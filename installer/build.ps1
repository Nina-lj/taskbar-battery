$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$dotnet = "C:\Program Files\dotnet\dotnet.exe"
$iscc = @(
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe",
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "找不到 ISCC.exe，先安装 Inno Setup 6" }

$stage = Join-Path $root "dist\app"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $root "dist") | Out-Null

$env:DOTNET_CLI_TELEMETRY_OPTOUT = "1"
& $dotnet publish (Join-Path $root "TaskbarBattery.csproj") `
    -c Release -r win-x64 --self-contained false `
    -p:DebugType=none -p:DebugSymbols=false `
    -o $stage
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $iscc (Join-Path $PSScriptRoot "setup.iss")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Get-ChildItem (Join-Path $root "dist\*.exe") | Select-Object FullName, Length
