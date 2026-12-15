#ifndef MyAppVersion
#define MyAppVersion "1.1.0"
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
Source: "..\dist\stage\TaskbarBattery.exe"; DestDir: "{app}"; Flags: ignoreversion

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Icons]
Name: "{autoprograms}\任务栏电量"; Filename: "{app}\TaskbarBattery.exe"; AppUserModelID: "TaskbarBattery"
Name: "{autodesktop}\任务栏电量"; Filename: "{app}\TaskbarBattery.exe"; Tasks: desktopicon; AppUserModelID: "TaskbarBattery"

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "TaskbarBattery"; ValueData: """{app}\TaskbarBattery.exe"""; Flags: uninsdeletevalue

[Run]
Filename: "{app}\TaskbarBattery.exe"; Description: "{cm:LaunchProgram,任务栏电量}"; Flags: nowait postinstall

[Code]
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

