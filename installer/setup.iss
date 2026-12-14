#ifndef MyAppVersion
#define MyAppVersion "1.0.0"
#endif

[Setup]
AppId={{8F4C2A91-6D3E-4B7A-9C15-2E7F0B6A4D18}}
AppName=任务栏电量
AppVersion={#MyAppVersion}
AppPublisher=TaskbarBattery
VersionInfoVersion={#MyAppVersion}
VersionInfoProductName=任务栏电量
DefaultDirName={localappdata}\Programs\TaskbarBattery
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=TaskbarBattery-{#MyAppVersion}-Setup
SetupIconFile=..\app.ico
UninstallDisplayIcon={app}\TaskbarBattery.exe
UninstallDisplayName=任务栏电量
Compression=lzma2/ultra
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
CloseApplications=force
RestartApplications=no
UsedUserAreasWarning=no

[Languages]
Name: "chinesesimplified"; MessagesFile: "ChineseSimplified.isl"

[Files]
Source: "https://aka.ms/dotnet/8.0/windowsdesktop-runtime-win-x64.exe"; DestDir: "{tmp}"; DestName: "windowsdesktop-runtime.exe"; ExternalSize: 56000000; Flags: external download ignoreversion; Check: not HasDesktopRuntime
Source: "..\dist\app\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Icons]
Name: "{autoprograms}\任务栏电量"; Filename: "{app}\TaskbarBattery.exe"
Name: "{autodesktop}\任务栏电量"; Filename: "{app}\TaskbarBattery.exe"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "TaskbarBattery"; ValueData: """{app}\TaskbarBattery.exe"""; Flags: uninsdeletevalue

[Run]
Filename: "{app}\TaskbarBattery.exe"; Description: "{cm:LaunchProgram,任务栏电量}"; Flags: nowait postinstall; Check: HasDesktopRuntime

[Code]
function HasDesktopRuntime: Boolean;
var
  Found: TFindRec;
begin
  Result := FindFirst(ExpandConstant('{commonpf64}\dotnet\shared\Microsoft.WindowsDesktop.App\8.*'), Found);
  if Result then
    FindClose(Found);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ResultCode: Integer;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM TaskbarBattery.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  Result := '';
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  ResultCode: Integer;
begin
  if CurUninstallStep = usUninstall then
    Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM TaskbarBattery.exe', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Code: Integer;
begin
  if (CurStep <> ssPostInstall) or HasDesktopRuntime then
    Exit;
  if (not ShellExec('', ExpandConstant('{tmp}\windowsdesktop-runtime.exe'), '/install /quiet /norestart', '', SW_SHOWNORMAL, ewWaitUntilTerminated, Code)) or
     ((Code <> 0) and (Code <> 3010)) then
    MsgBox('这台电脑没有 .NET 8 桌面运行时，而且没能装上。装完下面这个再打开任务栏电量：'#13#10'https://dotnet.microsoft.com/download/dotnet/8.0', mbError, MB_OK);
end;
