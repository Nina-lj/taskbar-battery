$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$iscc = @(
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "找不到 ISCC.exe，先安装 Inno Setup 6" }

$cxx = Get-Command g++ -ErrorAction SilentlyContinue
if (-not $cxx) {
    $found = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter g++.exe -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) { $cxx = $found.FullName } else { throw "找不到 g++" }
} else { $cxx = $cxx.Source }

$stage = Join-Path $root "dist\stage"
New-Item -ItemType Directory -Force -Path $stage | Out-Null
$src = @(
    "main","watch","strip","flyout","menu","state","hid","poll","log","settings","sora","dualsense","xbox","btdev",
    "audio_mix","vendors","catalog","mice","audio_drv","more"
) | ForEach-Object { Join-Path $root "src\$_.cpp" }
$res = Join-Path $stage "app.res.o"
& (Join-Path (Split-Path $cxx) "windres.exe") -I (Join-Path $root "src") -c 65001 -O coff (Join-Path $root "src\app.rc") -o $res
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cxx -std=c++20 -O2 -municode -mwindows -DUNICODE -D_UNICODE "-I$(Join-Path $root 'src')" @src $res `
    -o (Join-Path $stage "TaskbarBattery.exe") `
    -static `
    -lhid -lsetupapi -lgdi32 -lgdiplus -luser32 -lole32 -luuid -lcfgmgr32 -lshell32 -lws2_32 -lbthprops -ldwmapi -luxtheme -lwinhttp
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$version = "1.1.0"
$versionFile = Get-Content (Join-Path $root "src\version.h") -Raw
if ($versionFile -match 'TB_VERSION_STR\s+"([^"]+)"') { $version = $Matches[1] }
& $iscc "/DMyAppVersion=$version" (Join-Path $PSScriptRoot "setup.iss")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Get-ChildItem (Join-Path $root "dist\*.exe") | Select-Object FullName, Length
