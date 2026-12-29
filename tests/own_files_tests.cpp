// 2.04: Flatline copies and deletes only its own files, whatever else is in the folder (core/own_files.h).
#include "check.h"

#include "core/limiter_store.h"
#include "core/own_files.h"

#include <algorithm>
#include <fstream>

using namespace spikebuster::core;
namespace fs = std::filesystem;

namespace {

void Put(const fs::path& file, const std::string& text = "mine") {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string Read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::string GameProfile(const std::wstring& exe) {
    const auto text = WriteAppProfile(exe, GameRule{});
    std::string plain;
    for (const wchar_t c : text) plain += static_cast<char>(c);   // The names in these tests are plain ASCII.
    return plain;
}

// A folder of its own for one test, gone afterwards.
struct Folder {
    fs::path at;
    explicit Folder(const char* name) : at(fs::temp_directory_path() / (std::string("flatline-own-files-") + name)) { fs::remove_all(at); fs::create_directories(at); }
    ~Folder() { std::error_code ec; fs::remove_all(at, ec); }
};

} // namespace

TEST(OnlySetAsideProgramFilesAreOldCopies) {
    CHECK(IsOldProgramFile(L"Flatline.exe.old"));
    CHECK(IsOldProgramFile(L"flatlinepacer.DLL.old3"));
    CHECK(!IsOldProgramFile(L"notes.txt.old"));   // Deleted at every start up to 2.03.
    CHECK(!IsOldProgramFile(L"Flatline.exe.old0"));
    CHECK(!IsOldProgramFile(L"Flatline.exe.old12"));
    CHECK(!IsOldProgramFile(L"Flatline.exe.older"));
    CHECK(!IsOldProgramFile(L"Flatline.exe"));
    CHECK(!IsOldProgramFile(L".old"));
}

TEST(SettingsCopyLeavesOtherFilesAlone) {
    Folder t("copy");
    const auto profiles = t.at / "Profiles", picked = t.at / "Picked";
    Put(profiles / "Flatline.ini", "new");
    Put(profiles / "Apps" / "game.exe.ini", GameProfile(L"game.exe"));
    Put(profiles / "essay.txt", "old text");
    Put(picked / "Flatline.ini", "old");
    Put(picked / "essay.txt", "new text");
    Put(picked / "Apps" / "other.ini", "[other program]\nexe=1\n");
    CHECK(CopySettings(profiles, picked));
    CHECK(Read(picked / "Flatline.ini") == "new");
    CHECK(fs::exists(picked / "Apps" / "game.exe.ini"));
    CHECK(Read(picked / "essay.txt") == "new text");   // Overwritten with the old text up to 2.03.
    // And back: restoring from a folder with personal files brings in the settings only.
    Put(picked / "photo.jpg");
    CHECK(CopySettings(picked, t.at / "Restored"));
    CHECK(!fs::exists(t.at / "Restored" / "photo.jpg"));
    CHECK(!fs::exists(t.at / "Restored" / "Apps" / "other.ini"));
    CHECK(fs::exists(t.at / "Restored" / "Apps" / "game.exe.ini"));
    // Delete everything.
    RemoveFiles(picked, SettingsFiles(picked));
    CHECK(!fs::exists(picked / "Flatline.ini"));
    CHECK(!fs::exists(picked / "Apps" / "game.exe.ini"));
    CHECK(fs::exists(picked / "Apps" / "other.ini"));
    CHECK(fs::exists(picked / "essay.txt") && fs::exists(picked / "photo.jpg"));
}

TEST(MovingAnOlderCopyKeepsTheNewerFiles) {
    Folder t("missing");
    Put(t.at / "Flatline.ini", "old");
    Put(t.at / "Apps" / "game.exe.ini", GameProfile(L"game.exe"));
    Put(t.at / "Flatline Settings" / "Flatline.ini", "new");
    CHECK(AddMissingSettings(t.at, t.at / "Flatline Settings"));
    CHECK(Read(t.at / "Flatline Settings" / "Flatline.ini") == "new");
    CHECK(fs::exists(t.at / "Flatline Settings" / "Apps" / "game.exe.ini"));
}

TEST(AnEmptySettingsFileComesBackFromTheCopy) {   // 2.05
    Folder t("recover");
    const auto profiles = t.at / "Profiles", copy = t.at / "Copy";
    const auto game = fs::path("Apps") / "game.exe.ini", other = fs::path("Apps") / "other.exe.ini";
    Put(copy / "Flatline.ini", "corner=1\n");
    Put(copy / game, GameProfile(L"game.exe"));
    Put(copy / other, GameProfile(L"other.exe"));
    for (const std::string& damaged : {std::string(), std::string(400, '\0')}) {
        Put(profiles / "Flatline.ini", damaged);
        CHECK(!CopySettings(profiles, copy));   // An empty file never replaces the copy.
        CHECK(Read(copy / "Flatline.ini") == "corner=1\n");
        CHECK(RecoverSettings(profiles, copy));
        CHECK(Read(profiles / "Flatline.ini") == "corner=1\n" && fs::exists(profiles / game));
    }
    // Good settings stay, and only a damaged game profile comes back: a missing one may have been deleted.
    Put(profiles / "Flatline.ini", "corner=2\n");
    Put(profiles / game, "");
    fs::remove(profiles / other);
    CHECK(!RecoverSettings(profiles, copy));
    CHECK(Read(profiles / "Flatline.ini") == "corner=2\n");
    CHECK(Read(profiles / game) == GameProfile(L"game.exe") && !fs::exists(profiles / other));
    // Nothing usable in the copy, or no copy.
    fs::remove(profiles / "Flatline.ini");
    Put(copy / "Flatline.ini", "");
    CHECK(!RecoverSettings(profiles, copy) && !RecoverSettings(profiles, {}));
    CHECK(!fs::exists(profiles / "Flatline.ini"));
}

TEST(EarlierSettingsAreSetAsideNotWrittenOver) {   // 2.05: Start fresh, then Keep a copy.
    Folder t("aside");
    const auto game = fs::path("Apps") / "game.exe.ini";
    for (const char* text : {"first", "second"}) {
        Put(t.at / "Flatline.ini", text);
        Put(t.at / game, GameProfile(L"game.exe"));
        CHECK(SetAsideSettings(t.at));
        CHECK(SettingsFiles(t.at).empty());
    }
    CHECK(Read(t.at / "Earlier settings" / "Flatline.ini") == "first" && fs::exists(t.at / "Earlier settings" / game));
    CHECK(Read(t.at / "Earlier settings 2" / "Flatline.ini") == "second");
    // Delete everything takes them along, and nothing else.
    Put(t.at / "Flatline.ini", "third");
    Put(t.at / "Earlier settings" / "essay.txt");
    RemoveSettingsCopy(t.at);
    CHECK(!fs::exists(t.at / "Flatline.ini") && !fs::exists(t.at / "Earlier settings" / "Flatline.ini") && !fs::exists(t.at / "Earlier settings 2"));
    CHECK(fs::exists(t.at / "Earlier settings" / "essay.txt"));
}

TEST(SettingAsideMovesEverythingOrNothing) {   // 2.05
    Folder t("aside-link");
    const auto game = fs::path("Apps") / "game.exe.ini", copy = t.at / "Copy";
    Put(copy / "Flatline.ini");
    Put(t.at / "elsewhere" / "game.exe.ini", GameProfile(L"game.exe"));
    std::error_code ec;
    fs::create_directory_symlink(t.at / "elsewhere", copy / "Apps", ec);
    if (ec) return;   // Windows without developer mode can't make links.
    CHECK(!SetAsideSettings(copy));
    CHECK(Read(copy / "Flatline.ini") == "mine" && fs::exists(t.at / "elsewhere" / "game.exe.ini"));
    CHECK(!fs::exists(copy / "Earlier settings"));
}

TEST(SettingsCopyGoesInAFolderOfItsOwn) {
    CHECK(SettingsCopyIn(fs::path(L"Docs")) == fs::path(L"Docs") / L"Flatline Settings");
    CHECK(SettingsCopyIn(fs::path(L"Docs") / L"flatline settings") == fs::path(L"Docs") / L"flatline settings");
    CHECK(SettingsCopyIn({}).empty());
}

TEST(DataFolderKeepsOtherFiles) {
    Folder t("data");
    const auto data = t.at / "Data";
    const std::vector<fs::path> own = {"sessions.csv", "driver-backup.ini", "gsync-backup.ini.tmp", "limiter.ini.migrated", "update.ini",
        fs::path("Verify") / "presentmon-game.exe-1.csv", fs::path("Verify") / "presentmon-game.exe-1.txt", fs::path("update") / "swapped.txt",
        fs::path("update") / "Flatline-2.03.453-portable.zip", fs::path("update") / "new" / "Flatline.exe", fs::path("settings.pre-update") / "Flatline.ini"};
    const std::vector<fs::path> others = {"thesis.docx", fs::path("Verify") / "scan.csv", fs::path("update") / "driver.zip", fs::path("photos") / "a.jpg"};
    for (const auto& file : own) Put(data / file);
    for (const auto& file : others) Put(data / file);
    RemoveData(data);
    for (const auto& file : own) CHECK(!fs::exists(data / file));
    for (const auto& file : others) CHECK(fs::exists(data / file));
    CHECK(!fs::exists(data / "settings.pre-update"));
}

TEST(OwnFoldersGoWhenNothingElseIsInThem) {
    Folder t("empty");
    Put(t.at / "Data" / "sessions.csv");
    Put(t.at / "Data" / "update" / "new" / "Flatline.exe");
    fs::create_directories(t.at / "Data" / "Verify");
    RemoveData(t.at / "Data");
    CHECK(!fs::exists(t.at / "Data"));
    Put(t.at / "Profiles" / "Flatline.ini");
    Put(t.at / "Profiles" / "Apps" / "game.exe.ini", GameProfile(L"game.exe"));
    RemoveFiles(t.at / "Profiles", SettingsFiles(t.at / "Profiles"));
    CHECK(!fs::exists(t.at / "Profiles"));
}

TEST(NothingIsDeletedOrMovedThroughALink) {
    Folder t("link");
    Put(t.at / "elsewhere" / "sessions.csv");
    std::error_code ec;
    fs::create_directory_symlink(t.at / "elsewhere", t.at / "Data", ec);
    if (ec) return;   // Windows without developer mode can't make links.
    RemoveData(t.at / "Data");
    CHECK(fs::exists(t.at / "elsewhere" / "sessions.csv"));
    CHECK(!CopyFiles(t.at, t.at / "target", {fs::path("Data") / "sessions.csv"}, true));
    CHECK(!fs::exists(t.at / "target" / "Data" / "sessions.csv"));
}

TEST(UninstallKeepsABackupItCouldntPutBack) {
    Folder t("kept-backup");
    const auto data = t.at / "Data";
    for (const char* file : {"gsync-backup.ini", "amd-backup.ini", "sessions.csv"}) Put(data / file);
    const auto line = RemovalCommands(t.at, fs::path(L"System"), {L"gsync-backup.ini"});
    CHECK(line.find(L"\"Data\\gsync-backup.ini\"") == std::wstring::npos);
    CHECK(line.find(L"\"Data\\amd-backup.ini\"") != std::wstring::npos);
    CHECK(line.find(L"\"Data\\sessions.csv\"") != std::wstring::npos);
    RemoveData(data, {L"gsync-backup.ini"});
    CHECK(fs::exists(data / "gsync-backup.ini"));
    CHECK(!fs::exists(data / "amd-backup.ini"));
    CHECK(!fs::exists(data / "sessions.csv"));
}

TEST(UpdateRemovesOnlyRetiredFiles) {
    Folder t("retired");
    for (const wchar_t* file : kRetiredFiles) Put(t.at / file);
    for (const wchar_t* file : kProgramFiles) Put(t.at / file);
    Put(t.at / L"notes.txt");
    RemoveRetiredFiles(t.at);
    for (const wchar_t* file : kRetiredFiles) CHECK(!fs::exists(t.at / file));
    for (const wchar_t* file : kProgramFiles) CHECK(fs::exists(t.at / file));
    CHECK(fs::exists(t.at / L"notes.txt"));
}

TEST(RemovalCommandsNameEveryFile) {
    Folder t("commands");
    Put(t.at / "Data" / "sessions.csv");
    fs::create_directories(t.at / "Data" / "Verify");
    const auto line = RemovalCommands(t.at, fs::path(L"System"));
    // Whole folders went with /s up to 2.03; now only two that nothing else uses can.
    CHECK(line.find(L"rd /s /q \"Data\"") == std::wstring::npos);
    CHECK(line.find(L"rd /s /q \"Profiles") == std::wstring::npos);
    CHECK(line.find(L"rd /s /q \"Reports") == std::wstring::npos);
    CHECK(line.find(L"\"Data\\Verify\\presentmon-*.csv\"") != std::wstring::npos);
    CHECK(line.find(L"\"Flatline.exe.old?\"") != std::wstring::npos);
    CHECK(line.find(L"\"THIRD-PARTY-NOTICES.txt\"") != std::wstring::npos);
    CHECK(line.find(L"\"MinHook-LICENSE.txt\"") != std::wstring::npos);   // From a zip before 2.11.
    CHECK(line.rfind(L"cd /d \"" + t.at.wstring() + L"\" && (", 0) == 0);   // Nothing is deleted when cd fails.
    CHECK(line.size() < 6000);   // cmd takes 8191, and the folder's path is in it only twice.
}
