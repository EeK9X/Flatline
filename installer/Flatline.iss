; Flatline setup (Inno Setup 6). CI builds it from the packaged files:
;   ISCC /DAppVersion=1.9.40 /DSourceDir=..\package /DOutputDir=..\setup installer\Flatline.iss
;
; The installed copy keeps its profiles in %APPDATA%\Flatline\Profiles and its logs
; in %LOCALAPPDATA%\Flatline (Flatline finds unins000.exe next to Flatline.exe and
; knows it is installed). The portable zip keeps everything in its own folder.
; See docs/FILES.md.

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\package"
#endif
#ifndef OutputDir
  #define OutputDir "..\setup"
#endif

[Setup]
AppId={{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}
AppName=Flatline
AppVersion={#AppVersion}
AppVerName=Flatline {#AppVersion}
AppPublisher=EeK9X
DefaultDirName={autopf}\Flatline
DefaultGroupName=Flatline
DisableProgramGroupPage=yes
; Always show the folder page so the install location is a choice.
DisableDirPage=no
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename=Flatline-{#AppVersion}-setup
SetupIconFile=..\src\app\spikebuster.ico
UninstallDisplayIcon={app}\Flatline.exe
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
; Only Flatline itself is closed: games hold FlatlinePacer*.dll, and those are
; replaced at the next restart instead of asking to close the game.
CloseApplications=yes
CloseApplicationsFilter=Flatline.exe
RestartApplications=no
AppMutex=FlatlineAppMutex
; Flatline.exe runs as administrator too, so {userappdata} is the same folder for both.
UsedUserAreasWarning=no

; Shortcuts are opt-in: nothing is added unless ticked.
[Tasks]
Name: "startmenu"; Description: "Add Flatline to the Start menu"; GroupDescription: "Shortcuts:"; Flags: unchecked
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Shortcuts:"; Flags: unchecked

[Dirs]
Name: "{userappdata}\Flatline\Profiles"

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Excludes: "FlatlinePacer*.dll"; Flags: ignoreversion recursesubdirs
Source: "{#SourceDir}\FlatlinePacer*.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace uninsrestartdelete

[Icons]
Name: "{group}\Flatline"; Filename: "{app}\Flatline.exe"; Tasks: startmenu
Name: "{group}\Uninstall Flatline"; Filename: "{uninstallexe}"; Tasks: startmenu
Name: "{autodesktop}\Flatline"; Filename: "{app}\Flatline.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\Flatline.exe"; Description: "Start Flatline"; Flags: nowait postinstall skipifsilent shellexec

[Code]
// Uninstall: Flatline.exe --uninstall --from-setup runs before the program files go.
// It asks whether to keep the profiles (settings and per-game caps), whether to delete
// saved reports and whether to remove the NVIDIA driver caps, then removes the
// Start with Windows task and %LOCALAPPDATA%\Flatline. Silent uninstall keeps the
// profiles and the caps.
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Params: String;
  Code: Integer;
begin
  if CurUninstallStep = usUninstall then
  begin
    Params := '--uninstall --from-setup';
    if UninstallSilent then Params := Params + ' --silent';
    Exec(ExpandConstant('{app}\Flatline.exe'), Params, ExpandConstant('{app}'), SW_SHOWNORMAL, ewWaitUntilTerminated, Code);
  end;
end;
