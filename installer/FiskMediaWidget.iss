#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif
#define AppName "Fisk Media Widget"
#define AppExe "FiskMediaWidget.exe"

[Setup]
AppId={{A7E6A031-3F2A-4E54-9C62-D17568D210F5}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Fisk Media
DefaultDirName={localappdata}\Programs\FiskMediaWidget
DefaultGroupName=Fisk Media
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir=..\dist
OutputBaseFilename=FiskMediaWidget-Setup
SetupIconFile=..\resources\app.ico
UninstallDisplayIcon={app}\{#AppExe}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
CloseApplications=force
CloseApplicationsFilter=FiskMediaWidget.exe
RestartApplications=no

[Tasks]
Name: "autostart"; Description: "Iniciar o Fisk Media ao entrar no Windows"; GroupDescription: "Inicialização:"

[Files]
Source: "..\dist\FiskMediaWidget.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\build\_deps\json-src\LICENSE.MIT"; DestDir: "{app}\Licenses"; DestName: "nlohmann-json.txt"; Flags: ignoreversion
Source: "licenses\QRCodeGenerator.txt"; DestDir: "{app}\Licenses"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Fisk Media\Fisk Media Widget"; Filename: "{app}\{#AppExe}"; WorkingDir: "{app}"

[Registry]
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "FiskMediaWidget"; ValueData: """{app}\{#AppExe}"""; Tasks: autostart; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueName: "FiskMediaWidget"; Tasks: not autostart; Flags: deletevalue

[Run]
Filename: "{app}\{#AppExe}"; Description: "Abrir o Fisk Media Widget"; Flags: nowait postinstall skipifsilent
Filename: "{app}\{#AppExe}"; Flags: nowait; Check: WizardSilent

[Code]
function FindWindowW(ClassName, WindowName: string): HWND;
  external 'FindWindowW@user32.dll stdcall';
function PostMessageW(hWnd: HWND; Msg: UINT; wParam: LongWord; lParam: LongInt): Boolean;
  external 'PostMessageW@user32.dll stdcall';
function IsWindow(hWnd: HWND): Boolean;
  external 'IsWindow@user32.dll stdcall';

function CloseWidget(): Boolean;
var
  Window: HWND;
  Attempts: Integer;
begin
  Result := True;
  Window := FindWindowW('FiskMediaWidget.Native', 'Fisk Media');
  if Window = 0 then Exit;
  if not PostMessageW(Window, $0010, 0, 0) then begin
    Result := False;
    Exit;
  end;
  Attempts := 0;
  while IsWindow(Window) and (Attempts < 120) do begin
    Sleep(250);
    Attempts := Attempts + 1;
  end;
  Result := not IsWindow(Window);
end;

function InitializeSetup(): Boolean;
begin
  Result := CloseWidget();
  if not Result then MsgBox('Não foi possível encerrar o Fisk Media Widget.', mbError, MB_OK);
end;

function InitializeUninstall(): Boolean;
begin
  Result := CloseWidget();
  if not Result then MsgBox('Não foi possível encerrar o Fisk Media Widget.', mbError, MB_OK);
end;

