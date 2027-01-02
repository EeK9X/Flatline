// NVIDIA pacing in a Vulkan game (2.22), with FlatlinePacer.dll in this process and standin_driver.cpp as the driver.
// Run by tools/wine-vulkan-pacing.sh, one case per run: <case>. Exit code 0: passed, 10: no Vulkan here.
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <string>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include "app/motion_test_render.h"
#include "core/driver_pacing.h"
#include "core/pacer_protocol.h"

namespace core = spikebuster::core;
using State = core::DriverPacingState;

namespace {

int g_faults = 0;
void Need(bool ok, const char* what) { if (!ok) { ++g_faults; printf("  FAIL: %s\n", what); } }

// `starting`: as the game starts, before it loads Vulkan, with the request passed on as the app does it.
core::PacerBlock* LoadPacer(bool starting = false) {
    flatline::motiontest::LoadSystemDll(L"dxgi.dll");
    if (starting) CreateEventW(nullptr, TRUE, FALSE, (std::wstring(core::kPacerNvidiaPrefix) + std::to_wstring(GetCurrentProcessId())).c_str());
    else flatline::motiontest::LoadSystemDll(L"vulkan-1.dll");
    if (!LoadLibraryW(L"FlatlinePacer.dll")) { printf("  FlatlinePacer.dll is missing\n"); return nullptr; }
    wchar_t name[64]{};
    swprintf(name, 64, L"%ls%lu", core::kPacerBlockPrefix, GetCurrentProcessId());
    const HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    auto* block = mapping ? static_cast<core::PacerBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0)) : nullptr;
    for (int i = 0; block && i < 200 && block->state == static_cast<int32_t>(core::PacerState::Loading); ++i) Sleep(25);
    if (!block || block->state != static_cast<int32_t>(core::PacerState::Ready)) { printf("  the limiter didn't start\n"); return nullptr; }
    block->ramp = 0;
    block->pacingPoint = static_cast<int32_t>(core::PacingPoint::LowLatency);
    return block;
}

void Ask(core::PacerBlock* block, int fps, bool nvidia = true) {
    block->driverPacing = static_cast<int32_t>(nvidia ? core::DriverPacingRequest::On : core::DriverPacingRequest::Off);
    block->targetMilliFps = fps * 1000;
}

double Seconds() {
    LARGE_INTEGER now{}, frequency{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

// The frame rate over `frames` frames, after some for the change to settle.
double Run(flatline::motiontest::Renderer& game, int frames, int settle = 10) {
    double start = 0;
    for (int i = 0; i < settle + frames; ++i) {
        if (i == settle) start = Seconds();
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        game.Draw({});
        game.Present(0);
    }
    return frames / (Seconds() - start);
}

bool Near(double fps, double wanted) { return std::fabs(fps / wanted - 1) < 0.04; }

// A game that lists its Vulkan 1.2 features with timeline semaphores off.
int Features(core::PacerBlock* block) {
    Ask(block, 50);
    const HMODULE loader = GetModuleHandleW(L"vulkan-1.dll");
    const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo = &app;
    VkInstance instance{};
    if (!get || reinterpret_cast<PFN_vkCreateInstance>(get(nullptr, "vkCreateInstance"))(&info, nullptr, &instance) != VK_SUCCESS) return 10;
    uint32_t count = 1;
    VkPhysicalDevice physical{};
    reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get(instance, "vkEnumeratePhysicalDevices"))(instance, &count, &physical);
    if (!count) return 10;
    const float priority = 1;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkPhysicalDeviceVulkan12Features features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    const char* extension = "VK_KHR_swapchain";
    VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device.pNext = &features;
    device.queueCreateInfoCount = 1;
    device.pQueueCreateInfos = &queue;
    device.enabledExtensionCount = 1;
    device.ppEnabledExtensionNames = &extension;
    VkDevice made{};
    const auto create = reinterpret_cast<PFN_vkCreateDevice>(get(instance, "vkCreateDevice"));
    Need(create(physical, &device, nullptr, &made) == VK_SUCCESS, "the device wasn't made");   // The log says with what.
    Need(!features.timelineSemaphore && !features.pNext, "the game's own list was changed");
    if (made) reinterpret_cast<PFN_vkDestroyDevice>(get(instance, "vkDestroyDevice"))(made, nullptr);
    return g_faults ? 5 : 0;
}

} // namespace

int main(int argc, char** argv) {
    const std::string test = argc > 1 ? argv[1] : "";
    setvbuf(stdout, nullptr, _IONBF, 0);
    core::PacerBlock* block = nullptr;
    if (test != "late" && !(block = LoadPacer(test == "starting"))) return 3;
    if (test == "features") return Features(block);

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"FlatlineVulkanPacingTest";
    RegisterClassW(&wc);
    const HWND window = CreateWindowW(wc.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 40, 40, 320, 200, nullptr, nullptr, nullptr, nullptr);
    std::wstring error;
    const auto make = [&] { return flatline::motiontest::MakeVulkan(window, 320, 200, error); };
    // The part the stand-in plays goes by the cap.
    const int fps = test == "silent" ? 51 : test == "loose" ? 52 : test == "refuses" ? 53 : 50;
    if (block && test != "starting") Ask(block, fps, test != "asked-later");
    auto game = make();
    if (!game) { printf("  skipped: %ls\n", error.c_str()); return 10; }
    if (test == "late" && !(block = LoadPacer())) return 3;
    Ask(block, fps);
    const auto state = [&] { return static_cast<State>(block->driverPacingState); };
    const auto report = [&](const char* step, double rate) {
        printf("  %s: %.1f fps, state %d, driver interval %d us, paced %llu\n", step, rate, block->driverPacingState, block->driverIntervalUs, static_cast<unsigned long long>(block->pacedFrames));
        return rate;
    };
    if (test == "paces") {
        Need(Near(report("50 fps", Run(*game, 150)), 50) && state() == State::Active && block->driverIntervalUs == 20000, "the driver doesn't hold 50 fps");
        Ask(block, 40);
        Need(Near(report("40 fps", Run(*game, 80)), 40) && state() == State::Active && block->driverIntervalUs == 25000, "a new cap isn't taken");
        Ask(block, 40, false);
        Need(Near(report("Low latency", Run(*game, 80)), 40) && state() == State::Off, "Flatline doesn't take over");
        Ask(block, 0);
        Need(report("no cap", Run(*game, 80)) > 55 && state() == State::Off, "the driver still paces without a cap");
        Ask(block, 50);
        Need(Near(report("50 fps again", Run(*game, 80)), 50) && state() == State::Active, "the driver doesn't take it back");
        game.reset();   // A new device and swap chain, while the driver paced the old one.
        if (!(game = make())) return 10;
        for (const double start = Seconds(); Seconds() - start < 2;) Run(*game, 1, 0);   // Flatline follows a new swap chain once the old one has been still.
        Need(Near(report("new device", Run(*game, 80)), 50) && state() == State::Active, "a new device isn't paced");
    } else if (test == "starting") {
        Need(Near(report("from the start", Run(*game, 80)), fps) && state() == State::Active, "the driver doesn't pace it");
    } else if (test == "late" || test == "asked-later") {
        Need(Near(report("joined late", Run(*game, 80)), fps) && state() == State::LateLoad, "it doesn't ask for a restart, or lost the cap");
    } else {
        // The driver lets Flatline down: Flatline holds the cap itself.
        Need(Near(report("Flatline's turn", Run(*game, 100, 150)), fps) && state() == State::Failed, "Flatline doesn't hold the cap itself");
    }
    game.reset();
    DestroyWindow(window);
    return g_faults ? 5 : 0;
}
