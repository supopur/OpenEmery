; The Windows installer (docs/building.md "Windows installer"). Inno Setup copies the files, adds the
; shortcuts and removes everything again; the window people see is ours, oe-setup.exe (apps/oe-setup).
; It runs this setup a second time with /VERYSILENT and reads how far that is from the file in /PROGRESS.
;
; Without a window: /VERYSILENT [/GAME="folder"] [/NOEDITOR]. Exit code 1: no game, or OpenEmery runs.

#ifndef Id
  #define Id "OpenEmery"
#endif
#define UninstallKey "Software\Microsoft\Windows\CurrentVersion\Uninstall\" + Id

[Setup]
AppId={#Id}
AppName={#Id}
AppVersion={#Version}
AppVerName={#Id}
AppPublisher=OpenEmery contributors
AppPublisherURL=https://github.com/supopur/OpenEmery
VersionInfoVersion={#NumericVersion}
DefaultDirName={localappdata}\Programs\{#Id}
PrivilegesRequired=lowest
SetupArchitecture=x64
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
Compression=lzma2/max
SolidCompression=yes
SetupIconFile=OpenEmery.ico
UninstallDisplayIcon={app}\oe-game.exe
CloseApplications=no
DisableProgramGroupPage=yes

[Dirs]
; Also remove a folder that was there before, such as that of the NSIS installer.
Name: "{app}"; Flags: uninsalwaysuninstall

[InstallDelete]
; What an older version had and this one does not.
Type: filesandordirs; Name: "{app}\engine"
Type: filesandordirs; Name: "{app}\modsdk"
Type: files; Name: "{app}\oe-editor.exe"; Check: not WithEditor
Type: files; Name: "{userprograms}\{#Id} Editor.lnk"; Check: not WithEditor

[Files]
; First: the setup takes it out before anything else.
Source: "{#Setup}"; DestDir: "{app}"; DestName: "oe-setup.exe"; Flags: ignoreversion
Source: "{#Game}"; DestDir: "{app}"; DestName: "oe-game.exe"; Flags: ignoreversion; BeforeInstall: Phase('game')
Source: "{#Squasher}"; DestDir: "{app}"; DestName: "oe-bugsquasher.exe"; Flags: ignoreversion
#ifdef Online
Source: "{#Online}"; DestDir: "{app}"; DestName: "oe-online.exe"; Flags: ignoreversion
Source: "{#OnlineNotices}"; DestDir: "{app}"; DestName: "OnlineNotices.txt"; Flags: ignoreversion
#endif
Source: "{#Root}\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "{#Notices}"; DestDir: "{app}"; DestName: "ThirdParty.txt"; Flags: ignoreversion
Source: "ReadMe.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Root}\data\engine\*"; DestDir: "{app}\engine"; Flags: ignoreversion recursesubdirs
#ifdef Editor
Source: "{#Editor}"; DestDir: "{app}"; DestName: "oe-editor.exe"; Flags: ignoreversion; Check: WithEditor; BeforeInstall: Phase('editor')
#endif
Source: "{#Root}\tools\compile_mod_shaders.py"; DestDir: "{app}\modsdk"; Flags: ignoreversion; BeforeInstall: Phase('modding')
Source: "{#Root}\tools\compile_shaders.py"; DestDir: "{app}\modsdk"; Flags: ignoreversion
Source: "{#Root}\docs\modding\graphics.md"; DestDir: "{app}\modsdk"; Flags: ignoreversion
Source: "{#Root}\src\drivers\shaders\*"; DestDir: "{app}\modsdk\shaders"; Flags: ignoreversion recursesubdirs
; Included by the shaders, shared with C++.
Source: "{#Root}\src\render\include\oe\render\ray_shared.h"; DestDir: "{app}\modsdk\shaders\oe\render"; Flags: ignoreversion; AfterInstall: Phase('menu')

[Icons]
Name: "{userprograms}\{#Id}"; Filename: "{app}\oe-game.exe"; WorkingDir: "{app}"
#ifdef Editor
Name: "{userprograms}\{#Id} Editor"; Filename: "{app}\oe-editor.exe"; WorkingDir: "{app}"; Check: WithEditor
#endif

[Registry]
; oe-setup.exe writes the game's folder here, the game and the editor read it (installed_game.cpp).
Root: HKCU; Subkey: "Software\{#Id}"; ValueType: none; ValueName: "GameDirectory"; Flags: uninsdeletevalue uninsdeletekeyifempty

[Code]
var
  CurrentPhase: String;
  LastPercent: Integer;
  Removed: Boolean;

function Param(Name: String): String;
begin
  Result := ExpandConstant('{param:' + Name + '|}');
end;

function HasSwitch(Name: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/' + Name) = 0 then
      Result := True;
end;

function WithEditor: Boolean;
begin
  Result := not HasSwitch('NOEDITOR');
end;

// Runs oe-setup.exe and waits for it. Its exit code, -1 if it did not start.
function Helper(Folder, Arguments: String): Integer;
begin
  if not Exec(AddBackslash(Folder) + 'oe-setup.exe', Arguments + ' --id "{#Id}"', '', SW_SHOWNORMAL,
              ewWaitUntilTerminated, Result) then
    Result := -1;
end;

function GameArgument: String;
begin
  Result := Param('GAME');
  if Result = '' then
    Exit;
  if Result[Length(Result)] = '\' then
    Result := Result + '.'; // or it would take the quote after it along
  Result := ' --game "' + Result + '"';
end;

procedure Report;
begin
  // Best effort: the window may be reading the file right now.
  if (Param('PROGRESS') <> '') and (CurrentPhase <> '') then
    SaveStringToFile(Param('PROGRESS'), IntToStr(LastPercent) + ' ' + CurrentPhase + #13#10, True);
end;

procedure Phase(Name: String);
begin
  CurrentPhase := Name;
  Report;
end;

procedure CurInstallProgressChanged(CurProgress, MaxProgress: Integer);
var
  Percent: Integer;
begin
  Percent := Round(100.0 * CurProgress / MaxProgress);
  if Percent <> LastPercent then
  begin
    LastPercent := Percent;
    Report;
  end;
end;

function InitializeSetup: Boolean;
var
  Code: Integer;
begin
  ExtractTemporaryFile('oe-setup.exe');
  if WizardSilent then
  begin
    Code := Helper(ExpandConstant('{tmp}'), '--check' + GameArgument);
    if Code = 2 then
      Log('No Emergency 4 or 911: First Responders found; pass /GAME="folder".');
    if Code = 3 then
      Log('OpenEmery is running.');
    Result := Code = 0;
  end
  else
  begin
    Code := Helper(ExpandConstant('{tmp}'),
                   '--install --version "{#Version}" --setup "' + ExpandConstant('{srcexe}') + '"');
    if Code = -1 then
      MsgBox('Setup could not open its window. It needs 64-bit Windows 10 or newer.', mbError, MB_OK);
    Result := False; // the window has done it all
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Uninstaller: String;
begin
  if CurStep <> ssPostInstall then
    Exit;
  Helper(ExpandConstant('{app}'), '--remember' + GameArgument);
  // Take over from the NSIS installer, used up to 0.1.4. Its game folder was read just now.
  RegDeleteKeyIncludingSubkeys(HKCU, '{#UninstallKey}');
  DeleteFile(ExpandConstant('{app}\Uninstall.exe'));
  // Windows Settings removes with our window.
  Uninstaller := '"' + ExpandConstant('{uninstallexe}') + '" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART';
  RegWriteStringValue(HKCU, '{#UninstallKey}_is1', 'UninstallString', Uninstaller + ' /WINDOW');
  RegWriteStringValue(HKCU, '{#UninstallKey}_is1', 'QuietUninstallString', Uninstaller);
end;

function InitializeUninstall: Boolean;
begin
  // From a copy: the window is one of the files to remove.
  CopyFile(ExpandConstant('{app}\oe-setup.exe'), ExpandConstant('{tmp}\oe-setup.exe'), False);
  if HasSwitch('WINDOW') then
    Result := Helper(ExpandConstant('{tmp}'), '--remove') <> 1
  else
    Result := Helper(ExpandConstant('{tmp}'), '--closed') <> 3;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
    Removed := True;
end;

procedure DeinitializeUninstall;
begin
  if Removed and HasSwitch('WINDOW') then
    Helper(ExpandConstant('{tmp}'), '--removed');
end;
