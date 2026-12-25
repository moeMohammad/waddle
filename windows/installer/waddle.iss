; Per-user installer for the Windows app. Built by windows\scripts\package.ps1:
;   ISCC /DAppVersion=<version> /O<output folder> waddle.iss
; It installs the same way as windows\scripts\install.ps1: %LOCALAPPDATA%\Programs\Waddle,
; a Start menu entry and "Open with" entries, with no admin rights. It never sets a
; file type's default app.

#ifndef AppVersion
  #error Pass /DAppVersion=<version>
#endif

[Setup]
AppId={{6F0B9C1E-4D2A-4E58-9A51-2C8E7B3D9F40}
AppName=Waddle
AppVersion={#AppVersion}
AppVerName=Waddle {#AppVersion}
AppPublisher=moeMohammad
AppPublisherURL=https://github.com/moeMohammad/waddle
AppSupportURL=https://github.com/moeMohammad/waddle/issues
AppUpdatesURL=https://github.com/moeMohammad/waddle/releases
DefaultDirName={localappdata}\Programs\Waddle
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.19041
LicenseFile=..\..\LICENSE
SetupIconFile=..\app\Assets\waddle.ico
UninstallDisplayIcon={app}\Waddle.exe
UninstallDisplayName=Waddle
OutputBaseFilename=Waddle-{#AppVersion}-windows-x64-setup
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesAssociations=yes
; Never close a running Waddle, because it may hold unsaved annotations. [Code] asks the user to
; quit it instead, because Windows can't replace files in use.
; Waddle's own updater (engine/Updates.cs, UpdateInstall) relies on this: it quits through
; the usual Save/Discard/Cancel prompts, and a hidden helper starts this installer with
; /SILENT /SUPPRESSMSGBOXES /NORESTART only once Waddle has exited, then relaunches it.
; The updater also detects an installed copy by unins000.exe next to Waddle.exe.
CloseApplications=no

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\build\app\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\Waddle"; Filename: "{app}\Waddle.exe"; Comment: "Waddle PDF reader"
Name: "{autodesktop}\Waddle"; Filename: "{app}\Waddle.exe"; Tasks: desktopicon

[Registry]
; With PrivilegesRequired=lowest, HKA is HKEY_CURRENT_USER.
Root: HKA; Subkey: "Software\Classes\Waddle.Document"; ValueType: string; ValueName: ""; ValueData: "Waddle document"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Waddle.Document\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\Waddle.exe"",0"
Root: HKA; Subkey: "Software\Classes\Waddle.Document\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\Waddle.exe"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Applications\Waddle.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "Waddle"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Applications\Waddle.exe\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\Waddle.exe"" ""%1"""
Root: HKA; Subkey: "Software\Classes\Applications\Waddle.exe\SupportedTypes"; ValueType: string; ValueName: ".pdf"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\Waddle.exe\SupportedTypes"; ValueType: string; ValueName: ".epub"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\Waddle.exe\SupportedTypes"; ValueType: string; ValueName: ".xps"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\Waddle.exe\SupportedTypes"; ValueType: string; ValueName: ".cbz"; ValueData: ""
Root: HKA; Subkey: "Software\Classes\Applications\Waddle.exe\SupportedTypes"; ValueType: string; ValueName: ".fb2"; ValueData: ""
; "Open with" only: a type's default is the value of its key, which this never sets.
Root: HKA; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: string; ValueName: "Waddle.Document"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.epub\OpenWithProgids"; ValueType: string; ValueName: "Waddle.Document"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.xps\OpenWithProgids"; ValueType: string; ValueName: "Waddle.Document"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.cbz\OpenWithProgids"; ValueType: string; ValueName: "Waddle.Document"; ValueData: ""; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\.fb2\OpenWithProgids"; ValueType: string; ValueName: "Waddle.Document"; ValueData: ""; Flags: uninsdeletevalue

[Run]
; Keep skipifsilent: after a silent install the updater's helper relaunches Waddle itself,
; so launching it here as well would start it twice.
Filename: "{app}\Waddle.exe"; Description: "{cm:LaunchProgram,Waddle}"; Flags: nowait postinstall skipifsilent

[Code]
{ Windows doesn't let anyone write to a running program, whichever version of Waddle it is. }
function WaddleIsRunning: Boolean;
var
  Exe: String;
begin
  Result := False;
  Exe := ExpandConstant('{app}\Waddle.exe');
  if FileExists(Exe) then
    try
      TFileStream.Create(Exe, fmOpenReadWrite or fmShareDenyNone).Free;
    except
      Result := True;
    end;
end;

{ False if the user cancelled, which is also the answer of a run that shows no messages. }
function AskToQuitWaddle(Question: String; Silent: Boolean): Boolean;
var
  Seconds: Integer;
begin
  { A virus scanner can hold on to a program that has just ended, such as one that is updating. }
  Seconds := 0;
  if Silent then
    while WaddleIsRunning and (Seconds < 5) do begin
      Sleep(1000);
      Seconds := Seconds + 1;
    end;

  Result := True;
  while Result and WaddleIsRunning do
    Result := SuppressibleMsgBox(FmtMessage(Question, ['Waddle']), mbError, MB_OKCANCEL, IDCANCEL) = IDOK;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  if not AskToQuitWaddle(SetupMessage(msgSetupAppRunningError), WizardSilent) then
    Result := 'Waddle is still running. Quit it, then run Setup again.';
end;

function InitializeUninstall: Boolean;
begin
  Result := AskToQuitWaddle(SetupMessage(msgUninstallAppRunningError), UninstallSilent);
end;
