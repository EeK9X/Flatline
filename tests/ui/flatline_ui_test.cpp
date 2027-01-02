// Flatline UI test (Windows): starts the real Flatline.exe from a fresh portable folder and drives it from this
// separate process, the way a user would.
//
//   flatline_ui_test.exe <folder with Flatline.exe and FlatlinePacer.dll> <version> <output folder>
//   flatline_ui_test.exe <folder> <version> <output folder> --random <seed> <seconds>   (random-click run only)
//   flatline_ui_test.exe <folder> <version> <output folder> --sdr-hdr [switch|vulkan]   (SDR to HDR only, Experimental edition; switch: only Windows HDR on and off with a game; vulkan: only the Vulkan games)
//   flatline_ui_test.exe <folder> <version> <output folder> --other-gpu <fake_gpu_driver.dll>   (AMD and Intel cards only)
//
// Checks: the first-start question and its answer on disk, nothing written outside the folder, the version in the
// title bar, the default window size, dark title bar and window, every tab opens and its controls fit inside the
// window, no disabled (embossed) text labels, Light theme, text size 125% and Reset window size, About shows the version, a dragged size is not kept
// after a restart, and uninstall (Cancel keeps everything, "delete everything" removes the settings). Screenshots
// (BMP) of every step go to the output folder. Exit code: the number of failed checks (0 = all passed).
//
// Flatline requires administrator rights, so this test must run elevated too (GitHub's Windows runners are).
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <taskschd.h>
#include <oleacc.h>

#include <cstdio>
#include <cwctype>
#include <iterator>
#include <random>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <algorithm>
#include <array>
#include <tlhelp32.h>
#include <fstream>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "hdr_game.h"

namespace fs = std::filesystem;

namespace {

// From src/app/main.cpp and src/app/themed_dialog.h (kept in step by the test failing when they change).
constexpr UINT kGameStartMessage = WM_APP + 9;
constexpr UINT kPressMessage = WM_APP + 0x3A1;
constexpr UINT kExpandMessage = WM_APP + 0x3A2, kClippedMessage = WM_APP + 0x3A3, kUnboxedMessage = WM_APP + 0x3A4, kCardMessage = WM_APP + 0x3A5;
constexpr int kIdTabFirst = 1001, kIdPageFirst = 1011, kTabCount = 7;
constexpr int kSettingsTab = 6;
constexpr int kHdrTab = 5, kIdHdrFixOn = 1982, kIdSdrHdrOn = 2102, kIdSdrHdrStatus = 2109, kIdHdrGameHeader = 1955, kIdHdrGame = 1956;   // 1.42, 1.43
constexpr const wchar_t* kInHdr = L"HDR, converted by Flatline";   // The HDR tab, under the game's name.
constexpr int kIdExclusions = 1415, kIdAllow = 1673;   // Ignored apps and Never ignored
constexpr int kIdCloseToTray = 1401, kIdStartWithWindows = 1427;
constexpr int kIdSectionFirst = 1450, kAboutSection = 7, kExperimentalSection = 8, kSectionCount = 9;
constexpr int kIdThemeFirst = 1460;   // Dark, Light, Match Windows
constexpr int kIdAboutText = 1650, kIdUpdate = 1651, kIdAboutSupport = 1660, kIdAboutChannel = 1662, kIdAboutAdmin = 1663, kIdAboutAuto = 1664, kIdAboutFeedback = 1665;
constexpr int kIdGameName = 1100, kIdShowOverlay = 1105, kIdShowOverlayLabel = 1725, kIdScreenHeader = 1610, kIdLookHeader = 1233, kIdItemsHeader = 1211, kIdExport = 1106, kIdLimiterStatus = 1111, kIdNotGame = 1128, kIdFindConflicts = 1190, kIdCornerLabel = 1200, kIdMarginSlider = 1202, kIdCornerFirst = 1220, kIdPresetFirst = 1285, kIdDesignFirst = 1601, kIdStutterLine = 1707, kIdGroupFirst = 1280, kGroupCount = 5, kIdOverlayMore = 1709, kIdLayoutFirst = 1226, kIdHdrMore = 2125, kIdLatencyShowFirst = 1790;   // Overview and Overlay
constexpr int kReportsSection = 4;
constexpr int kIdExpOverlayBlock = 2141, kIdExpCompare = 2145;   // Settings > Experimental (1.48)
constexpr int kIdTextSizeSlider = 1851;   // 1.73: a slider; 1.76: 5 stops: 70, 85, 100, 125, 150 %
constexpr int kTextSizeStops[] = {70, 85, 100, 125, 150};
constexpr int kIdResetWindowSize = 1860, kIdViewFirst = 1863, kIdLatencyHeader = 1340, kIdPresentationHeader = 1307;   // 2.25: Compact, Expanded
constexpr int kIdHdrFixHeader = 1980, kIdSdrHdrHeader = 2100, kIdPresentHeader = 2160;   // Titles that close their group
constexpr int kMotionTab = 4, kIdMotionHint = 1730, kIdMotionMode = 1734, kIdMotionStatus = 1743;
constexpr int kIdMotionGame = 1732, kIdMotionTitle = 1754, kIdMotionBack = 1755, kIdMotionDisplayHeader = 1757, kIdMotionGamesHeader = 1758, kIdMotionSort = 1759, kIdMotionList = 1760, kIdMotionStrobeLine = 1762, kIdMotionStrobeSetup = 1763;   // 1.84: per game, first.
constexpr int kReportHotkeyId = 0x5250;   // main.cpp kDiagnosticsHotkeyId: the report shortcut copies the report by default.   // 1.56: motion clarity off while rebuilt
constexpr int kIdOsdItemCpuTemp = 1240 + 30, kIdCpuTempNote = 1239, kIdCpuSource = 1687;   // main.cpp kIdItemFirst + OsdItem::CpuTemp, and its note (2.24)
constexpr int kIdOsdItemRealFps = 1240 + 35;                 // main.cpp kIdItemFirst + OsdItem::RealFps (2.02)
constexpr int kOverlayTab = 1, kIdOsdItemMotion = 1240 + 34, kIdOsdItemGraph = 1240 + 3, kIdOsdItemLatency = 1240 + 31;   // main.cpp kIdItemFirst + OsdItem::Motion (1.63)
constexpr int kIdHotkey = 1403, kIdMotionHotkey = 1747, kIdOpenHotkey = 1685;         // The overlay and motion clarity shortcut fields.
constexpr int kShortcutsSection = 1, kDetectionSection = 3, kIdInGameKeysOn = 2190, kIdInGameKeyFirst = 2195;   // 1.81: in-game shortcuts
constexpr int kIdEngineFirst = 1125;   // Method: Flatline, Driver, Game.
constexpr int kIdPacingFirst = 1475;   // Smooth, Low latency, NVIDIA (2.11).
constexpr int kIdAboutSource = 2220, kIdAboutCreditsToggle = 2221, kIdAboutCredits = 1659, kIdAboutNotices = 2222;   // 2.11
constexpr int kIdHdrDisplayHeader = 1951;   // 2.15: a title that closes its group
constexpr int kIdHdrSwitch = 2230, kIdGuideFirst = 2240;   // 2.11: Windows HDR; the Guide link in About, then Learn more (motion, strobing, HDR)
constexpr int kIdLoadCap = 2200, kIdLoadCapLow = 2201;   // 1.90: the load-based cap on the Overview, Experimental build only
constexpr int kIdHideTearing = 2260, kIdTearWay = 2262, kIdTearLineLabel = 2263, kIdTearLine = 2264;   // 2.24: Hide tearing, the same
constexpr int kIdExpMotion = 2180;   // 1.60: the game's switch on the Motion tab, Experimental build only
constexpr int kGsyncTab = 3, kIdFlickerStatus = 1873, kIdFlickerRemove = 1874, kIdFlickerAppFirst = 1880;
constexpr int kIdGsyncLabelFirst = 1630, kIdGsyncComboFirst = 1640, kGsyncTweakCount = 5;   // 1.65: side by side   // 1.65: Flicker fix (Xbox app, Edge, Chrome, Discord first)
constexpr int kIdGsyncStatus = 1621, kIdGsyncRestart = 1622, kIdFlickerHeader = 1870, kIdFlickerHint = 1871, kIdAmdCapHeader = 2210, kIdAmdCap = 2211, kIdAmdCapHint = 2212;   // 1.93: AMD and Intel cards
constexpr int kBaseClientW = 372;     // default client width at 100%, DIPs
const wchar_t* kTabNames[kTabCount] = {L"overview", L"overlay", L"analyzer", L"gsync", L"motion", L"hdr", L"settings"};

fs::path g_out;
int g_failed = 0, g_passed = 0;
std::wofstream g_log;

void Log(std::wstring line) {
    for (wchar_t& c : line) if (c > 126) c = L'?';   // One "…" would stop both outputs for good.
    std::wprintf(L"%ls\n", line.c_str());
    std::fflush(stdout);
    g_log << line << L"\n";
    g_log.flush();
}

void Check(bool ok, const std::wstring& what) {
    (ok ? g_passed : g_failed)++;
    Log(std::wstring(ok ? L"PASS " : L"FAIL ") + what);
}

void Pause(int ms) { Sleep(ms); }

std::wstring ReadFileText(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    const std::string bytes = s.str();
    return std::wstring(bytes.begin(), bytes.end());   // ASCII is enough for these checks
}

bool Contains(const std::wstring& text, const std::wstring& part) { return text.find(part) != std::wstring::npos; }

// --- Windows of the Flatline process ---------------------------------------------------------------------------

struct Found { DWORD pid; const wchar_t* cls; HWND hwnd; bool visibleOnly; };

BOOL CALLBACK FindTop(HWND hwnd, LPARAM param) {
    auto* f = reinterpret_cast<Found*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (f->pid && pid != f->pid) return TRUE;
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if (wcscmp(cls, f->cls) != 0) return TRUE;
    if (f->visibleOnly && !IsWindowVisible(hwnd)) return TRUE;
    f->hwnd = hwnd;
    return FALSE;
}

HWND WaitWindow(DWORD pid, const wchar_t* cls, int ms, bool visibleOnly = true) {
    for (int waited = 0; waited <= ms; waited += 100) {
        Found f{pid, cls, nullptr, visibleOnly};
        EnumWindows(FindTop, reinterpret_cast<LPARAM>(&f));
        if (f.hwnd) return f.hwnd;
        Sleep(100);
    }
    return nullptr;
}

struct ById { int id; HWND hwnd; };
BOOL CALLBACK FindId(HWND hwnd, LPARAM param) {
    auto* f = reinterpret_cast<ById*>(param);
    if (GetDlgCtrlID(hwnd) == f->id) { f->hwnd = hwnd; return FALSE; }
    return TRUE;
}

HWND Control(HWND main, int id) {
    ById f{id, nullptr};
    EnumChildWindows(main, FindId, reinterpret_cast<LPARAM>(&f));
    return f.hwnd;
}

// A click on one of Flatline's buttons, as its parent sees it (pages pass it on to the main window).
// Text size slider: moves the thumb to a stop and lets go (what dragging it does).
bool SetTextSizeStop(HWND main, int stop, int settleMs = 1500) {
    HWND slider = Control(main, kIdTextSizeSlider);
    if (!slider) return false;
    SendMessageW(slider, TBM_SETPOS, TRUE, stop);
    SendMessageW(GetParent(slider), WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, stop), reinterpret_cast<LPARAM>(slider));
    Pause(settleMs);
    return true;
}

bool Click(HWND main, int id, int settleMs = 600) {
    HWND control = Control(main, id);
    if (!control) return false;
    SendMessageW(GetParent(control), WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(control));
    Pause(settleMs);
    return true;
}

// A click that opens a dialog: posted, so the test can answer the dialog while the click runs.
bool ClickLater(HWND main, int id) {
    HWND control = Control(main, id);
    if (!control) return false;
    PostMessageW(GetParent(control), WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(control));
    return true;
}

std::wstring Text(HWND hwnd) {
    const int n = GetWindowTextLengthW(hwnd);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    GetWindowTextW(hwnd, s.data(), n + 1);
    s.resize(static_cast<size_t>(n));
    return s;
}

// The keys in a shortcut's field: GetWindowText doesn't read another program's text fields.
std::wstring Keys(HWND field) {
    wchar_t text[100]{};
    if (field) SendMessageW(field, WM_GETTEXT, std::size(text), reinterpret_cast<LPARAM>(text));
    return text;
}

// The chosen row of a drop-down list (Windows gives no window text for another process's combo box).
std::wstring ChosenRow(HWND combo) {
    std::array<wchar_t, 128> text{};
    const auto at = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (at >= 0 && SendMessageW(combo, CB_GETLBTEXTLEN, static_cast<WPARAM>(at), 0) < static_cast<LRESULT>(text.size()))
        SendMessageW(combo, CB_GETLBTEXT, static_cast<WPARAM>(at), reinterpret_cast<LPARAM>(text.data()));
    return text.data();
}

// Width in pixels of a control's text in Segoe UI 9 pt (text size 100%) at the window's DPI. The control's own
// font handle belongs to Flatline's process and can't be used here; at larger text sizes the real text is wider.
int MinTextWidth(HWND hwnd) {
    const std::wstring text = Text(hwnd);
    HDC dc = GetDC(nullptr);
    HFONT font = CreateFontW(-MulDiv(9, static_cast<int>(GetDpiForWindow(hwnd)), 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, old);
    DeleteObject(font);
    ReleaseDC(nullptr, dc);
    return size.cx;
}

std::wstring DialogText(HWND dialog) {
    if (!OpenClipboard(nullptr)) return {};
    EmptyClipboard();
    CloseClipboard();
    SendMessageW(dialog, WM_COPY, 0, 0);
    std::wstring out;
    for (int i = 0; i < 20 && !OpenClipboard(nullptr); ++i) Sleep(50);
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) { out = p; GlobalUnlock(h); }
    CloseClipboard();
    return out;
}

// The report, as the report shortcut copies it (1.63).
std::wstring ReportText(HWND main) {
    if (OpenClipboard(nullptr)) { EmptyClipboard(); CloseClipboard(); }
    DWORD_PTR result = 0;
    SendMessageTimeoutW(main, WM_HOTKEY, kReportHotkeyId, 0, SMTO_ABORTIFHUNG, 30000, &result);
    std::wstring out;
    for (int i = 0; i < 20 && !OpenClipboard(nullptr); ++i) Sleep(50);
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
        if (const auto* p = static_cast<const wchar_t*>(GlobalLock(h))) { out = p; GlobalUnlock(h); }
    CloseClipboard();
    return out;
}

void Press(HWND dialog, int id) {
    PostMessageW(dialog, kPressMessage, static_cast<WPARAM>(id), 0);
    for (int i = 0; i < 50 && IsWindow(dialog) && IsWindowVisible(dialog); ++i) Sleep(100);
}

SIZE ClientSize(HWND hwnd) {
    RECT r{};
    GetClientRect(hwnd, &r);
    return {r.right, r.bottom};
}

// --- Screenshots ---------------------------------------------------------------------------------------------

std::vector<uint32_t> Capture(HWND hwnd, int& w, int& h) {
    RECT r{};
    GetWindowRect(hwnd, &r);
    w = r.right - r.left; h = r.bottom - r.top;
    std::vector<uint32_t> pixels;
    if (w <= 0 || h <= 0) return pixels;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader); info.bmiHeader.biWidth = w; info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap && bits) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT);
        pixels.assign(static_cast<uint32_t*>(bits), static_cast<uint32_t*>(bits) + static_cast<size_t>(w) * h);
        // Wine draws nothing for PW_RENDERFULLCONTENT: copy the window from the screen instead.
        if (std::all_of(pixels.begin(), pixels.end(), [](uint32_t p) { return (p & 0xFFFFFF) == 0; })) {
            BitBlt(dc, 0, 0, w, h, screen, r.left, r.top, SRCCOPY);
            pixels.assign(static_cast<uint32_t*>(bits), static_cast<uint32_t*>(bits) + static_cast<size_t>(w) * h);
        }
        SelectObject(dc, old);
    }
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return pixels;
}

void SaveBmp(const fs::path& path, int w, int h, const std::vector<uint32_t>& pixels) {
    if (pixels.empty()) return;
    std::ofstream out(path, std::ios::binary);
    const uint32_t size = static_cast<uint32_t>(pixels.size() * 4);
    BITMAPFILEHEADER file{0x4D42, 54 + size, 0, 0, 54};
    BITMAPINFOHEADER info{sizeof(info), w, -h, 1, 32, BI_RGB, size, 2835, 2835, 0, 0};
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(pixels.data()), size);
}

// Saves a picture of the window; returns the average brightness (0-255) of its client area.
int Shot(HWND hwnd, const std::wstring& name) {
    int w = 0, h = 0;
    const auto pixels = Capture(hwnd, w, h);
    SaveBmp(g_out / (name + L".bmp"), w, h, pixels);
    if (pixels.empty()) return -1;
    RECT window{}, client{};
    GetWindowRect(hwnd, &window);
    GetClientRect(hwnd, &client);
    POINT origin{0, 0};
    ClientToScreen(hwnd, &origin);
    const int x0 = origin.x - window.left, y0 = origin.y - window.top;
    uint64_t sum = 0, n = 0;
    for (int y = y0; y < y0 + client.bottom && y < h; y += 2)
        for (int x = x0; x < x0 + client.right && x < w; x += 2) {
            const uint32_t p = pixels[static_cast<size_t>(y) * w + x];
            sum += ((p >> 16) & 255) * 30 + ((p >> 8) & 255) * 59 + (p & 255) * 11;
            ++n;
        }
    return n ? static_cast<int>(sum / n / 100) : -1;
}

// The name a screen reader gets for a control.
std::wstring SpokenName(HWND hwnd) {
    IAccessible* accessible = nullptr;
    if (FAILED(AccessibleObjectFromWindow(hwnd, static_cast<DWORD>(OBJID_CLIENT), IID_PPV_ARGS(&accessible))) || !accessible) return L"";
    VARIANT self{};
    self.vt = VT_I4;
    self.lVal = CHILDID_SELF;
    BSTR name = nullptr;
    accessible->get_accName(self, &name);
    accessible->Release();
    const std::wstring text = name ? name : L"";
    SysFreeString(name);
    return text;
}

// How many light lines 1 to 40 pixels wide cross a window's row at `percent` of its height (0 when one is wider).
int LightLines(HWND hwnd, int percent) {
    int w = 0, h = 0;
    const auto pixels = Capture(hwnd, w, h);
    if (pixels.empty()) return 0;
    int lines = 0, run = 0;
    for (int x = 0; x <= w; ++x) {
        const bool light = x < w && ((pixels[static_cast<size_t>(h * percent / 100) * w + x] >> 8) & 255) > 150;
        if (light) { if (++run > 40) return 0; }
        else { lines += run > 0; run = 0; }
    }
    return lines;
}

// --- Process ---------------------------------------------------------------------------------------------------

HANDLE Start(const fs::path& exe, const std::wstring& args) {
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpFile = exe.c_str();
    info.lpParameters = args.empty() ? nullptr : args.c_str();
    const std::wstring dir = exe.parent_path().wstring();
    info.lpDirectory = dir.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) return nullptr;
    return info.hProcess;
}

// The program the Start with Windows task runs, as its XML names it; empty when there is no task.
std::wstring StartupTask() {
    std::wstring found;
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    static const CLSID scheduler{0x0f87369f, 0xa4e5, 0x4cfc, {0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd}};
    ITaskService* service = nullptr;
    if (SUCCEEDED(CoCreateInstance(scheduler, nullptr, CLSCTX_INPROC_SERVER, __uuidof(ITaskService), reinterpret_cast<void**>(&service))) && service) {
        VARIANT none{};
        ITaskFolder* folder = nullptr;
        IRegisteredTask* task = nullptr;
        BSTR root = SysAllocString(L"\\"), name = SysAllocString(L"Flatline"), xml = nullptr;
        if (SUCCEEDED(service->Connect(none, none, none, none)) && SUCCEEDED(service->GetFolder(root, &folder)) && folder &&
            SUCCEEDED(folder->GetTask(name, &task)) && task && SUCCEEDED(task->get_Xml(&xml)) && xml) {
            const std::wstring text = xml;
            const size_t start = text.find(L"<Command>"), end = text.find(L"</Command>");
            found = start == std::wstring::npos || end == std::wstring::npos ? L"?" : text.substr(start + 9, end - start - 9);
        }
        for (BSTR s : {root, name, xml}) SysFreeString(s);
        if (task) task->Release();
        if (folder) folder->Release();
        service->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return found;
}

// Flatline's main window in a process that runs this exe.
BOOL CALLBACK FindFlatline(HWND hwnd, LPARAM param) {
    auto* found = reinterpret_cast<std::pair<fs::path, HWND>*>(param);
    wchar_t cls[64] = {}, path[1024] = {};
    GetClassNameW(hwnd, cls, 64);
    if (wcscmp(cls, L"Flatline.Settings") != 0 || !IsWindowVisible(hwnd)) return TRUE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, [&] { DWORD pid = 0; GetWindowThreadProcessId(hwnd, &pid); return pid; }());
    DWORD size = 1024;
    if (process && QueryFullProcessImageNameW(process, 0, path, &size) && _wcsicmp(path, found->first.c_str()) == 0) found->second = hwnd;
    if (process) CloseHandle(process);
    return found->second == nullptr;
}
HWND WaitFlatline(const fs::path& exe, int ms) {
    std::pair<fs::path, HWND> found{exe, nullptr};
    for (int waited = 0; waited <= ms && !found.second; waited += 200) { EnumWindows(FindFlatline, reinterpret_cast<LPARAM>(&found)); if (!found.second) Sleep(200); }
    return found.second;
}

bool WaitExit(HANDLE process, int ms, DWORD* code = nullptr) {
    if (!process) return false;
    const bool exited = WaitForSingleObject(process, static_cast<DWORD>(ms)) == WAIT_OBJECT_0;
    if (exited && code) GetExitCodeProcess(process, code);
    return exited;
}

void Kill(HANDLE process) {
    if (process && WaitForSingleObject(process, 0) != WAIT_OBJECT_0) { TerminateProcess(process, 9); WaitForSingleObject(process, 5000); }
}

// The files of the DLLs and the exe a process has loaded.
std::vector<fs::path> Modules(DWORD pid) {
    std::vector<fs::path> files;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    if (snapshot == INVALID_HANDLE_VALUE) return files;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Module32FirstW(snapshot, &entry); more; more = Module32NextW(snapshot, &entry)) files.emplace_back(entry.szExePath);
    CloseHandle(snapshot);
    return files;
}

// Every visible control of a page lies inside the window horizontally (nothing cut off on the right).
struct FitCheck { HWND main; LONG right; int count; int outside; std::wstring first; };
BOOL CALLBACK CheckFit(HWND hwnd, LPARAM param) {
    auto* f = reinterpret_cast<FitCheck*>(param);
    if (!IsWindowVisible(hwnd)) return TRUE;
    RECT r{};
    GetWindowRect(hwnd, &r);
    MapWindowPoints(nullptr, f->main, reinterpret_cast<POINT*>(&r), 2);
    if (r.right <= r.left || r.bottom <= r.top) return TRUE;
    ++f->count;
    if (r.left < 0 || r.right > f->right + 1) {
        if (!f->outside++) f->first = L"id " + std::to_wstring(GetDlgCtrlID(hwnd)) + L" \"" + Text(hwnd).substr(0, 40) + L"\" x "
                                      + std::to_wstring(r.left) + L".." + std::to_wstring(r.right);
    }
    return TRUE;
}

// 1.46: Windows draws a disabled STATIC's text embossed (doubled and blurry on a dark page,
// worst under HDR), so a visible text label must never be disabled; Flatline dims it instead.
struct DisabledText { int count; std::wstring first; };
BOOL CALLBACK FindDisabledText(HWND hwnd, LPARAM param) {
    auto* d = reinterpret_cast<DisabledText*>(param);
    wchar_t cls[16] = {};
    GetClassNameW(hwnd, cls, 16);
    if (!IsWindowVisible(hwnd) || _wcsicmp(cls, L"Static") != 0 || IsWindowEnabled(hwnd)) return TRUE;
    if (Text(hwnd).empty()) return TRUE;
    if (!d->count++) d->first = L"id " + std::to_wstring(GetDlgCtrlID(hwnd)) + L" \"" + Text(hwnd).substr(0, 40) + L"\"";
    return TRUE;
}

// 2.15 (EeK): the layout rules, on every control a page shows. Boxes (buttons, lists, fields) are at least 8 DIP
// apart or touch side by side; what starts a row starts at one of the page's few left edges, never a few pixels off;
// check boxes in columns come out even; a text is at most 15 words. Everything to click is at least 32 DIP tall and all
// boxes are as tall; what belongs to a check box is indented 24; a text of several lines uses the page's whole width.
// Gives one line per miss.
struct LayoutItem { int id; bool boxed, check, list, text, lines; RECT r; std::wstring label; bool onOff = false; };
struct LayoutPage { HWND page; std::vector<LayoutItem> items; };
BOOL CALLBACK CollectLayout(HWND hwnd, LPARAM param) {
    auto* p = reinterpret_cast<LayoutPage*>(param);
    if (GetParent(hwnd) != p->page || !IsWindowVisible(hwnd)) return TRUE;
    wchar_t cls[32] = {};
    GetClassNameW(hwnd, cls, 32);
    if (_wcsicmp(cls, L"msctls_trackbar32") == 0) return TRUE;   // Its window reaches past the line it draws.
    const int id = GetDlgCtrlID(hwnd);
    if (id >= kIdCornerFirst && id < kIdCornerFirst + 4) return TRUE;   // Small on purpose (EeK), checked with the Overlay rows.
    LayoutItem item{id, false, false, false, _wcsicmp(cls, L"Static") == 0, false, {}, {}};
    GetWindowRect(hwnd, &item.r);
    MapWindowPoints(nullptr, p->page, reinterpret_cast<POINT*>(&item.r), 2);
    if (item.r.right <= item.r.left || item.r.bottom <= item.r.top) return TRUE;
    item.label = Text(hwnd);
    item.list = _wcsicmp(cls, L"ComboBox") == 0 || _wcsicmp(cls, L"Edit") == 0;
    item.lines = _wcsicmp(cls, L"Edit") == 0 && (GetWindowLongPtrW(hwnd, GWL_STYLE) & ES_MULTILINE);
    const bool button = _wcsicmp(cls, L"Button") == 0;
    const LRESULT unboxed = button ? SendMessageW(hwnd, kUnboxedMessage, 0, 0) : 0;
    item.onOff = unboxed == 3;   // A switch: its window is the row, with its name at the left.
    item.check = unboxed == 1 || item.onOff;
    item.boxed = item.list || (button && !unboxed);
    p->items.push_back(std::move(item));
    return TRUE;
}

int WordCount(const std::wstring& text) {
    std::wistringstream in(text);
    int count = 0;
    for (std::wstring word; in >> word;) count += std::any_of(word.begin(), word.end(), [](wchar_t c) { return iswalnum(c) != 0; });
    return count;
}

// 2.24 (EeK): a switch has no "On" or "Off" beside it, so the last thing drawn in its row is the 40 DIP switch itself, and
// a screen reader gets the state in its name. Gives one line per miss; `seen` counts the switches looked at.
std::vector<std::wstring> SwitchProblems(HWND main, HWND page, UINT dpi, int& seen) {
    LayoutPage p{page, {}};
    EnumChildWindows(page, CollectLayout, reinterpret_cast<LPARAM>(&p));
    int w = 0, h = 0;
    const auto pixels = Capture(main, w, h);
    RECT window{};
    GetWindowRect(main, &window);
    std::vector<std::wstring> problems;
    for (const auto& item : p.items) {
        if (!item.onOff && item.id != kIdShowOverlay) continue;
        ++seen;
        HWND control = Control(main, item.id);
        const std::wstring state = SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED ? L", on" : L", off", spoken = SpokenName(control);
        const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;   // Wine can't give a control another name.
        if (!wine && spoken != item.label + state) problems.push_back(L"\"" + item.label + L"\" is read as \"" + spoken + L"\"");
        RECT r{}, visible{};
        GetWindowRect(control, &r);
        GetWindowRect(page, &visible);
        if (pixels.empty() || r.top < visible.top || r.bottom > visible.bottom) continue;   // Scrolled out of sight.
        OffsetRect(&r, -window.left, -window.top);
        if (r.left < 0 || r.top < 0 || r.right > w || r.bottom > h) continue;
        const auto at = [&](LONG x, LONG y) { return pixels[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)]; };
        const uint32_t empty = at(r.right - 1, r.top + 1);
        const auto drawn = [&](LONG x) {
            for (LONG y = r.top + 1; y < r.bottom - 1; ++y) {
                const uint32_t c = at(x, y);
                int off = 0;
                for (int shift : {0, 8, 16}) off += std::abs(static_cast<int>((c >> shift) & 255) - static_cast<int>((empty >> shift) & 255));
                if (off > 24) return true;
            }
            return false;
        };
        LONG end = r.right;
        while (end > r.left && !drawn(end - 1)) --end;
        LONG start = end;
        while (start > r.left && drawn(start - 1)) --start;
        const int dips = MulDiv(static_cast<int>(end - start), 96, static_cast<int>(dpi));
        if (dips < 36 || dips > 44) problems.push_back(std::to_wstring(dips) + L" DIP wide is the last thing in the row of \"" + item.label + L"\", not the switch");
    }
    return problems;
}

// The circle's size of every slider, on screen or not (2.15: the HDR tab's had their own).
BOOL CALLBACK CollectSliderSizes(HWND hwnd, LPARAM param) {
    wchar_t cls[32] = {};
    GetClassNameW(hwnd, cls, 32);
    if (_wcsicmp(cls, TRACKBAR_CLASSW) == 0) reinterpret_cast<std::vector<LRESULT>*>(param)->push_back(SendMessageW(hwnd, TBM_GETTHUMBLENGTH, 0, 0));
    return TRUE;
}

// The cards of a page in the expanded view (2.25); none in the compact one.
std::vector<RECT> Cards(HWND page) {
    std::vector<RECT> cards;
    for (WPARAM i = 0;; ++i) {
        const LRESULT card = SendMessageW(page, kCardMessage, i, 2);
        if (card != 0 && card != 1) return cards;
        const LRESULT from = SendMessageW(page, kCardMessage, i, 0), to = SendMessageW(page, kCardMessage, i, 1);
        if (card) cards.push_back({GET_X_LPARAM(from), GET_Y_LPARAM(from), GET_X_LPARAM(to), GET_Y_LPARAM(to)});
    }
}

std::vector<std::wstring> GroupLayoutProblems(LayoutPage p, UINT dpi, const std::vector<int>& longTexts) {
    std::vector<std::wstring> problems;
    const auto px = [&](int dip) { return MulDiv(dip, static_cast<int>(dpi), 96); };
    const auto name = [](const LayoutItem& i) { return L"id " + std::to_wstring(i.id) + L" \"" + i.label.substr(0, 30) + L"\""; };
    const auto sameRow = [](const LayoutItem& a, const LayoutItem& b) {
        const LONG shared = std::min(a.r.bottom, b.r.bottom) - std::max(a.r.top, b.r.top);
        return shared > std::min(a.r.bottom - a.r.top, b.r.bottom - b.r.top) / 2;
    };
    auto& items = p.items;
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.r.top != b.r.top ? a.r.top < b.r.top : a.r.left < b.r.left; });
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& a = items[i];
        if (a.text && WordCount(a.label) > 15 && std::find(longTexts.begin(), longTexts.end(), a.id) == longTexts.end())
            problems.push_back(std::to_wstring(WordCount(a.label)) + L" words in " + name(a));
        for (size_t j = i + 1; j < items.size() && a.boxed; ++j) {
            const auto& b = items[j];
            if (!b.boxed) continue;
            const LONG across = std::max(a.r.left, b.r.left) - std::min(a.r.right, b.r.right), down = std::max(a.r.top, b.r.top) - std::min(a.r.bottom, b.r.bottom);
            const LONG gap = sameRow(a, b) ? across : across < 0 ? down : px(8);
            if (sameRow(a, b) && gap >= -1 && gap <= 1) continue;   // One row of choices: they share a border.
            if (gap < px(8) - 1) problems.push_back(std::to_wstring(gap) + L" px between " + name(a) + L" and " + name(b));
        }
    }
    // A column of lists, fields or buttons starts right after its longest name (EeK: Highlights' list was far from it).
    std::map<LONG, std::pair<int, std::wstring>> columns;   // By left edge: the closest name's gap, and that name.
    HDC dc = GetDC(nullptr);
    HFONT font = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, 0, 0, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    for (const auto& a : items) {
        if (!a.text || a.label.empty() || a.id == kIdGameName) continue;   // The game's name is a menu itself, not the name of Pause.
        const LayoutItem* next = nullptr;
        for (const auto& b : items)
            if (b.boxed && sameRow(a, b) && b.r.left >= a.r.right - 1 && (!next || b.r.left < next->r.left)) next = &b;
        if (!next) continue;
        SIZE size{};
        GetTextExtentPoint32W(dc, a.label.c_str(), static_cast<int>(a.label.size()), &size);
        const int gap = static_cast<int>(next->r.left - a.r.left - size.cx);
        const auto [at, added] = columns.try_emplace(next->r.left, gap, name(a));
        if (!added && gap < at->second.first) at->second = {gap, name(a)};
    }
    for (const auto& a : items) {   // A switch or slider shares the column of the lists around it, and its name counts there.
        SIZE size{};
        const auto names = [&](LONG left) { return a.onOff || (a.text && std::abs(a.r.right - left) <= 1); };   // A slider's name ends where its column starts.
        if (a.onOff || a.text) GetTextExtentPoint32W(dc, a.label.c_str(), static_cast<int>(a.label.size()), &size);
        for (auto& [left, closest] : columns)
            if (const int gap = static_cast<int>(left - a.r.left - size.cx); names(left) && gap >= 0 && gap < closest.first) closest = {gap, name(a)};
    }
    SelectObject(dc, oldFont);
    DeleteObject(font);
    ReleaseDC(nullptr, dc);
    for (const auto& [left, closest] : columns)
        if (closest.first > px(40)) problems.push_back(std::to_wstring(closest.first) + L" px from the name to its control: " + closest.second);
    LONG boxHeight = 0, pageLeft = LONG_MAX, pageRight = 0;
    for (const auto& a : items) {
        pageLeft = std::min(pageLeft, a.r.left);
        pageRight = std::max(pageRight, a.r.right);
        const LONG height = a.r.bottom - a.r.top;
        if ((a.boxed || a.check) && height < px(32)) problems.push_back(std::to_wstring(height) + L" px tall: " + name(a));
        if (!a.boxed || a.lines) continue;
        if (boxHeight && std::abs(height - boxHeight) > 1) problems.push_back(std::to_wstring(height) + L" px tall, not " + std::to_wstring(boxHeight) + L": " + name(a));
        else boxHeight = height;
    }
    for (const auto& a : items) {
        const bool alone = std::none_of(items.begin(), items.end(), [&](const auto& b) { return &a != &b && sameRow(a, b); });
        if (alone && a.text && boxHeight && a.r.bottom - a.r.top > boxHeight && a.r.right < pageRight - px(8)) problems.push_back(L"wraps before the page's edge: " + name(a));
    }
    // A row of buttons fills the page's width (EeK: two buttons and a third of another width below looked uneven).
    LONG edge = 0;   // Without the Guide link, whose window reaches 4 past the edge so that its text ends there.
    for (const auto& a : items) if (a.label != L"Guide") edge = std::max(edge, a.r.right);
    for (const auto& a : items) {
        const auto button = [](const LayoutItem& i) { return i.boxed && !i.list; };
        const auto inRow = [&](const LayoutItem& b) { return &a != &b && sameRow(a, b); };
        const bool row = button(a) && std::any_of(items.begin(), items.end(), inRow) && std::all_of(items.begin(), items.end(), [&](const auto& b) { return !inRow(b) || (button(b) && b.r.left < a.r.left); });
        if (row && std::abs(a.r.right - edge) > 1) problems.push_back(std::to_wstring(edge - a.r.right) + L" px free after the buttons that end with " + name(a));
    }
    // Left edges of what starts a row, and of the first box in it.
    std::vector<const LayoutItem*> starts;
    for (const auto& a : items) {
        bool first = true, firstBox = a.boxed;
        for (const auto& b : items) {
            if (&a == &b || !sameRow(a, b) || b.r.left >= a.r.left) continue;
            first = false;
            if (b.boxed) firstBox = false;
        }
        if (first || firstBox) starts.push_back(&a);
    }
    for (size_t i = 0; i < starts.size(); ++i)
        for (size_t j = i + 1; j < starts.size(); ++j) {
            const LONG off = std::abs(starts[i]->r.left - starts[j]->r.left);
            if (off >= 1 && off <= px(7)) problems.push_back(std::to_wstring(off) + L" px off: the left edges of " + name(*starts[i]) + L" and " + name(*starts[j]));
        }
    for (const auto* a : starts) {
        const LONG indent = a->r.left - pageLeft;
        if (a->id >= kIdFlickerAppFirst && a->id < kIdFlickerAppFirst + 24) continue;   // In the box of Flicker fix.
        if (indent > px(7) && indent < px(40) && std::abs(indent - px(24)) > 1) problems.push_back(std::to_wstring(indent) + L" px indent: " + name(*a));
    }
    // Lists and fields that end a few pixels apart.
    for (size_t i = 0; i < items.size(); ++i)
        for (size_t j = i + 1; j < items.size(); ++j) {
            const LONG off = std::abs(items[i].r.right - items[j].r.right);
            if (items[i].list && items[j].list && off >= 1 && off <= px(7)) problems.push_back(std::to_wstring(off) + L" px off: the right edges of " + name(items[i]) + L" and " + name(items[j]));
        }
    // Check boxes in columns: rows of the same width, one after the other. Only the last may be shorter, by one.
    std::vector<size_t> rows;
    const auto even = [&] {
        for (size_t k = 0; k < rows.size(); ++k)
            if (*std::max_element(rows.begin(), rows.end()) > 1 && rows[k] < rows.front() - (k + 1 == rows.size() && rows.front() > 1 ? 1 : 0)) return false;
        return true;
    };
    LONG left = -1, bottom = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        if (!items[i].check) continue;
        if (std::any_of(items.begin(), items.end(), [&](const auto& b) { return b.check && &b != &items[i] && sameRow(b, items[i]) && b.r.left < items[i].r.left; })) continue;
        const size_t width = static_cast<size_t>(std::count_if(items.begin(), items.end(), [&](const auto& b) { return b.check && sameRow(b, items[i]); }));
        if (left != items[i].r.left || items[i].r.top > bottom + px(6)) {
            if (!even()) problems.push_back(L"uneven columns of check boxes above " + name(items[i]));
            rows.clear();
        }
        rows.push_back(width);
        left = items[i].r.left; bottom = items[i].r.bottom;
    }
    if (!even()) problems.push_back(L"uneven columns of check boxes at the end");
    return problems;
}

// In the expanded view the rules hold in each card, and for what is outside them. There every control is inside one card or
// outside all, and the cards are 12 DIP apart.
std::vector<std::wstring> LayoutProblems(HWND page, UINT dpi, const std::vector<int>& longTexts = {}) {
    LayoutPage all{page, {}};
    EnumChildWindows(page, CollectLayout, reinterpret_cast<LPARAM>(&all));
    const auto cards = Cards(page);
    std::vector<LayoutPage> groups(cards.size() + 1, LayoutPage{page, {}});
    std::vector<std::wstring> problems;
    for (const auto& item : all.items) {
        size_t in = cards.size();
        for (size_t i = 0; i < cards.size(); ++i) {
            RECT shared{};
            if (!IntersectRect(&shared, &item.r, &cards[i])) continue;
            in = i;
            if (!EqualRect(&shared, &item.r)) problems.push_back(L"over the edge of its card: id " + std::to_wstring(item.id) + L" \"" + item.label.substr(0, 30) + L"\"");
        }
        groups[in].items.push_back(item);
    }
    const LONG gap = MulDiv(12, static_cast<int>(dpi), 96);
    for (size_t i = 0; i < cards.size(); ++i)
        for (size_t j = i + 1; j < cards.size(); ++j) {
            const auto &a = cards[i], &b = cards[j];
            const LONG across = std::max(a.left, b.left) - std::min(a.right, b.right), down = std::max(a.top, b.top) - std::min(a.bottom, b.bottom);
            if (std::max(across, down) < gap - 1) problems.push_back(std::to_wstring(std::max(across, down)) + L" px between two cards");
        }
    for (const auto& group : groups)
        for (auto& problem : GroupLayoutProblems(group, dpi, longTexts)) problems.push_back(std::move(problem));
    return problems;
}

DWORD Pid(HANDLE process) { return process ? GetProcessId(process) : 0; }

// For a failed wait: every top-level window of the process, so the log shows what was open instead.
BOOL CALLBACK ListTop(HWND hwnd, LPARAM param) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != static_cast<DWORD>(param)) return TRUE;
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    Log(L"    window " + std::wstring(cls) + L" \"" + Text(hwnd) + L"\"" + (IsWindowVisible(hwnd) ? L" visible" : L" hidden"));
    return TRUE;
}
void ListWindows(DWORD pid) { EnumWindows(ListTop, static_cast<LPARAM>(pid)); }

// Visible console windows on the desktop (the self-delete script must never show one).
BOOL CALLBACK CountConsole(HWND hwnd, LPARAM param) {
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if ((wcscmp(cls, L"ConsoleWindowClass") == 0 || wcscmp(cls, L"WineConsoleClass") == 0) && IsWindowVisible(hwnd)) ++*reinterpret_cast<int*>(param);
    return TRUE;
}
// Console hosts that belong to a ping.exe. In the hidden script the cmd.exe owns the console and ping shares it; when
// the script is started detached, ping has no console and Windows creates a new (visible) one for it.
int PingOwnedConsoles() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    std::vector<PROCESSENTRY32W> all;
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL more = Process32FirstW(snap, &entry); more; more = Process32NextW(snap, &entry)) all.push_back(entry);
    CloseHandle(snap);
    int count = 0;
    for (const auto& host : all) {
        if (_wcsicmp(host.szExeFile, L"conhost.exe") != 0 && _wcsicmp(host.szExeFile, L"wineconsole.exe") != 0) continue;
        for (const auto& parent : all) {
            if (parent.th32ProcessID != host.th32ParentProcessID) continue;
            static std::vector<std::wstring> seen;
            const std::wstring chain = std::wstring(host.szExeFile) + L" <- " + parent.szExeFile;
            if (std::find(seen.begin(), seen.end(), chain) == seen.end()) { seen.push_back(chain); Log(L"    console host: " + chain); }
            if (_wcsicmp(parent.szExeFile, L"ping.exe") == 0) ++count;
            break;
        }
    }
    return count;
}
int VisibleConsoleWindows() {
    int count = 0;
    EnumWindows(CountConsole, reinterpret_cast<LPARAM>(&count));
    return count + PingOwnedConsoles();
}

// --- Random-click run (dev-rules APP_RULES "Random-click run before a release") ------------------------------------
// Clicks, types, scrolls and resizes at random for a set time; a crash, a hang or a window that stops answering
// fails it. The choices come from the seed, so a failure can be run again with the same seed (timing can differ).

// Never clicked: anything that leaves the app (links, network, files, other programs) or changes Windows or the
// driver, and the controls that end the run (uninstall, quit). Matched on the control's text, so new ones are
// caught too.
bool Forbidden(HWND hwnd) {
    std::wstring text = Text(hwnd);
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    static const wchar_t* const kWords[] = {L"uninstall", L"update", L"http", L"ko-fi", L"github", L"feedback", L"restart",
        L"export", L"verify", L"open", L"find", L"license", L"folder", L"browse", L"report", L"download", L"install",
        L"quit", L"exit", L"tray", L"windows", L"driver", L"record", L"apply", L"block", L"copy", L"save", L"add",
        L"remove", L"test", L"session log"};
    for (const wchar_t* word : kWords)
        if (text.find(word) != std::wstring::npos) return true;
    return false;
}

struct Clickable { std::vector<HWND> list; };
BOOL CALLBACK CollectClickable(HWND hwnd, LPARAM param) {
    if (!IsWindowVisible(hwnd) || !IsWindowEnabled(hwnd) || Forbidden(hwnd)) return TRUE;
    wchar_t cls[32] = {};
    GetClassNameW(hwnd, cls, 32);
    if (_wcsicmp(cls, L"Button") == 0 || _wcsicmp(cls, L"ComboBox") == 0 || _wcsicmp(cls, L"msctls_trackbar32") == 0 ||
        (_wcsicmp(cls, L"Static") == 0 && (GetWindowLongW(hwnd, GWL_STYLE) & SS_NOTIFY)))
        reinterpret_cast<Clickable*>(param)->list.push_back(hwnd);
    return TRUE;
}

// Other visible windows of the process (dialogs, menus): answered with Cancel, else OK, else closed.
struct Popups { DWORD pid; HWND main; std::vector<HWND> list; };
BOOL CALLBACK CollectPopups(HWND hwnd, LPARAM param) {
    auto* p = reinterpret_cast<Popups*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if (pid == p->pid && hwnd != p->main && IsWindowVisible(hwnd) && wcscmp(cls, L"Flatline.Overlay") != 0) p->list.push_back(hwnd);
    return TRUE;
}

void SendKey(WORD key, bool shift = false) {
    std::vector<INPUT> in;
    const auto add = [&](WORD vk, bool up) { INPUT i{}; i.type = INPUT_KEYBOARD; i.ki.wVk = vk; i.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0; in.push_back(i); };
    if (shift) add(VK_SHIFT, false);
    add(key, false); add(key, true);
    if (shift) add(VK_SHIFT, true);
    SendInput(static_cast<UINT>(in.size()), in.data(), sizeof(INPUT));
}

void MouseAt(POINT screen, DWORD flags, DWORD data = 0) {
    SetCursorPos(screen.x, screen.y);
    INPUT i{};
    i.type = INPUT_MOUSE; i.mi.dwFlags = flags; i.mi.mouseData = data;
    SendInput(1, &i, sizeof(INPUT));
}

// The rows of a list: each app or game with its state, as a screen reader gets it.
std::wstring Row(HWND list, int row) {
    wchar_t text[300]{};
    const LRESULT length = SendMessageW(list, LB_GETTEXTLEN, static_cast<WPARAM>(row), 0);
    if (length > 0 && length < static_cast<LRESULT>(std::size(text))) SendMessageW(list, LB_GETTEXT, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(text));
    return text;
}
std::vector<std::wstring> ListRows(HWND list) {
    std::vector<std::wstring> rows;
    for (LRESULT i = 0, count = list ? SendMessageW(list, LB_GETCOUNT, 0, 0) : 0; i < count; ++i) rows.push_back(Row(list, static_cast<int>(i)));
    return rows;
}
void PressRow(HWND list, int row, WORD key) {
    SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(row), 0);
    PostMessageW(list, WM_KEYDOWN, key, 1);
    Pause(1200);
}

// 2.25 (EeK): "Learn more" starts 12 DIP after its text or switch, and its capitals are at the height of that text's.
// Measured on the picture. Gives one line per miss.
std::vector<std::wstring> LearnMoreProblems(HWND main, HWND page, UINT dpi, int& seen) {
    LayoutPage p{page, {}};
    EnumChildWindows(page, CollectLayout, reinterpret_cast<LPARAM>(&p));
    int w = 0, h = 0;
    const auto pixels = Capture(main, w, h);
    RECT window{}, visible{};
    GetWindowRect(main, &window);
    GetWindowRect(page, &visible);
    std::vector<std::wstring> problems;
    const auto onPicture = [&](int id) { RECT r{}; GetWindowRect(Control(main, id), &r); OffsetRect(&r, -window.left, -window.top); return r; };
    const auto drawn = [&](LONG x, LONG y, uint32_t empty) {
        const uint32_t c = pixels[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
        int off = 0;
        for (int shift : {0, 8, 16}) off += std::abs(static_cast<int>((c >> shift) & 255) - static_cast<int>((empty >> shift) & 255));
        return off > 90;
    };
    for (const auto& link : p.items) {
        if (link.label != L"Learn more" || pixels.empty()) continue;
        const LayoutItem* before = nullptr;
        for (const auto& b : p.items)
            if (&b != &link && !b.boxed && b.r.left < link.r.left && std::min(b.r.bottom, link.r.bottom) - std::max(b.r.top, link.r.top) > (link.r.bottom - link.r.top) / 2) before = &b;
        if (!before) continue;   // On a line of its own.
        const RECT l = onPicture(link.id), b = onPicture(before->id);
        if (std::min(l.top, b.top) + window.top < visible.top || std::max(l.bottom, b.bottom) + window.top > visible.bottom || l.left < 1 || l.right > w) continue;
        ++seen;
        const uint32_t empty = pixels[static_cast<size_t>(l.top) * static_cast<size_t>(w) + static_cast<size_t>(l.left - 1)];
        const auto column = [&](LONG x, const RECT& r) { for (LONG y = r.top; y < r.bottom; ++y) if (drawn(x, y, empty)) return true; return false; };
        LONG start = l.left, end = l.left;
        while (start < l.right && !column(start, l)) ++start;
        while (end > b.left && !column(end - 1, b)) --end;
        const int gap = MulDiv(static_cast<int>(start - end), 96, static_cast<int>(dpi));
        if (gap < 11 || gap > 14) problems.push_back(std::to_wstring(gap) + L" DIP before Learn more, after \"" + before->label + L"\"");
        // The first letter of both is a capital: its top and bottom, doubled middle.
        const auto middle = [&](RECT r) {
            while (r.left < r.right && !column(r.left, r)) ++r.left;
            LONG last = r.left, top = r.bottom, bottom = r.top;
            while (last < r.right && column(last, r)) ++last;
            for (LONG x = r.left; x < last; ++x)
                for (LONG y = r.top; y < r.bottom; ++y) if (drawn(x, y, empty)) { top = std::min(top, y); bottom = std::max(bottom, y + 1); }
            return top + bottom;
        };
        const LONG off = middle(l) - middle(b);
        if (std::abs(off) > 2) problems.push_back(std::to_wstring(off) + L" half pixels off: Learn more beside \"" + before->label + L"\"");
    }
    return problems;
}

// 2.25: Settings > General > View. Expanded is as wide as Phosphor, has the same settings as Compact, keeps the layout rules
// on every tab at every text size, and is kept in the settings file.
struct SettingIds { HWND page; std::set<int> ids; };
BOOL CALLBACK CollectSettings(HWND hwnd, LPARAM param) {
    wchar_t cls[32] = {};
    GetClassNameW(hwnd, cls, 32);
    if (IsWindowVisible(hwnd) && (_wcsicmp(cls, L"Button") == 0 || _wcsicmp(cls, L"ComboBox") == 0 || _wcsicmp(cls, L"Edit") == 0 || _wcsicmp(cls, L"ListBox") == 0 || _wcsicmp(cls, TRACKBAR_CLASSW) == 0))
        reinterpret_cast<SettingIds*>(param)->ids.insert(GetDlgCtrlID(hwnd));
    return TRUE;
}

// What can be set on every tab, with every group and section open.
std::set<int> AllSettings(HWND main) {
    SettingIds found{};
    const auto look = [&](int tab) { EnumChildWindows(Control(main, kIdPageFirst + tab), CollectSettings, reinterpret_cast<LPARAM>(&found)); };
    const auto lookWith = [&](int tab, int header) {
        look(tab);
        HWND bar = Control(main, header);
        if (!bar || !IsWindowVisible(bar)) return;
        Click(main, header, 250);
        look(tab);
        Click(main, header, 250);
    };
    for (int tab = 0; tab < kTabCount; ++tab) {
        Click(main, kIdTabFirst + tab, 300);
        look(tab);
        if (tab == kOverlayTab) {
            lookWith(tab, kIdOverlayMore);
            for (int group = 0; group < kGroupCount; ++group) lookWith(tab, kIdGroupFirst + group);
        }
        if (tab == 2) { lookWith(tab, kIdLatencyHeader); lookWith(tab, kIdPresentationHeader); }
        if (tab == kMotionTab) lookWith(tab, kIdMotionDisplayHeader);
        if (tab == kHdrTab) lookWith(tab, kIdHdrMore);
        if (tab == kSettingsTab)
            for (int section = 0; section < kSectionCount; ++section) lookWith(tab, kIdSectionFirst + section);
    }
    return found.ids;
}

void ExpandedRun(HWND main, const fs::path& app, UINT dpi) {
    const fs::path ini = app / L"Profiles" / L"Flatline.ini";
    const SIZE compact = ClientSize(main);
    const auto compactIds = AllSettings(main);
    Click(main, kIdTabFirst + kSettingsTab, 300);
    Check(Control(main, kIdViewFirst) && Text(Control(main, kIdViewFirst)) == L"Compact" && Text(Control(main, kIdViewFirst + 1)) == L"Expanded", L"Settings > General > View offers Compact and Expanded");
    Check(!Contains(ReadFileText(ini), L"view=expanded"), L"View: Compact is the default");
    Click(main, kIdViewFirst + 1, 1200);
    const SIZE expanded = ClientSize(main);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int wantW = MulDiv(720, static_cast<int>(dpi), 96), wantH = MulDiv(604, static_cast<int>(dpi), 96);
    const bool low = work.bottom - work.top < wantH + MulDiv(50, static_cast<int>(dpi), 96);
    Check(std::abs(expanded.cx - wantW) <= 2 && (low || std::abs(expanded.cy - wantH) <= 2), L"View > Expanded: the window is 720 x 604 (is " + std::to_wstring(expanded.cx) + L"x" + std::to_wstring(expanded.cy) + L")");
    Check(Contains(ReadFileText(ini), L"view=expanded"), L"View > Expanded is saved");
    RECT frame{};
    GetWindowRect(main, &frame);
    Check(frame.left >= work.left && frame.top >= work.top && frame.right <= work.right && frame.bottom <= work.bottom, L"View > Expanded: the window is fully on the screen");

    const auto expandedIds = AllSettings(main);
    std::wstring missing;
    const std::set<int> titles{kIdScreenHeader, kIdLookHeader, kIdItemsHeader, kIdOverlayMore, kIdHdrDisplayHeader, kIdSdrHdrHeader, kIdHdrFixHeader, kIdHdrMore, kIdPresentHeader, kIdFlickerHeader,
                               kIdAmdCapHeader, kIdMotionDisplayHeader, kIdMotionGamesHeader};   // They close their group in Compact; a card's title is only text.
    for (int id : compactIds)
        if (!expandedIds.count(id) && !titles.count(id)) missing += L" " + std::to_wstring(id);
    Check(compactIds.size() > 60 && missing.empty(), L"View > Expanded has every setting Compact has (" + std::to_wstring(compactIds.size()) + L"; missing:" + missing + L")");

    for (const int stop : {2, 0, 1, 3, 4}) {
        Click(main, kIdTabFirst + kSettingsTab, 200);
        SetTextSizeStop(main, stop, 700);
        const std::wstring size = L" at " + std::to_wstring(kTextSizeStops[stop]) + L"%";
        int shown = 0, rows = 0;
        std::vector<std::wstring> problems;
        const auto look = [&](int tab, const std::wstring& what) {
            HWND page = Control(main, kIdPageFirst + tab);
            FitCheck fit{main, ClientSize(main).cx, 0, 0, {}};
            EnumChildWindows(page, CheckFit, reinterpret_cast<LPARAM>(&fit));
            shown += fit.count;
            if (fit.outside) problems.push_back(what + L": outside the window: " + fit.first);
            const UINT drawn = static_cast<UINT>(MulDiv(ClientSize(main).cx, 96, 720));   // The zoom the window got on this screen.
            for (const auto& problem : LayoutProblems(page, drawn)) problems.push_back(what + L": " + problem);
            for (const auto& problem : SwitchProblems(main, page, drawn, rows)) problems.push_back(what + L": " + problem);
            for (const auto& problem : LearnMoreProblems(main, page, drawn, rows)) problems.push_back(what + L": " + problem);
        };
        for (int tab = 0; tab < kTabCount; ++tab) {
            Click(main, kIdTabFirst + tab, 300);
            if (tab != kSettingsTab) look(tab, kTabNames[tab]);
            if (stop == 2 || stop == 4) Shot(main, L"08-expanded-" + std::to_wstring(kTextSizeStops[stop]) + L"-" + kTabNames[tab]);
            if (tab == kOverlayTab && stop == 2) {
                Click(main, kIdDesignFirst + 1, 300);
                look(tab, L"overlay in Tiles");
                Shot(main, L"08-expanded-100-overlay-tiles");
                Click(main, kIdDesignFirst, 300);
            }
        }
        for (int section = 0; section < kSectionCount; ++section) {
            HWND bar = Control(main, kIdSectionFirst + section);
            if (!bar) continue;
            Click(main, kIdSectionFirst + section, 200);
            look(kSettingsTab, L"Settings > " + Text(bar));
        }
        Click(main, kIdSectionFirst, 200);
        Check(shown > 200 && problems.empty(), L"expanded view" + size + L": layout, switches and links on every tab and in every section (" + std::to_wstring(problems.size()) + L" misses)");
        for (const auto& problem : problems) Log(L"    " + problem);
    }
    SetTextSizeStop(main, 2);

    Click(main, kIdViewFirst, 1200);
    const SIZE back = ClientSize(main);
    Check(std::abs(back.cx - compact.cx) <= 2 && std::abs(back.cy - compact.cy) <= 2, L"View > Compact: the window is back at its size (is " + std::to_wstring(back.cx) + L"x" + std::to_wstring(back.cy) + L")");
    Check(!Contains(ReadFileText(ini), L"view=expanded"), L"View > Compact is saved");

    // Without a click on any section General shows in Expanded; it must still be open in Compact, with the switch in it.
    const auto shown = [&](int id) { HWND control = Control(main, id); return control && IsWindowVisible(control); };
    for (int section = 0; section < kSectionCount; ++section)
        if (section == 0 ? shown(kIdViewFirst) : section == kAboutSection && shown(kIdAboutText)) Click(main, kIdSectionFirst + section, 200);
    Check(!shown(kIdViewFirst), L"View: General is closed first");
    Click(main, kIdViewFirst + 1, 1000);
    Check(shown(kIdViewFirst), L"View > Expanded: General shows when no section is open");
    if (HWND page = Control(main, kIdPageFirst + kSettingsTab)) Check(!Cards(page).empty(), L"View > Expanded: the page has cards");
    Click(main, kIdViewFirst, 1000);
    Check(shown(kIdViewFirst), L"View > Compact: the section on screen stays open");
    Click(main, kIdSectionFirst, 200);
}

// 2.25: the Motion tab's list of games. Two games had a mode while the old switch for all games was off.
void MotionGamesRun(HANDLE process, HWND main, const fs::path& app) {
    const auto profile = [&](const wchar_t* name) { return ReadFileText(app / L"Profiles" / L"Apps" / (std::wstring(name) + L".exe.ini")); };
    const auto shown = [&](int id) { HWND control = Control(main, id); return control && IsWindowVisible(control); };
    Click(main, kIdTabFirst + kMotionTab, 1200);
    HWND list = Control(main, kIdMotionList), page = Control(main, kIdPageFirst + kMotionTab);
    Check(Text(Control(main, kIdMotionGamesHeader)) == L"Your games (2)" && shown(kIdMotionList), L"Motion: the games it was turned on in have a list");
    Check(Text(Control(main, kIdMotionSort)) == L"Sort by: Name" || Contains(Text(Control(main, kIdMotionSort)), L"A to Z"), L"Motion: the list says how it is sorted (is \"" + Text(Control(main, kIdMotionSort)) + L"\")");
    Check(ListRows(list) == std::vector<std::wstring>{L"lowlatency.exe, off, Steady Motion", L"smooth.exe, off, Steady Motion"}, L"Motion: a game stays off where the old switch for all games was off, and keeps its mode");
    PressRow(list, 1, VK_SPACE);
    if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 1500)) { Press(asked, IDOK); Pause(1000); }
    Check(Row(list, 1) == L"smooth.exe, on, Steady Motion" && Contains(profile(L"smooth"), L"motion=steady-motion") && Contains(profile(L"lowlatency"), L"motion=off"), L"Motion: the switch in a row turns it on in that game only");
    PressRow(list, 1, VK_RETURN);
    HWND onOff = Control(main, kIdExpMotion), modes = Control(main, kIdMotionMode);
    Check(shown(kIdExpMotion) && Text(onOff) == L"smooth.exe" && SendMessageW(onOff, BM_GETCHECK, 0, 0) == BST_CHECKED && shown(kIdMotionBack), L"Motion: a game picked in the list comes to the top with its switch");
    Check(ListRows(list).size() == 1 && Text(Control(main, kIdMotionGamesHeader)) == L"Other games (1)", L"Motion: the game on top isn't repeated in the list");
    wchar_t first[64]{};
    if (modes) SendMessageW(modes, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(first));
    Check(shown(kIdMotionMode) && std::wstring(first) == L"Steady Motion", L"Motion: Steady Motion is the first mode offered (is \"" + std::wstring(first) + L"\")");
    RECT status{}, mode{};
    GetWindowRect(Control(main, kIdMotionStatus), &status);
    GetWindowRect(modes, &mode);
    Check(shown(kIdMotionStatus) && Text(Control(main, kIdMotionStatus)) == L"Not running" && status.bottom <= mode.top, L"Motion: one short status line above the settings (is \"" + Text(Control(main, kIdMotionStatus)) + L"\")");
    const UINT dpi = GetDpiForWindow(main);
    Click(main, kIdMotionDisplayHeader, 600);
    FitCheck fit{main, ClientSize(main).cx, 0, 0, {}};
    EnumChildWindows(page, CheckFit, reinterpret_cast<LPARAM>(&fit));
    Check(fit.count > 0 && fit.outside == 0, L"Motion (on): every control fits inside the window" + (fit.outside ? L" (first " + fit.first + L")" : L""));
    const auto layout = LayoutProblems(page, dpi);
    Check(layout.empty(), L"layout, Motion (on): spacing, sizes, edges, columns and text length (" + std::to_wstring(layout.size()) + L" misses)");
    for (const auto& problem : layout) Log(L"    " + problem);
    int switches = 0;
    const auto wrong = SwitchProblems(main, page, dpi, switches);
    Check(switches > 0 && wrong.empty(), L"switches, Motion (on): no word beside them, and their state in their name");
    for (const auto& problem : wrong) Log(L"    " + problem);
    Shot(main, L"02-tab-4-motion-on-dark");
    Click(main, kIdMotionDisplayHeader, 400);
    // Turning it on counts as a change for Before and after.
    ClickLater(main, kIdExpCompare);
    HWND compare = WaitWindow(Pid(process), L"Flatline.Dialog", 5000);
    const std::wstring text = compare ? DialogText(compare) : L"";
    Check(Contains(text, L"Since your change on") && !Contains(text, L"Nothing to compare yet"), L"Before and after: counts from the motion clarity switch");
    if (compare) Press(compare, IDOK);
    Click(main, kIdExpMotion, 1000);
    Check(!shown(kIdMotionMode) && Contains(profile(L"smooth"), L"motion=off") && Contains(profile(L"smooth"), L"motion-kept=steady-motion"), L"Motion: its switch turns it off again and the game keeps its mode");
    Click(main, kIdMotionBack, 800);
    Check(shown(kIdMotionGame) && !shown(kIdExpMotion) && ListRows(list).size() == 2, L"Motion: Current game goes back, here to no game");
}

// Visible windows that aren't Flatline's: what a random click opened would cover the tests after it.
struct Others { DWORD pid; std::vector<HWND> list; };
BOOL CALLBACK CollectOthers(HWND hwnd, LPARAM param) {
    auto* o = reinterpret_cast<Others*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != o->pid && IsWindowVisible(hwnd) && !IsIconic(hwnd)) o->list.push_back(hwnd);
    return TRUE;
}

int RandomClickRun(const fs::path& exe, unsigned seed, int seconds) {
    Log(L"Random-click run: seed " + std::to_wstring(seed) + L", " + std::to_wstring(seconds) + L" s");
    // A test machine only: on a PC with an NVIDIA driver, a random pick in a G-SYNC list would change its settings.
    if (HMODULE nvapi = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        FreeLibrary(nvapi);
        Check(false, L"random-click: refused, this PC has an NVIDIA driver (run it on CI or under Wine)");
        return g_failed;
    }
    std::mt19937 rng(seed);
    const auto pick = [&](int n) { return n > 0 ? std::uniform_int_distribution<int>(0, n - 1)(rng) : 0; };
    // Links go to a file: a click on a Guide link opened the browser, which stayed over the tests after this one.
    const fs::path links = exe.parent_path() / L"test-links.txt";
    SetEnvironmentVariableW(L"FLATLINE_TEST_LINKS", links.c_str());
    HANDLE process = Start(exe, L"");
    SetEnvironmentVariableW(L"FLATLINE_TEST_LINKS", nullptr);
    Others before{Pid(process), {}};
    EnumWindows(CollectOthers, reinterpret_cast<LPARAM>(&before));
    for (int i = 0; i < 2; ++i)   // The settings copy, then the limiter's notice.
        if (HWND first = WaitWindow(Pid(process), L"Flatline.Dialog", 30000)) { Press(first, 100); Press(first, IDOK); }
    HWND main = WaitWindow(Pid(process), L"Flatline.Settings", 30000);
    Check(main != nullptr, L"random-click: the main window opens");
    if (!main) { Kill(process); return g_failed; }
    RECT frame{};
    GetWindowRect(main, &frame);
    const SIZE start{frame.right - frame.left, frame.bottom - frame.top};
    std::vector<std::wstring> recent;   // the last actions, logged when something fails
    const auto note = [&](int step, const std::wstring& what) {
        recent.push_back(L"  step " + std::to_wstring(step) + L": " + what);
        if (recent.size() > 12) recent.erase(recent.begin());
    };
    const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(seconds) * 1000;
    // Real input goes to whatever is there: a click where the taskbar covers Flatline once opened Windows Search, which
    // stayed over the tests after this one.
    const auto flatlines = [&](HWND window) {
        DWORD owner = 0;
        return window && GetWindowThreadProcessId(window, &owner) && owner == Pid(process);
    };
    int step = 0;
    bool ok = true;
    for (; GetTickCount64() < end; ++step) {
        DWORD code = 0;
        if (WaitExit(process, 0, &code)) {
            Log(L"  Flatline ended (exit code " + std::to_wstring(code) + L")");
            ok = false;
            break;
        }
        DWORD_PTR answer = 0;
        const ULONGLONG asked = GetTickCount64();
        if (!SendMessageTimeoutW(main, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 10000, &answer)) {
            // A stall or a hang: wait up to a minute more to tell them apart.
            bool back = false;
            while (!back && GetTickCount64() - asked < 70000) back = SendMessageTimeoutW(main, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &answer) != 0;
            const ULONGLONG ms = GetTickCount64() - asked;
            Log(back ? L"  Flatline stopped answering for " + std::to_wstring(ms / 1000) + L" s, then answered again"
                     : L"  Flatline stopped answering (no answer for " + std::to_wstring(ms / 1000) + L" s)");
            ok = false;
            break;
        }
        Popups popups{Pid(process), main, {}};
        EnumWindows(CollectPopups, reinterpret_cast<LPARAM>(&popups));
        if (!popups.list.empty()) {
            HWND top = popups.list.front();
            wchar_t cls[64] = {};
            GetClassNameW(top, cls, 64);
            note(step, L"answer " + std::wstring(cls) + L" \"" + Text(top).substr(0, 40) + L"\"");
            if (wcscmp(cls, L"Flatline.Dialog") == 0) { Press(top, IDCANCEL); if (IsWindowVisible(top)) Press(top, IDOK); }
            if (IsWindow(top) && IsWindowVisible(top)) { PostMessageW(top, WM_CLOSE, 0, 0); Pause(300); }
            continue;
        }
        if (!IsWindowVisible(main)) { note(step, L"show the window again"); ShowWindow(main, SW_SHOWNORMAL); }
        SetForegroundWindow(main);
        const int action = pick(100);
        if (action < 45) {   // click a control
            Clickable c;
            EnumChildWindows(main, CollectClickable, reinterpret_cast<LPARAM>(&c));
            if (c.list.empty()) continue;
            HWND target = c.list[static_cast<size_t>(pick(static_cast<int>(c.list.size())))];
            RECT r{};
            GetWindowRect(target, &r);
            POINT at{r.left + 1 + pick((std::max)(1, static_cast<int>(r.right - r.left - 2))), r.top + 1 + pick((std::max)(1, static_cast<int>(r.bottom - r.top - 2)))};
            HWND hit = WindowFromPoint(at);
            if (!flatlines(hit) || Forbidden(hit)) continue;   // covered by something that must not be clicked
            note(step, L"click id " + std::to_wstring(GetDlgCtrlID(target)) + L" \"" + Text(target).substr(0, 30) + L"\"");
            MouseAt(at, MOUSEEVENTF_LEFTDOWN);
            MouseAt(at, MOUSEEVENTF_LEFTUP);
        } else if (action < 65) {   // keys (never Enter or Escape on the main window, never while a forbidden control has focus)
            static const WORD kKeys[] = {VK_TAB, VK_TAB, VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_SPACE, VK_HOME, VK_END, VK_PRIOR, VK_NEXT};
            const WORD key = kKeys[pick(static_cast<int>(std::size(kKeys)))];
            GUITHREADINFO gui{sizeof(gui)};
            if (GetGUIThreadInfo(GetWindowThreadProcessId(main, nullptr), &gui) && gui.hwndFocus && Forbidden(gui.hwndFocus)) continue;
            const bool shift = pick(4) == 0;
            if (!flatlines(GetForegroundWindow())) continue;
            note(step, L"key " + std::to_wstring(key) + (shift ? L" with Shift" : L""));
            SendKey(key, shift);
        } else if (action < 80) {   // scroll
            RECT r{};
            GetWindowRect(main, &r);
            POINT at{r.left + pick((std::max)(1, static_cast<int>(r.right - r.left))), r.top + 40 + pick((std::max)(1, static_cast<int>(r.bottom - r.top - 40)))};
            const int clicks = pick(7) - 3;
            if (!flatlines(WindowFromPoint(at))) continue;
            note(step, L"scroll " + std::to_wstring(clicks));
            MouseAt(at, MOUSEEVENTF_WHEEL, static_cast<DWORD>(clicks * WHEEL_DELTA));
        } else if (action < 90) {   // resize, from half to one and a half times the size it opened at
            const int w = start.cx / 2 + pick(start.cx), h = start.cy / 2 + pick(start.cy);
            note(step, L"resize " + std::to_wstring(w) + L"x" + std::to_wstring(h));
            SetWindowPos(main, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER);
        } else {   // another tab, as a click on it
            const int tab = pick(kTabCount);
            note(step, L"tab " + std::wstring(kTabNames[tab]));
            Click(main, kIdTabFirst + tab, 0);
        }
        Pause(60 + pick(200));
    }
    Check(ok, L"random-click: " + std::to_wstring(step) + L" steps without a crash or hang (seed " + std::to_wstring(seed) + L")");
    if (!ok) {
        for (const auto& line : recent) Log(line);
        Log(L"  repeat with: flatline_ui_test <folder> <version> <output> --random " + std::to_wstring(seed) + L" " + std::to_wstring(seconds));
    }
    Shot(main, L"random-click-end");
    if (const std::wstring opened = ReadFileText(links); !opened.empty()) Log(L"  links clicked (none opened):\n" + opened);
    Others after{Pid(process), {}};
    EnumWindows(CollectOthers, reinterpret_cast<LPARAM>(&after));
    for (HWND window : after.list) {
        if (std::find(before.list.begin(), before.list.end(), window) != before.list.end()) continue;
        wchar_t cls[64] = {};
        GetClassNameW(window, cls, 64);
        Log(L"  a window that isn't Flatline's opened during the run: " + std::wstring(cls) + L" \"" + Text(window).substr(0, 60) + L"\"");
    }
    PostMessageW(main, WM_CLOSE, 0, 0);
    if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
    WaitExit(process, 10000);
    Kill(process);
    CloseHandle(process);
    return g_failed;
}

// --- AMD and Intel cards (1.93) -----------------------------------------------------------------------------------
// Flatline against a stand-in driver (fake_gpu_driver.cpp) in System32, only on a machine without the real one.

// A window for Flatline to see: a "game" (loads Direct3D) or an app that flickers. This program again, under
// another name; ends when it is closed.
int RunStandIn() {
    LoadLibraryW(L"d3d11.dll");
    WNDCLASSW cls{};
    cls.lpfnWndProc = [](HWND window, UINT message, WPARAM w, LPARAM l) -> LRESULT {
        if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(window, message, w, l);
    };
    cls.lpszClassName = L"FlatlineStandIn";
    RegisterClassW(&cls);
    // Titled after its own file: once it has been in front, Flatline shows its title instead of the file name.
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    HWND window = CreateWindowExW(0, cls.lpszClassName, fs::path(self).stem().c_str(), WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60, 500, 300, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(window);
    SetTimer(window, 1, 180000, [](HWND w, UINT, UINT_PTR, DWORD) { DestroyWindow(w); });   // Never left behind.
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) DispatchMessageW(&message);
    return 0;
}

struct StandIn {
    HANDLE process = nullptr;
    HWND window = nullptr;
    StandIn(const fs::path& exe) {
        wchar_t self[MAX_PATH]{};
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        std::error_code ec;
        fs::copy_file(self, exe, fs::copy_options::overwrite_existing, ec);
        process = Start(exe, L"--stand-in");
        window = WaitWindow(Pid(process), L"FlatlineStandIn", 15000);
        Pause(700);   // It puts itself in front once it is up; not after the test's own switch.
    }
    void Close() {
        if (window) PostMessageW(window, WM_CLOSE, 0, 0);
        if (!WaitExit(process, 5000)) Kill(process);
        CloseHandle(process);
        process = nullptr; window = nullptr;
    }
};

void ToFront(HWND window) {
    // Windows lets a process take the front only after input of its own: a tap of Alt counts.
    SendKey(VK_MENU);
    SetForegroundWindow(window);
    // Wine 9 doesn't announce a new front window to other programs, as Windows does.
    if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) NotifyWinEvent(EVENT_SYSTEM_FOREGROUND, window, OBJID_WINDOW, 0);
    Pause(200);
}

void OtherGpuRun(const fs::path& exe, const std::wstring& version, const fs::path& driver) {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    const fs::path amdDll = fs::path(system) / L"atiadlxx.dll", intelDll = fs::path(system) / L"ControlLib.dll";
    if (fs::exists(amdDll) || fs::exists(intelDll) || fs::exists(fs::path(system) / L"nvapi64.dll")) {
        Check(false, L"AMD and Intel: refused, this PC has a real graphics driver (run it on CI or under Wine)");
        return;
    }
    std::error_code ec;
    fs::copy_file(driver, amdDll, ec);
    fs::copy_file(driver, intelDll, ec);
    Check(fs::exists(amdDll) && fs::exists(intelDll), L"AMD and Intel: the stand-in driver is in place");

    const fs::path folder = exe.parent_path(), ini = g_out / L"fake-gpu.ini", note = folder / L"Data" / L"amd-backup.ini";
    const bool experimental = Contains(version, L"Experimental");
    SetEnvironmentVariableW(L"FLATLINE_FAKE_GPU", ini.c_str());
    const auto set = [&](const wchar_t* key, const std::wstring& value) { WritePrivateProfileStringW(L"gpu", key, value.c_str(), ini.c_str()); };
    const auto get = [&](const wchar_t* key) { return static_cast<int>(GetPrivateProfileIntW(L"gpu", key, -1, ini.c_str())); };
    const auto chillIs = [&](int on, int low, int high) { return get(L"chill") == on && get(L"chillMin") == low && get(L"chillMax") == high; };
    const auto waitFor = [&](auto test, int ms) { for (int waited = 0; waited < ms; waited += 100) { if (test()) return true; Pause(100); } return test(); };
    const auto shown = [](HWND window) { return window && IsWindowVisible(window); };
    const auto open = [&](HANDLE& process) {
        process = Start(exe, L"");
        HWND main = nullptr;
        for (int i = 0; i < 3 && !main; ++i) {   // First start: portable settings; later starts: maybe a note about what was undone.
            main = WaitWindow(Pid(process), L"Flatline.Settings", 10000);
            if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 500)) { Press(asked, 100); Press(asked, IDOK); }
        }
        return main;
    };
    const auto close = [&](HANDLE& process, HWND main) {
        if (HWND note = WaitWindow(Pid(process), L"Flatline.Dialog", 500)) Press(note, IDOK);
        PostMessageW(main, WM_CLOSE, 0, 0);
        if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
        Check(WaitExit(process, 20000), L"AMD and Intel: Flatline quits");
        Kill(process);
        CloseHandle(process);
        process = nullptr;
    };

    // Intel: read only, in both builds.
    set(L"vendor", L"intel");
    HANDLE process = nullptr;
    HWND main = open(process);
    Check(main != nullptr, L"Intel: Flatline opens");
    if (main) {
        Click(main, kIdCloseToTray, 600);   // Closing quits, for this whole run.
        Check(Text(Control(main, kIdTabFirst + kGsyncTab)) == L"VRR", L"Intel: the tab is called VRR");
        Click(main, kIdTabFirst + kGsyncTab, 1200);
        const auto status = Text(Control(main, kIdGsyncStatus));
        Log(L"  status: " + status);
        Check(Contains(status, L"Variable refresh: on, 48 to 165 Hz, Compatible profile"), L"Intel: the tab shows the driver's range and profile");
        Check(!shown(Control(main, kIdGsyncComboFirst)) && !shown(Control(main, kIdGsyncRestart)) && !shown(Control(main, kIdFlickerHeader)) && !shown(Control(main, kIdAmdCap)),
              L"Intel: nothing that doesn't work there is shown");
        Check(Contains(ReportText(main), L"Arc Sync, display 1: on, 48 to 165 Hz, profile Compatible"), L"Intel: the report has the driver's values");
        Shot(main, L"gpu-intel");
        close(process, main);
    }

    // AMD.
    set(L"vendor", L"amd");
    set(L"freesync", L"4"); set(L"chill", L"0"); set(L"chillMin", L"60"); set(L"chillMax", L"120");
    DISPLAY_DEVICEW display{};
    display.cb = sizeof(display);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &display, 0); ++i)
        if (display.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) { set(L"device", display.DeviceName); break; }
    fs::create_directories(folder / L"Profiles" / L"Apps", ec);
    std::ofstream(folder / L"Profiles" / L"Apps" / L"standingame.exe.ini", std::ios::binary | std::ios::trunc) << "exe=standingame.exe\nmode=manual\nfps=100\nmethod=driver\n";
    main = open(process);
    Check(main != nullptr, L"AMD: Flatline opens");
    if (!main) { Kill(process); return; }
    Check(Text(Control(main, kIdTabFirst + kGsyncTab)) == L"FreeSync", L"AMD: the tab is called FreeSync");
    Click(main, kIdTabFirst + kGsyncTab, 1200);
    const auto status = Text(Control(main, kIdGsyncStatus));
    Log(L"  status: " + status);
    Check(Contains(status, L"AMD Radeon RX 7900 XTX") && Contains(status, L"FreeSync: on, 48 to 165 Hz") && Contains(status, L"below about 51 FPS"),
          L"AMD: the tab shows the card, the range and the doubling estimate");
    Check(!shown(Control(main, kIdGsyncComboFirst)) && !shown(Control(main, kIdGsyncRestart)), L"AMD: NVIDIA's lists and buttons are not shown");
    Check(shown(Control(main, kIdFlickerHeader)) == experimental && shown(Control(main, kIdAmdCap)) == experimental, L"AMD: the switches show in the Experimental build only");
    const auto report = ReportText(main);
    Check(Contains(report, L"FreeSync, display 1: on, 48 to 165 Hz") && Contains(report, L"Radeon Chill: off, 60 to 120 FPS"), L"AMD: the report has the driver's values");
    Shot(main, L"gpu-amd");
    // The page's texts keep their full width and nothing overlaps at the smallest and largest text size.
    for (const int stop : {0, 4}) {
        SetTextSizeStop(main, stop);
        Click(main, kIdTabFirst + kGsyncTab, 1000);
        RECT client{};
        GetClientRect(main, &client);
        MapWindowPoints(main, nullptr, reinterpret_cast<POINT*>(&client), 2);
        LONG bottom = client.top;
        bool fits = true;
        for (const int id : {kIdGsyncStatus, kIdFlickerHeader, kIdFlickerHint, kIdAmdCapHeader, kIdAmdCapHint, kIdAmdCap}) {
            HWND control = Control(main, id);
            RECT r{};
            if (!shown(control) || !GetWindowRect(control, &r)) continue;
            fits = fits && r.left >= client.left && r.right <= client.right && r.top >= bottom && r.bottom > r.top;
            bottom = r.bottom;
        }
        Check(fits, L"AMD: the FreeSync tab fits at " + std::to_wstring(kTextSizeStops[stop]) + L"% text");
        Shot(main, L"gpu-amd-" + std::to_wstring(kTextSizeStops[stop]));
    }
    SetTextSizeStop(main, 2);

    StandIn game(folder / L"standingame.exe");
    Check(game.window != nullptr, L"AMD: the stand-in game runs");
    {   // 2.01: what loads into a game asks first. Here because this run has a game. Nothing to do with the card.
        const fs::path rules = folder / L"Profiles" / L"Apps" / L"standingame.exe.ini", antiCheat = folder / L"EasyAntiCheat";
        const auto on = [&](int id) { return SendMessageW(Control(main, id), BM_GETCHECK, 0, 0) == BST_CHECKED; };
        const auto asks = [&](int id) { ClickLater(main, id); return WaitWindow(Pid(process), L"Flatline.Dialog", 4000); };
        Click(main, kIdTabFirst + kHdrTab, 1000);
        Check(waitFor([&] { return IsWindowEnabled(Control(main, kIdSdrHdrOn)) != 0; }, 15000), L"Load question: the HDR tab knows the game");
        fs::create_directories(antiCheat, ec);
        HWND asked = asks(kIdSdrHdrOn);
        auto text = asked ? DialogText(asked) : std::wstring();
        Check(Contains(text, L"SDR to HDR can't be used in this game") && Contains(text, L"Easy Anti-Cheat"), L"Load question: with anti-cheat, a pop-up says why it can't be used");
        if (asked) { Shot(asked, L"load-refused"); Press(asked, IDOK); }
        Pause(500);
        Check(!on(kIdSdrHdrOn) && !Contains(ReadFileText(rules), L"sdr-hdr=1"), L"Load question: with anti-cheat, the switch stays off");
        fs::remove_all(antiCheat, ec);
        // 2.19 (EeK): nothing found in a game that runs, so no pop-up.
        ClickLater(main, kIdSdrHdrOn);
        Check(!WaitWindow(Pid(process), L"Flatline.Dialog", 1500) && waitFor([&] { return on(kIdSdrHdrOn); }, 3000), L"Load question: without anti-cheat, the switch turns on without a question");
        Check(!IsWindowEnabled(Control(main, kIdHdrFixOn)), L"HDR: Fix this game's HDR is gray while Make this game HDR is on");
        Click(main, kIdSdrHdrOn, 800);
        Check(!on(kIdSdrHdrOn), L"Load question: turning a feature off never asks");
        // 2.13: Ignore is a check box beside the name, and the app stays there so another click undoes it.
        const fs::path settings = folder / L"Profiles" / L"Flatline.ini";
        const auto named = [&] { return Contains(Text(Control(main, kIdGameName)), L"standingame"); };
        const auto excluded = [&] {   // As saved: Windows gives no window text for another process's edit field.
            const std::wstring saved = ReadFileText(settings);
            const size_t from = saved.find(L"\nexclusions=");
            return from != std::wstring::npos && Contains(saved.substr(from, saved.find(L'\n', from + 1) - from), L"standingame.exe");
        };
        Click(main, kIdTabFirst, 1000);
        Check(named() && shown(Control(main, kIdNotGame)) && !on(kIdNotGame), L"Ignore: a check box beside the game's name, off");
        RECT name{}, box{};
        GetWindowRect(Control(main, kIdGameName), &name);
        GetWindowRect(Control(main, kIdNotGame), &box);
        Check(box.left >= name.right && box.left - name.right < 100 && box.top == name.top, L"Ignore: right after the name, on the same line");
        Click(main, kIdNotGame, 2500);
        Check(on(kIdNotGame) && waitFor(excluded, 5000), L"Ignore: a click marks the app and saves it");
        Check(named() && shown(Control(main, kIdNotGame)), L"Ignore: the marked app stays on the Overview");
        Shot(main, L"not-a-game");
        Click(main, kIdNotGame, 1000);
        Check(!on(kIdNotGame) && waitFor([&] { return !excluded(); }, 5000) && named(), L"Ignore: another click undoes it in the same place");
        ToFront(game.window);
        Check(waitFor([&] { return IsWindowEnabled(Control(main, kIdSdrHdrOn)) != 0; }, 15000), L"Ignore: undone, the app is a game again");
        {   // 2.24: Alt+O opens Flatline over the game and goes back to it.
            const auto press = [&](WORD key) {
                INPUT in[4]{};
                for (int i = 0; i < 4; ++i) {   // Alt down, key down, key up, Alt up.
                    in[i].type = INPUT_KEYBOARD;
                    in[i].ki.wVk = i == 0 || i == 3 ? static_cast<WORD>(VK_MENU) : key;
                    in[i].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
                }
                SendInput(4, in, sizeof(INPUT));
            };
            const auto free = [] {
                const bool got = RegisterHotKey(nullptr, 0x4D37, MOD_ALT, 'O') != FALSE;
                if (got) UnregisterHotKey(nullptr, 0x4D37);
                return got;
            };
            const auto front = [&](HWND window) { return waitFor([&] { return GetForegroundWindow() == window; }, 5000); };
            Click(main, kIdTabFirst + kHdrTab, 500);
            ToFront(game.window);
            Check(waitFor([&] { return !free(); }, 10000), L"Open shortcut: Flatline holds Alt+O while a game is in front");
            press('O');
            Check(front(main) && shown(Control(main, kIdGameName)) && named(), L"Open shortcut: Alt+O opens Flatline over the game, on the Overview with that game");
            Pause(3000);   // Past the next look at the window in front.
            Check(!free(), L"Open shortcut: still held while Flatline is open over the game");
            press('O');
            Check(front(game.window) && IsWindowVisible(main) && !IsIconic(main), L"Open shortcut: again goes back to the game, Flatline's window stays as it was");
            ShowWindow(main, SW_MINIMIZE);
            ToFront(game.window);
            press('O');
            Check(front(main) && !IsIconic(main), L"Open shortcut: a minimized Flatline opens");
            press('O');
            Check(front(game.window) && waitFor([&] { return IsIconic(main) != 0; }, 3000), L"Open shortcut: and is minimized again on the way back");
            ShowWindow(main, SW_HIDE);
            ToFront(game.window);
            press('O');
            Check(front(main) && IsWindowVisible(main), L"Open shortcut: Flatline opens from the tray");
            press('O');
            Check(front(game.window) && waitFor([&] { return !IsWindowVisible(main); }, 3000), L"Open shortcut: and is in the tray again on the way back");
            SetWindowPos(game.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            press('O');
            Check(front(main) && (GetWindowLongPtrW(main, GWL_EXSTYLE) & WS_EX_TOPMOST), L"Open shortcut: Flatline shows above a game that stays on top");
            press('O');
            Check(front(game.window) && !(GetWindowLongPtrW(main, GWL_EXSTYLE) & WS_EX_TOPMOST), L"Open shortcut: and no longer stays on top itself");
            press('O');
            front(main);
            ToFront(game.window);   // A click on the game instead of the keys.
            Check(waitFor([&] { return !(GetWindowLongPtrW(main, GWL_EXSTYLE) & WS_EX_TOPMOST); }, 5000), L"Open shortcut: nor after a click on the game");
            SetWindowPos(game.window, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            ShowWindow(main, SW_SHOWNOACTIVATE);
            ToFront(main);
            Check(waitFor(free, 10000), L"Open shortcut: free again when no game is in front");
        }
        Click(main, kIdTabFirst + kGsyncTab, 1000);
    }
    if (!experimental) {
        Pause(8000);
        Check(chillIs(0, 60, 120) && get(L"freesync") == 4 && !fs::exists(note), L"AMD, Stable: nothing in the driver changes");
        close(process, main);
        // Left behind by the Experimental build: undone when Stable starts.
        set(L"chill", L"1"); set(L"chillMin", L"100"); set(L"chillMax", L"100"); set(L"freesync", L"0");
        fs::create_directories(note.parent_path(), ec);
        std::ofstream(note, std::ios::binary) << "chill|PCI_TEST_CARD|0|60|120|100\nfreesync|PCI_TEST_CARD|0|4\n";
        main = open(process);
        Check(waitFor([&] { return chillIs(0, 60, 120) && get(L"freesync") == 4 && !fs::exists(note); }, 8000),
              L"AMD, Stable: what the Experimental build left behind is undone at start");
        close(process, main);
    } else {
        HWND box = Control(main, kIdAmdCap);
        Check(Contains(Text(box), L"(experimental)") && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_UNCHECKED, L"AMD cap: labeled (experimental) and off by default");
        for (int i = 0; i < 4; ++i)
            Check(SendMessageW(Control(main, kIdFlickerAppFirst + i), BM_GETCHECK, 0, 0) == BST_UNCHECKED, L"AMD flicker fix: app " + std::to_wstring(i + 1) + L" is off by default");
        Pause(8000);
        Check(chillIs(0, 60, 120) && get(L"freesync") == 4, L"AMD: nothing in the driver changes while the switches are off");
        Click(main, kIdAmdCap, 500);
        Check(waitFor([&] { return chillIs(1, 100, 100); }, 12000), L"AMD cap: Radeon Chill holds the game's 100 fps");
        Check(Contains(ReadFileText(note), L"chill|PCI_TEST_CARD|0|60|120|100"), L"AMD cap: the user's values are noted");
        Check(Contains(ReportText(main), L"Radeon Chill cap on, holding 100 fps"), L"AMD cap: the report says so");
        {   // A second Flatline, from another folder, opened and closed.
            const fs::path other = g_out / L"other-copy";
            fs::create_directories(other, ec);
            for (const wchar_t* name : {L"Flatline.exe", L"FlatlinePacer.dll"}) fs::copy_file(folder / name, other / name, ec);
            std::ofstream(other / L"Flatline-portable.ini", std::ios::binary) << "profiles=folder\ncopy=none\n";
            fs::create_directories(other / L"Profiles", ec);
            fs::copy_file(folder / L"Profiles" / L"Flatline.ini", other / L"Profiles" / L"Flatline.ini", ec);   // Closing quits there too.
            HANDLE second = Start(other / L"Flatline.exe", L"");
            HWND window = WaitWindow(Pid(second), L"Flatline.Settings", 30000);
            Pause(1500);
            if (window) close(second, window); else Kill(second);
            Check(window && chillIs(1, 100, 100) && fs::exists(note), L"AMD cap: a second Flatline leaves the first one's cap alone");
        }
        {   // Motion clarity's flicker warning (1.98): here because this run has a game. Nothing to do with the card.
            const fs::path ini2 = folder / L"Profiles" / L"Flatline.ini";
            Click(main, kIdTabFirst + kMotionTab, 1000);
            Click(main, kIdMotionDisplayHeader, 500);
            Click(main, kIdExpMotion, 1000);
            HWND modes = Control(main, kIdMotionMode);   // Steady Motion, Black Frames, CRT Beam, and Display Strobing once it is set up.
            const auto pick = [&](int index) {
                SendMessageW(modes, CB_SETCURSEL, index, 0);
                PostMessageW(GetParent(modes), WM_COMMAND, MAKEWPARAM(kIdMotionMode, CBN_SELCHANGE), reinterpret_cast<LPARAM>(modes));
            };
            // Flatline's own refresh of the tab can put the list back between the two messages of `pick`: then pick again.
            const auto pickAndAsk = [&](int index) {
                HWND asked = nullptr;
                for (int tries = 0; tries < 3 && !asked; ++tries) { pick(index); asked = WaitWindow(Pid(process), L"Flatline.Dialog", 3000); }
                return asked;
            };
            HWND warning = pickAndAsk(1);
            const auto text = warning ? DialogText(warning) : std::wstring();
            Check(Contains(text, L"Black Frames: flicker warning") && Contains(text, L"epilepsy") && Contains(text, L"starts by itself") && Contains(text, L"flashes"), L"Motion: picking Black Frames warns about flicker first");
            if (warning) { Shot(warning, L"motion-flicker-warning"); Press(warning, IDCANCEL); }
            Check(warning && waitFor([&] { return !IsWindow(warning) && SendMessageW(modes, CB_GETCURSEL, 0, 0) == 0; }, 5000) && !Contains(ReadFileText(ini2), L"motionStrobeWarned=1"), L"Motion: Cancel leaves the mode as it was and the warning not accepted");
            warning = pickAndAsk(1);
            Check(warning != nullptr, L"Motion: the warning comes back until it is accepted");
            if (warning) { PostMessageW(warning, kPressMessage, 101, 0); Press(warning, IDOK); }   // 101: OLED.
            Check(waitFor([&] { return Contains(ReadFileText(ini2), L"motionStrobeWarned=1") && Contains(ReadFileText(ini2), L"motionPanel=1"); }, 5000) && SendMessageW(modes, CB_GETCURSEL, 0, 0) == 1, L"Motion: accepted, the mode is on and the answer is saved");
            Shot(main, L"motion-black-frames");
            pick(2);
            Check(!WaitWindow(Pid(process), L"Flatline.Dialog", 1500), L"Motion: it asks only once");
            pick(0);
            Pause(500);
            // 1.99: a display that flashes by itself. The runner's doesn't, but the test takes the user's word for what they saw.
            const auto dialog = [&] { return WaitWindow(Pid(process), L"Flatline.Dialog", 8000); };
            const auto choose = [&](HWND window, int radio) { if (window) SendMessageW(window, kPressMessage, static_cast<WPARAM>(radio), 0); };
            const auto setUp = [&](int kind, int seen, bool shots) {
                ClickLater(main, kIdMotionStrobeSetup);
                HWND first = dialog();
                if (!first) return false;
                choose(first, 100 + kind);
                if (shots) Shot(first, L"motion-strobe-kind");
                Press(first, IDOK);
                HWND steps = dialog();
                if (!steps) return false;
                if (shots) {
                    const auto how = DialogText(steps);
                    Check(Contains(how, L"Turn G-SYNC, FreeSync or Adaptive Sync off") && Contains(how, L"epilepsy"), L"Motion: display strobing says what to turn on, and warns about flicker");
                    Shot(steps, L"motion-strobe-steps");
                }
                Press(steps, IDOK);
                HWND test = WaitWindow(0, L"Flatline.MotionTest", 15000);
                if (!test) return false;
                Pause(1500);
                if (shots) {
                    Shot(test, L"motion-strobe-test");
                    const int upper = LightLines(test, 39), lower = LightLines(test, 75);
                    std::printf("strobe test: %d lines in the upper row, %d in the lower\n", upper, lower);
                    Check(upper >= 3 && lower >= 3, L"Motion: the display test shows thin lines in both rows");
                }
                PostMessageW(test, WM_KEYDOWN, VK_ESCAPE, 0);
                HWND question = dialog();
                if (!question) return false;
                choose(question, 100 + seen);
                if (shots) Shot(question, L"motion-strobe-question");
                Press(question, IDOK);
                return true;
            };
            Check(SendMessageW(modes, CB_GETCOUNT, 0, 0) == 3, L"Motion: no mode for the display's strobing until it is set up");
            Check(setUp(1, 0, true), L"Motion: display strobing is set up in four steps");
            Check(waitFor([&] { return Contains(ReadFileText(ini2), L":1:") && SendMessageW(modes, CB_GETCOUNT, 0, 0) == 4; }, 5000), L"Motion: seen flashing, the display is saved and its mode is in the list");
            Check(Contains(Text(Control(main, kIdMotionStrobeLine)), L"flashing backlight, tested at"), L"Motion: the tab says what this display was set up as");
            pick(3);
            Check(!WaitWindow(Pid(process), L"Flatline.Dialog", 1500) && SendMessageW(modes, CB_GETCURSEL, 0, 0) == 3, L"Motion: the display's own strobing can be picked for a game");
            Shot(main, L"motion-display-strobing");
            Check(setUp(2, 1, false), L"Motion: display strobing can be tested again");
            HWND told = dialog();
            Check(told && Contains(DialogText(told), L"wasn't flashing"), L"Motion: one blurred line means that nothing is set up");
            if (told) Press(told, IDOK);
            Check(Contains(Text(Control(main, kIdMotionStatus)), L"Set up this display's own strobing first"), L"Motion: a game that has the mode says that its display isn't set up");
            pick(0);
            Check(waitFor([&] { return SendMessageW(modes, CB_GETCOUNT, 0, 0) == 3; }, 5000), L"Motion: then the mode leaves the list");
            Click(main, kIdExpMotion, 800);
            Click(main, kIdTabFirst + kGsyncTab, 1000);
        }
        game.Close();
        Check(waitFor([&] { return chillIs(0, 60, 120) && !fs::exists(note); }, 12000), L"AMD cap: the user's values are back when the game closes");

        // Flicker fix: Google Chrome is third on the list.
        Click(main, kIdFlickerAppFirst + 2, 800);
        Check(Contains(ReadFileText(folder / L"Profiles" / L"Flatline.ini"), L"exp.amd.flicker=chrome.exe"), L"AMD flicker fix: turning an app on is saved");
        Check(SendMessageW(Control(main, kIdFlickerAppFirst + 2), BM_GETCHECK, 0, 0) == BST_CHECKED && Text(Control(main, kIdFlickerStatus)).empty(), L"AMD flicker fix: its switch says it, no line repeats it");
        ShowWindow(main, SW_MINIMIZE);
        StandIn chrome(folder / L"chrome.exe"), other(folder / L"otherapp.exe");
        ToFront(chrome.window);
        Check(waitFor([&] { return get(L"freesync") == 0; }, 5000), L"AMD flicker fix: FreeSync goes off while the app is in front");
        ToFront(other.window);
        Pause(1000);
        Check(get(L"freesync") == 0, L"AMD flicker fix: FreeSync waits before it comes back on");
        ToFront(chrome.window);
        Pause(3500);
        Check(get(L"freesync") == 0, L"AMD flicker fix: a quick switch away and back changes nothing");
        ToFront(other.window);
        Check(waitFor([&] { return get(L"freesync") == 4 && !fs::exists(note); }, 6000), L"AMD flicker fix: FreeSync is back on when another app is in front");

        // A crash with both switches in use, then a normal start and exit.
        StandIn again(folder / L"standingame.exe");
        Check(waitFor([&] { return chillIs(1, 100, 100); }, 15000), L"AMD cap: holds again for the next run of the game");
        ToFront(chrome.window);
        Check(waitFor([&] { return get(L"freesync") == 0; }, 5000), L"AMD: both switches in use at once");
        Kill(process);
        CloseHandle(process);
        ToFront(other.window);
        again.Close();
        Check(chillIs(1, 100, 100) && get(L"freesync") == 0 && fs::exists(note), L"AMD: after a crash the changes are still there, and noted");
        main = open(process);
        Check(waitFor([&] { return chillIs(0, 60, 120) && get(L"freesync") == 4 && !fs::exists(note); }, 8000), L"AMD: the next start undoes what a crash left behind");
        ToFront(chrome.window);
        Check(waitFor([&] { return get(L"freesync") == 0; }, 5000), L"AMD flicker fix: still on after a restart");
        close(process, main);
        Check(get(L"freesync") == 4 && !fs::exists(note), L"AMD: closing Flatline undoes its changes");
        chrome.Close();
        other.Close();

        // Uninstall after a crash.
        set(L"freesync", L"0");
        fs::create_directories(note.parent_path(), ec);
        std::ofstream(note, std::ios::binary) << "freesync|PCI_TEST_CARD|0|4\n";
        process = Start(exe, L"--uninstall");
        HWND dialog = WaitWindow(Pid(process), L"Flatline.Dialog", 30000);
        Check(dialog && Contains(DialogText(dialog), L"AMD driver settings (put back as before)"), L"AMD: uninstall says it puts the driver settings back");
        if (dialog) Press(dialog, 201);
        for (int i = 0; i < 3; ++i) {
            HWND next = WaitWindow(Pid(process), L"Flatline.Dialog", 5000);
            if (!next) break;
            Press(next, IDOK);
        }
        Check(WaitExit(process, 30000) && get(L"freesync") == 4, L"AMD: uninstall puts FreeSync back");
        CloseHandle(process);
    }
    if (game.process) game.Close();
    fs::remove(amdDll, ec);
    fs::remove(intelDll, ec);
    SetEnvironmentVariableW(L"FLATLINE_FAKE_GPU", nullptr);
}

}  // namespace

// SDR to HDR from start to end (2.16), with a game that starts as real ones do (hdr_game.h) and a stand-in for the
// display's HDR. The picture is read off the screen, so it shows what the game's 128 and 64 gray became: in scRGB with
// SDR white at 200 nits they are brighter than in SDR.
void SdrHdrRun(const fs::path& exe, const std::wstring& only) {
    const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    const fs::path folder = exe.parent_path(), hdr = folder / L"test-hdr.txt";
    std::error_code ec;
    std::ofstream(hdr, std::ios::trunc) << "on";
    SetEnvironmentVariableW(L"FLATLINE_TEST_HDR", hdr.c_str());
    SetEnvironmentVariableW(L"FLATLINE_TEST_OPEN", L"hdr");
    fs::create_directories(folder / L"Profiles" / L"Apps", ec);
    std::ofstream(folder / L"Flatline-portable.ini", std::ios::binary) << "profiles=folder\ncopy=none\n";
    std::ofstream(folder / L"Profiles" / L"Flatline.ini", std::ios::binary) << "liveConsent=1\nexp.motion.on=1\n";
    struct Case { const wchar_t* game; const char* rule; int loadMs; const wchar_t* what; const wchar_t* kind = L""; };
    const std::vector<Case> cases{{L"hdrgame.exe", "sdr-hdr=1\n", 400, L"a game that starts quickly"},
                            {L"slowhdrgame.exe", "sdr-hdr=1\n", 4000, L"a game that takes 4 seconds", L" one-thread"},
                            {L"sdrgame.exe", "sdr-hdr=0\n", 400, L"a game with SDR to HDR off"},
                            {L"steadysdrgame.exe", "sdr-hdr=0\nmotion=steady-motion\n", 1500, L"a game with Steady Motion only"},
                            {L"steadyhdrgame.exe", "sdr-hdr=1\nmotion=steady-motion\n", 1500, L"a game with Steady Motion too"},
                            {L"fnahdrgame.exe", "sdr-hdr=1\n", 400, L"a game that starts as FNA games do", L" fna"},
                            {L"dx12hdrgame.exe", "sdr-hdr=1\n", 400, L"a DirectX 12 game", L" dx12"},
                            {L"dx10hdrgame.exe", "sdr-hdr=1\n", 400, L"a DirectX 10 game", L" dx10"},
                            {L"dx9hdrgame.exe", "sdr-hdr=1\n", 400, L"a DirectX 9 game", L" dx9"},
                            {L"openglhdrgame.exe", "sdr-hdr=1\n", 400, L"an OpenGL game", L" opengl"},
                            {L"vulkanhdrgame.exe", "sdr-hdr=1\n", 400, L"a Vulkan game", L" vulkan"}};
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (const auto& c : cases) {
        fs::copy_file(self, folder / c.game, fs::copy_options::overwrite_existing, ec);
        std::ofstream(folder / L"Profiles" / L"Apps" / (std::wstring(c.game) + L".ini"), std::ios::binary)
            << "exe=" << fs::path(c.game).string() << "\nmode=off\nload-told=1\n" << c.rule;
    }
    for (const char* late : {"closedgame.exe", "lateDx11.exe", "lateDx12.exe", "lateVulkan.exe"}) {   // A saved game: Flatline follows it in a small window too.
        fs::copy_file(self, folder / late, fs::copy_options::overwrite_existing, ec);
        std::ofstream(folder / L"Profiles" / L"Apps" / (std::string(late) + ".ini"), std::ios::binary) << "exe=" << late << "\nmode=off\n";
    }
    fs::copy_file(self, folder / L"dx9full.exe", fs::copy_options::overwrite_existing, ec);
    std::ofstream(folder / L"Profiles" / L"Apps" / L"dx9full.exe.ini", std::ios::binary) << "exe=dx9full.exe\nmode=off\nload-told=1\nsdr-hdr=1\n";
    if (wchar_t opengl[MAX_PATH]{}; GetEnvironmentVariableW(L"FLATLINE_TEST_OPENGL", opengl, MAX_PATH))   // Mesa's, beside the test games.
        for (const wchar_t* name : {L"opengl32.dll", L"libgallium_wgl.dll"}) fs::copy_file(fs::path(opengl) / name, folder / name, fs::copy_options::overwrite_existing, ec);
    HANDLE process = Start(exe, L"");
    HWND main = WaitWindow(Pid(process), L"Flatline.Settings", 30000);
    Check(main != nullptr, L"SDR to HDR: Flatline opens");
    Pause(3000);
    if (HWND note = WaitWindow(Pid(process), L"Flatline.Dialog", 500)) Press(note, IDOK);
    bool noVulkan = false;
    bool steadyRuns = false;   // Steady motion runs on this machine, without SDR to HDR.
    for (const auto& c : cases) {
        if (!main || only == L"switch") break;
        if (!only.empty() && !Contains(c.kind, only)) continue;
        const std::wstring name = L"SDR to HDR, " + std::wstring(c.what) + L": ";
        const bool on = std::string(c.rule).starts_with("sdr-hdr=1");
        HANDLE game = Start(folder / c.game, L"--hdr-game " + std::to_wstring(c.loadMs) + c.kind);
        if (wine) PostMessageW(main, kGameStartMessage, Pid(game), 0);   // Wine doesn't report program starts.
        HWND window = WaitWindow(Pid(game), kHdrGameClass, 15000);
        const bool vulkan = Contains(c.kind, L"vulkan");
        if (DWORD code = 0; (vulkan || Contains(c.kind, L"opengl")) && WaitForSingleObject(game, 3000) == WAIT_OBJECT_0 && GetExitCodeProcess(game, &code) && code == 30) {
            Log(std::wstring(L"No driver on this PC for ") + c.what + L": not tested");
            Check(GetEnvironmentVariableW(L"FLATLINE_TEST_NEEDS_DRIVERS", nullptr, 0) == 0, name + L"this machine should have a driver");
            CloseHandle(game);
            noVulkan |= vulkan;
            continue;
        }
        Check(window != nullptr, name + L"the game runs");
        std::wstring status;
        for (int i = 0; window && i < 80 && !Contains(status, kInHdr); ++i) {
            if (i % 10 == 0 && wine) ToFront(window);
            Pause(250);
            status = Text(Control(main, kIdHdrGame)) + L" " + Text(Control(main, kIdSdrHdrStatus));
            if (!on && i > 20) break;
        }
        Pause(2500);
        const std::wstring report = ReportText(main);
        const size_t section = report.find(L"== HDR ==");
        if (section != std::wstring::npos) Log(report.substr(section, report.find(L"\n==", section + 5) - section));
        Check(!on || Contains(status, kInHdr), name + L"Flatline says it is in HDR (" + status + L")");
        Check(Contains(report, on ? std::wstring(c.game) + L": SDR to HDR state 1," : L"Make this game HDR: off"), name + L"so does the report");
        Check(window && Text(window) == L"typed", name + L"the game still sees its own format");
        HDC screen = GetDC(nullptr);
        const int half = GetRValue(GetPixel(screen, 140, 140)), dark = GetRValue(GetPixel(screen, 540, 140));
        ReleaseDC(nullptr, screen);
        // Wine shows scRGB without Windows' sRGB curve.
        const bool linear = wine && !Contains(c.kind, L"vulkan");   // There Flatline's own picture is sRGB in the test.
        const int wantHalf = !on ? 128 : linear ? 140 : 195, wantDark = !on ? 64 : linear ? 30 : 97;
        Check(std::abs(half - wantHalf) <= 6 && std::abs(dark - wantDark) <= 6,
              name + L"the screen shows " + std::to_wstring(half) + L" and " + std::to_wstring(dark) + L", should be " + std::to_wstring(wantHalf) + L" and " + std::to_wstring(wantDark));
        if (Contains(c.game, L"steady")) {
            const size_t motion = report.find(L"Motion clarity (experimental): ");
            const std::wstring text = motion == std::wstring::npos ? L"" : report.substr(motion, 1500);
            Log(text);
            const std::wstring first = text.substr(0, text.find(L'\n'));
            const bool runs = !first.empty() && !Contains(first, L"not supported") && !Contains(first, L"failed");
            if (!on) steadyRuns = runs;
            else Check(runs || !steadyRuns, name + L"Steady Motion runs, as it does without SDR to HDR (" + first + L")");
        }
        DWORD code = 0;
        Check(GetExitCodeProcess(game, &code) && code == STILL_ACTIVE, name + L"the game is still running");
        Kill(game);
        CloseHandle(game);
        Pause(3000);
    }
    Check(Contains(ReadFileText(hdr), L"on"), L"Windows HDR: on before the games, it stays on after them");

    // 2.19: Windows HDR goes on for a game made HDR, and off with it. Turned on for a game that runs already, the
    // setting asks for a restart: before 2.19 it called a DirectX 12 game "not DirectX 11 or 12".
    const auto waitFor = [&](auto test, int ms) { for (int waited = 0; waited < ms; waited += 100) { if (test()) return true; Pause(100); } return test(); };
    const auto hdrOn = [&] { return Contains(ReadFileText(hdr), L"on"); };
    const auto status = [&] { return Text(Control(main, kIdSdrHdrStatus)); };
    const fs::path colors = folder / L"test-hdr.txt.colors";
    const auto start = [&](const Case& c) {
        HANDLE game = Start(folder / c.game, L"--hdr-game " + std::to_wstring(c.loadMs) + c.kind);
        if (wine) PostMessageW(main, kGameStartMessage, Pid(game), 0);
        if (HWND window = WaitWindow(Pid(game), kHdrGameClass, 15000)) ToFront(window);
        return game;
    };
    // The HDR tab follows the game. Its header is the window's title, the same for all of them here, so the report says
    // which one: a click too early changed the game before it.
    const auto shows = [&](const wchar_t* exe) {
        return waitFor([&, n = 0]() mutable {
            if (wine && n++ % 25 == 0) if (HWND window = FindWindowW(kHdrGameClass, nullptr)) ToFront(window);
            return Contains(Text(Control(main, kIdHdrGameHeader)), L"typed") && IsWindowEnabled(Control(main, kIdSdrHdrOn)) && Contains(ReportText(main), L"Game: " + std::wstring(exe) + L" (running)");
        }, 20000);
    };
    const auto end = [&](HANDLE game) { Kill(game); CloseHandle(game); };
    if (main) {
        std::ofstream(hdr, std::ios::trunc) << "off";
        std::ofstream(colors, std::ios::trunc) << "1";
        Click(main, kIdTabFirst, 500);
        Click(main, kIdTabFirst + kHdrTab, 1000);   // Reads the display again.
        if (only != L"vulkan") {   // A game that closed can't be checked for anti-cheat, so there the question comes, once.
            const Case closed{L"closedgame.exe", "", 400, L""};
            const fs::path rules = folder / L"Profiles" / L"Apps" / L"closedgame.exe.ini";
            HANDLE game = start(closed);
            Check(shows(closed.game), L"Load question: the HDR tab knows the game");
            end(game);
            Pause(3000);
            const auto on = [&] { return SendMessageW(Control(main, kIdSdrHdrOn), BM_GETCHECK, 0, 0) == BST_CHECKED; };
            const auto asks = [&] { ClickLater(main, kIdSdrHdrOn); return WaitWindow(Pid(process), L"Flatline.Dialog", 4000); };
            HWND asked = asks();
            const auto text = asked ? DialogText(asked) : std::wstring();
            Check(Contains(text, L"loads into the game") && Contains(text, L"offline"), L"Load question: a game that couldn't be checked asks first");
            if (asked) { Shot(asked, L"load-first"); Press(asked, IDCANCEL); }
            Pause(500);
            Check(!on() && !Contains(ReadFileText(rules), L"load-told=1"), L"Load question: Leave it off changes nothing");
            asked = asks();
            if (asked) Press(asked, IDOK);
            Check(asked && waitFor([&] { return on() && Contains(ReadFileText(rules), L"load-told=1"); }, 5000), L"Load question: Turn it on turns it on, and the answer is saved");
            Click(main, kIdSdrHdrOn, 800);
            ClickLater(main, kIdSdrHdrOn);
            Check(!WaitWindow(Pid(process), L"Flatline.Dialog", 1500) && on(), L"Load question: once for each game");
        }
        if (only.empty() || only == L"dx9") {   // No window of Flatline's can show over it, so Windows HDR stays off too.
            HANDLE game = start(Case{L"dx9full.exe", "", 400, L"", L" dx9-full"});
            // The report: the window doesn't draw while a game covers it.
            const bool says = waitFor([&] { return Contains(ReportText(main), L"Set the game to borderless or windowed"); }, 20000);
            Check(says, L"DirectX 9 in fullscreen: Flatline says what to do");
            Pause(3000);
            Check(!hdrOn(), L"DirectX 9 in fullscreen: Windows HDR stays off");
            if (!says) Log(ReportText(main));
            end(game);
            Pause(3000);
        }
        for (const wchar_t* name : {L"lateDx11.exe", L"lateDx12.exe", L"lateVulkan.exe"}) {
            const bool dx12 = Contains(name, L"Dx12"), vulkan = Contains(name, L"Vulkan");
            if ((!only.empty() && only != L"switch" && !(vulkan && only == L"vulkan")) || (vulkan && noVulkan)) continue;
            const Case late{name, "", 400, L"", dx12 ? L" dx12" : vulkan ? L" vulkan" : L""};
            const std::wstring api = dx12 ? L"dx12" : vulkan ? L"vulkan" : L"dx11", what = L"Windows HDR, " + api + L": ";
            std::ofstream(colors, std::ios::trunc) << "1";
            HANDLE game = start(late);
            Check(shows(name), what + L"the tab shows the game");
            ClickLater(main, kIdSdrHdrOn);
            HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 1500);
            Check(!asked, what + L"no warning in a game where no anti-cheat was found");
            if (asked) Press(asked, IDOK);
            const bool restart = waitFor([&] { return Contains(status(), L"estart the game"); }, 15000);
            // Wine 9 hangs when a second Direct3D 12 device is made beside a game that draws, so Flatline's DLL never gets that far there.
            if (wine && dx12) Log(L"Wine: the restart message isn't checked for DirectX 12");
            else Check(restart, what + L"in a game that runs already, it asks for a restart (" + status() + L")");
            if (!restart && !wine) Log(ReportText(main));
            Check(!hdrOn(), what + L"it stays off until the restart");
            Shot(main, L"hdr-restart-" + api);
            end(game);
            Pause(4500);
            // As after HDR changed on a real display: reading it takes longer than the game's start. Flatline then joined
            // the game too late and asked for another restart, for ever.
            std::ofstream(hdr, std::ios::trunc) << "off 700";
            PostMessageW(main, WM_DISPLAYCHANGE, 32, 0);
            game = start(late);
            Check(waitFor(hdrOn, 15000), what + L"it goes on with the restarted game");
            const auto runs = [&] {
                return waitFor([&, n = 0]() mutable {
                    if (wine && n++ % 25 == 0) if (HWND window = FindWindowW(kHdrGameClass, nullptr)) ToFront(window);   // Flatline follows the game in front.
                    return Contains(Text(Control(main, kIdHdrGame)), kInHdr);
                }, 10000);
            };
            bool running = runs();
            for (int i = 0; i < 3 && !running && wine && vulkan; ++i) {   // Wine's X11 code (XFlush in PeekMessage) sometimes hangs a Vulkan program for good.
                Log(L"Wine: the Vulkan game hangs, started again");
                end(game);
                Pause(4500);
                game = start(late);
                running = runs();
            }
            Check(running, what + L"the game is in HDR (" + status() + L")");
            Shot(main, L"hdr-on-" + api);
            Check(Contains(ReportText(main), L"Turned on by Flatline"), what + L"the report says who turned it on");
            if (dx12) {   // Flatline closes unexpectedly: the next start sees to it.
                Kill(process);
                CloseHandle(process);
                end(game);
                Check(hdrOn(), what + L"still on after a crash");
                process = Start(exe, L"");
                main = WaitWindow(Pid(process), L"Flatline.Settings", 30000);
            } else end(game);
            Check(waitFor([&] { return !hdrOn(); }, 15000), what + (dx12 ? L"the next start turns it off" : L"it goes off when the game closes"));
            Check(waitFor([&] { const auto c = ReadFileText(colors); return c.size() >= 3 && c.ends_with(L"01"); }, 8000), what + L"Windows' color management is applied again (" + ReadFileText(colors) + L")");
        }
    }
    if (main) PostMessageW(main, WM_CLOSE, 0, 0);
    if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
    if (!WaitExit(process, 5000)) Kill(process);
    CloseHandle(process);
}

int wmain(int argc, wchar_t** argv) {
    if (argc >= 3 && std::wstring(argv[1]) == L"--hdr-game")
    {
        const std::wstring kind = argc < 4 ? L"" : argv[3];
        return RunHdrGame(_wtoi(argv[2]), kind == L"dx10" ? HdrGameKind::Dx10 : kind == L"dx9" ? HdrGameKind::Dx9 : kind == L"dx9-full" ? HdrGameKind::Dx9Fullscreen : kind == L"opengl" ? HdrGameKind::OpenGl : kind == L"dx12" ? HdrGameKind::Dx12 : kind == L"vulkan" ? HdrGameKind::Vulkan :
                                          kind == L"fna" ? HdrGameKind::Fna : kind == L"one-thread" ? HdrGameKind::OneThread : HdrGameKind::Plain);
    }
    if (argc == 2 && std::wstring(argv[1]) == L"--stand-in") return RunStandIn();
    if (argc < 4) {
        std::fwprintf(stderr, L"usage: flatline_ui_test <folder with Flatline.exe> <version> <output folder>\n");
        return 100;
    }
    SetEnvironmentVariableW(L"FLATLINE_TEST_NO_AUTO_CHECK", L"1");   // 1.79: the check at start has unit tests; no test goes online.
    const fs::path source = argv[1];
    const std::wstring version = argv[2];
    g_out = argv[3];
    std::error_code ec;
    fs::remove_all(g_out, ec);
    fs::create_directories(g_out);
    g_log.open(g_out / L"results.txt");

    // A fresh portable folder, as unzipped.
    const fs::path app = g_out / L"app";
    fs::create_directories(app);
    for (const wchar_t* name : {L"Flatline.exe", L"FlatlinePacer.dll"}) fs::copy_file(source / name, app / name, ec);
    const fs::path exe = app / L"Flatline.exe";
    Check(fs::exists(exe), L"Flatline.exe copied to a fresh folder");

    // Settings copy outside the folder: noted before, so the test never touches one a user already has.
    wchar_t* roaming = nullptr;
    fs::path copyFolder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) copyFolder = fs::path(roaming) / L"Flatline Settings";
    CoTaskMemFree(roaming);
    const bool copyExisted = fs::exists(copyFolder);

    // flatline_ui_test <folder> <version> <output> --random <seed> <seconds>: only the random-click run.
    if (argc >= 7 && std::wstring(argv[4]) == L"--random") {
        RandomClickRun(exe, static_cast<unsigned>(std::wcstoul(argv[5], nullptr, 10)), (std::max)(1, _wtoi(argv[6])));
        Log(std::to_wstring(g_passed) + L" passed, " + std::to_wstring(g_failed) + L" failed");
        return g_failed;
    }

    // flatline_ui_test <folder> <version> <output> --sdr-hdr: only SDR to HDR, in small games of its own.
    if (argc >= 5 && std::wstring(argv[4]) == L"--sdr-hdr") {
        SdrHdrRun(exe, argc >= 6 ? argv[5] : L"");
        Log(std::to_wstring(g_passed) + L" passed, " + std::to_wstring(g_failed) + L" failed");
        return g_failed;
    }

    // flatline_ui_test <folder> <version> <output> --other-gpu <fake_gpu_driver.dll>: only AMD and Intel cards.
    if (argc >= 6 && std::wstring(argv[4]) == L"--other-gpu") {
        OtherGpuRun(exe, version, argv[5]);
        Log(std::to_wstring(g_passed) + L" passed, " + std::to_wstring(g_failed) + L" failed");
        return g_failed;
    }

    // --- First start ------------------------------------------------------------------------------------------
    HANDLE process = Start(exe, L"");
    Check(process != nullptr, L"Flatline starts (elevated)");
    if (!process) return 100;
    HWND dialog = WaitWindow(Pid(process), L"Flatline.Dialog", 30000);
    Check(dialog != nullptr, L"first start shows a question");
    if (!dialog) {
        ListWindows(Pid(process));
        std::error_code exists;
        Log(L"    Flatline-portable.ini: " + ReadFileText(app / L"Flatline-portable.ini"));
        Log(L"    Profiles\\Flatline.ini exists: " + std::to_wstring(fs::exists(app / L"Profiles" / L"Flatline.ini", exists)) +
            L", Profiles\\Apps exists: " + std::to_wstring(fs::exists(app / L"Profiles" / L"Apps", exists)));
        for (const auto& entry : fs::recursive_directory_iterator(app, exists)) Log(L"    file " + entry.path().wstring());
    }
    if (dialog) {
        Shot(dialog, L"01-first-start");
        const std::wstring text = DialogText(dialog);
        Log(L"  dialog: " + text.substr(0, 200));
        Check(Contains(text, L"Keep a copy of your settings outside this folder?"), L"first start asks about a settings copy");
        Check(Contains(text, L"[100] No copy") && Contains(text, L"[101] Keep a copy in AppData") && Contains(text, L"[102]"),
              L"no copy, AppData and a chosen folder are offered");
        Press(dialog, 100);   // No copy (also the default)
        Press(dialog, IDOK);  // Continue
    }
    // 2.01: Flatline's limiter loads into games by default, so a new user is told before anything else.
    HWND notice = WaitWindow(Pid(process), L"Flatline.Dialog", 10000);
    Check(notice && Contains(DialogText(notice), L"Use Flatline's limiter for single-player games only"), L"first start says that the limiter is for single-player games");
    if (notice) { Shot(notice, L"01-first-start-limiter"); Press(notice, IDOK); }
    HWND main = WaitWindow(Pid(process), L"Flatline.Settings", 30000);
    Check(main != nullptr, L"the main window opens");
    if (!main) { Kill(process); return g_failed; }
    Pause(2000);
    const std::wstring portable = ReadFileText(app / L"Flatline-portable.ini");
    Check(Contains(portable, L"copy=none"), L"the answer is saved in the folder (copy=none)");
    Check(Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"liveConsent=1"), L"the limiter's notice is saved as seen");
    Check(copyExisted || !fs::exists(copyFolder), L"no settings copy is made outside the folder");

    const std::wstring title = Text(main);
    Check(title == L"Flatline " + version, L"title is \"Flatline " + version + L"\" (is \"" + title + L"\")");
    const UINT dpi = GetDpiForWindow(main);
    const SIZE size = ClientSize(main);
    const int expectedW = MulDiv(kBaseClientW, static_cast<int>(dpi), 96);
    Log(L"  DPI " + std::to_wstring(dpi) + L", client " + std::to_wstring(size.cx) + L"x" + std::to_wstring(size.cy));
    // 344 DIP, or wider when the Overview's fixed rows need it (BaseClientWidth in main.cpp).
    Check(size.cx >= expectedW,
          L"opens at the default width (at least " + std::to_wstring(expectedW) + L" px at this DPI, is " + std::to_wstring(size.cx) + L")");
    const int defaultW = size.cx;   // the later checks compare against the width Flatline chose here
    const auto nearDefault = [&](int w) { return w >= defaultW - 2 && w <= defaultW + 2; };
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    RECT frame{};
    GetWindowRect(main, &frame);
    Check(frame.left >= work.left && frame.top >= work.top && frame.right <= work.right && frame.bottom <= work.bottom,
          L"the window is fully on the screen");
    BOOL darkTitle = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(main, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkTitle, sizeof(darkTitle))))
        Check(darkTitle != FALSE, L"dark title bar by default");
    else
        Log(L"  (this Windows does not report the title bar theme)");

    // --- Overview and Overlay rows (2.13) ------------------------------------------------------------------------
    {
        const auto on = [&](int id) { HWND control = Control(main, id); return control && IsWindowVisible(control); };
        const auto top = [&](int id) { RECT r{}; GetWindowRect(Control(main, id), &r); return r; };
        Click(main, kIdTabFirst, 800);
        Check(Text(Control(main, kIdFindConflicts)) == L"Find conflicts" && Text(Control(main, kIdUpdate)) == L"Check for updates", L"Overview: Find conflicts and Check for updates");
        const RECT left = top(kIdFindConflicts), right = top(kIdUpdate);
        Check(left.top == right.top && left.right < right.left && left.right - left.left == right.right - right.left, L"Overview: the two buttons share the bottom row, equally wide");
        Check(!on(kIdShowOverlay) && !on(kIdExport) && !on(kIdNotGame), L"Overview: no Show overlay or Export report, and no Ignore without an app");
        Click(main, kIdTabFirst + kOverlayTab, 800);
        Check(on(kIdShowOverlay) && top(kIdScreenHeader).bottom <= top(kIdShowOverlay).top && top(kIdShowOverlayLabel).top == top(kIdShowOverlay).top && top(kIdShowOverlay).bottom <= top(kIdCornerLabel).top
                  && top(kIdShowOverlay).left == top(kIdDesignFirst).left, L"Overlay: its switch is the first setting");
        Check(Text(Control(main, kIdShowOverlayLabel)) == L"Overlay (Alt+F)", L"Overlay: the name has the shortcut (is \"" + Text(Control(main, kIdShowOverlayLabel)) + L"\")");
        const RECT corners[] = {top(kIdCornerFirst), top(kIdCornerFirst + 1), top(kIdCornerFirst + 2), top(kIdCornerFirst + 3)};
        const LONG across = corners[1].left - corners[0].right, down = corners[2].top - corners[0].bottom;
        Check(across > 0 && across == down && corners[0].top == corners[1].top && corners[0].left == corners[2].left && corners[3].left == corners[1].left && corners[3].top == corners[2].top
                  && corners[0].left == top(kIdDesignFirst).left, L"Overlay: the four corners are an even square that starts where the rows start");
        const auto shows = [&] { return SendMessageW(Control(main, kIdShowOverlay), BM_GETCHECK, 0, 0) == BST_CHECKED; };
        const bool before = shows();
        Click(main, kIdShowOverlay, 800);
        Check(before && !shows(), L"Overlay: its switch turns the overlay off");
        Click(main, kIdShowOverlay, 800);
        Check(shows(), L"Overlay: its switch turns the overlay on again");
        // Each group closes with its title. All start open.
        const int titles[][2] = {{kIdScreenHeader, kIdCornerLabel}, {kIdLookHeader, kIdDesignFirst}, {kIdItemsHeader, kIdGroupFirst}};
        for (const auto& [group, inside] : titles) {
            const std::wstring name = Text(Control(main, group));
            const bool open = on(inside);
            const LONG more = top(kIdOverlayMore).top;
            Click(main, group, 500);
            const bool closed = !on(inside) && top(kIdOverlayMore).top < more;
            if (group == kIdLookHeader) {
                const auto saved = [&] { return Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"closedGroups=2"); };
                for (int i = 0; i < 30 && !saved(); ++i) Sleep(200);
                Check(saved(), L"Overlay: a closed group is saved");
            }
            Click(main, group, 500);
            Check(open && closed && on(inside) && top(kIdOverlayMore).top == more, L"Overlay: a click on \"" + name + L"\" closes the group, another opens it");
        }
        // 2.15 (EeK): the main choices first, everything else one click away or only there while it does something.
        Check(corners[2].bottom <= top(kIdDesignFirst).top && top(kIdDesignFirst).bottom <= top(kIdPresetFirst).top && top(kIdPresetFirst).bottom <= top(kIdGroupFirst).top
                  && top(kIdGroupFirst).bottom <= top(kIdOverlayMore).top, L"Overlay: Position comes first, then Style, Preset right above the items, and More options");
        Check(!on(kIdOsdItemGraph) && !on(kIdStutterLine) && !on(kIdLatencyShowFirst) && !on(kIdLayoutFirst), L"Overlay: the items and More options are closed at first");
        const auto checked = [&](int id) { return SendMessageW(Control(main, id), BM_GETCHECK, 0, 0) == BST_CHECKED; };
        Click(main, kIdGroupFirst, 500);
        Check(on(kIdOsdItemGraph) && on(kIdOsdItemLatency), L"Overlay: a click opens a group's items");
        // 2.25: another tab opened by something other than a click on it: the keys follow, not a control that is hidden now.
        {
            const DWORD thread = GetWindowThreadProcessId(main, nullptr);
            SetForegroundWindow(main);
            AttachThreadInput(GetCurrentThreadId(), thread, TRUE);
            SetFocus(Control(main, kIdGroupFirst));
            AttachThreadInput(GetCurrentThreadId(), thread, FALSE);
            const auto focused = [&] { GUITHREADINFO gui{sizeof(gui)}; GetGUIThreadInfo(thread, &gui); return gui.hwndFocus ? GetDlgCtrlID(gui.hwndFocus) : 0; };
            const int first = focused();
            Click(main, kIdTabFirst, 500);
            const int after = focused();
            Click(main, kIdTabFirst + 1, 500);
            Check(first == kIdGroupFirst && after == kIdTabFirst, L"Opening another tab moves the keyboard to it (" + std::to_wstring(first) + L", then " + std::to_wstring(after) + L")");
        }
        for (const auto& [item, child, what] : {std::tuple{kIdOsdItemGraph, kIdStutterLine, L"the graph's settings"}, std::tuple{kIdOsdItemLatency, kIdLatencyShowFirst, L"Latency shows"}}) {
            const bool was = checked(item);
            Check(on(child) == was, std::wstring(L"Overlay: ") + what + L" show only while the item is on");
            Click(main, item, 500);
            Check(on(child) != was, std::wstring(L"Overlay: ") + what + L" follow the item's check box");
            if (was) Click(main, item, 500);   // Both on for what follows.
        }
        Click(main, kIdDesignFirst + 1, 500);
        Click(main, kIdOverlayMore, 500);
        Check(!on(kIdLayoutFirst), L"Overlay: Tiles hides what only Classic uses");
        Click(main, kIdDesignFirst, 500);
        Check(on(kIdLayoutFirst), L"Overlay: More options has Classic's layout");
        constexpr int kSwitches[]{1700, 1703, 1611};   // Cards only, Vendor colors, OLED care.
        Check(std::all_of(std::begin(kSwitches), std::end(kSwitches), [&](int id) { return on(id) && SendMessageW(Control(main, id), kUnboxedMessage, 0, 0) == 3; }), L"Overlay: More options' on/off settings are switches");
        // 2.15: Latency shows, two even columns of three.
        bool even = true;
        for (int i = 0; i < 3; ++i)
            even = even && on(kIdLatencyShowFirst + i) && on(kIdLatencyShowFirst + 3 + i) && top(kIdLatencyShowFirst + i).top == top(kIdLatencyShowFirst + 3 + i).top
                && top(kIdLatencyShowFirst + i).left == top(kIdLatencyShowFirst).left && top(kIdLatencyShowFirst + i).right < top(kIdLatencyShowFirst + 3 + i).left;
        Check(even, L"Overlay: Latency shows has two even columns");
        // 2.14: the graph's Stutter line, on in Tiles and off in Classic, each with its own choice.
        const auto line = [&] { return SendMessageW(Control(main, kIdStutterLine), BM_GETCHECK, 0, 0) == BST_CHECKED; };
        Click(main, kIdDesignFirst, 500);
        Check(on(kIdStutterLine) && !line(), L"Overlay: the Stutter line is off in Classic");
        Click(main, kIdDesignFirst + 1, 500);
        Check(line(), L"Overlay: the Stutter line is on in Tiles");
        Click(main, kIdStutterLine, 500);
        Check(!line(), L"Overlay: the Stutter line can be turned off in Tiles");
        Click(main, kIdDesignFirst, 500);
        Click(main, kIdStutterLine, 500);
        Check(line(), L"Overlay: the Stutter line can be turned on in Classic");
        Click(main, kIdDesignFirst + 1, 500);
        Check(!line(), L"Overlay: Tiles keeps its own choice");
        Click(main, kIdStutterLine, 500);
        Click(main, kIdDesignFirst, 500);
        Click(main, kIdStutterLine, 500);
        for (int g = 1; g < kGroupCount; ++g) Click(main, kIdGroupFirst + g, 200);   // All open for the checks of every tab.
        // 2.24: Experimental reads the CPU temperature from a monitoring tool, here a stand-in for Core Temp's shared memory.
        HWND cpuTemp = Control(main, kIdOsdItemCpuTemp);
        if (!Contains(version, L"Experimental")) {
            Check(Text(cpuTemp) == L"System temp (ACPI)" && !on(kIdCpuTempNote), L"Overlay: Stable keeps System temp");
        } else {
            const auto becomes = [&](bool shown) { for (int i = 0; i < 50 && on(kIdCpuTempNote) != shown; ++i) Sleep(100); return on(kIdCpuTempNote) == shown; };
            const bool quiet = Text(cpuTemp) == L"CPU temperature" && !on(kIdCpuTempNote) && !on(kIdCpuSource);
            Click(main, kIdOsdItemCpuTemp, 500);
            Check(quiet && becomes(true) && on(kIdCpuSource), L"Overlay: CPU temperature says when no monitoring tool gives one");
            const auto shotAtEnd = [&](const wchar_t* name) {   // The CPU items are below the fold.
                for (int y = 0; y < 40; ++y) {
                    RECT note{}, page{};
                    GetWindowRect(Control(main, kIdCpuTempNote), &note);
                    GetWindowRect(GetParent(cpuTemp), &page);
                    if (note.bottom <= page.bottom) break;
                    SendMessageW(GetParent(cpuTemp), WM_VSCROLL, SB_LINEDOWN, 0);
                }
                Sleep(300);
                Shot(main, name);
            };
            shotAtEnd(L"overlay-cpu-temperature-no-tool");
            HANDLE tool = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4260, L"CoreTempMappingObjectEx");
            if (auto* data = static_cast<BYTE*>(tool ? MapViewOfFile(tool, FILE_MAP_WRITE, 0, 0, 0) : nullptr)) {
                const auto put = [&](size_t at, auto value) { std::memcpy(data + at, &value, sizeof(value)); };
                put(1536, 2u); put(1540, 1u); put(1544, 58.0f); put(1548, 63.0f);   // 2 cores, 1 CPU, their temperatures.
                UnmapViewOfFile(data);
            }
            const bool read = becomes(false);
            const auto report = ReportText(main);
            Check(read && Contains(report, L"CPU temperature 63 C, from Core Temp"), L"Overlay: CPU temperature comes from the monitoring tool that runs");
            const auto pick = [&](int source) {
                SendMessageW(Control(main, kIdCpuSource), CB_SETCURSEL, static_cast<WPARAM>(source), 0);
                SendMessageW(GetParent(Control(main, kIdCpuSource)), WM_COMMAND, MAKEWPARAM(kIdCpuSource, CBN_SELCHANGE), reinterpret_cast<LPARAM>(Control(main, kIdCpuSource)));
                Sleep(3000);
            };
            pick(1);
            shotAtEnd(L"overlay-cpu-temperature-windows-only");
            const auto windows = ReportText(main);
            Check(on(kIdCpuTempNote) && Contains(windows, L"(Windows only)") && !Contains(windows, L"from Core Temp"), L"Overlay: Windows only doesn't ask the tools");
            pick(0);
            Check(becomes(false), L"Overlay: Automatic asks them again");
            if (tool) CloseHandle(tool);
            Check(becomes(true), L"Overlay: a closed tool gives no CPU temperature");
            Click(main, kIdOsdItemCpuTemp, 500);
            Check(!on(kIdCpuTempNote) && !on(kIdCpuSource), L"Overlay: Read from and its note go with the item");
        }
        Click(main, kIdTabFirst + kSettingsTab, 800);
        Check(!on(kIdExport), L"Settings: Export report is inside Reports");
        Click(main, kIdSectionFirst + kReportsSection, 800);
        Check(on(kIdExport), L"Settings: Reports has Export report");
        Click(main, kIdSectionFirst + kReportsSection, 800);
        Click(main, kIdTabFirst, 800);
    }

    // --- Every tab ---------------------------------------------------------------------------------------------
    std::vector<LRESULT> sliderSizes;
    EnumChildWindows(main, CollectSliderSizes, reinterpret_cast<LPARAM>(&sliderSizes));
    Check(sliderSizes.size() > 5 && std::adjacent_find(sliderSizes.begin(), sliderSizes.end(), std::not_equal_to<>()) == sliderSizes.end(),
          L"every slider has the same circle (" + std::to_wstring(sliderSizes.size()) + L" sliders)");
    int darkBrightness = -1;
    for (int tab = 0; tab < kTabCount; ++tab) {
        const bool clicked = Click(main, kIdTabFirst + tab, 1200);
        // The G-SYNC and Motion tabs may ask something on this machine (no NVIDIA card): answer with the default.
        if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 300)) {
            Log(L"  tab " + std::wstring(kTabNames[tab]) + L" asked: " + DialogText(asked).substr(0, 120));
            Press(asked, IDCANCEL);
            Press(asked, IDOK);
        }
        HWND page = Control(main, kIdPageFirst + tab);
        bool onlyThis = page && IsWindowVisible(page);
        for (int other = 0; other < kTabCount; ++other)
            if (other != tab) if (HWND p = Control(main, kIdPageFirst + other)) onlyThis = onlyThis && !IsWindowVisible(p);
        Check(clicked && onlyThis, L"tab " + std::wstring(kTabNames[tab]) + L" opens its page");
        FitCheck fit{main, ClientSize(main).cx, 0, 0, {}};
        if (page) EnumChildWindows(page, CheckFit, reinterpret_cast<LPARAM>(&fit));
        Check(fit.count > 0, L"tab " + std::wstring(kTabNames[tab]) + L" shows controls (" + std::to_wstring(fit.count) + L")");
        Check(fit.outside == 0, L"tab " + std::wstring(kTabNames[tab]) + L": every control fits inside the window"
                                 + (fit.outside ? L" (" + std::to_wstring(fit.outside) + L" outside, first " + fit.first + L")" : L""));
        DisabledText disabled{0, {}};
        if (page) EnumChildWindows(page, FindDisabledText, reinterpret_cast<LPARAM>(&disabled));
        const auto checkLayout = [&](const std::wstring& what) {
            const auto problems = LayoutProblems(page, dpi);
            Check(page && problems.empty(), L"layout, " + what + L": spacing, sizes, edges, columns and text length (" + std::to_wstring(problems.size()) + L" misses)");
            for (const auto& problem : problems) Log(L"    " + problem);
            int switches = 0;
            const auto wrong = SwitchProblems(main, page, dpi, switches);
            if (switches) Check(wrong.empty(), L"switches, " + what + L": no word beside the " + std::to_wstring(switches) + L", and their state in their name");
            for (const auto& problem : wrong) Log(L"    " + problem);
            int links = 0;
            const auto apart = LearnMoreProblems(main, page, dpi, links);
            if (links) Check(apart.empty(), L"Learn more, " + what + L": 12 DIP after its text, and centered on it");
            for (const auto& problem : apart) Log(L"    " + problem);
        };
        if (tab == kHdrTab || tab == kGsyncTab) {
            // 2.15: the groups close with their title, as on the Overlay tab.
            const int group = tab == kHdrTab ? kIdHdrDisplayHeader : kIdFlickerHeader, inside = tab == kHdrTab ? kIdHdrSwitch : kIdFlickerAppFirst;
            HWND bar = Control(main, group), row = Control(main, inside);
            if (bar && row && IsWindowVisible(bar)) {
                const bool open = IsWindowVisible(row) != 0;
                Click(main, group, 500);
                const bool closed = !IsWindowVisible(row);
                Click(main, group, 500);
                Check(open && closed && IsWindowVisible(row), L"tab " + std::wstring(kTabNames[tab]) + L": a click on \"" + Text(bar) + L"\" closes the group, another opens it");
            }
        }
        if (tab == kHdrTab) Click(main, kIdHdrMore, 500);
        checkLayout(L"tab " + std::wstring(kTabNames[tab]));
        if (tab == kOverlayTab) {
            Click(main, kIdDesignFirst + 1, 500);
            checkLayout(L"tab overlay in Tiles");
            Click(main, kIdDesignFirst, 500);
        }
        if (tab == kHdrTab) Click(main, kIdHdrMore, 500);
        if (tab == kSettingsTab)
            for (int section = 0; section < kSectionCount; ++section) {
                if (!Control(main, kIdSectionFirst + section)) continue;
                Click(main, kIdSectionFirst + section, 400);
                checkLayout(L"Settings > " + Text(Control(main, kIdSectionFirst + section)));
                Click(main, kIdSectionFirst + section, 200);
            }
        if (tab == 0) {
            // 1.90: the load-based cap is per game, off, and only in the Experimental build.
            HWND box = Control(main, kIdLoadCap), low = Control(main, kIdLoadCapLow);
            if (!Contains(version, L"Experimental")) {
                Check(!box && !low, L"Overview: Stable has no load-based cap");
            } else {
                Check(box && IsWindowVisible(box) && Contains(Text(box), L"(experimental)") && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
                      L"Overview: the load-based cap is offered, labeled (experimental), and off by default");
                Check(low && !IsWindowVisible(low) && ChosenRow(low) == L"to 90 fps", L"Overview: its lowest cap starts at 90 fps and shows only while it is on (is \"" + (low ? ChosenRow(low) : std::wstring()) + L"\")");
                Check(box && low && !IsWindowEnabled(box) && !IsWindowEnabled(low), L"Overview: the load-based cap waits for a game");
            }
            // 2.24: Hide tearing, the same.
            HWND hide = Control(main, kIdHideTearing);
            if (!Contains(version, L"Experimental"))
                Check(!hide && !Control(main, kIdTearWay), L"Overview: Stable has no Hide tearing");
            else
                Check(hide && IsWindowVisible(hide) && Contains(Text(hide), L"(experimental)") && SendMessageW(hide, BM_GETCHECK, 0, 0) == BST_UNCHECKED && !IsWindowEnabled(hide),
                      L"Overview: Hide tearing is offered, labeled (experimental), off by default, and waits for a game");
        }
        if (HWND way = Control(main, kIdTearWay); way && tab == kSettingsTab) {
            // Its advanced way: the Tear line slider comes with it, and goes with it.
            constexpr int kLimiterSection = 5;
            HWND line = Control(main, kIdTearLine);
            Click(main, kIdSectionFirst + kLimiterSection, 400);
            Check(IsWindowVisible(way) && ChosenRow(way) == L"Whole frames" && !IsWindowVisible(line), L"Settings > Limiter: Hide tearing uses whole frames, with no Tear line slider");
            const auto pick = [&](int row) {
                SendMessageW(way, CB_SETCURSEL, static_cast<WPARAM>(row), 0);
                SendMessageW(GetParent(way), WM_COMMAND, MAKEWPARAM(kIdTearWay, CBN_SELCHANGE), reinterpret_cast<LPARAM>(way));
                Sleep(300);
            };
            pick(1);
            Check(IsWindowVisible(line) && IsWindowVisible(Control(main, kIdTearLineLabel)), L"Settings > Limiter: picking the tear line shows its slider");
            checkLayout(L"Settings > Limiter with the tear line");
            pick(0);
            Check(!IsWindowVisible(line), L"Settings > Limiter: whole frames hide it again");
            Click(main, kIdSectionFirst + kLimiterSection, 200);
        }
        Check(disabled.count == 0, L"tab " + std::wstring(kTabNames[tab]) + L": no text drawn embossed (disabled label)"
                                   + (disabled.count ? L" (" + std::to_wstring(disabled.count) + L", first " + disabled.first + L")" : L""));
        if (tab == kOverlayTab) {
            // 1.63: the overlay can show motion clarity's mode, frame rate and state. The box
            // is offered where the feature is: the Experimental build only.
            HWND item = Control(main, kIdOsdItemMotion);
            if (Contains(version, L"Experimental"))
                Check(item && IsWindowVisible(item) && Text(item) == L"Motion clarity", L"Overlay: the Experimental build offers a Motion clarity item");
            else
                Check(!item || !IsWindowVisible(item), L"Overlay: Stable has no Motion clarity item");
            // 2.02: real and generated FPS. Grayed out only in a game with nothing that generates frames.
            HWND realFps = Control(main, kIdOsdItemRealFps);
            Check(realFps && IsWindowVisible(realFps) && Text(realFps) == L"Real and generated FPS", L"Overlay: offers Real and generated FPS");
            Check(realFps && IsWindowEnabled(realFps) && SendMessageW(realFps, BM_GETCHECK, 0, 0) == BST_UNCHECKED, L"Overlay: Real and generated FPS is off by default, and can be turned on");
        }
        if (tab == kMotionTab) {
            // 1.60: motion clarity is an Experimental feature with its own switch, off by default.
            HWND hint = Control(main, kIdMotionHint), mode = Control(main, kIdMotionMode), box = Control(main, kIdExpMotion);
            if (!Contains(version, L"Experimental")) {
                Check(hint && IsWindowVisible(hint) && Contains(Text(hint), L"Experimental build"), L"Motion: Stable says motion clarity is in the Experimental build");
                Check(!box || !IsWindowVisible(box), L"Motion: Stable has no switch for it");
                Check(!mode || !IsWindowVisible(mode), L"Motion: Stable has no mode list to turn it on");
            } else {
                HWND heading = Control(main, kIdMotionTitle), line = Control(main, kIdMotionGame);
                Check(heading && IsWindowVisible(heading) && Text(heading) == L"Motion clarity (experimental)", L"Motion: the Experimental build's tab is labeled (experimental)");
                Check(line && IsWindowVisible(line) && Text(line) == L"No game running" && (!box || !IsWindowVisible(box)), L"Motion: without a game it says so, and there is no switch");
                Check(!mode || !IsWindowVisible(mode), L"Motion: no mode list without a game");
                HWND games = Control(main, kIdMotionGamesHeader);
                Check(!games || !IsWindowVisible(games), L"Motion: no list of games while it was never on in one");
                Click(main, kIdMotionDisplayHeader, 600);
                Check(IsWindowVisible(Control(main, kIdMotionStrobeSetup)), L"Motion: Display settings opens with a click on its title");
                Shot(main, L"02-tab-4-motion-no-game-dark");
            }
        }
        if (tab == kSettingsTab) {
            // 2.01: with every section closed all of it fits, and no grayed-out scroll bar is left. Its place is
            // kept, so the headers stay as wide when a section opens.
            const auto bar = [&] { return (GetWindowLongPtrW(page, GWL_STYLE) & WS_VSCROLL) != 0; };
            const auto headerWidth = [&] { RECT r{}; GetWindowRect(Control(main, kIdSectionFirst), &r); return r.right - r.left; };
            const auto width = headerWidth();
            Check(!bar(), L"Settings: no scroll bar while everything fits");
            Click(main, kIdSectionFirst + kShortcutsSection, 600);
            Click(main, kIdSectionFirst + kAboutSection, 600);
            Check(bar(), L"Settings: the scroll bar shows when it is needed");
            Check(headerWidth() == width, L"Settings: nothing changes width when the scroll bar shows");
            Click(main, kIdSectionFirst + kAboutSection, 600);
            Click(main, kIdSectionFirst + kShortcutsSection, 600);
            Check(!bar(), L"Settings: the scroll bar hides again");
        }
        const int brightness = Shot(main, L"02-tab-" + std::to_wstring(tab) + L"-" + kTabNames[tab] + L"-dark");
        if (tab == 0) darkBrightness = brightness;
    }
    Check(darkBrightness >= 0 && darkBrightness < 90, L"the window is dark by default (brightness " + std::to_wstring(darkBrightness) + L")");

    // --- Settings: Light theme, back to Dark -----------------------------------------------------------------
    Click(main, kIdTabFirst + kSettingsTab);
    Check(Click(main, kIdThemeFirst + 1, 1200), L"Settings > Theme > Light can be chosen");
    const int lightBrightness = Shot(main, L"03-settings-light");
    Check(lightBrightness > 170, L"Light theme is light (brightness " + std::to_wstring(lightBrightness) + L")");
    BOOL lightTitle = TRUE;
    if (SUCCEEDED(DwmGetWindowAttribute(main, 20, &lightTitle, sizeof(lightTitle)))) Check(lightTitle == FALSE, L"Light theme: light title bar");
    Click(main, kIdThemeFirst, 1200);
    Check(Shot(main, L"04-settings-dark-again") < 90, L"Dark theme again");

    // --- Text size 125%, then Reset window size -------------------------------------------------------------
    Check(SetTextSizeStop(main, 3), L"Settings > Text size slider > 125% can be chosen");
    const int wide125 = MulDiv(defaultW, 125, 100);
    const SIZE at125 = ClientSize(main);
    Shot(main, L"05-text-size-125");
    Check(at125.cx >= wide125 - 2 && at125.cx <= wide125 + MulDiv(10, static_cast<int>(dpi), 96),
          L"125%: the window is 125% as wide (" + std::to_wstring(wide125) + L" px, is " + std::to_wstring(at125.cx) + L")");
    // 1.65: the G-SYNC lists sit beside their labels (1.63's narrower window stacked them, with big gaps).
    Click(main, kIdTabFirst + kGsyncTab, 1200);
    if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 300)) { Press(asked, IDCANCEL); Press(asked, IDOK); }
    {
        int sideBySide = 0;
        for (int i = 0; i < kGsyncTweakCount; ++i) {
            HWND label = Control(main, kIdGsyncLabelFirst + i), combo = Control(main, kIdGsyncComboFirst + i);
            RECT l{}, b{};
            if (label && combo && GetWindowRect(label, &l) && GetWindowRect(combo, &b) && b.top >= l.top && b.top < l.bottom && l.right <= b.left) ++sideBySide;
        }
        Check(sideBySide == kGsyncTweakCount, L"125%: every G-SYNC list sits beside its label (" + std::to_wstring(sideBySide) + L" of 5)");
        // 1.69: and at the narrowest the window can get (80%): the lists get narrower instead of dropping under their names.
        RECT outer{}; GetWindowRect(main, &outer);
        SetWindowPos(main, nullptr, outer.left, outer.top, 100, outer.bottom - outer.top, SWP_NOZORDER | SWP_NOACTIVATE);   // Windows stops it at the smallest size.
        Pause(800);
        int narrowSide = 0;
        for (int i = 0; i < kGsyncTweakCount; ++i) {
            HWND label = Control(main, kIdGsyncLabelFirst + i), combo = Control(main, kIdGsyncComboFirst + i);
            RECT l{}, b{};
            if (label && combo && GetWindowRect(label, &l) && GetWindowRect(combo, &b) && b.top >= l.top && b.top < l.bottom && l.right <= b.left) ++narrowSide;
        }
        Shot(main, L"05b-gsync-narrowest");
        Check(narrowSide == kGsyncTweakCount, L"narrowest window: every G-SYNC list sits beside its label (" + std::to_wstring(narrowSide) + L" of 5)");
        SetWindowPos(main, nullptr, outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top, SWP_NOZORDER | SWP_NOACTIVATE);
        Pause(800);
        Shot(main, L"05a-gsync-125");
    }
    Click(main, kIdTabFirst + kSettingsTab, 800);
    // Text size is a slider with 5 stops: 70% at the left end, 100% the default.
    SetTextSizeStop(main, 0);
    {
        const SIZE at70 = ClientSize(main);
        Shot(main, L"05c-text-size-70");
        const int wide70 = MulDiv(defaultW, 70, 100);
        // The text needs a little more than 70% of the width at this size (small fonts round up), so allow up to 85%.
        Check(at70.cx >= wide70 - 2 && at70.cx < MulDiv(defaultW, 85, 100),
              L"70%: the window is 70% as wide, at most 85% (" + std::to_wstring(wide70) + L" px, is " + std::to_wstring(at70.cx) + L")");
    }
    // 1.76: every stop can be chosen: the slider reads back that stop and the window is that wide (100% in the middle).
    {
        Click(main, kIdSectionFirst, 800);   // Open General, so the screenshots show the slider.
        HWND slider = Control(main, kIdTextSizeSlider);
        Check(slider && SendMessageW(slider, TBM_GETRANGEMAX, 0, 0) == 4 && SendMessageW(slider, TBM_GETRANGEMIN, 0, 0) == 0, L"Text size slider has 5 stops");
        for (int stop = 0; stop < 5; ++stop) {
            SetTextSizeStop(main, stop);
            const int percent = kTextSizeStops[stop];
            Check(slider && SendMessageW(slider, TBM_GETPOS, 0, 0) == stop, L"Text size stop " + std::to_wstring(percent) + L"% stays chosen");
            Check(Control(main, kIdTextSizeSlider) != nullptr && Control(main, kIdResetWindowSize) != nullptr, L"Settings stays open at " + std::to_wstring(percent) + L"%");
            const SIZE at = ClientSize(main);
            const int wide = MulDiv(defaultW, percent, 100);
            // The window never grows past the screen: on the CI runner's screen 150% may come out a little narrower, but still wider than 125%.
            const int low = percent >= 150 ? MulDiv(defaultW, 125, 100) + 1 : wide - 2;
            Check(at.cx >= low && at.cx <= wide + (percent <= 85 ? defaultW / 6 : MulDiv(10, static_cast<int>(dpi), 96)),
                  L"text size " + std::to_wstring(percent) + L"%: the window is that wide (" + std::to_wstring(wide) + L" px, is " + std::to_wstring(at.cx) + L")");
            if (percent == 100 || percent == 150) Shot(main, percent == 100 ? L"05d-text-size-100" : L"05e-text-size-150");
        }
    }
    SetTextSizeStop(main, 2);
    Click(main, kIdSectionFirst, 600);   // Close General again.
    // Drag smaller (a resize as the grip would), then Reset window size.
    GetWindowRect(main, &frame);
    SetWindowPos(main, nullptr, 0, 0, (frame.right - frame.left) * 3 / 4, (frame.bottom - frame.top) * 3 / 4, SWP_NOMOVE | SWP_NOZORDER);
    Pause(1000);
    Check(ClientSize(main).cx < defaultW, L"the window can be made smaller");
    Shot(main, L"06-dragged-smaller");
    Check(Click(main, kIdResetWindowSize, 1500), L"Settings > Reset window size can be pressed");
    Check(nearDefault(ClientSize(main).cx), L"Reset window size: back to the default width (is " + std::to_wstring(ClientSize(main).cx) + L")");

    // --- Expanded view (2.25) ------------------------------------------------------------------------------------
    ExpandedRun(main, app, dpi);
    Click(main, kIdTabFirst + kSettingsTab, 600);

    // --- About ---------------------------------------------------------------------------------------------------
    Click(main, kIdSectionFirst + kAboutSection, 1000);
    HWND about = Control(main, kIdAboutText);
    const std::wstring aboutText = about ? Text(about) : L"";
    Log(L"  About: " + aboutText.substr(0, 160));
    Check(Contains(aboutText, version), L"About shows the version");
    Check(Contains(aboutText, L"EeK9X"), L"About shows who developed it");
    // 1.59: the repository is public, so About has no access token field (its old id was 1655) and asks for none.
    Check(Control(main, 1655) == nullptr && !Contains(aboutText, L"token"), L"About has no access token field");
    // 1.56: About explains why Flatline needs administrator rights and what works without them.
    ClickLater(main, kIdAboutAdmin);
    HWND admin = WaitWindow(Pid(process), L"Flatline.Dialog", 5000);
    Check(admin != nullptr, L"About > Why administrator rights? opens");
    if (admin) {
        const std::wstring text = DialogText(admin);
        Check(Contains(text, L"read frame times") && Contains(text, L"installs no service or driver") && Contains(text, L"Uninstall puts everything back"), L"the admin dialog says what the rights are for");
        SendMessageW(admin, kExpandMessage, 1, 0);
        Check(SendMessageW(admin, kClippedMessage, 0, 0) == 0, L"the admin dialog's link and buttons aren't cut off");
        Shot(admin, L"05b-about-admin");
        Press(admin, IDOK);
    }
    HWND support = Control(main, kIdAboutSupport);
    Check(support && IsWindowVisible(support) && Text(support) == L"Support me on Ko-fi", L"About shows the Ko-fi button");
    if (support && about) {   // the link sits under the About text and is not cut off
        RECT link{}, text{};
        GetWindowRect(support, &link);
        GetWindowRect(about, &text);
        RECT client{};
        GetClientRect(main, &client);
        MapWindowPoints(main, nullptr, reinterpret_cast<POINT*>(&client), 2);
        const int need = MinTextWidth(support);
        Log(L"  Ko-fi link " + std::to_wstring(link.right - link.left) + L" px wide, text needs at least " + std::to_wstring(need));
        Check(link.top >= text.bottom && link.right - link.left >= need && link.right <= client.right,
              L"the Ko-fi button fits under the About text");
        // 1.86: Send feedback, on the line of links between them (2.11).
        HWND feedback = Control(main, kIdAboutFeedback);
        RECT fb{};
        if (feedback) GetWindowRect(feedback, &fb);
        Check(feedback && IsWindowVisible(feedback) && Text(feedback) == L"Send feedback" && fb.top >= text.bottom && fb.bottom <= link.top &&
              fb.right - fb.left >= MinTextWidth(feedback) && fb.right <= client.right, L"About shows Send feedback under the About text, not cut off");
    }
    {   // 2.11: the credits stay closed until they are asked for.
        HWND credits = Control(main, kIdAboutCredits), notices = Control(main, kIdAboutNotices), toggle = Control(main, kIdAboutCreditsToggle);
        Check(toggle && Text(toggle) == L"Show credits" && credits && !IsWindowVisible(credits) && notices && !IsWindowVisible(notices), L"About: the credits are closed at first");
        Click(main, kIdAboutCreditsToggle, 800);
        Check(toggle && Text(toggle) == L"Hide credits" && credits && IsWindowVisible(credits) && Contains(Text(credits), L"PresentMon") && notices && IsWindowVisible(notices),
              L"About: Show credits lists them, with a link to the licenses");
        FitCheck open{main, ClientSize(main).cx, 0, 0, {}};
        EnumChildWindows(Control(main, kIdPageFirst + kSettingsTab), CheckFit, reinterpret_cast<LPARAM>(&open));
        Check(open.count > 0 && open.outside == 0, L"About: the open credits fit inside the window");
        Shot(main, L"07-about-credits");
        Click(main, kIdAboutCreditsToggle, 800);
        Check(credits && !IsWindowVisible(credits), L"About: Hide credits closes them");
    }
    Shot(main, L"07-about");

    // --- Update channel (1.48) --------------------------------------------------------------------------------
    const bool experimental = Contains(version, L"Experimental");
    if (HWND channel = Control(main, kIdAboutChannel)) {
        Check(IsWindowVisible(channel), L"About shows the Update channel choice");
        const int shown = static_cast<int>(SendMessageW(channel, CB_GETCURSEL, 0, 0));
        Check(shown == (experimental ? 1 : 0), experimental ? L"the Experimental build starts on the Experimental channel" : L"Stable starts on the Stable channel");
        if (!experimental) {
            // Choosing Experimental warns first; "Stay on Stable" keeps Stable.
            SendMessageW(channel, CB_SETCURSEL, 1, 0);
            PostMessageW(GetParent(channel), WM_COMMAND, MAKEWPARAM(kIdAboutChannel, CBN_SELCHANGE), reinterpret_cast<LPARAM>(channel));
            HWND warn = WaitWindow(Pid(process), L"Flatline.Dialog", 5000);
            Check(warn != nullptr, L"choosing Experimental shows a warning first");
            if (warn) {
                const std::wstring text = DialogText(warn);
                Shot(warn, L"07b-experimental-warning");
                Check(Contains(text, L"before they are widely tested") && Contains(text, L"go back to Stable at any time"), L"the warning says what Experimental means");
                Check(Contains(text, L"[100] Use Experimental") && Contains(text, L"[101] Stay on Stable"), L"the warning offers Use Experimental and Stay on Stable");
                Press(warn, 101);
                Pause(500);
                Check(SendMessageW(channel, CB_GETCURSEL, 0, 0) == 0, L"Stay on Stable keeps the Stable channel");
            }
        }
    } else {
        Check(false, L"About shows the Update channel choice");
    }

    // --- Check at startup (1.79) ------------------------------------------------------------------------------
    // On by default; the switch saves, and on is the default so no line is kept. (No test reaches GitHub:
    // FLATLINE_TEST_NO_AUTO_CHECK is set below, and the once-a-day rules are unit-tested.)
    if (HWND autoCheck = Control(main, kIdAboutAuto)) {
        Check(IsWindowVisible(autoCheck) && Text(autoCheck) == L"Check at startup", L"About shows the Check at startup switch");
        Check(SendMessageW(autoCheck, BM_GETCHECK, 0, 0) == BST_CHECKED, L"Check at startup is on by default");
        Click(main, kIdAboutAuto);
        Check(SendMessageW(autoCheck, BM_GETCHECK, 0, 0) == BST_UNCHECKED, L"clicking Check at startup turns it off");
        Check(Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"autoUpdateCheck=0"), L"off is saved");
        Click(main, kIdAboutAuto);
        Check(SendMessageW(autoCheck, BM_GETCHECK, 0, 0) == BST_CHECKED, L"clicking it again turns it back on");
        Check(!Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"autoUpdateCheck"), L"on is the default, so no line is kept");
    } else {
        Check(false, L"About shows the Check at startup switch");
    }

    // --- Experimental section (1.48): only in the Experimental build ------------------------------------------
    // 1.63: the overlay shortcut is Alt+F (it was Ctrl+Alt+R), and Flatline holds it only while a
    // game is in front, because Alt+F opens the File menu in most apps. No game runs here, so
    // another program (this test) can take the keys. The report shortcut is held everywhere,
    // which shows that this way of asking tells the two apart.
    {
        HWND keys = Control(main, kIdHotkey);
        Check(Keys(keys) == L"Alt+F", L"Settings: the overlay shortcut is Alt+F by default (is \"" + Keys(keys) + L"\")");
        const bool overlayFree = RegisterHotKey(nullptr, 0x4D32, MOD_ALT, 'F') != FALSE;
        if (overlayFree) UnregisterHotKey(nullptr, 0x4D32);
        const bool motionFree = RegisterHotKey(nullptr, 0x4D33, MOD_ALT, 'M') != FALSE;
        if (motionFree) UnregisterHotKey(nullptr, 0x4D33);
        const bool reportFree = RegisterHotKey(nullptr, 0x4D34, MOD_CONTROL | MOD_ALT, 'D') != FALSE;
        if (reportFree) UnregisterHotKey(nullptr, 0x4D34);
        if (Contains(version, L"Experimental")) Check(Keys(Control(main, kIdMotionHotkey)) == L"Alt+M", L"Shortcuts: motion clarity's is Alt+M by default");
        Check(overlayFree && motionFree, L"Shortcuts: Alt+F and Alt+M stay free for other apps while no game is in front");
        Check(!reportFree, L"Shortcuts: the report shortcut (Ctrl+Alt+D) is held everywhere");
        // Alt+M is motion clarity's, which only the Experimental build has: Stable takes it for something else (2.06).
        const auto press = [&](WORD key) {
            ToFront(main);
            const DWORD theirs = GetWindowThreadProcessId(keys, nullptr), mine = GetCurrentThreadId();
            AttachThreadInput(mine, theirs, TRUE);   // Only so the focus can be put on another program's field.
            SetFocus(keys);
            AttachThreadInput(mine, theirs, FALSE);
            Pause(300);
            INPUT in[4]{};
            for (int i = 0; i < 4; ++i) {   // Alt down, key down, key up, Alt up.
                in[i].type = INPUT_KEYBOARD;
                in[i].ki.wVk = i == 0 || i == 3 ? static_cast<WORD>(VK_MENU) : key;
                in[i].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
            }
            SendInput(4, in, sizeof(INPUT));
            Pause(500);
        };
        const auto typed = [&] {   // GetWindowText doesn't read another program's text fields.
            wchar_t text[100]{};
            SendMessageW(keys, WM_GETTEXT, std::size(text), reinterpret_cast<LPARAM>(text));
            return std::wstring(text);
        };
        const bool openFree = RegisterHotKey(nullptr, 0x4D38, MOD_ALT, 'O') != FALSE;
        if (openFree) UnregisterHotKey(nullptr, 0x4D38);
        Check(openFree, L"Shortcuts: Alt+O stays free for other apps while no game is in front");
        Check(Contains(ReportText(main), L"Open Flatline shortcut: Alt+O"), L"Shortcuts: the Open Flatline shortcut is Alt+O by default");
        press('O');
        HWND taken = WaitWindow(Pid(process), L"Flatline.Dialog", 2000);
        Check(taken && Contains(DialogText(taken), L"Open Flatline shortcut") && typed() == L"Alt+F", L"Shortcuts: the overlay can't take Open Flatline's keys");
        if (taken) Press(taken, IDOK);
        press('M');
        HWND refused = WaitWindow(Pid(process), L"Flatline.Dialog", 1000);
        if (Contains(version, L"Experimental")) {
            Check(refused && Contains(DialogText(refused), L"motion clarity shortcut") && typed() == L"Alt+F", L"Shortcuts: Experimental keeps Alt+M for motion clarity");
        } else {
            Check(!refused && typed() == L"Alt+M", L"Shortcuts: Stable takes Alt+M (is \"" + typed() + L"\"" + (refused ? L", asked: " + DialogText(refused) : L"") + L")");
        }
        if (refused) Press(refused, IDOK);
        press('F');
        Check(typed() == L"Alt+F", L"Shortcuts: and Alt+F again");
    }

    // 1.81: in-game shortcuts for the cap and pacing, off by default; in both builds since 1.88.
    // Like the overlay shortcut they are held only while a game is in front.
    {
        Click(main, kIdSectionFirst + kShortcutsSection, 800);
        HWND box = Control(main, kIdInGameKeysOn);
        auto field = [&](int i) { HWND f = Control(main, kIdInGameKeyFirst + i); return f && IsWindowVisible(f) ? f : nullptr; };
        const auto ini = [&] { return ReadFileText(app / L"Profiles" / L"Flatline.ini"); };
        Check(box && IsWindowVisible(box) && !Contains(Text(box), L"(experimental)") && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
              L"Shortcuts: in-game shortcuts are offered, not labeled (experimental), and off by default");
        Check(!field(0), L"Shortcuts: their keys stay hidden while the box is off");
        Click(main, kIdInGameKeysOn, 800);
        const bool shown = field(0) && field(1) && field(2) && field(3);
        Check(box && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED && shown, L"Shortcuts: checking the box shows the 4 in-game shortcuts");
        Check(shown && Keys(field(0)) == L"Alt+Plus" && Keys(field(1)) == L"Alt+Minus" && Keys(field(2)) == L"Alt+0" && Keys(field(3)) == L"Alt+P",
              L"Shortcuts: the in-game defaults are Alt+Plus, Alt+Minus, Alt+0 and Alt+P");
        Check(Contains(ini(), L"\ningamekeys.on=1"), L"Shortcuts: turning in-game shortcuts on is saved");
        const bool pacingFree = RegisterHotKey(nullptr, 0x4D35, MOD_ALT, 'P') != FALSE;
        if (pacingFree) UnregisterHotKey(nullptr, 0x4D35);
        const bool capUpFree = RegisterHotKey(nullptr, 0x4D36, MOD_ALT, VK_OEM_PLUS) != FALSE;
        if (capUpFree) UnregisterHotKey(nullptr, 0x4D36);
        Check(pacingFree && capUpFree, L"Shortcuts: no game in front, so Alt+P and Alt+Plus stay free for other apps");
        Check(Contains(ReportText(main), L"In-game shortcuts: Cap up Alt+Plus"), L"Shortcuts: the report lists the in-game shortcuts");
        Shot(main, L"07-shortcuts-ingame-keys-dark");
        Click(main, kIdInGameKeysOn, 800);
        Check(box && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_UNCHECKED && !field(0) && !Contains(ini(), L"ingamekeys.on"),
              L"Shortcuts: unchecking hides them again and keeps no setting");
        Click(main, kIdSectionFirst + kShortcutsSection, 600);
    }
    {   // NVIDIA driver pacing: a third choice under Pacing since 2.11, only where it works. No NVIDIA card or game here.
        HWND smooth = Control(main, kIdPacingFirst), nvidia = Control(main, kIdPacingFirst + 2);
        Check(smooth && nvidia && GetParent(nvidia) == Control(main, kIdPageFirst) && Text(nvidia) == L"NVIDIA", L"Overview: NVIDIA is the third choice under Pacing");
        Check(nvidia && !(GetWindowLongPtrW(nvidia, GWL_STYLE) & WS_VISIBLE), L"Overview: it stays hidden without an NVIDIA card");
        HWND autoSwitch = Control(main, kIdPacingFirst + 3);   // The Auto pacing switch, between Method and Pacing.
        RECT above{}, below{}, method{};
        if (autoSwitch && smooth) { GetWindowRect(autoSwitch, &above); GetWindowRect(smooth, &below); GetWindowRect(Control(main, kIdEngineFirst), &method); }
        Check(autoSwitch && Text(autoSwitch) == L"Auto pacing" && method.bottom <= above.top && above.bottom <= below.top && method.left == below.left, L"Overview: the Auto pacing switch is above the Pacing buttons, which line up with Method");
        Check(autoSwitch && SendMessageW(autoSwitch, BM_GETCHECK, 0, 0) == BST_CHECKED, L"Overview: Auto pacing starts on");
    }

    HWND expHeader = Control(main, kIdSectionFirst + kExperimentalSection);
    if (!experimental) {
        Check(!expHeader || !IsWindowVisible(expHeader), L"Stable shows no Experimental section");
        const std::wstring report = ReportText(main);
        Check(Contains(report, L"Flatline report") && !Contains(report, L"Motion clarity (experimental)"), L"Stable: the report has no motion clarity line");
        Check(Contains(report, L"== HDR ==\r\nWindows HDR: ") || Contains(report, L"== HDR ==\nWindows HDR: "), L"the report has its HDR part");
    } else {
        Check(expHeader && IsWindowVisible(expHeader), L"the Experimental build shows the Experimental section");
        Click(main, kIdSectionFirst + kAboutSection, 600);   // Close About, open Experimental.
        Click(main, kIdSectionFirst + kExperimentalSection, 1000);
        HWND block = Control(main, kIdExpOverlayBlock);
        Check(block && IsWindowVisible(block) && Contains(Text(block), L"(experimental)"), L"Experimental: features are labeled (experimental)");
        Check(!IsWindowVisible(Control(main, kIdExpOverlayBlock + 1)), L"Experimental: Choose overlays shows only while its feature is on");
        Shot(main, L"07c-experimental");
        // Before and after: reads the session log only; with nothing turned on yet it says so.
        ClickLater(main, kIdExpCompare);
        HWND compare = WaitWindow(Pid(process), L"Flatline.Dialog", 5000);
        Check(compare != nullptr, L"Before and after opens");
        if (compare) {
            Check(Contains(DialogText(compare), L"Nothing to compare yet"), L"Before and after: nothing to compare before a change");
            Press(compare, IDOK);
        }
        Click(main, kIdSectionFirst + kExperimentalSection, 600);
        Click(main, kIdSectionFirst + kAboutSection, 600);
        // 1.63: the report always has its motion clarity line (1.60 wrote it only with Low
        // latency pacing, so the first report from a real PC said nothing about it).
        const std::wstring report = ReportText(main);
        Check(Contains(report, L"Flatline report") && Contains(report, L"Motion clarity (experimental): setting off"), L"Experimental: the report has its motion clarity line, with no game too");
    }

    // --- Close, drag-size not kept ----------------------------------------------------------------------------
    // Quit instead of staying in the tray: turn "Close to tray" off first.
    Click(main, kIdCloseToTray, 600);
    GetWindowRect(main, &frame);
    SetWindowPos(main, nullptr, 0, 0, (frame.right - frame.left) * 3 / 4, (frame.bottom - frame.top) * 3 / 4, SWP_NOMOVE | SWP_NOZORDER);
    Pause(800);
    PostMessageW(main, WM_CLOSE, 0, 0);
    if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 1500)) {   // a tray reminder if the setting stayed on
        Log(L"  closing asked: " + DialogText(asked).substr(0, 120));
        Press(asked, IDOK);
    }
    Check(WaitExit(process, 20000), L"Flatline quits when closed (tray option off)");
    Kill(process);
    CloseHandle(process);
    Check(fs::exists(app / L"Profiles" / L"Flatline.ini") || fs::exists(app / L"Data"), L"settings are saved in the folder");
    // 1.49: CRT beam's scan is saved, rolling (0) by default.
    Check(Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"motionCrtScan=0"), L"CRT Beam's scan is saved as rolling by default");
    // 1.52: the sharper rolling scan (2) is read back and kept (an older build would turn it into 0).
    {
        const fs::path ini = app / L"Profiles" / L"Flatline.ini";
        std::string bytes;
        { std::ifstream in(ini, std::ios::binary); std::stringstream s; s << in.rdbuf(); bytes = s.str(); }
        const auto at = bytes.find("motionCrtScan=0");
        if (at != std::string::npos) bytes[at + 14] = '2';
        // 1.65: an app added to Flicker fix by hand, to check it can be removed.
        const auto apps = bytes.find("flickerApps=");
        if (apps != std::string::npos) bytes.insert(apps + 12, "snippingtool.exe");
        // 1.69: a built-in app the user removed from the list stays off it.
        const auto hidden = bytes.find("flickerHidden=");
        if (hidden != std::string::npos) bytes.insert(hidden + 14, "discord.exe");
        // 1.80: a game motion clarity set fixed refresh for is remembered while it isn't running.
        const auto motionFixed = bytes.find("motionFixedApps=");
        if (motionFixed != std::string::npos) bytes.insert(motionFixed + 16, "screamer.exe");
        const auto motionFixedOff = bytes.find("motionFixedOff=");
        if (motionFixedOff != std::string::npos) bytes.insert(motionFixedOff + 15, "screamer.exe");
        // 1.88: settings saved by 1.87's Experimental build, with the pacing key on the overlay's shortcut.
        // Without a chosen update channel (after going back to Stable the switches would stay off).
        if (const auto channel = bytes.find("updateChannel="); channel != std::string::npos) bytes.erase(channel, bytes.find('\n', channel) + 1 - channel);
        if (const auto point = bytes.find("pacingPoint="); point != std::string::npos) bytes[point + 12] = '1';
        fs::create_directories(app / L"Profiles" / L"Apps", ec);
        for (const char* name : {"smooth", "lowlatency"})
            std::ofstream(app / L"Profiles" / L"Apps" / (std::string(name) + ".exe.ini"), std::ios::binary)
                << "exe=" << name << ".exe\nmode=manual\nfps=100\nmethod=flatline\npacing=" << (name[0] == 's' ? "smooth" : "low-latency")
                << "\nmotion=steady-motion\n";   // 2.25: picked while motion clarity's old switch for all games was off.
        bytes += "motionSort=1\nopenGroups=2\nexp.ingamekeys.on=1\nexp.ingamekeys.pacing=Alt+F\nexp.driverpacing.on=1\n";
        std::ofstream(ini, std::ios::binary | std::ios::trunc) << bytes;
    }

    // 1.59: a token file left by an older build is deleted on start.
    fs::create_directories(app / L"Data");
    std::ofstream(app / L"Data" / L"update.ini", std::ios::binary | std::ios::trunc) << "TokenEnc=00ff\n";
    // 1.65: an app set to fixed refresh by an earlier run (its driver backup line) shows checked on the next start.
    std::ofstream(app / L"Data" / L"fixed-refresh-backup.ini", std::ios::binary | std::ios::trunc)
        << "chrome.exe|Google Chrome|0|0|0|0\nchrome.exe:request|Google Chrome|0|0|0|0\n";

    process = Start(exe, L"");
    main = WaitWindow(Pid(process), L"Flatline.Settings", 30000);
    Check(main != nullptr, L"Flatline starts again, with no first-start question");
    Check(!fs::exists(app / L"Data" / L"update.ini"), L"an access token saved by an older build is deleted");
    if (main) {
        Pause(2000);
        Check(!WaitWindow(Pid(process), L"Flatline.Dialog", 200), L"no question on the second start");
        Check(nearDefault(ClientSize(main).cx), L"a dragged size is not kept: opens at the default width (is " + std::to_wstring(ClientSize(main).cx) + L")");
        Shot(main, L"08-second-start");
        Click(main, kIdTabFirst + kGsyncTab, 1200);
        if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 300)) { Press(asked, IDCANCEL); Press(asked, IDOK); }
        HWND chrome = Control(main, kIdFlickerAppFirst + 2), xbox = Control(main, kIdFlickerAppFirst);
        Check(chrome && Text(chrome) == L"Google Chrome" && SendMessageW(chrome, BM_GETCHECK, 0, 0) == BST_CHECKED,
              L"Flicker fix: an app saved by an earlier run shows checked after a restart");
        Check(xbox && SendMessageW(xbox, BM_GETCHECK, 0, 0) == BST_UNCHECKED, L"Flicker fix: an app that was never set stays unchecked");
        HWND added = Control(main, kIdFlickerAppFirst + 3), remove = Control(main, kIdFlickerRemove);
        Check(added && Text(added) == L"Snippingtool", L"Flicker fix: an app added by hand is listed after the common ones");
        Check(!Control(main, kIdFlickerAppFirst + 4) && !Contains(Text(Control(main, kIdFlickerStatus)), L"Discord"), L"Flicker fix: a built-in app that was removed stays off the list");
        Check(remove && IsWindowVisible(remove) && Text(remove) == L"Remove app", L"Flicker fix: Remove app shows when an app was added by hand");
        HWND status = Control(main, kIdFlickerStatus);
        const std::wstring statusText = status ? Text(status) : L"";
        Log(L"  flicker status: " + statusText);
        Check(!Contains(statusText, L"Google Chrome"), L"Flicker fix: the status line doesn't repeat what the switches say");
        Shot(main, L"08b-flicker-fix");
        if (Contains(version, L"Experimental")) MotionGamesRun(process, main, app);
        // 1.88: in-game shortcuts and driver pacing keep what the Experimental build had saved.
        Click(main, kIdTabFirst + kSettingsTab, 1200);
        HWND inGame = Control(main, kIdInGameKeysOn), pacingKey = Control(main, kIdInGameKeyFirst + 3);
        Check(inGame && SendMessageW(inGame, BM_GETCHECK, 0, 0) == BST_CHECKED && pacingKey && Keys(pacingKey) == L"Alt+F", L"Moved to Stable: settings from the Experimental build carry over");
        // Turning the shortcuts on names one that another Flatline shortcut already uses.
        Click(main, kIdInGameKeysOn, 800);
        ClickLater(main, kIdInGameKeysOn);
        HWND clash = WaitWindow(Pid(process), L"Flatline.Dialog", 5000);
        Check(clash && Contains(DialogText(clash), L"Pacing (Alt+F): That's the overlay shortcut"), L"Shortcuts: turning them on names a clash with another Flatline shortcut");
        if (clash) Press(clash, IDOK);
        PostMessageW(main, WM_CLOSE, 0, 0);
        if (HWND asked = WaitWindow(Pid(process), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
    }
    Check(WaitExit(process, 20000), L"Flatline quits again");
    Kill(process);
    CloseHandle(process);
    Check(Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"motionCrtScan=2"), L"CRT Beam's sharper rolling scan is read and saved again");
    Check(Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"motionFixedApps=screamer.exe"),
          L"motion clarity's fixed refresh games are read and saved again (so turning it off can undo them)");
    Check(Contains(ReadFileText(app / L"Profiles" / L"Flatline.ini"), L"motionFixedOff=screamer.exe"),
          L"games turned off in Flicker fix are read and saved again (not set again when they start)");
    fs::remove(app / L"Data" / L"fixed-refresh-backup.ini", ec);   // Made up for the check above: no driver change to undo.

    // --- Check at start, on a test clock -------------------------------------------------------------------------
    // Test switches (src/core/test_switches.h): FLATLINE_TEST_NOW sets the clock, FLATLINE_TEST_BUILDS gives the
    // update information from a folder instead of GitHub, FLATLINE_TEST_OPEN opens Settings > About.
    {
        const fs::path builds = app / L"test-builds";   // Test files count only inside Flatline's folder (1.94).
        fs::create_directories(builds);
        const auto publish = [&](const std::string& v, const std::string& sha = std::string(64, 'a')) {
            for (const bool exp : {false, true}) {
                if (exp && !experimental) continue;
                std::ofstream(builds / (exp ? L"latest-experimental.json" : L"latest.json"), std::ios::binary | std::ios::trunc)
                    << "{\"version\":\"" << v << "\",\"notes\":\"Test build\",\"zip\":\"Flatline-" << v
                    << (exp ? "-experimental" : "") << "-portable.zip\",\"sha256\":\"" << sha << "\"}";
            }
        };
        // Starts Flatline at that time and returns the update button's text on the Overview once the check had time to run (it waits 10 s).
        const auto statusAt = [&](long long now, const std::wstring& expect) {
            SetEnvironmentVariableW(L"FLATLINE_TEST_NOW", std::to_wstring(now).c_str());
            HANDLE proc = Start(exe, L"");
            HWND win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
            std::wstring line;
            if (win) {
                HWND aboutBox = Control(win, kIdAboutText);   // Flatline opens it just after the window shows
                for (int waited = 0; waited < 5000 && !(aboutBox && IsWindowVisible(aboutBox)); waited += 100) { Pause(100); aboutBox = Control(win, kIdAboutText); }
                Check(aboutBox && IsWindowVisible(aboutBox), L"FLATLINE_TEST_OPEN=settings/about opens About");
                for (int waited = 0; waited < 16000 && !Contains(line, expect); waited += 500) {
                    Pause(500);
                    line = Text(Control(win, kIdUpdate));
                }
                PostMessageW(win, WM_CLOSE, 0, 0);
                if (HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
            }
            Check(win && WaitExit(proc, 20000), L"Flatline starts and quits on the test clock");
            Kill(proc);
            CloseHandle(proc);
            Log(L"  update button: " + line);
            return line;
        };
        SetEnvironmentVariableW(L"FLATLINE_TEST_NO_AUTO_CHECK", nullptr);
        SetEnvironmentVariableW(L"FLATLINE_TEST_BUILDS", builds.c_str());
        SetEnvironmentVariableW(L"FLATLINE_TEST_OPEN", L"settings/about");
        const long long day = 24 * 60 * 60, start = 1900000000;
        const fs::path ini = app / L"Profiles" / L"Flatline.ini";

        publish("99.0.1");
        Check(Contains(statusAt(start, L"99.0.1"), L"Update to 99.0.1"), L"Check at start finds a newer build and offers it on the Overview");
        Check(Contains(ReadFileText(ini), L"lastUpdateCheck=" + std::to_wstring(start)), L"Check at start saves when it checked");
        publish("99.0.2");
        Check(!Contains(statusAt(start + 3600, L"99.0.2"), L"99.0.2"), L"Check at start doesn't check again within a day");
        Check(Contains(ReadFileText(ini), L"lastUpdateCheck=" + std::to_wstring(start)), L"the time of the day's check is kept");
        Check(Contains(statusAt(start + day, L"99.0.2"), L"Update to 99.0.2"), L"Check at start checks again after a day");
        Check(!fs::exists(app / L"Data" / L"update"), L"Check at start downloads nothing");

        // 1.92: Check for updates, then Install update; the dialog after it must say `expect`. The test folder has no zip, as
        // when a publish has just replaced it.
        SetEnvironmentVariableW(L"FLATLINE_TEST_NOW", std::to_wstring(start + day + 60).c_str());
        const auto installSays = [&](const std::wstring& expect, const std::wstring& offered, const std::wstring& refused) {
            HANDLE proc = Start(exe, L"");
            HWND win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
            if (win) {
                Pause(1500);
                ClickLater(win, kIdUpdate);
                HWND offer = WaitWindow(Pid(proc), L"Flatline.Dialog", 10000);
                Check(offer && Contains(DialogText(offer), L"99.0.2"), offered);
                if (offer) {
                    Press(offer, 100);   // Install update
                    HWND failed = nullptr;
                    for (int waited = 0; waited < 10000 && (!failed || failed == offer); waited += 250) { Pause(250); failed = WaitWindow(Pid(proc), L"Flatline.Dialog", 250); }
                    const std::wstring why = failed ? DialogText(failed) : std::wstring(), line = Text(Control(win, kIdLimiterStatus));
                    Log(L"  not installed: " + why + L" | " + line);
                    Check(Contains(why, expect) && line == L"Update not installed", refused);
                    if (failed) { Press(failed, IDCANCEL); Press(failed, IDOK); }
                }
                PostMessageW(win, WM_CLOSE, 0, 0);
                if (HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
            }
            Check(win && WaitExit(proc, 20000), L"Flatline quits after an update that wasn't installed");
            Kill(proc);
            CloseHandle(proc);
        };
        std::ofstream(builds / L"limited") << "1";
        installSays(L"again in 5 minutes", L"Check for updates at GitHub's limit still offers the newer build",
                    L"an update whose zip was replaced says when to check again");
        fs::remove(builds / L"limited", ec);
        publish("99.0.2", "");
        installSays(L"no published SHA-256", L"Check for updates offers a build without a checksum", L"an update without a checksum is refused");

        for (const wchar_t* name : {L"FLATLINE_TEST_NOW", L"FLATLINE_TEST_BUILDS", L"FLATLINE_TEST_OPEN"}) SetEnvironmentVariableW(name, nullptr);
        SetEnvironmentVariableW(L"FLATLINE_TEST_NO_AUTO_CHECK", L"1");
        fs::remove_all(builds, ec);
    }

    // --- Send feedback (1.86) ----------------------------------------------------------------------------------
    // FLATLINE_TEST_LINKS writes the address to a file instead of opening the browser.
    {
        const fs::path links = app / L"test-links.txt";
        SetEnvironmentVariableW(L"FLATLINE_TEST_LINKS", links.c_str());
        SetEnvironmentVariableW(L"FLATLINE_TEST_OPEN", L"settings/about");
        HANDLE proc = Start(exe, L"");
        HWND win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        if (win) {
            Pause(1000);
            Click(win, kIdAboutFeedback, 500);   // STN_CLICKED is BN_CLICKED (0), so the usual click works
            PostMessageW(win, WM_CLOSE, 0, 0);
            if (HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
        }
        WaitExit(proc, 20000);
        Kill(proc);
        CloseHandle(proc);
        const std::wstring url = ReadFileText(links);
        fs::remove(links, ec);
        Log(L"  feedback link: " + url.substr(0, 300));
        const std::wstring number = version.substr(0, version.find(L' '));
        Check(Contains(url, L"https://github.com/EeK9X/Flatline/issues/new?body="), L"Send feedback opens a new Flatline issue on GitHub");
        Check(Contains(url, L"Flatline%20" + number + (Contains(version, L"Experimental") ? L"%20%28Experimental%29" : L"%20%28Stable%29")),
              L"the issue names this Flatline version and edition");
        Check(Contains(url, L"%0AWindows"), L"the issue names the Windows version");
        for (const wchar_t* name : {L"FLATLINE_TEST_LINKS", L"FLATLINE_TEST_OPEN"}) SetEnvironmentVariableW(name, nullptr);
    }

    // --- Windows HDR, and the Guide and Source code links (2.11) ----------------------------------------------------
    // FLATLINE_TEST_HDR: a file stands in for the display.
    {
        const fs::path links = app / L"test-links.txt", hdr = app / L"test-hdr.txt", colors = app / L"test-hdr.txt.colors";
        std::ofstream(hdr, std::ios::trunc) << "off";
        std::ofstream(colors, std::ios::trunc) << "1";   // "Automatically manage color for apps" is on.
        SetEnvironmentVariableW(L"FLATLINE_TEST_LINKS", links.c_str());
        SetEnvironmentVariableW(L"FLATLINE_TEST_HDR", hdr.c_str());
        SetEnvironmentVariableW(L"FLATLINE_TEST_OPEN", L"hdr");
        HANDLE proc = Start(exe, L"");
        HWND win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        if (win) {
            Pause(2500);
            HWND box = Control(win, kIdHdrSwitch);
            Check(box && IsWindowVisible(box) && IsWindowEnabled(box) && Text(box) == L"Windows HDR" && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_UNCHECKED,
                  L"HDR: Windows HDR is off, and can be turned on");
            Click(win, kIdHdrSwitch, 1500);
            Check(Contains(ReadFileText(hdr), L"on") && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED, L"HDR: a click turns Windows HDR on");
            Check(ReadFileText(colors) == L"1", L"HDR: turning it on leaves Windows' color management alone");
            Shot(win, L"09-hdr-switch");
            Click(win, kIdHdrSwitch, 2500);
            Check(ReadFileText(colors) == L"101", L"HDR: after HDR goes off, Windows' color management is switched off and on again");
            Check(Contains(ReadFileText(hdr), L"off") && SendMessageW(box, BM_GETCHECK, 0, 0) == BST_UNCHECKED, L"HDR: another click turns it off");
            Click(win, kIdHdrSwitch, 1500);
            HWND guide = Control(win, kIdGuideFirst + 3);
            Check(guide && IsWindowVisible(guide) && Text(guide) == L"Learn more", L"HDR: Make this game HDR has a Learn more link");
            for (int i = 0; i < 4; ++i) Click(win, kIdGuideFirst + i, 300);
            // Links work with the keyboard: Tab reaches them, Enter opens them.
            HWND code = Control(win, kIdAboutSource), update = Control(win, kIdUpdate);
            Check(code && update && (GetWindowLongPtrW(code, GWL_STYLE) & WS_TABSTOP) && (GetWindowLongPtrW(update, GWL_STYLE) & WS_TABSTOP), L"Links: Tab reaches them");
            PostMessageW(code, WM_KEYDOWN, VK_RETURN, 1);
            Pause(300);
            PostMessageW(win, WM_CLOSE, 0, 0);
            if (HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
        }
        Check(win && WaitExit(proc, 20000), L"Flatline quits after the HDR checks");
        Kill(proc);
        CloseHandle(proc);
        Check(Contains(ReadFileText(hdr), L"on"), L"HDR: Windows HDR stays as it was left when Flatline closes");
        const std::wstring opened = ReadFileText(links);
        for (const wchar_t* section : {L"", L"#motion-clarity", L"#displays-that-flash-by-themselves", L"#hdr"})
            Check(Contains(opened, L"https://github.com/EeK9X/Flatline/blob/main/docs/GUIDE.md" + std::wstring(section) + L"\n") ||
                  Contains(opened, L"https://github.com/EeK9X/Flatline/blob/main/docs/GUIDE.md" + std::wstring(section) + L"\r"), L"Guide and Learn more: one opens " + (*section ? std::wstring(section) : std::wstring(L"the whole guide")));
        Check(Contains(opened, L"https://github.com/EeK9X/Flatline\n") || Contains(opened, L"https://github.com/EeK9X/Flatline\r"), L"About: Enter on Source code opens the repository");
        fs::remove(links, ec);
        fs::remove(hdr, ec);
        fs::remove(colors, ec);
        for (const wchar_t* name : {L"FLATLINE_TEST_LINKS", L"FLATLINE_TEST_HDR", L"FLATLINE_TEST_OPEN"}) SetEnvironmentVariableW(name, nullptr);
    }

    {
        const std::wstring saved = ReadFileText(app / L"Profiles" / L"Flatline.ini");
        Check(Contains(saved, L"\ningamekeys.pacing=Alt+F") && !Contains(saved, L"driverpacing") && !Contains(saved, L"exp.ingamekeys"),
              L"Moved to Stable: the settings are saved under their new names");
        // 2.11: the NVIDIA driver pacing check box became the third choice under Pacing. Low latency games had used it.
        Check(Contains(saved, L"pacingPoint=0"), L"Pacing: the app-wide choice is gone, new games start on Auto");
        Check(Contains(ReadFileText(app / L"Profiles" / L"Apps" / L"lowlatency.exe.ini"), L"pacing=nvidia"), L"Pacing: a Low latency game moves to NVIDIA");
        Check(Contains(ReadFileText(app / L"Profiles" / L"Apps" / L"smooth.exe.ini"), L"pacing=smooth"), L"Pacing: a Smooth game stays on Smooth");
    }

    // --- Windows' own DLLs come from System32 only (1.94) --------------------------------------------------------
    const auto close = [&](HANDLE proc, HWND win) {   // Close, and OK if it asks about the tray.
        PostMessageW(win, WM_CLOSE, 0, 0);
        if (HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 1500)) Press(asked, IDOK);
        WaitExit(proc, 20000);
    };
    {
        // Files another program could leave beside Flatline.exe. First one that isn't a DLL for every name in System32:
        // loading one at start would stop Flatline from starting. Then real copies of what Flatline had loaded:
        // a DLL that is loaded later, or whose failure Flatline survives, shows up in its list of modules (1.96).
        wchar_t system[MAX_PATH] = {};
        GetSystemDirectoryW(system, MAX_PATH);
        std::vector<fs::path> planted;
        for (const auto& entry : fs::directory_iterator(system, ec)) {
            if (_wcsicmp(entry.path().extension().c_str(), L".dll") != 0 || fs::exists(app / entry.path().filename(), ec)) continue;
            planted.push_back(app / entry.path().filename());
            std::ofstream(planted.back(), std::ios::binary | std::ios::trunc) << "not a DLL";
        }
        std::vector<fs::path> loaded;
        const auto run = [&](const wchar_t* what) {
            HANDLE proc = Start(exe, L"");
            HWND win = proc ? WaitWindow(Pid(proc), L"Flatline.Settings", 20000) : nullptr;
            Check(win != nullptr, what);
            if (win) {
                for (int tab = 0; tab < kTabCount; ++tab) Click(win, kIdTabFirst + tab, 400);
                loaded = Modules(Pid(proc));
                close(proc, win);
            }
            Kill(proc);
            CloseHandle(proc);
            for (const auto& file : planted) fs::remove(file, ec);
        };
        run(L"Flatline starts with other DLLs named like Windows' in its folder, and ignores them");
        planted.clear();
        for (const auto& module : loaded) {
            const fs::path file = app / module.filename();
            if (_wcsicmp(module.parent_path().c_str(), system) == 0 && fs::copy_file(module, file, ec)) planted.push_back(file);
        }
        Check(planted.size() > 20, L"copies of the DLLs Flatline uses are in its folder (" + std::to_wstring(planted.size()) + L")");
        run(L"Flatline starts with copies of Windows' DLLs in its folder");
        std::wstring own;
        for (const auto& module : loaded)
            if (_wcsicmp(module.parent_path().c_str(), app.c_str()) == 0 && _wcsicmp(module.filename().c_str(), L"Flatline.exe") != 0)
                own += L" " + module.filename().wstring();
        Check(!loaded.empty() && own.empty(), L"and uses Windows' own ones (from its folder:" + own + L")");
    }

    // --- Settings that come back after a restart (2.05) -----------------------------------------------------------
    {
        const fs::path base = app.parent_path() / L"flatline-uitest-settings", folder = base / L"app", copy = base / L"Documents" / L"Flatline Settings";
        const fs::path ini = folder / L"Profiles" / L"Flatline.ini", program = folder / L"Flatline.exe";
        fs::remove_all(base, ec);
        fs::create_directories(folder / L"Profiles", ec);
        fs::create_directories(folder / L"Data", ec);
        fs::create_directories(copy.parent_path(), ec);
        for (const wchar_t* name : {L"Flatline.exe", L"FlatlinePacer.dll", L"Profiles/Flatline.ini"}) fs::copy_file(app / name, folder / name, ec);
        std::ofstream(folder / L"Flatline-portable.ini", std::ios::binary) << "profiles=folder\ncopy=" << copy.string() << "\n";
        {
            // Motion clarity set fixed refresh for this game in the Experimental build, and the Stable build starts next.
            std::ofstream(ini, std::ios::binary | std::ios::app) << "exp.motion.on=1\nmotionFixedApps=screamer.exe\n";
            std::ofstream(folder / L"Data" / L"fixed-refresh-backup.ini", std::ios::binary) << "screamer.exe|Screamer|0|0|0|0\nscreamer.exe:request|Screamer|0|0|0|0\n";
        }
        {   // Ignored apps and Never ignored, as an older Flatline saved them from their text boxes.
            std::ifstream in(ini, std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(in)), {});
            in.close();
            for (const char* key : {"exclusions=", "alwaysGames="})
                if (const auto at = ("\n" + bytes).find(std::string("\n") + key); at != std::string::npos) bytes.erase(at, bytes.find('\n', at) + 1 - at);
            bytes += "exclusions=first.exe, ForzaHorizon6.exe, \xD0\xB8\xD0\xB3\xD1\x80\xD0\xB0.exe\nalwaysGames=one.exe, two.exe\n";
            std::ofstream(ini, std::ios::binary | std::ios::trunc) << bytes;
        }
        HANDLE proc = Start(program, L"");
        HWND win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        if (!Contains(version, L"Experimental")) {
            HWND undone = WaitWindow(Pid(proc), L"Flatline.Dialog", 10000);
            Check(undone && Contains(DialogText(undone), L"Experimental features were turned off"), L"back to Stable: motion clarity is turned off, and Flatline says so");
            if (undone) Press(undone, IDOK);
            Pause(500);
            const auto saved = ReadFileText(ini);
            Check(!Contains(saved, L"exp.motion.on=1"), L"back to Stable: motion clarity stays off");
            // No NVIDIA card here to undo the change on, so the game stays noted for a start that has one.
            Check(Contains(saved, L"motionFixedApps=screamer.exe"), L"back to Stable: a game whose G-SYNC couldn't be put back is still noted");
        }
        fs::remove(folder / L"Data" / L"fixed-refresh-backup.ini", ec);
        {   // 2.25: a click on a row takes the app off the list, and it stays there to be put back.
            Click(win, kIdTabFirst + kSettingsTab, 800);
            Click(win, kIdSectionFirst + kDetectionSection, 800);
            HWND ignored = Control(win, kIdExclusions);
            Check(ListRows(ignored) == std::vector<std::wstring>{L"first.exe, checked", L"ForzaHorizon6.exe, checked", L"\x0438\x0433\x0440\x0430.exe, checked"}, L"Ignored apps: every app has its row");
            Check(ListRows(Control(win, kIdAllow)) == std::vector<std::wstring>{L"one.exe, checked", L"two.exe, checked"}, L"Never ignored: every app has its row");
            Shot(win, L"09-ignored-apps");
            PressRow(ignored, 0, VK_SPACE);
            const auto saved = [&] { return Contains(ReadFileText(ini), L"first.exe"); };
            Check(Row(ignored, 0) == L"first.exe, not checked" && !saved(), L"Ignored apps: unchecking takes an app off, its row stays");
            PressRow(ignored, 0, VK_SPACE);
            Check(Row(ignored, 0) == L"first.exe, checked" && saved(), L"Ignored apps: checking it again puts it back");
        }
        close(proc, win);
        CloseHandle(proc);
        Check(Contains(ReadFileText(copy / L"Flatline.ini"), L"first.exe") && Contains(ReadFileText(copy / L"Flatline.ini"), L"ForzaHorizon6.exe"), L"the lists reach the settings copy whole");
        // A power cut can leave the file empty: it comes back from the copy, which stays as it was.
        std::ofstream(ini, std::ios::binary | std::ios::trunc).close();
        proc = Start(program, L"");
        HWND back = WaitWindow(Pid(proc), L"Flatline.Dialog", 30000);
        Check(back && Contains(DialogText(back), L"your settings came back from the copy"), L"an empty settings file comes back from the copy, and Flatline says so");
        if (back) Press(back, IDOK);
        win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        Click(win, kIdTabFirst + kSettingsTab, 800);
        Click(win, kIdSectionFirst + kDetectionSection, 800);
        Check(ListRows(Control(win, kIdExclusions)).size() == 3 && ListRows(Control(win, kIdAllow)).size() == 2, L"Ignored apps and Never ignored keep every app after a restart");
        close(proc, win);
        CloseHandle(proc);
        // Explorer restarted: the icon next to the clock is gone until Flatline puts it back (2.06).
        // The test takes the icon away itself, then sends what Explorer sends.
        proc = Start(program, L"");
        win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        Pause(1000);
        const auto icon = [&](DWORD action) {
            NOTIFYICONDATAW data{};
            data.cbSize = sizeof(data); data.hWnd = win; data.uID = 1;
            return Shell_NotifyIconW(action, &data) != FALSE;
        };
        if (icon(NIM_MODIFY)) {
            Check(icon(NIM_DELETE) && !icon(NIM_MODIFY), L"the icon next to the clock is gone, as after an Explorer restart");
            SendMessageW(win, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
            Check(icon(NIM_MODIFY), L"and Flatline puts it back when Explorer is there again");
        } else {
            Check(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr, L"Flatline has an icon next to the clock");
        }
        close(proc, win);
        CloseHandle(proc);
        // Started twice (2.06): the open one comes to the front, and the second ends without touching the settings.
        proc = Start(program, L"");
        win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        ShowWindow(win, SW_MINIMIZE);
        HANDLE again = Start(program, L"");
        Check(WaitExit(again, 15000), L"a second start from the same folder ends by itself");
        Kill(again);
        CloseHandle(again);
        Pause(1000);
        Check(IsWindow(win) && !IsIconic(win), L"and brings the open Flatline back");
        again = Start(program, L"--startup");
        Check(WaitExit(again, 15000), L"Start with Windows opens no second Flatline either");
        Kill(again);
        CloseHandle(again);
        // Windows shuts down while a slider is being dragged: it is saved before Windows ends Flatline (2.06).
        HWND margin = Control(win, kIdMarginSlider);
        SendMessageW(margin, TBM_SETPOS, TRUE, 10);
        SendMessageW(GetParent(margin), WM_HSCROLL, MAKEWPARAM(TB_THUMBTRACK, 10), reinterpret_cast<LPARAM>(margin));
        SendMessageW(win, WM_ENDSESSION, FALSE, 0);
        Check(!Contains(ReadFileText(ini), L"overlayMargin=10"), L"a canceled shutdown saves nothing early");
        SendMessageW(win, WM_ENDSESSION, TRUE, 0);
        Check(Contains(ReadFileText(ini), L"overlayMargin=10"), L"Windows shutting down saves the last change");
        Kill(proc);
        CloseHandle(proc);
        // Start fresh, then keep a copy where the earlier settings are: they are set aside, not written over.
        if (!fs::exists(copyFolder)) {
            fs::create_directories(copyFolder, ec);
            std::ofstream(copyFolder / L"Flatline.ini", std::ios::binary) << "exclusions=earlier.exe\n";
            fs::remove_all(folder / L"Profiles", ec);
            fs::remove(folder / L"Flatline-portable.ini", ec);
            proc = Start(program, L"");
            HWND offer = WaitWindow(Pid(proc), L"Flatline.Dialog", 30000);
            Check(offer && Contains(DialogText(offer), L"Start fresh leaves them there"), L"earlier settings are offered first");
            if (offer) Press(offer, IDNO);
            Pause(1000);
            if (HWND where = WaitWindow(Pid(proc), L"Flatline.Dialog", 10000)) { Press(where, 101); Press(where, IDOK); }
            Pause(1000);
            if (HWND limiter = WaitWindow(Pid(proc), L"Flatline.Dialog", 10000)) Press(limiter, IDOK);
            win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
            Click(win, kIdCloseToTray, 600);
            close(proc, win);
            CloseHandle(proc);
            Check(Contains(ReadFileText(copyFolder / L"Earlier settings" / L"Flatline.ini"), L"exclusions=earlier.exe"), L"Start fresh, then keep a copy: the earlier settings are still there");
            Check(Contains(ReadFileText(copyFolder / L"Flatline.ini"), L"corner=") && !Contains(ReadFileText(copyFolder / L"Flatline.ini"), L"earlier.exe"), L"and the copy has the new ones");
            fs::remove_all(copyFolder, ec);
        }
        fs::remove_all(base, ec);
    }

    // --- Start with Windows, and the move to Program Files (1.94) --------------------------------------------------
    wchar_t* programFiles = nullptr;
    fs::path moved;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programFiles))) moved = fs::path(programFiles) / L"Flatline Portable";
    CoTaskMemFree(programFiles);
    const bool canMove = !moved.empty() && !fs::exists(moved) && StartupTask().empty();
    Check(canMove, L"this PC has no Flatline in Program Files and no Flatline startup task (this test makes and removes both)");
    if (canMove) {
        const fs::path saved = g_out / L"app-saved";
        fs::copy(app, saved, fs::copy_options::recursive, ec);
        const fs::path report = L"Reports\\flatline-report-uitest.txt";
        fs::create_directories(app / L"Reports", ec);
        std::ofstream(app / report, std::ios::binary) << "kept";
        SetEnvironmentVariableW(L"FLATLINE_TEST_OPEN", L"settings/general");
        HANDLE proc = Start(exe, L"");
        HWND win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        const auto ask = [&](int answer) {
            ClickLater(win, kIdStartWithWindows);
            HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 5000);
            const std::wstring text = asked ? DialogText(asked) : L"";
            if (asked && answer == IDCANCEL) Pause(700), Shot(asked, L"11-move-to-program-files");
            if (asked) Press(asked, answer);
            Pause(1500);
            return text;
        };
        if (win) {
            Pause(1500);
            const std::wstring text = ask(IDCANCEL);
            Log(L"  dialog: " + text.substr(0, 700));
            Check(Contains(text, L"Move Flatline to Program Files?") && Contains(text, L"[100] ") && Contains(text, L"[101] ") && Contains(text, moved.wstring()),
                  L"Start with Windows offers to move Flatline to Program Files first");
            Check(StartupTask().empty() && !fs::exists(moved), L"Cancel leaves Start with Windows off and moves nothing");
            ask(101);
            Check(Contains(StartupTask(), exe.wstring()) && !fs::exists(moved), L"turned on without moving: the task starts this copy");
            // Turned on before 1.94: no answer is saved yet, so the offer shows once when the window opens.
            const fs::path settings = app / L"Profiles" / L"Flatline.ini";
            const auto reopen = [&] {
                proc = Start(exe, L"");
                win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
                HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 3000);
                const std::wstring offer = asked ? DialogText(asked) : L"";
                if (asked) Press(asked, 101);
                Pause(1000);
                return offer;
            };
            const auto quit = [&] { close(proc, win); Kill(proc); CloseHandle(proc); };
            quit();
            {
                std::ifstream in(settings, std::ios::binary);
                std::string iniText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                in.close();
                const size_t at = iniText.find("startupMoveAsked=1");
                Check(at != std::string::npos, L"the answer is saved");
                if (at != std::string::npos) std::ofstream(settings, std::ios::binary | std::ios::trunc) << iniText.erase(at, 18);
            }
            Check(Contains(reopen(), L"[101] Leave it here"), L"Start with Windows on from before: the move is offered when the window opens");
            quit();
            Check(reopen().empty(), L"and only once");
            Check(!StartupTask().empty(), L"leaving it there keeps Start with Windows on");
            ClickLater(win, kIdStartWithWindows);
            Pause(1500);
            Check(StartupTask().empty(), L"turning Start with Windows off asks nothing and removes the task");
            ask(100);
            Check(WaitExit(proc, 20000), L"moving closes the old copy");
        }
        Kill(proc);
        CloseHandle(proc);
        SetEnvironmentVariableW(L"FLATLINE_TEST_OPEN", nullptr);
        const fs::path movedExe = moved / L"Flatline.exe";
        HWND newWin = WaitFlatline(movedExe, 30000);
        Check(newWin != nullptr, L"Flatline starts again from Program Files");
        Pause(3000);
        Check(Contains(StartupTask(), movedExe.wstring()), L"the task starts the copy in Program Files");
        Check(ReadFileText(moved / report) == L"kept" && fs::exists(moved / L"Profiles" / L"Flatline.ini") && fs::exists(moved / L"Flatline-portable.ini"),
              L"settings and reports moved along");
        for (int waited = 0; waited < 30000 && fs::exists(app); waited += 500) Sleep(500);
        Check(!fs::exists(app), L"nothing is left in the old folder");
        if (newWin) {
            DWORD pid = 0;
            GetWindowThreadProcessId(newWin, &pid);
            HANDLE now = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            Check(!WaitWindow(pid, L"Flatline.Dialog", 1000), L"the moved copy asks nothing");
            close(now, newWin);
            Kill(now);
            CloseHandle(now);
        }
        // Another copy, unzipped somewhere else, doesn't take the task over.
        fs::remove_all(app, ec);
        fs::copy(saved, app, fs::copy_options::recursive, ec);
        proc = Start(exe, L"");
        win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        Pause(1500);
        Check(win && Contains(StartupTask(), movedExe.wstring()), L"another copy leaves the task with the one in Program Files");
        if (win) close(proc, win);
        Kill(proc);
        CloseHandle(proc);
        // Uninstall the copy in Program Files: everything it made goes.
        proc = Start(movedExe, L"--uninstall");
        for (int i = 0; i < 4 && WaitForSingleObject(proc, 0) == WAIT_TIMEOUT; ++i) {
            HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 10000);
            if (!asked) break;
            const std::wstring text = DialogText(asked);
            if (i == 0) Check(Contains(text, L"The Start with Windows task"), L"uninstall lists the startup task");
            Press(asked, i == 0 ? 201 : IDOK);
            Pause(500);
        }
        WaitExit(proc, 20000);
        Kill(proc);
        CloseHandle(proc);
        for (int waited = 0; waited < 20000 && fs::exists(moved); waited += 500) Sleep(500);
        Check(!fs::exists(moved) && StartupTask().empty(), L"uninstall removes the copy in Program Files and the task");
        fs::remove_all(saved, ec);
    }

    // --- Uninstall in a folder with other files (2.04) ------------------------------------------------------------
    // Flatline unzipped into a folder already in use, with the settings copy in one too: only Flatline's files go. The copy
    // is as 2.03 left it, loose in the picked folder, so its move into a folder of its own is covered as well.
    for (const int choice : {200, 201}) {
        const std::wstring how = choice == 200 ? L"keep my settings" : L"delete everything";
        const fs::path used = app.parent_path() / L"flatline-uitest-used", busy = used / L"Downloads", picked = used / L"Documents";
        fs::remove_all(used, ec);
        fs::create_directories(busy / L"Profiles", ec);
        for (const wchar_t* name : {L"Flatline.exe", L"FlatlinePacer.dll", L"Profiles/Flatline.ini"}) fs::copy_file(app / name, busy / name, ec);
        const auto put = [](const fs::path& file, const char* text) {
            fs::create_directories(file.parent_path());
            std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        };
        const std::vector<fs::path> others = {busy / L"notes.txt.old", busy / L"Data" / L"thesis.docx", busy / L"Data" / L"Verify" / L"scan.csv", busy / L"Profiles" / L"essay.txt",
            busy / L"Profiles" / L"Apps" / L"other.ini", busy / L"Reports" / L"tax.pdf", picked / L"essay.txt", picked / L"Apps" / L"other.ini"};
        for (const auto& file : others) put(file, "mine");
        put(picked / L"Flatline.ini", "shortcutDefaults=1\n");
        put(busy / L"Data" / L"sessions.csv", "x");
        const fs::path needed = busy / L"Data" / L"fixed-refresh-backup.ini";   // No NVIDIA card here, so it can't be put back.
        put(needed, "chrome.exe|Google Chrome|0|0|0|0\n");
        put(busy / L"Flatline.exe.old", "x");
        put(busy / L"Flatline-portable.ini", ("profiles=folder\ncopy=" + picked.string() + "\n").c_str());
        HANDLE proc = Start(busy / L"Flatline.exe", L"");
        HWND win = WaitWindow(Pid(proc), L"Flatline.Settings", 30000);
        Check(win != nullptr, L"used folder: Flatline starts");
        Pause(3000);
        Check(fs::exists(busy / L"notes.txt.old") && !fs::exists(busy / L"Flatline.exe.old"), L"used folder: a start clears only Flatline's own .old files");
        Kill(proc);
        CloseHandle(proc);
        proc = Start(busy / L"Flatline.exe", L"--uninstall");
        bool told = false;
        for (int i = 0; i < 4 && WaitForSingleObject(proc, 0) == WAIT_TIMEOUT; ++i) {
            HWND asked = WaitWindow(Pid(proc), L"Flatline.Dialog", 15000);
            if (!asked) break;
            const std::wstring said = DialogText(asked);
            told |= Contains(said, L"It needs what is left in ") && Contains(said, L"\\Data, so don't delete that") && !Contains(said, L"delete anything left");
            Press(asked, i == 0 ? choice : IDOK);
            Pause(500);
        }
        Check(WaitExit(proc, 20000), how + L": the uninstaller finishes in a used folder");
        Kill(proc);
        CloseHandle(proc);
        for (int waited = 0; waited < 20000 && fs::exists(busy / L"Flatline.exe"); waited += 500) Sleep(500);
        Pause(2000);
        Check(told, how + L": uninstall says where the old driver values are");
        Check(Contains(ReadFileText(needed), L"chrome.exe"), how + L": a driver backup that couldn't be put back stays (2.06)");
        std::wstring lost, left;
        for (const auto& file : others) if (ReadFileText(file) != L"mine") lost += L" " + file.lexically_relative(used).wstring();
        Check(lost.empty(), how + L": the other files in the folder are untouched" + lost);
        for (const auto& entry : fs::recursive_directory_iterator(used, ec)) {
            const bool copy = choice == 200 && entry.path().wstring().find(L"Flatline Settings") != std::wstring::npos;
            if (entry.is_regular_file(ec) && !copy && entry.path() != needed && std::find(others.begin(), others.end(), entry.path()) == others.end()) left += L" " + entry.path().lexically_relative(used).wstring();
        }
        Check(left.empty(), how + L": nothing of Flatline's is left there" + left);
        Check(fs::exists(picked / L"Flatline Settings" / L"Flatline.ini") == (choice == 200), how + L": the settings copy is in its own folder, or gone");
        fs::remove_all(used, ec);
    }

    // --- Uninstall: Cancel -----------------------------------------------------------------------------------
    // 1.88: a present method change made up here (no NVIDIA card on the test machine) is on the list of what is put back.
    std::ofstream(app / L"Data" / L"present-method-backup.ini", std::ios::binary | std::ios::trunc) << "global|Base Profile|0|0|0|0\n";
    process = Start(exe, L"--uninstall");
    dialog = WaitWindow(Pid(process), L"Flatline.Dialog", 30000);
    Check(dialog != nullptr, L"Flatline.exe --uninstall asks first");
    if (dialog) {
        Shot(dialog, L"09-uninstall");
        const std::wstring text = DialogText(dialog);
        Log(L"  dialog: " + text.substr(0, 300));
        Check(Contains(text, L"Uninstall Flatline?"), L"uninstall question");
        Check(Contains(text, L"present method (put back as before)") && !Contains(text, L"Experimental changes"), L"uninstall lists the present method, and only what changed");
        Check(Contains(text, L"[200] Uninstall and keep my settings") && Contains(text, L"[201] Uninstall and delete everything")
              && Contains(text, L"[2] Cancel"), L"keep, delete everything and Cancel are offered");
        Press(dialog, IDCANCEL);
    }
    DWORD code = 0;
    Check(WaitExit(process, 20000, &code), L"Cancel closes the uninstaller");
    Kill(process);
    CloseHandle(process);
    Pause(2000);
    Check(fs::exists(exe) && fs::exists(app / L"Flatline-portable.ini"), L"Cancel removes nothing");
    fs::remove(app / L"Data" / L"present-method-backup.ini", ec);

    // --- Uninstall and delete everything ------------------------------------------------------------------------
    const int consoleBaseline = VisibleConsoleWindows();
    int consolePeak = consoleBaseline;
    process = Start(exe, L"--uninstall");
    dialog = WaitWindow(Pid(process), L"Flatline.Dialog", 30000);
    if (dialog) Press(dialog, 201);
    // Per-game caps question (none here) or the summary.
    for (int i = 0; i < 3; ++i) {
        HWND next = WaitWindow(Pid(process), L"Flatline.Dialog", 10000);
        if (!next) break;
        const std::wstring text = DialogText(next);
        Shot(next, L"10-uninstall-step-" + std::to_wstring(i));
        Log(L"  dialog: " + text.substr(0, 300));
        if (Contains(text, L"Flatline is uninstalled")) {
            Check(Contains(text, L"Your settings and saved reports were deleted."), L"the summary says the settings were deleted");
            Press(next, IDOK);
            break;
        }
        Press(next, IDOK);
    }
    Check(WaitExit(process, 30000), L"the uninstaller finishes");
    Kill(process);
    CloseHandle(process);
    // The folder is removed by a short script once Flatline has closed. Watch for a console window from the
    // uninstall click until the exe is gone plus 2 s (at most 30 s).
    for (int waited = 0, after = 0; waited < 30000 && after < 2000; waited += 50) {
        consolePeak = (std::max)(consolePeak, VisibleConsoleWindows());
        if (!fs::exists(exe)) after += 50;
        Sleep(50);
    }
    Pause(2000);
    Check(consolePeak == consoleBaseline, L"uninstall shows no console window");
    Check(!fs::exists(app / L"Profiles" / L"Flatline.ini"), L"delete everything: the settings are gone");
    Check(!fs::exists(app / L"Data"), L"delete everything: the Data folder is gone");
    Check(!fs::exists(exe), L"delete everything: Flatline.exe is gone");
    Check(copyExisted || !fs::exists(copyFolder), L"nothing is left outside the folder");

    Log(std::to_wstring(g_passed) + L" passed, " + std::to_wstring(g_failed) + L" failed");
    return g_failed;
}
