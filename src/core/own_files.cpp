#include "core/own_files.h"

#include "core/settings_file.h"

#include <algorithm>
#include <fstream>

namespace spikebuster::core {
namespace {

namespace fs = std::filesystem;

constexpr wchar_t kEarlierSettings[] = L"Earlier settings";

std::wstring LowerText(std::wstring_view text) {
    std::wstring out(text);
    for (auto& c : out) if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
    return out;
}

// `pattern` with "\" as written above, as a path on this system.
fs::path Native(std::wstring text) {
#ifndef _WIN32
    std::replace(text.begin(), text.end(), L'\\', L'/');
#endif
    return text;
}

bool RealFolder(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type() == fs::file_type::directory;
}

// Every folder from `folder` down to the one that holds `file` (relative) is a real one, not a link.
bool ReachedWithoutLinks(const fs::path& folder, const fs::path& file) {
    if (!RealFolder(folder)) return false;
    fs::path at = folder;
    for (const auto& part : file.parent_path()) if (!RealFolder(at /= part)) return false;
    return true;
}

// Whether a file in Apps is a per-game profile: what core::WriteAppProfile puts in its first lines.
bool IsGameProfile(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string first, second;
    std::getline(in, first);
    std::getline(in, second);
    return first.rfind("# ", 0) == 0 && first.find(" profile for ") != std::string::npos && second.rfind("exe=", 0) == 0;
}

template <class Take>
void ForFilesIn(const fs::path& folder, Take take) {
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code failed;
        if (it->is_regular_file(failed)) take(it->path());
    }
}

} // namespace

bool IsOldProgramFile(std::wstring_view name) {
    const std::wstring lower = LowerText(name);
    const auto dot = lower.rfind(L".old");
    if (dot == std::wstring::npos) return false;
    const std::wstring tail = lower.substr(dot + 4), file = lower.substr(0, dot);
    if (!tail.empty() && (tail.size() != 1 || tail[0] < L'1' || tail[0] > L'9')) return false;
    return std::any_of(std::begin(kProgramFiles), std::end(kProgramFiles), [&](const wchar_t* own) { return LowerText(own) == file; });
}

std::vector<fs::path> SettingsFiles(const fs::path& folder) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (const wchar_t* name : {L"Flatline.ini", L"Flatline.ini.tmp", L"driver-backup.ini", L"driver-backup.ini.tmp"})
        if (fs::is_regular_file(folder / name, ec)) files.emplace_back(name);
    ForFilesIn(folder / L"Apps", [&](const fs::path& file) {
        const auto name = LowerText(file.filename().wstring());
        if ((name.ends_with(L".ini") || name.ends_with(L".ini.tmp")) && IsGameProfile(file)) files.push_back(fs::path(L"Apps") / file.filename());
    });
    return files;
}

std::vector<fs::path> DataFiles(const fs::path& folder) {
    std::vector<fs::path> files;
    std::error_code ec;
    for (const wchar_t* entry : kDataFiles) {
        const fs::path pattern = Native(entry);
        const std::wstring name = LowerText(pattern.filename().wstring());
        const auto star = name.find(L'*');
        if (star == std::wstring::npos) {
            if (fs::is_regular_file(folder / pattern, ec)) files.push_back(pattern);
            continue;
        }
        ForFilesIn(folder / pattern.parent_path(), [&](const fs::path& file) {
            const auto found = LowerText(file.filename().wstring());
            if (found.size() >= name.size() - 1 && found.starts_with(name.substr(0, star)) && found.ends_with(name.substr(star + 1)))
                files.push_back(pattern.parent_path() / file.filename());
        });
    }
    return files;
}

bool CopyFiles(const fs::path& from, const fs::path& to, const std::vector<fs::path>& files, bool plainOnly) {
    bool ok = true;
    for (const auto& file : files) {
        std::error_code ec;
        if (plainOnly && (!ReachedWithoutLinks(from, file) || fs::symlink_status(from / file, ec).type() != fs::file_type::regular)) { ok = false; continue; }
        fs::create_directories((to / file).parent_path(), ec);
        fs::path temp = to / file;
        temp += L".tmp";
        bool copied = fs::copy_file(from / file, temp, fs::copy_options::overwrite_existing, ec) && !ec;
        if (copied) {
            fs::rename(temp, to / file, ec);
            copied = !ec;
        }
        if (!copied) { ok = false; fs::remove(temp, ec); }
    }
    return ok;
}

bool CopySettings(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (fs::exists(from / L"Flatline.ini", ec) && !HasContent(from / L"Flatline.ini")) return false;
    auto files = SettingsFiles(from);
    std::erase_if(files, [](const fs::path& file) { return LowerText(file.extension().wstring()) == L".tmp"; });
    return CopyFiles(from, to, files);
}

bool AddMissingSettings(const fs::path& from, const fs::path& to) {
    auto files = SettingsFiles(from);
    std::error_code ec;
    std::erase_if(files, [&](const fs::path& file) { return HasContent(to / file) || (fs::exists(to / file, ec) && !HasContent(from / file)); });
    return CopyFiles(from, to, files);
}

bool RecoverSettings(const fs::path& profiles, const fs::path& copy) {
    if (copy.empty()) return false;
    std::error_code ec;
    const bool lost = !HasContent(profiles / L"Flatline.ini");
    std::vector<fs::path> files;
    if (lost && HasContent(copy / L"Flatline.ini")) files.emplace_back(L"Flatline.ini");
    for (const auto& file : SettingsFiles(copy))
        if (file.has_parent_path() && LowerText(file.extension().wstring()) == L".ini" && !HasContent(profiles / file) && (lost || fs::exists(profiles / file, ec)))
            files.push_back(file);
    CopyFiles(copy, profiles, files);
    return lost && HasContent(profiles / L"Flatline.ini");
}

bool SetAsideSettings(const fs::path& copy) {
    const auto files = SettingsFiles(copy);
    std::error_code ec;
    fs::path aside = copy / kEarlierSettings;
    for (int n = 2; fs::exists(aside, ec); ++n) aside = copy / (std::wstring(kEarlierSettings) + L" " + std::to_wstring(n));
    for (size_t i = 0; i < files.size(); ++i) {
        const bool own = ReachedWithoutLinks(copy, files[i]);
        if (own) {
            fs::create_directories((aside / files[i]).parent_path(), ec);
            fs::rename(copy / files[i], aside / files[i], ec);
        }
        if (own && !ec) continue;
        while (i-- > 0) fs::rename(aside / files[i], copy / files[i], ec);   // All or nothing.
        fs::remove(aside / L"Apps", ec);
        fs::remove(aside, ec);
        return false;
    }
    return true;
}

void RemoveSettingsCopy(const fs::path& copy) {
    std::vector<fs::path> earlier;
    std::error_code ec;
    for (fs::directory_iterator it(copy, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename().wstring().starts_with(kEarlierSettings) && RealFolder(it->path())) earlier.push_back(it->path());
    for (const auto& folder : earlier) if (const auto files = SettingsFiles(folder); !files.empty()) RemoveFiles(folder, files);
    if (const auto files = SettingsFiles(copy); !files.empty() || !earlier.empty()) RemoveFiles(copy, files);
}

void RemoveFiles(const fs::path& folder, const std::vector<fs::path>& files) {
    std::error_code ec;
    for (const auto& file : files) if (ReachedWithoutLinks(folder, file)) fs::remove(folder / file, ec);
    // fs::remove deletes a folder only when it is empty.
    for (const auto& file : files)
        for (auto parent = file.parent_path(); !parent.empty(); parent = parent.parent_path())
            if (RealFolder(folder / parent)) fs::remove(folder / parent, ec);
    if (RealFolder(folder)) fs::remove(folder, ec);
}

void ClearUpdateFolder(const fs::path& dataFolder) {
    std::error_code ec;
    const fs::path update = dataFolder / L"update";
    if (!ReachedWithoutLinks(dataFolder, fs::path(L"update") / L"new")) return;
    fs::remove_all(update / L"new", ec);
    for (const auto& file : DataFiles(dataFolder)) if (file.parent_path() == L"update") fs::remove(dataFolder / file, ec);
    fs::remove(update, ec);
}

void RemoveData(const fs::path& folder, const std::vector<std::wstring>& keep) {
    if (!RealFolder(folder)) return;
    std::error_code ec;
    ClearUpdateFolder(folder);
    fs::remove_all(folder / L"settings.pre-update", ec);
    auto files = DataFiles(folder);
    std::erase_if(files, [&](const fs::path& file) { return std::find(keep.begin(), keep.end(), file.wstring()) != keep.end(); });
    files.push_back(fs::path(L"Verify") / L"-");   // These two go when they are empty, even if Flatline left no file in them.
    files.push_back(fs::path(L"Diagnostics") / L"-");
    RemoveFiles(folder, files);
}

fs::path SettingsCopyIn(const fs::path& picked) {
    if (picked.empty() || LowerText(picked.filename().wstring()) == LowerText(kSettingsCopyName)) return picked;
    return picked / kSettingsCopyName;
}

void RemoveRetiredFiles(const fs::path& folder) {
    std::error_code ec;
    for (const wchar_t* file : kRetiredFiles) fs::remove(folder / file, ec);
}

std::wstring RemovalCommands(const fs::path& folder, const fs::path& elsewhere, const std::vector<std::wstring>& keep) {
    const auto quoted = [](const std::wstring& text) { return L"\"" + text + L"\""; };
    // Relative names, so a long folder path can't make the line longer than cmd allows. The rest runs only when cd worked.
    std::wstring out = L"cd /d " + quoted(folder.wstring()) + L" && (cd";
    for (const wchar_t* file : kProgramFiles)
        out += L" & del /f /q " + quoted(file) + L" " + quoted(std::wstring(file) + L".old?");   // "?" is one character or none.
    for (const wchar_t* file : kRetiredFiles) out += L" & del /f /q " + quoted(file);
    const fs::path data = folder / L"Data";
    for (const wchar_t* file : kDataFiles)
        if (std::find(keep.begin(), keep.end(), file) == keep.end() && ReachedWithoutLinks(data, Native(file)))
            out += L" & del /f /q " + quoted(L"Data\\" + std::wstring(file));
    for (const wchar_t* tree : kDataTrees)
        if (ReachedWithoutLinks(data, Native(tree))) out += L" & rd /s /q " + quoted(L"Data\\" + std::wstring(tree));
    for (const wchar_t* empty : {L"Data\\update", L"Data\\Verify", L"Data\\Diagnostics", L"Data", L"Profiles\\Apps", L"Profiles", L"Reports"})
        out += L" & rd " + quoted(empty);
    return out + L" & cd /d " + quoted(elsewhere.wstring()) + L" & rd " + quoted(folder.wstring()) + L") >nul 2>nul";
}

} // namespace spikebuster::core
