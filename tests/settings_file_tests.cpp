// 2.05: Flatline.ini is never left half-written, and its lists and letters survive a restart (core/settings_file.h).
#include "check.h"

#include "core/game_filter.h"
#include "core/own_files.h"
#include "core/settings_file.h"
#include "core/text.h"

#include <fstream>

#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#endif

using namespace spikebuster::core;
namespace fs = std::filesystem;

namespace {

std::string Read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Folder {
    fs::path at;
    explicit Folder(const char* name) : at(fs::temp_directory_path() / (std::string("flatline-settings-") + name)) { fs::remove_all(at); fs::create_directories(at); }
    ~Folder() { std::error_code ec; fs::remove_all(at, ec); }
};

#ifndef _WIN32
// Every file ends after `bytes` while this lives, as on a disk that runs full.
struct FullDisk {
    rlimit before{};
    explicit FullDisk(rlim_t bytes) {
        std::signal(SIGXFSZ, SIG_IGN);
        getrlimit(RLIMIT_FSIZE, &before);
        rlimit now = before;
        now.rlim_cur = bytes;
        setrlimit(RLIMIT_FSIZE, &now);
    }
    ~FullDisk() { setrlimit(RLIMIT_FSIZE, &before); }
};
#endif

} // namespace

TEST(SettingsAreReplacedOnlyByAWholeFile) {
    Folder t("whole");
    const auto ini = t.at / "Profiles" / "Flatline.ini";
    CHECK(WriteWholeFile(ini, "corner=1\n"));
    CHECK(WriteWholeFile(ini, "corner=2\n"));
    CHECK(Read(ini) == "corner=2\n");
    CHECK(!fs::exists(t.at / "Profiles" / "Flatline.ini.tmp"));
#ifndef _WIN32
    const std::string longer(5000, 'x');
    fs::create_directories(t.at / "new");
    std::ofstream(t.at / "new" / "Flatline.ini", std::ios::binary) << longer;
    bool wrote = true, copied = true;
    {
        FullDisk full(1000);
        wrote = WriteWholeFile(ini, longer);
        copied = CopySettings(t.at / "new", t.at / "Profiles");
    }
    CHECK(!wrote && !copied);
    CHECK(Read(ini) == "corner=2\n");
    CHECK(!fs::exists(t.at / "Profiles" / "Flatline.ini.tmp"));
#endif
}

TEST(SettingsKeepEveryLetter) {
    const std::wstring text = L"reportFolder=D:\\Caf\u00E9\\\u0418\u0433\u0440\u044B\\\u6E38\u620F\nexclusions=\u0438\u0433\u0440\u0430.exe\n";
    CHECK(SettingsText(SettingsBytes(text)) == text);
    CHECK(SettingsBytes(L"\u00E9\u20AC") == "\xC3\xA9\xE2\x82\xAC");
    const std::string emoji = "a=\xF0\x9F\x8E\xAE\n";
    CHECK(SettingsBytes(SettingsText(emoji)) == emoji);
    // Up to 2.04: one byte per letter.
    CHECK(SettingsText("reportFolder=D:\\Caf\xE9\nhotkey=Alt+F\n") == L"reportFolder=D:\\Caf\u00E9\nhotkey=Alt+F\n");
    CHECK(SettingsText("\xC3") == L"\u00C3" && SettingsText("").empty());
}

TEST(GameListsKeepEveryLine) {
    const std::wstring typed = L"ForzaHorizon6.exe\r\nOther.exe\r\n\r\n third.exe, fourth.exe";
    const std::wstring line = OneLineList(typed);
    CHECK(line == L"ForzaHorizon6.exe, Other.exe, third.exe, fourth.exe");
    CHECK(SplitList(line) == SplitList(typed));
    CHECK(OneLineList(line) == line && OneLineList(L"\r\n , ").empty());
    CHECK(ClassifyApp(L"D:\\Games\\Third.exe", L"C:\\Windows", SplitList(line), {}) == AppVerdict::UserBlocked);
    // A file 2.04 saved right after the lists were typed still holds every app.
    CHECK(RejoinLists(L"theme=1\r\nexclusions=a.exe\r\r\nb.exe\r\r\nc.exe\r\nalwaysGames=d.exe\r\r\ne.exe\r\nflickerApps=\r\nstray\r\nhotkey=Alt+F\r\n") ==
          L"theme=1\nexclusions=a.exe, b.exe, c.exe\nalwaysGames=d.exe, e.exe\nflickerApps=\nstray\nhotkey=Alt+F\n");
    CHECK(RejoinLists(L"exclusions=\nalwaysGames=x.exe") == L"exclusions=\nalwaysGames=x.exe\n");
}
