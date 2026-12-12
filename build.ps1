# Build NyxMap from source and open it, on Windows 10/11 (x64). Run from build.cmd (double-click), build.sh (Git Bash)
# or PowerShell: powershell -ExecutionPolicy Bypass -File build.ps1 [options]
#
#   --no-install            do not install anything (the requirements are there)
#   --no-run                build only
#   --benchmark-pbr         build NyxMap and the PBR benchmark in build-pbr
#   --no-ndi                without NDI (included by default: you accept the NDI SDK License Agreement, https://ndi.video/sdk/)
#   --no-touchengine        without TouchEngine (included by default: you have accepted its SDK and TouchDesigner terms)
#   --clean                 start from an empty build folder
#   --debug                 a Debug build
#
# It installs with winget what is missing: Git, CMake, Ninja, Python, LLVM (clang, for OMT), the .NET 8 SDK and the
# Visual Studio 2022 Build Tools (C++). Qt (with aqtinstall) and FFmpeg (an LGPL build, checksummed) go to build-deps\,
# at the versions the CI uses (.github/workflows/build.yml).
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$Install = $true; $Run = $true; $Clean = $false; $Ndi = "ON"
$Tox = "ON"; $Type = "Release"; $BuildName = "build"; $Bench = $false
foreach ($a in $args) {
    switch ($a) {
        "--no-install" { $Install = $false }
        "--no-run" { $Run = $false }
        "--benchmark-pbr" { $BuildName = "build-pbr"; $Bench = $true; $Run = $false }
        "--clean" { $Clean = $true }
        "--debug" { $Type = "Debug" }
        "--accept-ndi-license" { $Ndi = "ON" }
        "--no-ndi" { $Ndi = "OFF" }
        "--accept-touchengine-license" { $Tox = "ON" }
        "--no-touchengine" { $Tox = "OFF" }
        { $_ -in "-h", "--help" } { Get-Content $PSCommandPath -TotalCount 13 | ForEach-Object { $_ -replace '^# ?', '' }; exit 0 }
        default { Write-Host "Unknown option: $a (see build.ps1 --help)" -ForegroundColor Red; exit 2 }
    }
}

function Step($text) { Write-Host "`n==> $text" -ForegroundColor Cyan }
function Fail($text) { Write-Host "`nError: $text" -ForegroundColor Red; exit 1 }
function Have($name) { [bool](Get-Command $name -ErrorAction SilentlyContinue) }
function Native($what) { if ($LASTEXITCODE -ne 0) { Fail "$what failed (exit code $LASTEXITCODE)" } }
# What winget installed is on the PATH of new windows only: read it again
function RefreshPath {
    $env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")
    foreach ($d in "$env:ProgramFiles\LLVM\bin", "$env:ProgramFiles\dotnet", "$env:ProgramFiles\CMake\bin") {
        if ((Test-Path $d) -and ($env:Path -notlike "*$d*")) { $env:Path += ";$d" }
    }
}

function HaveDotNet8Sdk {
    if (-not (Have dotnet)) { return $false }
    $sdks = @(dotnet --list-sdks)
    return ($LASTEXITCODE -eq 0 -and [bool]($sdks -match '^8\.[0-9]+\.[0-9]+\s'))
}

# --- Requirements
if ($Install) {
    $packages = @(
        @{ Id = "Git.Git"; Cmd = "git" },
        @{ Id = "Kitware.CMake"; Cmd = "cmake" },
        @{ Id = "Ninja-build.Ninja"; Cmd = "ninja" },
        @{ Id = "Python.Python.3.12"; Cmd = "py" },
        @{ Id = "LLVM.LLVM"; Cmd = "clang++" },
        @{ Id = "Microsoft.DotNet.SDK.8"; Cmd = "dotnet" }
    )
    $missing = @($packages | Where-Object {
        if ($_.Cmd -eq "dotnet") { -not (HaveDotNet8Sdk) }
        else { -not (Have $_.Cmd) -and -not ($_.Cmd -eq "py" -and (Have python)) }
    })
    if ($missing) {
        if (-not (Have winget)) {
            Fail "winget is needed to install $($missing.Id -join ', ') (App Installer, from the Microsoft Store); or install them yourself and use --no-install"
        }
        Step "Installing what is missing with winget"
        foreach ($p in $missing) {
            Write-Host "  $($p.Id)"
            winget install --id $p.Id -e --source winget --accept-package-agreements --accept-source-agreements --silent
            RefreshPath
        }
    }
}
RefreshPath
if (-not (HaveDotNet8Sdk)) { Fail "The .NET 8 SDK is needed to build OMT. Install Microsoft.DotNet.SDK.8 and rerun the build." }
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
function FindVs {
    if (-not (Test-Path $vswhere)) { return $null }
    & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
$vs = FindVs
if (-not $vs) {
    if (-not $Install) { Fail "Visual Studio 2022 (or its Build Tools) with the C++ tools is needed" }
    Step "Installing the Visual Studio 2022 Build Tools (C++), a few GB: this takes a while"
    winget install --id Microsoft.VisualStudio.2022.BuildTools -e --source winget --accept-package-agreements --accept-source-agreements `
        --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive --wait"
    $vs = FindVs
    if (-not $vs) { Fail "the C++ build tools are not found after their installation: run build again in a new window" }
}
foreach ($c in "git", "cmake", "ninja") { if (-not (Have $c)) { Fail "$c is not installed (open a new window if it was just installed)" } }
# Python by its executable's path: PowerShell names are case-insensitive, a function "py" would call itself
$launcher = Get-Command py -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$pythonExe = Get-Command python -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $launcher -and -not $pythonExe) { Fail "Python 3 is not installed" }
function Invoke-Python {
    if ($launcher) { & $launcher.Source -3 @args } else { & $pythonExe.Source @args }
}

# The compiler's environment (cl, link, the Windows SDK), for x64
Step "Visual Studio: $vs"
Import-Module (Join-Path $vs "Common7\Tools\Microsoft.VisualStudio.DevShell.dll")
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64" | Out-Null
Set-Location $PSScriptRoot
# CMake and Ninja must agree with the prefix cl emits for /showIncludes.
$env:VSLANG = "1033"

# --- The versions the CI builds with
$workflow = Get-Content .github\workflows\build.yml -Raw
function FromWorkflow($pattern, $what) {
    $m = [regex]::Match($workflow, $pattern)
    if (-not $m.Success) { Fail "$what not found in .github/workflows/build.yml" }
    $m.Groups[1].Value
}
$qtVersion = FromWorkflow "QT_VERSION:\s*'([^']+)'" "Qt version"
$qtArch = FromWorkflow "QT_ARCH:\s*'(win64_msvc[^']+)'" "Qt architecture"
$ffZip = FromWorkflow "FFMPEG_ZIP:\s*(\S+)" "FFmpeg archive"
$ffRelease = FromWorkflow "FFMPEG_RELEASE:\s*(\S+)" "FFmpeg release"
$ffSha = FromWorkflow "FFMPEG_SHA256:\s*(\S+)" "FFmpeg checksum"
$deps = Join-Path $PSScriptRoot "build-deps"
New-Item -ItemType Directory -Force $deps | Out-Null

# --- Qt (with Qt Multimedia, Qt Shader Tools, and Qt WebEngine for the Web Page generator: it needs Qt WebChannel and Qt Positioning),
# through aqtinstall
$qtDir = Join-Path $deps "Qt\$qtVersion\$($qtArch -replace '^win64_', '')"
$qtMissing = @("bin\qmake.exe", "lib\cmake\Qt6ShaderTools", "lib\cmake\Qt6Multimedia",
               "lib\cmake\Qt6WebEngineCore", "lib\cmake\Qt6WebChannel", "lib\cmake\Qt6Positioning") |
    Where-Object { -not (Test-Path (Join-Path $qtDir $_)) }
if ($qtMissing) {
    if (-not $Install) { Fail "Qt $qtVersion is not in $qtDir" }
    Step "Installing Qt $qtVersion ($qtArch, with Qt Multimedia, Qt Shader Tools and Qt WebEngine) in build-deps\Qt"
    Invoke-Python -m pip install --user --upgrade aqtinstall; Native "pip install aqtinstall"
    Invoke-Python -m aqt install-qt windows desktop $qtVersion $qtArch -m qtmultimedia qtshadertools qtwebengine qtwebchannel qtpositioning -O (Join-Path $deps "Qt"); Native "Qt installation"
}

# --- FFmpeg: the LGPL shared build the CI uses, checksummed
$ffDir = Join-Path $deps $ffZip
if (-not (Test-Path "$ffDir\bin")) {
    if (-not $Install) { Fail "FFmpeg is not in $ffDir" }
    Step "Downloading FFmpeg ($ffZip, LGPL)"
    $zip = Join-Path $deps "ffmpeg.zip"
    try {
        Invoke-WebRequest "https://github.com/BtbN/FFmpeg-Builds/releases/download/$ffRelease/$ffZip.zip" -OutFile $zip -UseBasicParsing
    } catch {
        Fail "FFmpeg download failed ($($_.Exception.Message)). The pinned build may have been removed from BtbN's releases: update FFMPEG_* in .github/workflows/build.yml"
    }
    if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $ffSha) { Fail "FFmpeg archive checksum mismatch" }
    Expand-Archive $zip -DestinationPath $deps -Force
    Remove-Item $zip
}

# --- Sources: the submodules (third_party\)
if (Test-Path .git) {
    Step "Fetching the submodules"
    git submodule update --init --recursive; Native "git submodule update"
} elseif (-not (Test-Path third_party\pxs-qt\third_party\pxs-core\third_party\miniaudio\miniaudio.h)) {
    Fail "third_party\ is empty: clone the repository with git (git clone --recurse-submodules https://github.com/PixelStereo/NyxMap.git)"
}

# --- Build
$buildDir = Join-Path $PSScriptRoot $BuildName
$rules = Join-Path $buildDir "CMakeFiles\rules.ninja"
if (Test-Path -LiteralPath $rules) {
    Invoke-Python scripts/fix_msvc_ninja_deps.py --check $rules
    if ($LASTEXITCODE -eq 2) {
        $backupName = "build-msvc-deps-backup-" + [Guid]::NewGuid().ToString("N")
        Step "Moving the build with invalid MSVC dependencies to $backupName"
        Rename-Item -LiteralPath $buildDir -NewName $backupName
    } else {
        Native "Check Ninja MSVC dependencies"
    }
}
if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
    $resolved = (Resolve-Path -LiteralPath $buildDir).Path
    if ($resolved -ne $buildDir -or ((Get-Item -LiteralPath $buildDir).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        Fail "Cannot clean an unexpected build path: $resolved"
    }
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}
$cmakeArgs = @("-S", ".", "-B", $buildDir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=$Type", "-DCMAKE_PREFIX_PATH=$qtDir",
               "-DNYXMAP_ACCEPT_TOUCHENGINE_LICENSE=$Tox", "-DFFMPEG_ROOT=$ffDir", "-DNYXMAP_BUNDLE_RUNTIMES=ON", "-DNYXMAP_ACCEPT_NDI_SDK_LICENSE=$Ndi")
Step "Configuring (cmake $($cmakeArgs -join ' '))"
cmake @cmakeArgs; Native "CMake configure"
Invoke-Python scripts/fix_msvc_ninja_deps.py $rules; Native "Configure Ninja MSVC dependencies"
Step "Building"
$buildArgs = @("--build", $buildDir)
if ($Bench) { $buildArgs += @("--target", "NyxMap", "nyxmap_scene_view_bench") }
cmake @buildArgs; Native "Build"
# Deploy Qt's FFmpeg 7 DLLs alongside NyxMap's FFmpeg 8 DLLs copied by the build.
$appName = (Get-Content -LiteralPath (Join-Path $buildDir "application.json") -Raw | ConvertFrom-Json).name
$exe = Join-Path $buildDir "${appName}.exe"
$deployArgs = @(if ($Type -eq "Debug") { "--debug" } else { "--release" }) + @("--no-compiler-runtime", "-multimedia", $exe)
& "$qtDir\bin\windeployqt.exe" @deployArgs | Out-Null; Native "windeployqt"

# --- Open
if (-not (Test-Path $exe)) { Fail "$exe was not built" }
Write-Host "`nNyxMap is built: $exe" -ForegroundColor Green
if ($Run) { Start-Process $exe -WorkingDirectory $buildDir }
