// Rules for the files and folders Flatline trusts (1.94). Flatline runs as administrator, so a folder, a
// settings file or a test switch another program can change must not decide what it runs or writes.
// Text rules only, no Windows headers; the Windows side is in src/app.
#pragma once

#include <string>

namespace spikebuster::core {

// Whether `path` is inside `folder` (not the folder itself). Both must be full Windows paths; case and the
// direction of slashes don't matter. False for a path holding "..".
bool PathInside(const std::wstring& folder, const std::wstring& path);

// A path on another computer (\\server\share). Windows signs in to that computer when the path is opened.
bool IsNetworkPath(const std::wstring& path);

// Settings > General > Restore from a folder: the text of the Flatline.ini to use. The file may come from someone
// else, so network folders in it are left out, except the reports folder in use now (`currentReportFolder`, UTF-8).
std::string RestoredSettings(const std::string& ini, const std::string& currentReportFolder);

// The program a Task Scheduler task runs, from the task's XML: its <Command> without quotes. Empty when there is none.
std::wstring TaskCommand(const std::wstring& xml);

// Start with Windows points at the copy of Flatline that started last, so moving the folder keeps it working. Not
// when it points at a copy in Program Files that still exists and this copy is somewhere less protected.
bool TaskFollowsThisCopy(bool taskCopyProtected, bool taskCopyExists, bool thisCopyProtected);

} // namespace spikebuster::core
