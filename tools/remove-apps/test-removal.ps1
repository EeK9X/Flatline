# Tests Remove-Flatline-and-Phosphor.cmd on a Windows machine (CI runs it on windows-latest).
#   1. Fake Flatline and Phosphor copies, settings, registry values and a startup task: dry run, a
#      refused backup folder, then the real run. Checks what was saved, removed and left alone.
#   2. With -SetupExe: the real Flatline installer is installed, then removed by the tool.
# Run: pwsh tools\remove-apps\test-removal.ps1 [-SetupExe path\to\Flatline-x-setup.exe]
param([string]$SetupExe = '')

$ErrorActionPreference = 'Stop'
$tool = Join-Path $PSScriptRoot 'Remove-Flatline-and-Phosphor.cmd'
$failed = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Host ('ok    ' + $what) } else { Write-Host ('FAIL  ' + $what) -ForegroundColor Red; $script:failed++ }
}
function Run-Tool([string]$toolArgs) {
    $line = '"' + $tool + '" ' + $toolArgs
    & cmd.exe /d /s /c ('"' + $line + '"') | Out-Host
    return [int]$LASTEXITCODE
}
function Touch([string]$path, [string]$text = 'x') {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    Set-Content -LiteralPath $path -Value $text
}
function Reg-Has([string]$path, [string]$name) {
    if (-not (Test-Path -LiteralPath $path)) { return $false }
    return $null -ne (Get-Item -LiteralPath $path).GetValue($name, $null)
}

$root = Join-Path ([IO.Path]::GetTempPath()) ('rfa-test-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force -Path $root | Out-Null
$realAppData = $env:APPDATA; $realLocal = $env:LOCALAPPDATA; $realHome = $env:USERPROFILE

# ---------------------------------------------------------------- 1. fake copies
$env:APPDATA = "$root\appdata"; $env:LOCALAPPDATA = "$root\local"; $env:USERPROFILE = "$root\home"
$dl = "$root\home\Downloads"
$fl = "$dl\Flatline-1.16.99"
$ph = "$dl\Phosphor-0.7.0"
foreach ($f in 'Flatline.exe', 'FlatlinePacer.dll', 'FlatlinePacer32.dll', 'PresentMon.exe', 'PresentMon-LICENSE.txt', 'Flatline-LICENSE.txt', 'CapFrameX-LICENSE.txt', 'Flatline-portable.ini') { Touch "$fl\$f" }
Touch "$fl\Profiles\Flatline.ini" 'overlay=1'
Touch "$fl\Profiles\Apps\game.exe.ini" 'fps=100'
Touch "$fl\Data\sessions.csv" 'a,b'
Touch "$fl\Reports\report.txt" 'report'
Touch "$env:APPDATA\Flatline\Profiles\Flatline.ini" 'user profile'
Touch "$env:LOCALAPPDATA\Flatline\sessions.csv" 'log'
Touch "$env:LOCALAPPDATA\Flatline\driver-backup.ini" "# header`ngame.exe|Profile|0|0|0|0"
foreach ($f in 'Phosphor.exe', 'phosphor_layer.dll', 'phosphor_layer.json', 'phosphor_dx.dll', 'README.txt', 'my-notes.txt') { Touch "$ph\$f" }
Touch "$ph\Data\phosphor.ini" '[default]'
Touch "$ph\Data\games.txt" 'C:\games\a.exe'
Touch "$ph\Data\install.ini" 'mode=portable'
Touch "$ph\Data\vk_loader_settings.json" '{ "name": "VK_LAYER_PHOSPHOR_crt" }'
Touch "$ph\Profiles\game.ini" '[profile]'
Touch "$env:LOCALAPPDATA\Phosphor\phosphor.ini" '[default]'
Touch "$env:LOCALAPPDATA\Phosphor\games.txt" 'C:\games\b.exe'
Touch "$env:APPDATA\Phosphor\Profiles\std.ini" '[profile]'

$loaderKey = 'HKCU:\SOFTWARE\Khronos\Vulkan\LoaderSettings'
$layerKey = 'HKCU:\SOFTWARE\Khronos\Vulkan\ImplicitLayers'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$appsKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Phosphor'
$ourLoader = "$ph\Data\vk_loader_settings.json"
$otherLoader = 'C:\SomeOther\vk_loader_settings.json'
$ourLayer = "$ph\phosphor_layer.json"
$otherLayer = 'C:\Other\other_layer.json'
New-Item -Force -Path $runKey | Out-Null; New-Item -Force -Path $loaderKey | Out-Null; New-Item -Force -Path $layerKey | Out-Null
New-ItemProperty -LiteralPath $loaderKey -Name $ourLoader -Value 0 -PropertyType DWord -Force | Out-Null
New-ItemProperty -LiteralPath $loaderKey -Name $otherLoader -Value 0 -PropertyType DWord -Force | Out-Null
New-ItemProperty -LiteralPath $layerKey -Name $ourLayer -Value 0 -PropertyType DWord -Force | Out-Null
New-ItemProperty -LiteralPath $layerKey -Name $otherLayer -Value 0 -PropertyType DWord -Force | Out-Null
New-ItemProperty -LiteralPath $runKey -Name 'Phosphor' -Value ('"' + $ph + '\Phosphor.exe" --startup') -Force | Out-Null
New-ItemProperty -LiteralPath $runKey -Name 'OtherApp' -Value 'C:\Other\other.exe' -Force | Out-Null
New-Item -Force -Path $appsKey | Out-Null
New-ItemProperty -LiteralPath $appsKey -Name 'DisplayName' -Value 'Phosphor' -Force | Out-Null
$action = New-ScheduledTaskAction -Execute "$fl\Flatline.exe" -Argument '--startup'
Register-ScheduledTask -TaskName 'Flatline' -TaskPath '\' -Action $action -Trigger (New-ScheduledTaskTrigger -AtLogOn) -Force | Out-Null

$bk = "$root\backup"
New-Item -ItemType Directory -Force -Path $bk | Out-Null

Write-Host "`n== dry run"
$code = Run-Tool ('-Auto -DryRun -BackupFolder "' + $bk + '" -NoDefaultSearch -SearchRoot "' + $dl + '" -Caps Keep')
Check ($code -eq 0) "dry run exits 0 (got $code)"
Check ((Test-Path "$fl\Flatline.exe") -and (Test-Path "$ph\Phosphor.exe")) 'dry run keeps both apps'
Check (@(Get-ChildItem $bk).Count -eq 0) 'dry run writes no backup'
Check (Reg-Has $loaderKey $ourLoader) 'dry run keeps registry values'
Check ($null -ne (Get-ScheduledTask -TaskName 'Flatline' -ErrorAction SilentlyContinue)) 'dry run keeps the task'

Write-Host "`n== backup folder inside a removed folder"
$code = Run-Tool ('-Auto -BackupFolder "' + $fl + '\inside" -NoDefaultSearch -SearchRoot "' + $dl + '" -Caps Keep')
Check ($code -eq 1) "refused (exit 1, got $code)"
Check (Test-Path "$fl\Flatline.exe") 'nothing removed after the refusal'

Write-Host "`n== real run"
$code = Run-Tool ('-Auto -BackupFolder "' + $bk + '" -NoDefaultSearch -SearchRoot "' + $dl + '" -Caps Keep')
Check ($code -eq 2) "exits 2 because a folder still holds a file that is not Phosphor's (got $code)"
$b = @(Get-ChildItem $bk -Directory | Where-Object { $_.Name -like 'Flatline and Phosphor settings *' })
Check ($b.Count -eq 1) 'one backup folder'
$B = $b[0].FullName
foreach ($rel in @('Flatline\AppData\Roaming\Flatline\Profiles\Flatline.ini', 'Flatline\AppData\Local\Flatline\sessions.csv', 'Flatline\AppData\Local\Flatline\driver-backup.ini',
        'Flatline\Portable folder 1 (Flatline-1.16.99)\Profiles\Apps\game.exe.ini', 'Flatline\Portable folder 1 (Flatline-1.16.99)\Data\sessions.csv',
        'Flatline\Portable folder 1 (Flatline-1.16.99)\Reports\report.txt', 'Flatline\Portable folder 1 (Flatline-1.16.99)\Flatline-portable.ini',
        'Phosphor\Copy 1 (standard)\phosphor.ini', 'Phosphor\Copy 1 (standard)\games.txt', 'Phosphor\Copy 1 (standard)\Profiles\std.ini',
        'Phosphor\Copy 2 (Phosphor-0.7.0)\phosphor.ini', 'Phosphor\Copy 2 (Phosphor-0.7.0)\games.txt', 'Phosphor\Copy 2 (Phosphor-0.7.0)\Profiles\game.ini',
        'HOW TO BRING YOUR SETTINGS BACK.txt', 'removal-log.txt')) {
    Check (Test-Path -LiteralPath (Join-Path $B $rel)) ('saved: ' + $rel)
}
$guide = Get-Content -LiteralPath (Join-Path $B 'HOW TO BRING YOUR SETTINGS BACK.txt') -Raw
Check ($guide -match 'DRIVER LIMITS ARE STILL SET' -and $guide -match 'game\.exe') 'the guide says the driver limits are still set'
Check (-not (Test-Path $fl)) 'Flatline folder removed'
Check (-not (Test-Path "$env:APPDATA\Flatline") -and -not (Test-Path "$env:LOCALAPPDATA\Flatline")) 'Flatline AppData removed'
Check (-not (Test-Path "$env:LOCALAPPDATA\Phosphor") -and -not (Test-Path "$env:APPDATA\Phosphor")) 'Phosphor AppData removed'
Check ((Test-Path "$ph\my-notes.txt") -and -not (Test-Path "$ph\Phosphor.exe") -and -not (Test-Path "$ph\Data") -and -not (Test-Path "$ph\Profiles")) "Phosphor's files removed, a file that is not Phosphor's stays"
Check ($null -eq (Get-ScheduledTask -TaskName 'Flatline' -ErrorAction SilentlyContinue)) 'startup task removed'
Check (-not (Reg-Has $loaderKey $ourLoader)) "Phosphor's Vulkan loader value removed"
Check (Reg-Has $loaderKey $otherLoader) "another app's Vulkan loader value kept"
Check (-not (Reg-Has $layerKey $ourLayer)) "Phosphor's Vulkan layer value removed"
Check (Reg-Has $layerKey $otherLayer) "another app's Vulkan layer value kept"
Check (-not (Reg-Has $runKey 'Phosphor')) "Phosphor's start with Windows value removed"
Check (Reg-Has $runKey 'OtherApp') "another app's start with Windows value kept"
Check (-not (Test-Path $appsKey)) "Phosphor's Apps list entry removed"
Remove-ItemProperty -LiteralPath $loaderKey -Name $otherLoader -ErrorAction SilentlyContinue
Remove-ItemProperty -LiteralPath $layerKey -Name $otherLayer -ErrorAction SilentlyContinue
Remove-ItemProperty -LiteralPath $runKey -Name 'OtherApp' -ErrorAction SilentlyContinue

# ---------------------------------------------------------------- 2. the real installer
$env:APPDATA = $realAppData; $env:LOCALAPPDATA = $realLocal; $env:USERPROFILE = $realHome
if ($SetupExe) {
    Write-Host "`n== real Flatline installer"
    $inst = "$root\Flatline-installed"
    Start-Process -FilePath $SetupExe -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', ('/DIR="' + $inst + '"') -Wait
    Check ((Test-Path "$inst\Flatline.exe") -and (Test-Path "$inst\unins000.exe")) 'installed'
    Touch "$realAppData\Flatline\Profiles\Flatline.ini" 'installed profile'
    Touch "$realAppData\Flatline\Profiles\Apps\game.exe.ini" 'fps=90'
    Touch "$realLocal\Flatline\sessions.csv" 'log'
    $bk2 = "$root\backup2"
    New-Item -ItemType Directory -Force -Path $bk2 | Out-Null
    $code = Run-Tool ('-Auto -BackupFolder "' + $bk2 + '" -NoDefaultSearch -Caps Keep')
    Check ($code -eq 0) "installed copy: exits 0 (got $code)"
    Check (-not (Test-Path $inst)) 'installed copy: program folder removed'
    Check (-not (Test-Path "$realAppData\Flatline") -and -not (Test-Path "$realLocal\Flatline")) 'installed copy: AppData removed'
    $uk = Get-ChildItem 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall' -ErrorAction SilentlyContinue |
        Where-Object { $_.PSChildName -like '{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}*' }
    Check (@($uk).Count -eq 0) 'installed copy: Apps list entry removed'
    $b2 = @(Get-ChildItem $bk2 -Directory)[0].FullName
    Check (Test-Path "$b2\Flatline\AppData\Roaming\Flatline\Profiles\Apps\game.exe.ini") 'installed copy: profiles saved'
    Check (Test-Path "$b2\Flatline\AppData\Local\Flatline\sessions.csv") 'installed copy: logs saved'
}

Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
if ($failed -gt 0) { Write-Host "`n$failed check(s) failed" -ForegroundColor Red; exit 1 }
Write-Host "`nAll checks passed"
