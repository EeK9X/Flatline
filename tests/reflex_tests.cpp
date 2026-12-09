#include "check.h"

#include "core/reflex.h"

#include <string>

using namespace spikebuster::core;

namespace {
std::vector<uint8_t> Bytes(const std::string& text) { return std::vector<uint8_t>(text.begin(), text.end()); }
}

TEST(ReflexDllsAreRecognizedByNameInAnyCase) {
    CHECK(ReflexSignFromModule(L"C:\\Games\\X\\SL.Reflex.dll") == ReflexSign::Streamline);
    CHECK(ReflexSignFromModule(L"sl.pcl.dll") == ReflexSign::Streamline);
    CHECK(ReflexSignFromModule(L"D:\\Games\\Y\\NvLowLatencyVk.dll") == ReflexSign::VulkanLayer);
    CHECK(ReflexSignFromModule(L"nvngx_dlssg.dll") == ReflexSign::FrameGeneration);
    CHECK(ReflexSignFromModule(L"NVUnityPlugin.dll") == ReflexSign::UnityPlugin);
    CHECK(ReflexSignFromModule(L"nvngx_dlss.dll") == ReflexSign::None);   // Super Resolution alone says nothing.
    CHECK(ReflexSignFromModule(L"C:\\Windows\\System32\\nvapi64.dll") == ReflexSign::None);   // Every NVIDIA game may load it.
    CHECK(ReflexSignFromModules({L"d3d12.dll", L"xinput1_4.dll", L"sl.reflex.dll"}) == ReflexSign::Streamline);
    CHECK(ReflexSignFromModules({L"d3d11.dll"}) == ReflexSign::None);
}

TEST(ReflexStatsIsFoundInFileBytes) {
    auto a = Bytes(std::string(5000, 'x') + "PCLStatsEvent" + std::string(100, '\0'));
    CHECK(ContainsReflexStats(a.data(), a.size()));
    auto b = Bytes("....ReflexStatsTraceLoggingProvider....");
    CHECK(ContainsReflexStats(b.data(), b.size()));
    const std::string guid("\x06\x6F\x21\x0D\xA6\x82\x49\x4D\xBC\x4F\x8F\x38\xAE\x56\xEF\xAB", 16);
    auto c = Bytes(std::string(64, '\0') + guid + std::string(64, '\0'));
    CHECK(ContainsReflexStats(c.data(), c.size()));
    auto d = Bytes(std::string(10000, 'a') + "PCLStats Event");   // Not the event name.
    CHECK(!ContainsReflexStats(d.data(), d.size()));
    CHECK(!ContainsReflexStats(nullptr, 0));
}

TEST(GameInstallFolderSkipsUnrealBinaries) {
    CHECK(GameInstallFolder(L"C:\\Games\\Cool Game\\Cool.exe") == L"c:\\games\\cool game\\");
    CHECK(GameInstallFolder(L"D:\\SteamLibrary\\steamapps\\common\\Big\\Project\\Binaries\\Win64\\Project-Win64-Shipping.exe") ==
          L"d:\\steamlibrary\\steamapps\\common\\big\\");
    CHECK(GameInstallFolder(L"E:\\G\\bin\\x64\\game.exe") == L"e:\\g\\");
    CHECK(GameInstallFolder(L"game.exe").empty());
}

TEST(OnlyTheGamesOwnDllsAreRead) {
    const std::wstring game = L"d:\\games\\big\\", windows = L"c:\\windows\\";
    CHECK(IsGameOwnModule(L"D:\\Games\\Big\\Engine\\Plugins\\x.dll", game, windows));
    CHECK(!IsGameOwnModule(L"C:\\Windows\\System32\\d3d12.dll", game, windows));
    CHECK(!IsGameOwnModule(L"C:\\Program Files\\RivaTuner\\RTSSHooks64.dll", game, windows));
    CHECK(!IsGameOwnModule(L"C:\\x.dll", L"c:\\", windows));   // A drive root is no install folder.
}

TEST(ReflexStateCombinesSigns) {
    ReflexState s;
    CHECK(s.Support() == ReflexSupport::Unknown);
    s.filesRead = true;
    CHECK(s.Support() == ReflexSupport::No);
    CHECK(s.Sign() == ReflexSign::None);
    s.markers = true;   // Encrypted files, but the game sends markers.
    CHECK(s.Support() == ReflexSupport::Yes);
    CHECK(s.Sign() == ReflexSign::Markers);
    ReflexState t;
    t.moduleSign = ReflexSign::FrameGeneration;
    CHECK(t.Support() == ReflexSupport::Yes);
    CHECK(std::wstring(ReflexSignText(t.Sign())) == L"DLSS Frame Generation (needs Reflex)");
}
