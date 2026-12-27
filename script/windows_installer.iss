#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef AppVersionMajor
  #define AppVersionMajor "0"
#endif
#ifndef AppVersionMinor
  #define AppVersionMinor "0"
#endif
#ifndef AppVersionPatch
  #define AppVersionPatch "0"
#endif
#ifndef AppVersionBuild
  #define AppVersionBuild "0"
#endif

[Setup]
AppId={{8E009B86-B83D-40EA-9A85-12A17C379FC5}
AppName=AmneThron
AppVersion={#AppVersion}
AppVerName=AmneThron {#AppVersion}
AppPublisher=AmneThron
VersionInfoVersion={#AppVersionMajor}.{#AppVersionMinor}.{#AppVersionPatch}.{#AppVersionBuild}
VersionInfoProductVersion={#AppVersionMajor}.{#AppVersionMinor}.{#AppVersionPatch}.{#AppVersionBuild}
VersionInfoTextVersion={#AppVersion}
VersionInfoProductTextVersion={#AppVersion}
VersionInfoProductName=AmneThron
VersionInfoDescription=AmneThron Setup
VersionInfoCopyright=Throne
SourceDir=..
OutputDir=deployment\installer
OutputBaseFilename=ThroneSetup-{#AppVersion}
SetupIconFile=res\Throne.ico
UninstallDisplayName=AmneThron
UninstallDisplayIcon={app}\Throne.exe
WizardStyle=modern
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
DefaultDirName={code:DefaultInstallDir}
DirExistsWarning=no
DisableProgramGroupPage=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=force
RestartApplications=no
; Uninstall removes the associations Throne registers at runtime, so Explorer has to reload them.
ChangesAssociations=yes
Compression=lzma2/ultra64
SolidCompression=yes
LZMAUseSeparateProcess=yes
LZMANumBlockThreads=4
; The default block is 4x the dictionary (256 MB), which would leave two of the four threads idle.
LZMABlockSize=118784

[Messages]
SelectDirBrowseLabel=Choose a folder for AmneThron. Existing AmneThron installations keep their data directory.

[Files]
Source: "deployment\windows-amd64\Throne.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "deployment\windows-amd64\ThroneCore.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "deployment\windows-amd64\libcronet.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "deployment\windows-amd64\rulesets\*.srs"; DestDir: "{app}\rulesets"; Flags: ignoreversion
Source: "deployment\windows-amd64\rule-sets\Profile_*"; DestDir: "{app}\rule-sets"; Flags: ignoreversion
Source: "deployment\windows-amd64\rule-sets\Bypass_*"; DestDir: "{app}\rule-sets"; Flags: ignoreversion
Source: "deployment\windows-amd64\rule-sets\Proxy_*"; DestDir: "{app}\rule-sets"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\AmneThron"; Filename: "{app}\Throne.exe"
Name: "{autodesktop}\AmneThron"; Filename: "{app}\Throne.exe"

[Registry]
Root: HKA; Subkey: "Software\AmneThron"; ValueType: string; ValueName: "InstallPath"; ValueData: "{app}"; Flags: uninsdeletekey

[UninstallDelete]
Type: files; Name: "{app}\updater.old"

[Run]
Filename: "{app}\Throne.exe"; Description: "{cm:LaunchProgram,AmneThron}"; Flags: postinstall nowait skipifsilent

[UninstallRun]
; Removes this user's autostart task, elevated-core task and protected ThroneCore copy; asks for UAC only when one of them needs it.
Filename: "{app}\Throne.exe"; Parameters: "--elevated-helper uninstall"; Flags: runhidden waituntilterminated; RunOnceId: "RevokeCoreElevation"

[Code]
const
  LegacyUninstall = 'Microsoft\Windows\CurrentVersion\Uninstall\Throne';

var
  DeleteUserData: Boolean;

// The NSIS installer was 32-bit, so on 64-bit Windows its HKLM keys sit under WOW6432Node of this installer's 64-bit view.
function LegacyKey(const SubKey: String): String;
begin
  if IsAdminInstallMode and Is64BitInstallMode then
    Result := 'Software\WOW6432Node\' + SubKey
  else
    Result := 'Software\' + SubKey;
end;

function LegacyValue(const SubKey, Name: String; var Value: String): Boolean;
begin
  if IsAdminInstallMode then
    Result := RegQueryStringValue(HKEY_LOCAL_MACHINE, LegacyKey(SubKey), Name, Value)
  else
    Result := RegQueryStringValue(HKEY_CURRENT_USER, LegacyKey(SubKey), Name, Value);
  Result := Result and (Value <> '');
end;

function SameAsApp(const Dir: String): Boolean;
begin
  Result := CompareText(RemoveBackslashUnlessRoot(Dir), RemoveBackslashUnlessRoot(ExpandConstant('{app}'))) = 0;
end;

// Only the 0.1.x NSIS fork used this version series. Leave an original Throne installation alone.
function LegacyAmneThron(var Dir: String): Boolean;
var
  Version: String;
begin
  Result := LegacyValue(LegacyUninstall, 'DisplayVersion', Version) and
    (Pos('0.1.', Version) = 1) and LegacyValue(LegacyUninstall, 'InstallLocation', Dir) and
    (CompareText(ExtractFileName(RemoveBackslashUnlessRoot(Dir)), 'Throne') = 0) and
    FileExists(AddBackslash(Dir) + 'Throne.exe');
end;

function DefaultInstallDir(Param: String): String;
begin
  if LegacyAmneThron(Result) then
    Exit;
  if IsAdminInstallMode then
    Result := ExpandConstant('{autopf}\AmneThron')
  else
    Result := ExpandConstant('{localappdata}\AmneThron');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Dir, Probe, Previous: String;
  Created: Boolean;
begin
  Result := True;
  if CurPageID <> wpSelectDir then
    Exit;
  Dir := RemoveBackslashUnlessRoot(WizardDirValue);
  // Uninstalling can delete <dir>\config, so Throne must get a folder of its own.
  if (CompareText(ExtractFileName(Dir), 'AmneThron') <> 0) and
     not (LegacyAmneThron(Previous) and SameAsApp(Previous)) and
     not (RegQueryStringValue(HKA, 'Software\AmneThron', 'InstallPath', Previous) and SameAsApp(Previous)) then
  begin
    Dir := AddBackslash(Dir) + 'AmneThron';
    WizardForm.DirEdit.Text := Dir;
  end;
  if IsAdminInstallMode then
    Exit;
  Created := not DirExists(Dir);
  Probe := AddBackslash(Dir) + '.throne-write-test';
  Result := ForceDirectories(Dir) and SaveStringToFile(Probe, '', False);
  DeleteFile(Probe);
  if Created then
    RemoveDir(Dir);
  if not Result then
    SuppressibleMsgBox('You do not have permission to install to "' + Dir + '".' + #13#10#13#10 +
      'Choose a different folder, or restart Setup and choose to install for all users.', mbError, MB_OK, IDOK);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Dir: String;
begin
  if CurStep <> ssPostInstall then
    Exit;
  // Otherwise the NSIS installer's Apps & Features entry and uninstall.exe outlive the migration and remove these files.
  if LegacyAmneThron(Dir) and SameAsApp(Dir) then
  begin
    if IsAdminInstallMode then
      RegDeleteKeyIncludingSubkeys(HKEY_LOCAL_MACHINE, LegacyKey(LegacyUninstall))
    else
      RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, LegacyKey(LegacyUninstall));
    DeleteFile(ExpandConstant('{app}\uninstall.exe'));
    DeleteFile(ExpandConstant('{app}\updater.exe'));
    if LegacyValue('Throne', 'InstallPath', Dir) and SameAsApp(Dir) then
    begin
      if IsAdminInstallMode then
        RegDeleteValue(HKEY_LOCAL_MACHINE, LegacyKey('Throne'), 'InstallPath')
      else
        RegDeleteValue(HKEY_CURRENT_USER, LegacyKey('Throne'), 'InstallPath');
    end;
    DeleteFile(ExpandConstant('{autodesktop}\Throne.lnk'));
    DeleteFile(ExpandConstant('{autoprograms}\Throne\Throne.lnk'));
    RemoveDir(ExpandConstant('{autoprograms}\Throne'));
  end;
end;

procedure StopThrone;
var
  Locator, Service, Processes, Process: Variant;
  Prefix, ExePath: String;
  I: Integer;
  Stopped: Boolean;
begin
  Prefix := Lowercase(AddBackslash(ExpandConstant('{app}')));
  Stopped := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Processes := Service.ExecQuery('SELECT * FROM Win32_Process WHERE Name = ''Throne.exe'' OR Name = ''ThroneCore.exe''');
    for I := 0 to Processes.Count - 1 do
    begin
      Process := Processes.ItemIndex(I);
      if not VarIsNull(Process.ExecutablePath) then
      begin
        // Pascal Script converts a Variant to String on assignment, but not when passed as a String parameter.
        ExePath := Process.ExecutablePath;
        if Pos(Prefix, Lowercase(ExePath)) = 1 then
        begin
          Process.Terminate(0);
          Stopped := True;
        end;
      end;
    end;
  except
    Log('Could not stop Throne: ' + GetExceptionMessage);
  end;
  if Stopped then
    Sleep(1000);
end;

// Throne writes these at runtime; an entry that points at another copy by now belongs to that copy.
function PointsAtApp(const SubKey: String): Boolean;
var
  Command: String;
begin
  Result := RegQueryStringValue(HKEY_CURRENT_USER, SubKey + '\shell\open\command', '', Command) and
    (Pos(Lowercase(ExpandConstant('{app}\Throne.exe')), Lowercase(Command)) > 0);
end;

procedure RemoveOpenWith(const Ext: String);
begin
  RegDeleteValue(HKEY_CURRENT_USER, 'Software\Classes\' + Ext + '\OpenWithProgids', 'Throne.Config');
end;

procedure RemoveAssociations;
begin
  if PointsAtApp('Software\Classes\throne') then
    RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\Classes\throne');
  if PointsAtApp('Software\Classes\Applications\Throne.exe') then
    RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\Classes\Applications\Throne.exe');
  if not PointsAtApp('Software\Classes\Throne.Config') then
    Exit;
  RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\Classes\Throne.Config');
  RemoveOpenWith('.json');
  RemoveOpenWith('.conf');
  RemoveOpenWith('.yaml');
  RemoveOpenWith('.yml');
  // Claimed before 1.3.
  RemoveOpenWith('.ini');
  RemoveOpenWith('.txt');
end;

// Throne writes these to HKLM when it runs elevated, so a per-user uninstall lacks the rights to remove them.
procedure RemoveCrashDumpKey(const ExeName: String);
var
  SubKey, Folder: String;
begin
  SubKey := 'SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\' + ExeName;
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE, SubKey, 'DumpFolder', Folder) then
    Exit;
  Folder := Lowercase(AddBackslash(Folder));
  if (Pos(Lowercase(AddBackslash(ExpandConstant('{app}'))), Folder) = 1) or
     (Pos(Lowercase(ExpandConstant('{localappdata}\Throne\')), Folder) = 1) then
    RegDeleteKeyIncludingSubkeys(HKEY_LOCAL_MACHINE, SubKey);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App: String;
begin
  App := ExpandConstant('{app}');
  if CurUninstallStep = usUninstall then
  begin
    StopThrone;
    RemoveAssociations;
    RemoveCrashDumpKey('Throne.exe');
    RemoveCrashDumpKey('ThroneCore.exe');
    DeleteUserData := SuppressibleMsgBox('Also delete your AmneThron profiles, settings and logs?' + #13#10#13#10 +
      'Choose No if you plan to reinstall AmneThron later and want to keep them.', mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES;
  end
  else if (CurUninstallStep = usPostUninstall) and DeleteUserData then
  begin
    if FileExists(App + '\config\throne.db') then
      DelTree(App + '\config', True, True, True);
    // AppData may be shared with another copy, so only offer to remove the local config.
    RemoveDir(App);
  end;
end;
