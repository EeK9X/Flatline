# Software drivers for the Vulkan and OpenGL tests on GitHub's Windows machines, which have none (from Phosphor's tests). For the test
# only: nothing here goes into Flatline. EeK approved both versions; don't change them without asking.
#   get_drivers.ps1 <folder>   makes <folder>\mesa\x64 and <folder>\loader\vulkan-1.dll, and sets both up on this machine
param([string]$dir)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
New-Item -ItemType Directory $dir -Force | Out-Null
$dir = (Resolve-Path $dir).Path

if (-not (Test-Path "$dir\loader\vulkan-1.dll")) {   # Kept from an earlier run.
    # Mesa's software driver, a build by pal1000 (Mesa publishes no Windows files)
    $file = "$dir\mesa.7z"
    Invoke-WebRequest 'https://github.com/pal1000/mesa-dist-win/releases/download/26.3.3/mesa3d-26.3.3-release-msvc.7z' -OutFile $file
    $got = (Get-FileHash $file -Algorithm SHA256).Hash
    if ($got -ne '13e1eac06eae95235d9fc539479e76249aae620073db2a9f3724c25a4d92f48c') { "FAIL Mesa's file has SHA-256 $got"; exit 1 }
    7z x -y $file "-o$dir\mesa" x64 | Select-Object -Last 3
    Remove-Item $file

    # Khronos' Vulkan loader, built from its source: vulkan-sdk-1.4.370.0
    $source = "$dir\loader-source"
    $commit = '664d675319b3b59671709f9af46563ac65a51e6b'
    git init -q $source
    git -C $source fetch -q --depth 1 https://github.com/KhronosGroup/Vulkan-Loader $commit
    if ($LASTEXITCODE) { "FAIL the Vulkan loader's source"; exit 1 }
    git -C $source checkout -q FETCH_HEAD
    cmake -S $source -B "$source\build" -A x64 -D UPDATE_DEPS=ON -D BUILD_TESTS=OFF | Select-Object -Last 3
    cmake --build "$source\build" --config Release --parallel | Select-Object -Last 3
    New-Item -ItemType Directory "$dir\loader" -Force | Out-Null
    Copy-Item (Get-ChildItem "$source\build" -Recurse -Filter vulkan-1.dll | Select-Object -First 1).FullName "$dir\loader"
    Remove-Item $source -Recurse -Force
}

# For every program: the loader ignores the environment in programs that run as administrator, as they do there.
$drivers = 'HKLM:\SOFTWARE\Khronos\Vulkan\Drivers'
New-Item $drivers -Force | Out-Null
New-ItemProperty $drivers "$dir\mesa\x64\lvp_icd.x86_64.json" -PropertyType DWord -Value 0 -Force | Out-Null
if (-not (Test-Path "$env:windir\System32\vulkan-1.dll")) { Copy-Item "$dir\loader\vulkan-1.dll" "$env:windir\System32" }
