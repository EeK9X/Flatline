// Reading and writing Flatline.ini and the other small files Flatline can't lose (2.05).
// Standard C++ only, no Windows headers: unit tested on any platform.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace spikebuster::core {

// Writes `bytes` to "<path>.tmp", makes sure they are on the disk, and only then puts it in the place of `path`. False when
// that fails (a full disk): the old file is then still there, whole.
bool WriteWholeFile(const std::filesystem::path& path, const std::string& bytes);

// False for a file that is missing, empty or full of zeros, which is what a power cut can leave behind. A file that can't be
// opened now (another program holds it) counts as having some.
bool HasContent(const std::filesystem::path& file);

// Text to bytes (UTF-8) and back. Up to 2.04 Flatline.ini had one byte per letter, and a letter that doesn't fit in one ended
// the file there: a line that isn't UTF-8 is read that way.
std::string SettingsBytes(const std::wstring& text);
std::wstring SettingsText(const std::string& bytes);

// The game lists as one line, "a.exe, b.exe": their fields take one app per line, and a setting ends with its line.
std::wstring OneLineList(const std::wstring& list);
// Up to 2.04 they were saved with their line breaks, so the apps after the first follow on lines of their own. Puts them back.
std::wstring RejoinLists(const std::wstring& ini);

} // namespace spikebuster::core
