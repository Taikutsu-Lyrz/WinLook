#ifndef PackageDir
  #error PackageDir must point to the staged WinLook application
#endif
#ifndef WebView2Installer
  #error WebView2Installer must point to the Microsoft WebView2 Evergreen Bootstrapper
#endif
#ifndef ReleaseVersion
  #define ReleaseVersion "0.2.12"
#endif

[Setup]
AppId=WinLook.ControlCenter
AppName=WinLook
AppVersion={#ReleaseVersion}
DefaultDirName={localappdata}\Programs\WinLook
DefaultGroupName=WinLook
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
CloseApplications=yes
RestartApplications=no
OutputBaseFilename=WinLook_{#ReleaseVersion}_x64-setup
UninstallDisplayIcon={app}\WinLook.exe
SetupIconFile=..\assets\WinLook.ico
Compression=lzma2/fast
SolidCompression=yes
WizardStyle=modern

[Files]
Source: "{#PackageDir}\*"; DestDir: "{app}"; Excludes: "vc_redist.x64.exe,WinLookConverter.exe,filee-cli.exe,Filee.exe,magick.exe"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#WebView2Installer}"; DestName: "MicrosoftEdgeWebview2Setup.exe"; Flags: dontcopy

[Icons]
Name: "{autoprograms}\WinLook"; Filename: "{app}\WinLook.exe"; WorkingDir: "{app}"
Name: "{userstartup}\WinLook"; Filename: "{app}\WinLook.exe"; Parameters: "--sign-in"; WorkingDir: "{app}"; Check: ShouldInstallStartupShortcut; Flags: uninsneveruninstall

[Run]
Filename: "{app}\WinLook.exe"; Parameters: "--updated"; Flags: nowait skipifnotsilent runasoriginaluser; Check: IsWinLookUpdate
Filename: "{app}\WinLook.exe"; Description: "Open WinLook"; Flags: nowait postinstall skipifsilent

[Code]
const
  WebView2Key = 'SOFTWARE\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}';
  StartupKey = 'Software\Microsoft\Windows\CurrentVersion\Run';
  StartupPreferenceKey = 'Software\WinLook\WinLook\Startup';
  StartupShortcut = '{userstartup}\WinLook.lnk';
  InstallKey = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\WinLook.ControlCenter_is1';

var
  PreviousExecutable: String;

function IsWinLookUpdate: Boolean;
begin
  Result := ExpandConstant('{param:WINLOOKUPDATE|0}') = '1';
end;

procedure InitializeWizard;
var
  PreviousLocation: String;
begin
  if RegQueryStringValue(HKCU, InstallKey, 'InstallLocation', PreviousLocation) and
    (PreviousLocation <> '') then
    PreviousExecutable := AddBackslash(PreviousLocation) + 'WinLook.exe';
end;

function IsWinLookTarget(const Path, PreviousTarget: String): Boolean;
begin
  Result := (CompareText(Path, ExpandConstant('{app}\WinLook.exe')) = 0) or
    ((PreviousTarget <> '') and (CompareText(Path, PreviousTarget) = 0));
end;

function OwnsStartupShortcut(const PreviousTarget: String): Boolean;
var
  Shell, Link: Variant;
  Path: String;
begin
  Path := ExpandConstant(StartupShortcut);
  Result := False;
  if not FileExists(Path) then Exit;
  try
    Shell := CreateOleObject('WScript.Shell');
    Link := Shell.CreateShortcut(Path);
    Result := ((Link.Arguments = '') or (Link.Arguments = '--sign-in')) and
      IsWinLookTarget(Link.TargetPath, PreviousTarget);
  except
    Log('Could not verify the WinLook startup shortcut.');
  end;
end;

function OwnsLegacyStartup(const PreviousTarget: String): Boolean;
var
  Command: String;
begin
  Result := False;
  if not RegQueryStringValue(HKCU, StartupKey, 'WinLook', Command) then Exit;
  Command := Trim(Command);
  if (Length(Command) < 3) or (Command[1] <> '"') or (Command[Length(Command)] <> '"') then Exit;
  Result := IsWinLookTarget(Copy(Command, 2, Length(Command) - 2), PreviousTarget);
end;

function ShouldInstallStartupShortcut: Boolean;
var
  Path: String;
  Enabled: Cardinal;
begin
  Path := ExpandConstant(StartupShortcut);
  if FileExists(Path) or DirExists(Path) then begin
    Result := OwnsStartupShortcut(PreviousExecutable);
    Exit;
  end;
  Result := OwnsLegacyStartup(PreviousExecutable) or
    (RegQueryDWordValue(HKCU, StartupPreferenceKey, 'Enabled', Enabled) and (Enabled <> 0));
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  ExitCode: Integer;
begin
  if CurStep <> ssPostInstall then Exit;
  if OwnsStartupShortcut('') and OwnsLegacyStartup(PreviousExecutable) then
    RegDeleteValue(HKCU, StartupKey, 'WinLook');
  if not Exec(ExpandConstant('{app}\WinLook.exe'), '--repair-startup', '', SW_HIDE,
    ewWaitUntilTerminated, ExitCode) or (ExitCode <> 0) then
    Log('WinLook could not migrate startup registration.');
end;

function HasWebView2(Root: Integer): Boolean;
var
  Version: String;
begin
  Result := RegQueryStringValue(Root, WebView2Key, 'pv', Version) and
    (Version <> '') and (Version <> '0.0.0.0');
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  ExitCode: Integer;
begin
  Result := '';
  if HasWebView2(HKCU) or HasWebView2(HKLM32) then Exit;
  ExtractTemporaryFile('MicrosoftEdgeWebview2Setup.exe');
  if not Exec(ExpandConstant('{tmp}\MicrosoftEdgeWebview2Setup.exe'), '/silent /install', '', SW_HIDE,
    ewWaitUntilTerminated, ExitCode) then
    Result := 'Windows could not start the Microsoft WebView2 installer.'
  else if not (HasWebView2(HKCU) or HasWebView2(HKLM32)) then
    Result := Format('WebView2 installation did not complete (code %d). Connect to the internet and try again.', [ExitCode]);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  ExitCode: Integer;
begin
  if CurUninstallStep <> usUninstall then Exit;
  if FileExists(ExpandConstant('{app}\WinLook.exe')) and
    (not Exec(ExpandConstant('{app}\WinLook.exe'), '--remove-startup', '', SW_HIDE,
      ewWaitUntilTerminated, ExitCode) or (ExitCode <> 0)) then
    Log('WinLook could not remove its logon task.');
  if OwnsStartupShortcut('') then
    DeleteFile(ExpandConstant(StartupShortcut));
  if OwnsLegacyStartup('') then
    RegDeleteValue(HKCU, StartupKey, 'WinLook');
end;
