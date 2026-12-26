#define Product "Graphite Dock"
#define Exe "GraphiteDock.exe"
#define Version GetVersionNumbersString(SourcePath + "\..\stage\" + Exe)
[Setup]
AppId={{D06E2AE4-8C25-445B-A371-71332D6F464A}
AppName={#Product}
AppVersion={#Version}
AppPublisher=Graphite Dock
AppPublisherURL=https://github.com/rilawer/Graphite-Dock
DefaultDirName={localappdata}\Programs\Graphite Dock
DisableDirPage=no
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
WizardStyle=modern
SetupIconFile=..\windows\resources\Graphite.ico
UninstallDisplayIcon={app}\{#Exe}
AppMutex=Local\GraphiteDock.Windows11.Dock.Singleton
OutputDir=..\dist
OutputBaseFilename=GraphiteDock-Setup
Compression=lzma2
SolidCompression=yes

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"

[CustomMessages]
en.RecoverDock=Graphite Dock - Restore Windows taskbar
ru.RecoverDock=Graphite Dock - Вернуть панель задач Windows
en.StartAtLogin=Launch Graphite Dock when I sign in
ru.StartAtLogin=Запускать Graphite Dock при входе в Windows

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked
Name: "startup"; Description: "{cm:StartAtLogin}"; Flags: unchecked; Check: FirstInstall

[Files]
Source: "..\stage\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{cm:RecoverDock}"; Filename: "{app}\{#Exe}"; Parameters: "--restore-taskbar"
Name: "{autoprograms}\Graphite Dock"; Filename: "{app}\{#Exe}"
Name: "{autodesktop}\Graphite Dock"; Filename: "{app}\{#Exe}"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "GraphiteDock"; ValueData: """{app}\{#Exe}"""; Check: WantStartup

[Run]
Filename: "{app}\{#Exe}"; Description: "{cm:LaunchProgram,Graphite Dock}"; Flags: nowait postinstall skipifsilent

[Code]
const RunKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
function FirstInstall: Boolean;
begin
  Result := not RegValueExists(HKCU, RunKey, 'GraphiteDock');
end;

function WantStartup: Boolean;
begin
  Result := WizardIsTaskSelected('startup') or RegValueExists(HKCU, RunKey, 'GraphiteDock');
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var Cmd: String;
begin
  if Step = usUninstall then begin
    if RegQueryStringValue(HKCU, RunKey, 'GraphiteDock', Cmd) then
      if CompareText(Cmd, ExpandConstant('"{app}\{#Exe}"')) = 0 then
        RegDeleteValue(HKCU, RunKey, 'GraphiteDock');
  end;
end;
