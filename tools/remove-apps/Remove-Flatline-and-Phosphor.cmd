@echo off
rem Remove Flatline and Phosphor 1.0 - removes both apps and saves their settings to a folder you choose.
rem Double-click this file. The work is done by the PowerShell script that follows the launcher below.
rem Options for testing: -Auto, -BackupFolder FOLDER, -Caps Keep, -SearchRoot FOLDER, -NoDefaultSearch, -DryRun
setlocal
set "RFA_SELF=%~f0"
set "RFA_ARGS=%*"
powershell.exe -NoProfile -ExecutionPolicy Bypass -Command "$global:RfaExit=1; $t=[IO.File]::ReadAllText($env:RFA_SELF); & ([scriptblock]::Create($t.Substring($t.IndexOf('#PS'+'BEGIN')))); exit $global:RfaExit"
exit /b %errorlevel%
#PSBEGIN
# ---------------------------------------------------------------------------------------------
# Remove Flatline and Phosphor. Saves each app's settings first, then removes the apps, their
# data folders, their Windows registrations (startup task, Vulkan loader entries, Apps list) and,
# only if you say yes, the frame-rate limits Flatline set in the NVIDIA driver.
# Only known Flatline and Phosphor files are deleted; folders are removed only when empty.
# ---------------------------------------------------------------------------------------------
$ToolVersion = '1.0'
$Title = 'Remove Flatline and Phosphor ' + $ToolVersion
$ErrorActionPreference = 'Continue'

# ---- options (from the command line, for testing) --------------------------------------------
$Opt = @{}
$q = [string][char]34
$tokens = [regex]::Matches([string]$env:RFA_ARGS, ($q + '[^' + $q + ']*' + $q + '|\S+'))
$optName = $null
foreach ($tok in $tokens) {
    $v = $tok.Value
    if ($v.StartsWith('-')) { if ($optName) { $Opt[$optName] = $true }; $optName = $v.TrimStart('-') }
    elseif ($optName) { $Opt[$optName] = $v.Trim([char]34); $optName = $null }
}
if ($optName) { $Opt[$optName] = $true }
$script:Auto = $Opt.ContainsKey('Auto')
$script:DryRun = $Opt.ContainsKey('DryRun')
$script:NoDefaultSearch = $Opt.ContainsKey('NoDefaultSearch')
$script:BackupFolderOpt = ''
if ($Opt.ContainsKey('BackupFolder') -and ($Opt['BackupFolder'] -is [string])) { $script:BackupFolderOpt = $Opt['BackupFolder'] }
$script:CapsMode = 'Ask'
if ($Opt.ContainsKey('Caps') -and ($Opt['Caps'] -is [string])) { $script:CapsMode = $Opt['Caps'] }
$script:ExtraRoots = @()
if ($Opt.ContainsKey('SearchRoot') -and ($Opt['SearchRoot'] -is [string])) { $script:ExtraRoots = @($Opt['SearchRoot'] -split ';' | Where-Object { $_ }) }

# ---- administrator rights (Task Scheduler, Program Files, the Flatline uninstaller) -----------
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Host 'Windows will ask for administrator rights...'
    try {
        if ($env:RFA_ARGS) { Start-Process -FilePath $env:RFA_SELF -ArgumentList $env:RFA_ARGS -Verb RunAs }
        else { Start-Process -FilePath $env:RFA_SELF -Verb RunAs }
        $global:RfaExit = 0
    } catch {
        Write-Host 'Administrator rights were not granted. Nothing was changed.'
        Start-Sleep -Seconds 4
        $global:RfaExit = 1
    }
    return
}

# ---- shared state ----------------------------------------------------------------------------
$script:Warnings = New-Object System.Collections.ArrayList
$script:LogLines = New-Object System.Collections.ArrayList
$script:RebootNeeded = $false
$script:FlatCopies = @{}
$script:PhosCopies = @{}
$script:Roaming = $env:APPDATA
$script:Local = $env:LOCALAPPDATA
$script:UserHome = $env:USERPROFILE

function Say([string]$m, [string]$color = 'Gray') {
    [void]$script:LogLines.Add(('{0:HH:mm:ss}  {1}' -f (Get-Date), $m))
    Write-Host $m -ForegroundColor $color
}
function Warn([string]$m) {
    [void]$script:Warnings.Add($m)
    Say ('WARNING: ' + $m) 'Yellow'
}

# ---- Windows API: delete at restart for files a game still holds, and sharp dialogs at 4K ------
Add-Type -Namespace Rfa -Name Native -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("kernel32.dll", CharSet = System.Runtime.InteropServices.CharSet.Unicode, SetLastError = true)]
public static extern bool MoveFileEx(string existing, string target, int flags);
[System.Runtime.InteropServices.DllImport("shcore.dll")]
public static extern int SetProcessDpiAwareness(int value);
[System.Runtime.InteropServices.DllImport("user32.dll")]
public static extern bool SetProcessDPIAware();
'@

$script:Gui = $false
$script:Owner = $null
if (-not $script:Auto) {
    try {
        Add-Type -AssemblyName System.Windows.Forms
        Add-Type -AssemblyName System.Drawing
        try { [void][Rfa.Native]::SetProcessDpiAwareness(2) } catch { try { [void][Rfa.Native]::SetProcessDPIAware() } catch {} }
        [System.Windows.Forms.Application]::EnableVisualStyles()
        $form = New-Object System.Windows.Forms.Form
        $form.TopMost = $true
        $form.ShowInTaskbar = $false
        $form.FormBorderStyle = 'None'
        $form.Opacity = 0
        $form.StartPosition = 'CenterScreen'
        $form.Size = New-Object System.Drawing.Size(1, 1)
        $form.Show()
        $form.Activate()
        $script:Owner = $form
        $script:Gui = $true
    } catch { $script:Gui = $false }
}

# Returns 'Yes', 'No', 'OK' or 'Cancel'. With -Auto every question is answered yes.
function Ask([string]$text, [string]$buttons = 'YesNo', [string]$icon = 'Question') {
    if ($script:Auto) {
        Say ('[auto] ' + (($text -split "`n")[0]))
        if ($buttons -eq 'OK') { return 'OK' }
        return 'Yes'
    }
    if ($script:Gui) {
        $r = [System.Windows.Forms.MessageBox]::Show($script:Owner, $text, $Title, [System.Windows.Forms.MessageBoxButtons]::$buttons, [System.Windows.Forms.MessageBoxIcon]::$icon)
        return $r.ToString()
    }
    Write-Host ''
    Write-Host $text
    if ($buttons -eq 'OK') { [void](Read-Host 'Press Enter'); return 'OK' }
    $a = Read-Host 'Type Y for yes, N for no'
    if ($a -match '^[Yy]') { return 'Yes' }
    return 'No'
}

function Pick-Folder([string]$description, [string]$start) {
    if ($script:Gui) {
        $d = New-Object System.Windows.Forms.FolderBrowserDialog
        $d.Description = $description
        $d.ShowNewFolderButton = $true
        if ($start -and (Test-Path -LiteralPath $start)) { $d.SelectedPath = $start }
        if ($d.ShowDialog($script:Owner) -eq [System.Windows.Forms.DialogResult]::OK) { return $d.SelectedPath }
        return ''
    }
    Write-Host $description
    return (Read-Host 'Folder path (empty to cancel)')
}

# ---- paths -----------------------------------------------------------------------------------
function Norm([string]$p) {
    try { return [IO.Path]::GetFullPath($p).TrimEnd('\') } catch { return $p.TrimEnd('\') }
}
function Is-Inside([string]$child, [string]$parent) {
    $c = (Norm $child).ToLowerInvariant()
    $p = (Norm $parent).ToLowerInvariant()
    return ($c -eq $p) -or $c.StartsWith($p + '\')
}
function File-Exists([string]$p) { return [IO.File]::Exists($p) }
function Dir-Exists([string]$p) { return [IO.Directory]::Exists($p) }
function Exists([string]$p) { return [IO.File]::Exists($p) -or [IO.Directory]::Exists($p) }
function Count-Files([string]$p) {
    if (-not (Dir-Exists $p)) { return 0 }
    return @(Get-ChildItem -LiteralPath $p -Recurse -File -Force -ErrorAction SilentlyContinue).Count
}

# ---- finding the apps ------------------------------------------------------------------------
$FlatKnownFiles = @('Flatline.exe', 'SpikeBuster.exe', 'FlatlinePacer.dll', 'FlatlinePacer32.dll', 'Flatline-LICENSE.txt', 'THIRD-PARTY-NOTICES.txt', 'CapFrameX-LICENSE.txt',
    'MinHook-LICENSE.txt', 'PresentMon-LICENSE.txt', 'Vulkan-Headers-LICENSE.md', 'CRT-Beam-Simulator-LICENSE.txt', 'Lottes-RBF-LICENSE.txt', 'PumboAutoHDR-LICENSE.md', 'Flatline-portable.ini')
$PhosKnownFiles = @('Phosphor.exe', 'phosphor_layer.dll', 'phosphor_layer.json', 'phosphor_dx.dll', 'phosphor_dx32.dll', 'phosphor_load32.exe', 'README.txt')
$SkipNames = @('windows', '$recycle.bin', 'system volume information', 'programdata', 'users', 'recovery', 'perflogs', 'node_modules', '.git', 'appdata')

function Is-FlatlineDir([string]$d) {
    $exe = $null
    foreach ($n in 'Flatline.exe', 'SpikeBuster.exe') { if (File-Exists (Join-Path $d $n)) { $exe = $n; break } }
    if (-not $exe) { return $null }
    foreach ($m in 'FlatlinePacer.dll', 'FlatlinePacer32.dll', 'PresentMon.exe', 'Flatline-LICENSE.txt', 'Flatline-portable.ini', 'unins000.exe') {
        if (File-Exists (Join-Path $d $m)) { return $exe }
    }
    try {
        $vi = (Get-Item -LiteralPath (Join-Path $d $exe)).VersionInfo
        if ((([string]$vi.ProductName) + ' ' + ([string]$vi.FileDescription)) -match 'Flatline|SpikeBuster') { return $exe }
    } catch {}
    return $null
}
function Is-PhosphorDir([string]$d) {
    if (-not (File-Exists (Join-Path $d 'Phosphor.exe'))) { return $false }
    foreach ($m in 'phosphor_layer.dll', 'phosphor_dx.dll', 'phosphor_layer.json', 'phosphor_load32.exe') {
        if (File-Exists (Join-Path $d $m)) { return $true }
    }
    try {
        $vi = (Get-Item -LiteralPath (Join-Path $d 'Phosphor.exe')).VersionInfo
        if ((([string]$vi.ProductName) + ' ' + ([string]$vi.FileDescription)) -match 'Phosphor') { return $true }
    } catch {}
    return $false
}
function Consider-Dir([string]$d) {
    if (-not $d) { return }
    $key = (Norm $d).ToLowerInvariant()
    if ($script:FlatCopies.ContainsKey($key) -or $script:PhosCopies.ContainsKey($key)) { return }
    $exe = Is-FlatlineDir $d
    if ($exe) {
        $script:FlatCopies[$key] = [pscustomobject]@{ Dir = (Norm $d); Exe = $exe; Installed = (File-Exists (Join-Path $d 'unins000.exe')) }
        return
    }
    if (Is-PhosphorDir $d) {
        $script:PhosCopies[$key] = [pscustomobject]@{ Dir = (Norm $d) }
    }
}
function Get-DirsDeep([string]$root, [int]$depth) {
    $out = New-Object System.Collections.ArrayList
    if (-not (Dir-Exists $root)) { return @() }
    $stack = New-Object System.Collections.Stack
    $stack.Push(@($root, 0))
    while ($stack.Count -gt 0) {
        $cur = $stack.Pop()
        [void]$out.Add([string]$cur[0])
        if ($cur[1] -ge $depth) { continue }
        try { $subs = [IO.Directory]::GetDirectories([string]$cur[0]) } catch { continue }
        foreach ($s in $subs) {
            $leaf = [IO.Path]::GetFileName($s).ToLowerInvariant()
            if ($SkipNames -contains $leaf) { continue }
            $stack.Push(@($s, ($cur[1] + 1)))
        }
    }
    return @($out)
}
function Get-SearchRoots {
    $roots = New-Object System.Collections.ArrayList
    foreach ($r in $script:ExtraRoots) { [void]$roots.Add([pscustomobject]@{ Path = $r; Depth = 5 }) }
    if (-not $script:NoDefaultSearch) {
        foreach ($sub in 'Downloads', 'Desktop', 'Documents') {
            [void]$roots.Add([pscustomobject]@{ Path = (Join-Path $script:UserHome $sub); Depth = 4 })
            if ($env:OneDrive) { [void]$roots.Add([pscustomobject]@{ Path = (Join-Path $env:OneDrive $sub); Depth = 4 }) }
        }
        [void]$roots.Add([pscustomobject]@{ Path = $script:UserHome; Depth = 1 })
        foreach ($pf in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) { if ($pf) { [void]$roots.Add([pscustomobject]@{ Path = $pf; Depth = 2 }) } }
        foreach ($drive in [IO.DriveInfo]::GetDrives()) {
            if ($drive.DriveType -eq 'Fixed' -and $drive.IsReady) { [void]$roots.Add([pscustomobject]@{ Path = $drive.RootDirectory.FullName; Depth = 3 }) }
        }
    }
    return @($roots)
}

function Detect-Copies {
    # Running now.
    foreach ($p in @(Get-Process -ErrorAction SilentlyContinue | Where-Object { @('Flatline', 'SpikeBuster', 'Phosphor') -contains $_.ProcessName })) {
        $path = $null
        try { $path = $p.Path } catch {}
        if ($path) { Consider-Dir (Split-Path -Parent $path) }
    }
    # The Windows Apps list.
    foreach ($k in 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}_is1',
                   'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}_is1',
                   'HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}_is1',
                   'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Phosphor') {
        if (Test-Path -LiteralPath $k) {
            $loc = (Get-ItemProperty -LiteralPath $k -ErrorAction SilentlyContinue).InstallLocation
            if ($loc) { Consider-Dir ([string]$loc).TrimEnd('\') }
        }
    }
    # Folders: Downloads, Desktop, Documents, Program Files, drive roots.
    foreach ($root in Get-SearchRoots) {
        foreach ($d in (Get-DirsDeep $root.Path $root.Depth)) { Consider-Dir $d }
    }
}

function Find-FlatlineTasks {
    $out = @()
    try {
        foreach ($name in 'Flatline', 'SpikeBuster') {
            $t = Get-ScheduledTask -TaskName $name -TaskPath '\' -ErrorAction SilentlyContinue
            if ($t) {
                $exes = @($t.Actions | ForEach-Object { [string]$_.Execute })
                if (($exes -join ' ') -match '(?i)(flatline|spikebuster)\.exe') { $out += $name }
            }
        }
    } catch {}
    return @($out)
}

function Reg-Open([string]$hive, [string]$sub, [bool]$write) {
    $root = [Microsoft.Win32.Registry]::CurrentUser
    if ($hive -eq 'HKLM') { $root = [Microsoft.Win32.Registry]::LocalMachine }
    try { return $root.OpenSubKey($sub, $write) } catch { return $null }
}

# Phosphor's registrations in Windows. Only values that are Phosphor's are listed.
function Find-PhosphorRegistry {
    $found = New-Object System.Collections.ArrayList
    $lsub = 'SOFTWARE\Khronos\Vulkan\LoaderSettings'
    $k = Reg-Open 'HKCU' $lsub $false
    if ($k) {
        foreach ($n in $k.GetValueNames()) {
            if (-not $n.ToLowerInvariant().EndsWith('\vk_loader_settings.json')) { continue }
            $ours = $n -match '(?i)phosphor'
            if (-not $ours) { foreach ($c in $script:PhosCopies.Values) { if (Is-Inside $n $c.Dir) { $ours = $true } } }
            if (-not $ours -and (File-Exists $n)) { try { $ours = ([IO.File]::ReadAllText($n) -match 'VK_LAYER_PHOSPHOR_crt') } catch {} }
            if ($ours) { [void]$found.Add([pscustomobject]@{ Hive = 'HKCU'; Sub = $lsub; Name = $n; File = $n; Label = 'Vulkan loader entry' }) }
        }
        $k.Close()
    }
    foreach ($hive in 'HKCU', 'HKLM') {
        $isub = 'SOFTWARE\Khronos\Vulkan\ImplicitLayers'
        $k = Reg-Open $hive $isub $false
        if ($k) {
            foreach ($n in $k.GetValueNames()) {
                if ($n.ToLowerInvariant().EndsWith('\phosphor_layer.json')) { [void]$found.Add([pscustomobject]@{ Hive = $hive; Sub = $isub; Name = $n; File = $null; Label = 'Vulkan layer entry' }) }
            }
            $k.Close()
        }
    }
    $k = Reg-Open 'HKCU' 'Software\Microsoft\Windows\CurrentVersion\Run' $false
    if ($k) {
        $v = $k.GetValue('Phosphor', $null)
        if ($v -and ([string]$v -match '(?i)phosphor\.exe')) { [void]$found.Add([pscustomobject]@{ Hive = 'HKCU'; Sub = 'Software\Microsoft\Windows\CurrentVersion\Run'; Name = 'Phosphor'; File = $null; Label = 'start with Windows entry' }) }
        $k.Close()
    }
    $k = Reg-Open 'HKCU' 'Software\Microsoft\Windows\CurrentVersion\Uninstall\Phosphor' $false
    if ($k) {
        if ([string]$k.GetValue('DisplayName', '') -eq 'Phosphor') { [void]$found.Add([pscustomobject]@{ Hive = 'HKCU'; Sub = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\Phosphor'; Name = $null; File = $null; Label = 'Apps list entry' }) }
        $k.Close()
    }
    return @($found)
}

# Games Flatline set a driver limit for (from driver-backup.ini).
function Get-CapFiles {
    $files = @((Join-Path $script:Local 'Flatline\driver-backup.ini'), (Join-Path $script:Local 'SpikeBuster\driver-backup.ini'),
               (Join-Path $script:Roaming 'Flatline\Profiles\driver-backup.ini'))
    foreach ($c in $script:FlatCopies.Values) { $files += (Join-Path $c.Dir 'Data\driver-backup.ini') }
    return @($files | Where-Object { File-Exists $_ })
}
function Get-CapGames {
    $games = New-Object System.Collections.ArrayList
    foreach ($f in (Get-CapFiles)) {
        foreach ($line in @(Get-Content -LiteralPath $f -Encoding UTF8 -ErrorAction SilentlyContinue)) {
            if ($line -and -not $line.StartsWith('#')) {
                $g = (($line -split '\|')[0]).Trim()
                if ($g -and -not $games.Contains($g)) { [void]$games.Add($g) }
            }
        }
    }
    return @($games)
}

# ---- doing things (all honor -DryRun) -------------------------------------------------------
function Stop-Ours {
    $names = @('Flatline', 'SpikeBuster', 'Phosphor', 'phosphor_load32')
    $procs = @(Get-Process -ErrorAction SilentlyContinue | Where-Object { $names -contains $_.ProcessName })
    foreach ($p in @(Get-Process -Name 'PresentMon*' -ErrorAction SilentlyContinue)) {
        $path = $null
        try { $path = $p.Path } catch {}
        if ($path) { foreach ($c in $script:FlatCopies.Values) { if (Is-Inside $path $c.Dir) { $procs += $p } } }
    }
    foreach ($p in $procs) {
        Say ('Closing ' + $p.ProcessName)
        if (-not $script:DryRun) { try { $p | Stop-Process -Force -ErrorAction Stop } catch { Warn ('Could not close ' + $p.ProcessName) } }
    }
    if ($procs.Count -gt 0 -and -not $script:DryRun) { Start-Sleep -Seconds 2 }
}
function Remove-File([string]$p) {
    if (-not (File-Exists $p)) { return }
    if ($script:DryRun) { Say ('[dry run] delete ' + $p); return }
    try { Remove-Item -LiteralPath $p -Force -ErrorAction Stop; Say ('Deleted ' + $p) }
    catch {
        if ([Rfa.Native]::MoveFileEx($p, $null, 4)) { $script:RebootNeeded = $true; Say ('In use. Windows deletes it at the next restart: ' + $p) }
        else { Warn ('Could not delete ' + $p) }
    }
}
function Remove-Tree([string]$p) {
    if (-not (Dir-Exists $p)) { return }
    $item = Get-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue
    if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { Warn ('Left ' + $p + ' (it is a link to another folder)'); return }
    if ($script:DryRun) { Say ('[dry run] delete folder ' + $p); return }
    try { Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction Stop; Say ('Deleted folder ' + $p) }
    catch {
        foreach ($f in @(Get-ChildItem -LiteralPath $p -Recurse -File -Force -ErrorAction SilentlyContinue)) { Remove-File $f.FullName }
        Remove-Item -LiteralPath $p -Recurse -Force -ErrorAction SilentlyContinue
        if (Dir-Exists $p) { Warn ('Could not fully delete ' + $p) }
    }
}
function Remove-DirIfEmpty([string]$p) {
    if (-not (Dir-Exists $p)) { return }
    if (@(Get-ChildItem -LiteralPath $p -Force -ErrorAction SilentlyContinue).Count -gt 0) { return }
    if ($script:DryRun) { Say ('[dry run] delete empty folder ' + $p); return }
    try { Remove-Item -LiteralPath $p -Force -ErrorAction Stop; Say ('Deleted empty folder ' + $p) } catch { Warn ('Could not delete ' + $p) }
}
function Remove-RegEntry($e) {
    $what = $e.Hive + ':\' + $e.Sub
    if ($e.Name) { $what += '  value ' + $e.Name }
    if ($script:DryRun) { Say ('[dry run] remove registry ' + $what); return }
    try {
        $root = [Microsoft.Win32.Registry]::CurrentUser
        if ($e.Hive -eq 'HKLM') { $root = [Microsoft.Win32.Registry]::LocalMachine }
        if ($e.Name) {
            $k = $root.OpenSubKey($e.Sub, $true)
            if ($k) { $k.DeleteValue($e.Name, $false); $k.Close() }
        } else {
            $root.DeleteSubKeyTree($e.Sub, $false)
        }
        Say ('Removed registry ' + $what)
    } catch { Warn ('Could not remove registry ' + $what) }
}
function Copy-Tree([string]$src, [string]$dst) {
    if (-not (Dir-Exists $src)) { return $true }
    if ($script:DryRun) { Say ('[dry run] copy ' + $src + ' -> ' + $dst); return $true }
    New-Item -ItemType Directory -Force -Path $dst | Out-Null
    & robocopy.exe $src $dst /E /COPY:DAT /DCOPY:DAT /R:2 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
    return ($LASTEXITCODE -lt 8)
}
function Copy-One([string]$src, [string]$dst) {
    if (-not (File-Exists $src)) { return $true }
    if ($script:DryRun) { Say ('[dry run] copy ' + $src + ' -> ' + $dst); return $true }
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    try { Copy-Item -LiteralPath $src -Destination $dst -Force -ErrorAction Stop; return $true } catch { return $false }
}

# ---- what exists on this PC ------------------------------------------------------------------
Say ($Title) 'Cyan'
Say 'Looking for Flatline and Phosphor...'
Detect-Copies

$flatUser = @(@((Join-Path $script:Roaming 'Flatline'), (Join-Path $script:Local 'Flatline'), (Join-Path $script:Local 'SpikeBuster')) | Where-Object { Dir-Exists $_ })
$phosUser = @(@((Join-Path $script:Roaming 'Phosphor'), (Join-Path $script:Local 'Phosphor')) | Where-Object { Dir-Exists $_ })
$flatTasks = @(Find-FlatlineTasks)
$phosReg = @(Find-PhosphorRegistry)
$flatCopies = @($script:FlatCopies.Values | Sort-Object Dir)
$phosCopies = @($script:PhosCopies.Values | Sort-Object Dir)
$capGames = @(Get-CapGames)

$anyFlat = ($flatCopies.Count + $flatUser.Count + $flatTasks.Count) -gt 0
$anyPhos = ($phosCopies.Count + $phosUser.Count + $phosReg.Count) -gt 0
if (-not $anyFlat -and -not $anyPhos) {
    [void](Ask ("Flatline and Phosphor were not found on this PC, so there is nothing to remove.`n`nIf you keep one in an unusual folder, move it into Downloads or Documents and run this again.") 'OK' 'Information')
    $global:RfaExit = 0
    return
}

# Plan shown before anything changes.
$plan = New-Object System.Collections.ArrayList
if ($anyFlat) {
    [void]$plan.Add('FLATLINE')
    foreach ($c in $flatCopies) { [void]$plan.Add('  ' + $c.Dir + $(if ($c.Installed) { '  (installed)' } else { '  (portable)' })) }
    foreach ($p in $flatUser) { [void]$plan.Add('  Settings and logs: ' + $p) }
    foreach ($t in $flatTasks) { [void]$plan.Add('  Start with Windows task: ' + $t) }
    if ($capGames.Count -gt 0) { [void]$plan.Add('  Driver limits for ' + $capGames.Count + ' game(s): you choose below') }
}
if ($anyPhos) {
    [void]$plan.Add('PHOSPHOR')
    foreach ($c in $phosCopies) { [void]$plan.Add('  ' + $c.Dir) }
    foreach ($p in $phosUser) { [void]$plan.Add('  Settings and logs: ' + $p) }
    if ($phosReg.Count -gt 0) { [void]$plan.Add('  Windows entries: ' + (($phosReg | ForEach-Object { $_.Label } | Select-Object -Unique) -join ', ')) }
}
foreach ($l in $plan) { Say $l }
$r = Ask ("This removes:`n`n" + ($plan -join "`n") + "`n`nYour settings are saved first, to the folder you choose next. Close your games before you continue.`n`nContinue?") 'YesNo' 'Question'
if ($r -ne 'Yes') { Say 'Canceled. Nothing was changed.'; $global:RfaExit = 1; return }

# ---- where to save the settings --------------------------------------------------------------
$deleteTargets = @($flatUser) + @($phosUser) + @($flatCopies | ForEach-Object { $_.Dir }) + @($phosCopies | ForEach-Object { $_.Dir })
$backupRoot = $null
for (;;) {
    $chosen = $script:BackupFolderOpt
    if (-not $chosen) { $chosen = Pick-Folder 'Choose where to save your Flatline and Phosphor settings. A new folder with today''s date is created inside it.' ([Environment]::GetFolderPath('MyDocuments')) }
    if (-not $chosen) { Say 'No folder chosen. Nothing was changed.'; $global:RfaExit = 1; return }
    $bad = $false
    foreach ($t in $deleteTargets) { if (Is-Inside $chosen $t) { $bad = $true } }
    if ($bad) {
        [void](Ask ("That folder is inside a folder this tool removes.`n`nChoose another place, for example Documents or a USB drive.") 'OK' 'Warning')
        if ($script:Auto) { $global:RfaExit = 1; return }
        $script:BackupFolderOpt = ''
        continue
    }
    $stamp = Get-Date -Format 'yyyy-MM-dd HHmm'
    $backupRoot = Join-Path $chosen ('Flatline and Phosphor settings ' + $stamp)
    $n = 2
    while (Exists $backupRoot) { $backupRoot = Join-Path $chosen ('Flatline and Phosphor settings ' + $stamp + ' (' + $n + ')'); $n++ }
    break
}
Say ('Settings will be saved in ' + $backupRoot)

# ---- close the apps, then the driver limits --------------------------------------------------
Stop-Ours
if ($capGames.Count -gt 0) {
    $choice = $script:CapsMode
    if ($choice -eq 'Ask') {
        $list = (($capGames | Select-Object -First 8) -join ', ')
        if ($capGames.Count -gt 8) { $list += ' and ' + ($capGames.Count - 8) + ' more' }
        $r = Ask ("Flatline set a frame-rate limit in the NVIDIA driver for: " + $list + ".`n`nThese limits stay in the driver after Flatline is gone.`n`nYes: remove the limits. Flatline opens once, and you click one button.`nNo: keep the limits.") 'YesNo' 'Question'
        if ($r -eq 'Yes') { $choice = 'Remove' } else { $choice = 'Keep' }
    }
    if ($choice -eq 'Remove') {
        $exe = $null
        foreach ($c in ($flatCopies | Sort-Object { (Get-Item -LiteralPath (Join-Path $_.Dir $_.Exe)).LastWriteTime } -Descending)) { if (-not $exe) { $exe = Join-Path $c.Dir $c.Exe } }
        if (-not $exe) { Warn 'No Flatline.exe was found to remove the driver limits, so they were kept.' }
        elseif ($script:Auto -or $script:DryRun) { Warn 'Driver limits can only be removed with the Flatline window open, so they were kept.' }
        else {
            for (;;) {
                Say 'Opening Flatline to remove the driver limits...'
                Start-Process -FilePath $exe | Out-Null
                [void](Ask ("Flatline is open.`n`nIn Flatline: Settings > Limiter > click 'Remove all Flatline caps'.`n`nClick OK here after it says the caps are removed.") 'OK' 'Information')
                Stop-Ours
                $left = @(Get-CapGames)
                if ($left.Count -eq 0) { Say 'Driver limits removed.' 'Green'; break }
                $r = Ask ("Limits are still set for: " + (($left | Select-Object -First 8) -join ', ') + ".`n`nYes: try again.`nNo: keep the remaining limits.") 'YesNo' 'Warning'
                if ($r -ne 'Yes') { Warn ('Driver limits kept for: ' + ($left -join ', ')); break }
            }
        }
    } else {
        Say ('Driver limits kept for: ' + ($capGames -join ', '))
    }
}
$capGamesLeft = @(Get-CapGames)

# ---- save the settings -----------------------------------------------------------------------
$items = New-Object System.Collections.ArrayList
function Add-Item([string]$kind, [string]$src, [string]$dst) {
    if ($kind -eq 'tree' -and (Dir-Exists $src)) { [void]$items.Add([pscustomobject]@{ Kind = 'tree'; Src = $src; Dst = $dst }) }
    if ($kind -eq 'file' -and (File-Exists $src)) { [void]$items.Add([pscustomobject]@{ Kind = 'file'; Src = $src; Dst = $dst }) }
}
$fb = Join-Path $backupRoot 'Flatline'
Add-Item 'tree' (Join-Path $script:Roaming 'Flatline') (Join-Path $fb 'AppData\Roaming\Flatline')
Add-Item 'tree' (Join-Path $script:Local 'Flatline') (Join-Path $fb 'AppData\Local\Flatline')
Add-Item 'tree' (Join-Path $script:Local 'SpikeBuster') (Join-Path $fb 'AppData\Local\SpikeBuster')
$i = 0
foreach ($c in $flatCopies) {
    $hasData = (Dir-Exists (Join-Path $c.Dir 'Profiles')) -or (Dir-Exists (Join-Path $c.Dir 'Data')) -or (Dir-Exists (Join-Path $c.Dir 'Reports')) -or (File-Exists (Join-Path $c.Dir 'Flatline-portable.ini'))
    if (-not $hasData) { continue }
    $i++
    $dest = Join-Path $fb ('Portable folder ' + $i + ' (' + (Split-Path -Leaf $c.Dir) + ')')
    foreach ($d in 'Profiles', 'Data', 'Reports') { Add-Item 'tree' (Join-Path $c.Dir $d) (Join-Path $dest $d) }
    Add-Item 'file' (Join-Path $c.Dir 'Flatline-portable.ini') (Join-Path $dest 'Flatline-portable.ini')
}

# Phosphor: the layout its "Bring back settings" button reads (phosphor.ini, games.txt, Profiles).
$pSources = New-Object System.Collections.ArrayList
$userIni = @((Join-Path $script:Local 'Phosphor\phosphor.ini'), (Join-Path $script:Roaming 'Phosphor\phosphor.ini'))
$userGames = @((Join-Path $script:Local 'Phosphor\games.txt'), (Join-Path $script:Roaming 'Phosphor\games.txt'))
if ($phosUser.Count -gt 0) {
    [void]$pSources.Add([pscustomobject]@{ Name = 'standard'; Ini = $userIni; Games = $userGames; Profiles = @((Join-Path $script:Roaming 'Phosphor\Profiles')) })
}
foreach ($c in $phosCopies) {
    if ((Dir-Exists (Join-Path $c.Dir 'Data')) -or (Dir-Exists (Join-Path $c.Dir 'Profiles'))) {
        [void]$pSources.Add([pscustomobject]@{ Name = (Split-Path -Leaf $c.Dir); Ini = @((Join-Path $c.Dir 'Data\phosphor.ini')); Games = @((Join-Path $c.Dir 'Data\games.txt')); Profiles = @((Join-Path $c.Dir 'Profiles')) })
    }
}
$pb = Join-Path $backupRoot 'Phosphor'
$k = 0
$customLeft = New-Object System.Collections.ArrayList
foreach ($s in $pSources) {
    $k++
    $dest = $pb
    if ($pSources.Count -gt 1) { $dest = Join-Path $pb ('Copy ' + $k + ' (' + $s.Name + ')') }
    foreach ($ini in $s.Ini) { if (File-Exists $ini) { Add-Item 'file' $ini (Join-Path $dest 'phosphor.ini'); break } }
    foreach ($g in $s.Games) { if (File-Exists $g) { Add-Item 'file' $g (Join-Path $dest 'games.txt'); break } }
    $profileDirs = @($s.Profiles)
    foreach ($ini in $s.Ini) {
        if (File-Exists $ini) {
            $text = ''
            try { $text = [IO.File]::ReadAllText($ini) } catch {}
            $m = [regex]::Match($text, '(?im)^\s*profiles\s*=\s*(.+?)\s*$')
            if ($m.Success -and (Dir-Exists $m.Groups[1].Value)) { $profileDirs += $m.Groups[1].Value; [void]$customLeft.Add($m.Groups[1].Value) }
        }
    }
    foreach ($pd in $profileDirs) { Add-Item 'tree' $pd (Join-Path $dest 'Profiles') }
}

$ok = $true
foreach ($it in $items) {
    if ($it.Kind -eq 'tree') {
        if (-not (Copy-Tree $it.Src $it.Dst)) { $ok = $false; Warn ('Could not copy ' + $it.Src) }
        elseif (-not $script:DryRun -and ((Count-Files $it.Dst) -lt (Count-Files $it.Src))) { $ok = $false; Warn ('The copy of ' + $it.Src + ' is incomplete') }
    } else {
        if (-not (Copy-One $it.Src $it.Dst)) { $ok = $false; Warn ('Could not copy ' + $it.Src) }
        elseif (-not $script:DryRun -and -not (File-Exists $it.Dst)) { $ok = $false; Warn ('The copy of ' + $it.Src + ' is missing') }
    }
}
if (-not $ok) {
    [void](Ask ("Your settings could not be saved completely, so nothing was removed.`n`nChoose another folder (for example on a different drive) and run this again.`n`nDetails: " + (($script:Warnings | Select-Object -First 3) -join "`n")) 'OK' 'Error')
    $global:RfaExit = 1
    return
}
Say ('Saved ' + $items.Count + ' settings location(s) to ' + $backupRoot) 'Green'

# How to bring the settings back.
$guide = New-Object System.Collections.ArrayList
[void]$guide.Add('HOW TO BRING YOUR SETTINGS BACK')
[void]$guide.Add('Saved ' + (Get-Date -Format 'yyyy-MM-dd HH:mm') + ' by ' + $Title)
[void]$guide.Add('')
if (Dir-Exists $fb) {
    [void]$guide.Add('FLATLINE (folder "Flatline")')
    [void]$guide.Add('1. Install or unzip Flatline, but do not start it yet.')
    [void]$guide.Add('2. Copy the folder  Flatline\AppData\Roaming\Flatline  to  ' + (Join-Path $script:Roaming 'Flatline'))
    [void]$guide.Add('   (it holds the Profiles folder: Flatline.ini and one file per game). A portable Flatline offers these on its first start; choose "In AppData".')
    [void]$guide.Add('3. Optional, a portable copy that keeps its settings in its own folder: copy the contents of  Flatline\Portable folder ...\Profiles  into  <Flatline folder>\Profiles.')
    [void]$guide.Add('4. Logs, driver-limit records and reports are in  Flatline\AppData\Local\Flatline  and  Flatline\Portable folder ...  if you want them.')
    if ($capGamesLeft.Count -gt 0) {
        [void]$guide.Add('5. DRIVER LIMITS ARE STILL SET in the NVIDIA driver for: ' + ($capGamesLeft -join ', ') + '.')
        [void]$guide.Add('   To remove them later: put  driver-backup.ini  (found in the Data or Local\Flatline folder here) into  ' + (Join-Path $script:Local 'Flatline') + '  (or <Flatline folder>\Data for a portable copy), start Flatline, and use Settings > Limiter > Remove all Flatline caps.')
    }
    [void]$guide.Add('')
}
if (Dir-Exists $pb) {
    [void]$guide.Add('PHOSPHOR (folder "Phosphor")')
    [void]$guide.Add('1. Install or unzip Phosphor and start it.')
    [void]$guide.Add('2. On the first start choose "Bring back settings" and pick the folder  Phosphor  (the one that holds phosphor.ini).')
    [void]$guide.Add('   If you kept several copies, each "Copy N" folder inside Phosphor is one.')
    [void]$guide.Add('')
}
[void]$guide.Add('Nothing in this folder is needed to run the apps. Delete it when you no longer want the settings.')
if (-not $script:DryRun) {
    New-Item -ItemType Directory -Force -Path $backupRoot | Out-Null
    Set-Content -LiteralPath (Join-Path $backupRoot 'HOW TO BRING YOUR SETTINGS BACK.txt') -Value $guide -Encoding UTF8
}

# ---- remove ----------------------------------------------------------------------------------
Say 'Removing...' 'Cyan'
foreach ($t in $flatTasks) {
    Say ('Removing the Start with Windows task ' + $t)
    if (-not $script:DryRun) { try { Unregister-ScheduledTask -TaskName $t -TaskPath '\' -Confirm:$false -ErrorAction Stop } catch { Warn ('Could not remove the task ' + $t) } }
}
foreach ($c in $flatCopies) {
    $dir = $c.Dir
    if ($c.Installed -and -not $script:DryRun) {
        $u = Join-Path $dir 'unins000.exe'
        Say ('Running the Flatline uninstaller in ' + $dir)
        try {
            Start-Process -FilePath $u -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -Wait
            $sw = [Diagnostics.Stopwatch]::StartNew()
            while ((File-Exists $u) -and $sw.Elapsed.TotalSeconds -lt 90) { Start-Sleep -Milliseconds 500 }
            Start-Sleep -Seconds 1
        } catch { Warn ('The Flatline uninstaller did not run in ' + $dir) }
    }
    # Flatline's own PresentMon.exe sits next to its license file; a PresentMon you added yourself stays.
    $ownPresentMon = (File-Exists (Join-Path $dir 'THIRD-PARTY-NOTICES.txt')) -or (File-Exists (Join-Path $dir 'PresentMon-LICENSE.txt'))
    $known = @($FlatKnownFiles)
    if ($c.Installed) { $known += @('unins000.exe', 'unins000.dat', 'unins000.msg') }
    foreach ($f in $known) { Remove-File (Join-Path $dir $f) }
    if ($ownPresentMon) { Remove-File (Join-Path $dir 'PresentMon.exe') }
    foreach ($d in 'Data', 'Profiles', 'Reports') { Remove-Tree (Join-Path $dir $d) }
    Remove-DirIfEmpty $dir
    if ((Dir-Exists $dir) -and -not $script:DryRun) { Warn ('Left ' + $dir + ': it still holds files that are not Flatline''s.') }
}
# Flatline's entry in the Apps list, if its uninstaller left it behind.
foreach ($pair in @(@('HKLM', 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}_is1'),
                    @('HKLM', 'SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}_is1'),
                    @('HKCU', 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}_is1'))) {
    $kk = Reg-Open $pair[0] $pair[1] $false
    if ($kk) {
        $kk.Close()
        $stillThere = $false
        foreach ($c in $flatCopies) { if (Dir-Exists $c.Dir) { $stillThere = $true } }
        if (-not $stillThere) { Remove-RegEntry ([pscustomobject]@{ Hive = $pair[0]; Sub = $pair[1]; Name = $null }) }
    }
}
foreach ($p in $flatUser) { Remove-Tree $p }

foreach ($e in $phosReg) {
    Remove-RegEntry $e
    if ($e.File) { Remove-File $e.File; Remove-File ($e.File + '.tmp') }
}
foreach ($c in $phosCopies) {
    $dir = $c.Dir
    foreach ($f in $PhosKnownFiles) { Remove-File (Join-Path $dir $f) }
    foreach ($d in 'Data', 'Profiles') { Remove-Tree (Join-Path $dir $d) }
    Remove-DirIfEmpty $dir
    if ((Dir-Exists $dir) -and -not $script:DryRun) { Warn ('Left ' + $dir + ': it still holds files that are not Phosphor''s.') }
}
foreach ($p in $phosUser) { Remove-Tree $p }

# ---- what was left alone, then the summary ---------------------------------------------------
$left = New-Object System.Collections.ArrayList
$docs = [Environment]::GetFolderPath('MyDocuments')
if ([string]::IsNullOrEmpty($docs)) { $docs = Join-Path $script:UserHome 'Documents' }
if (Dir-Exists (Join-Path $docs 'Flatline')) { [void]$left.Add('Flatline reports: ' + (Join-Path $docs 'Flatline')) }
if (Dir-Exists (Join-Path $docs 'Phosphor Backup')) { [void]$left.Add('Phosphor''s own backup copy: ' + (Join-Path $docs 'Phosphor Backup')) }
foreach ($cp in $customLeft) { [void]$left.Add('A profiles folder you chose in Phosphor: ' + $cp) }
if ($capGamesLeft.Count -gt 0) { [void]$left.Add('NVIDIA driver limits for: ' + ($capGamesLeft -join ', ')) }

$sum = New-Object System.Collections.ArrayList
if ($script:DryRun) { [void]$sum.Add('DRY RUN: nothing was changed.') }
else { [void]$sum.Add('Flatline and Phosphor are removed.') }
[void]$sum.Add('')
[void]$sum.Add('Your settings are saved in:')
[void]$sum.Add($backupRoot)
[void]$sum.Add('(open "HOW TO BRING YOUR SETTINGS BACK.txt" there when you reinstall)')
if ($left.Count -gt 0) { [void]$sum.Add(''); [void]$sum.Add('Left alone on purpose:'); foreach ($l in $left) { [void]$sum.Add('  ' + $l) } }
if ($script:RebootNeeded) { [void]$sum.Add(''); [void]$sum.Add('Restart Windows to finish: a game still had some files open.') }
if ($script:Warnings.Count -gt 0) { [void]$sum.Add(''); [void]$sum.Add('Some steps did not finish:'); foreach ($w in $script:Warnings) { [void]$sum.Add('  ' + $w) } }
foreach ($l in $sum) { Say $l }
if (-not $script:DryRun) {
    try { Set-Content -LiteralPath (Join-Path $backupRoot 'removal-log.txt') -Value $script:LogLines -Encoding UTF8 } catch {}
}
$icon = 'Information'
if ($script:Warnings.Count -gt 0) { $icon = 'Warning' }
[void](Ask ($sum -join "`n") 'OK' $icon)
if (-not $script:Auto -and -not $script:DryRun) { try { Start-Process -FilePath 'explorer.exe' -ArgumentList ('"' + $backupRoot + '"') } catch {} }
if ($script:Warnings.Count -gt 0) { $global:RfaExit = 2 } else { $global:RfaExit = 0 }
return
