; setup.iss -- the setup wizard (Inno Setup 7). Built by make_setup.py, which makes the two archives and gives the version.
;
; The wizard holds the port's source and Python, and no game data. The player chooses a version: Project Springfield
; (online, their APK) or offline on this PC (EA's own APK and a local server). It checks the APK (from_apk.py --check),
; and then runs install.py, which downloads the tools, converts the game's code and builds it, and for the offline
; version also sets up the server and downloads the game's content from EA. That happens on the Ready page's Install
; button, before Inno's own install step, so a failure leaves the player on that page with the reason and a second try.
; Inno's own step only adds the shortcuts and the uninstaller.
;
; Command line, besides Inno's own: /SERVER=springfield or local, /APK=FILE, /TOWN=FILE (offline: start from that town)
; and, for tests, /DOWNLOADS=FOLDER (where the tools already are), /CONTENTFROM=FOLDER (where the offline content
; already is), /JOBS=N (files compiled at a time), /KEEP=yes or no (the uninstaller's question; no deletes the offline
; town too).

#ifndef Version
  #error Run make_setup.py
#endif
; Display is what a player reads ("1.0 beta"); Version is numbers only, for Windows' own version field.
#ifndef Display
  #define Display Version
#endif
#define Name "The Simpsons: Tapped Out: Untapped"
#define Short "Tapped Out Untapped"

[Setup]
AppId={{6C2B8C0E-6B0F-4F5C-9C55-7B0A5D0F4E21}
AppName={#Name}
AppVersion={#Display}
AppVerName={#Name} {#Display}
VersionInfoVersion={#Version}
VersionInfoDescription={#Short} Setup
DefaultDirName={autopf}\{#Short}
DefaultGroupName={#Short}
DisableProgramGroupPage=yes
DisableDirPage=no
DisableWelcomePage=no
DirExistsWarning=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
WizardStyle=modern dynamic
InfoBeforeFile=about.txt
UninstallFilesDir={app}\uninstall
UninstallDisplayName={#Name}
UninstallDisplayIcon={app}\Tapped Out.exe
ArchiveExtraction=full
Compression=lzma2
SolidCompression=no
OutputDir={#Out}
OutputBaseFilename={#Short} Setup {#Display}
; What install.py wants free for the online version: the build and the content the game downloads. The offline one
; needs about 3.5 GB more; install.py checks the real figure before it starts.
ExtraDiskSpaceRequired=6815744000

[Files]
Source: "{#Stage}\source.zip"; Flags: dontcopy
Source: "{#Stage}\{#PythonZip}"; Flags: dontcopy nocompression
Source: "{#Stage}\cacert.pem"; Flags: dontcopy

; The folder is made before Inno gets to it, so it has to be told to remove it.
[Dirs]
Name: "{app}"; Flags: uninsalwaysuninstall

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Icons]
Name: "{group}\{#Short}"; Filename: "{app}\Tapped Out.exe"; WorkingDir: "{app}"
Name: "{group}\{#Short} Settings"; Filename: "{app}\Tapped Out Settings.exe"; WorkingDir: "{app}"
Name: "{autodesktop}\{#Short}"; Filename: "{app}\Tapped Out.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\Tapped Out.exe"; WorkingDir: "{app}"; Description: "{cm:LaunchProgram,{#Short}}"; Flags: nowait postinstall skipifsilent unchecked

[Messages]
WelcomeLabel1=Welcome to the setup of [name]
WelcomeLabel2=This builds [name] on your PC from your own copy of the Android game.%n%nYou need the game's APK file: Project Springfield's (teamtsto.org, version 4.70.5) to play online, or EA's own (version 4.69.5) to play offline on this PC.
FinishedLabel=The game is ready.
ReadyLabel2a=Click Install to build the game. This takes about 15 minutes on a fast PC and can take an hour on a slower one.
ReadyLabel2b=Click Install to build the game. This takes about 15 minutes on a fast PC and can take an hour on a slower one.

[Code]
var
  VersionPage: TInputOptionWizardPage;
  ApkPage, TownPage: TInputFileWizardPage;
  BuildPage: TOutputProgressWizardPage;
  StopButton: TNewButton;
  Problem, StopFile, ShownFor, InnoDiskText: String;
  Stopping, Ready: Boolean;

function Build(const Path: String): String;
begin
  Result := AddBackslash(WizardDirValue) + 'build\' + Path;
end;

function Offline: Boolean;
begin
  Result := VersionPage.SelectedValueIndex = 1;
end;

function ServerName: String;
begin
  if Offline then
    Result := 'local'
  else
    Result := 'springfield';
end;

function RemovePeriod(const S: String): String;
begin
  Result := S;
  while (Result <> '') and (Result[Length(Result)] = '.') do
    SetLength(Result, Length(Result) - 1);
end;

procedure InitializeWizard;
var
  Chosen: String;
begin
  VersionPage := CreateInputOptionPage(wpInfoBefore, 'Which version?', 'Where should your town live?',
    'You can install the other version later too, in another folder.', True, False);
  VersionPage.Add('Online, on Project Springfield. Your town is on their server; you need a Project Springfield ' +
    'account and their APK (teamtsto.org), version 4.70.5.');
  VersionPage.Add('Offline, on this PC. Your town stays on this PC and needs no account or internet once it is set ' +
    'up; you need EA''s own APK, version 4.69.5. The setup also downloads the game''s content from EA, about 3.4 GB.');
  Chosen := ExpandConstant('{param:SERVER|}');
  if Chosen = '' then
    Chosen := GetPreviousData('Server', 'springfield');
  if Chosen = 'local' then
    VersionPage.SelectedValueIndex := 1
  else
    VersionPage.SelectedValueIndex := 0;

  { Made with the longer of the two texts CurPageChanged puts there: the page leaves room for the text it starts with. }
  ApkPage := CreateInputFilePage(VersionPage.ID, 'Your game file', 'Where is the APK file of the game?',
    'Choose EA''s own APK of the game, version 4.69.5. Project Springfield''s APK and other versions do not work for ' +
    'the offline version. The setup only reads the file.');
  ApkPage.Add('APK file:', 'Android app (*.apk)|*.apk|All files (*.*)|*.*', '.apk');

  TownPage := CreateInputFilePage(ApkPage.ID, 'Your town', 'Start a new town, or bring one you have?',
    'Leave this empty to start a new town. If you have a town file, for example a backup, choose it here: the ' +
    'setup copies it and does not change the file itself.');
  TownPage.Add('Town file (optional):', 'All files (*.*)|*.*', '');
  TownPage.Values[0] := ExpandConstant('{param:TOWN|}');

  BuildPage := CreateOutputProgressPage('Building the game',
    'You can go on using your PC. Stopping is fine too: the next try goes on from there.');
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'Server', ServerName);
  SetPreviousData(PreviousDataKey, 'Apk-' + ServerName, ApkPage.Values[0]);
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = TownPage.ID) and not Offline;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if (CurPageID = ApkPage.ID) and (ShownFor <> ServerName) then begin
    { The APK each version wants, and the one chosen for it last time. }
    ShownFor := ServerName;
    if Offline then
      ApkPage.SubCaptionLabel.Caption := 'Choose EA''s own APK of the game, version 4.69.5. Project Springfield''s ' +
        'APK and other versions do not work for the offline version. The setup only reads the file.'
    else
      ApkPage.SubCaptionLabel.Caption := 'Choose the APK you downloaded from Project Springfield (teamtsto.org), ' +
        'version 4.70.5. Other versions do not work. The setup only reads the file.';
    ApkPage.Values[0] := ExpandConstant('{param:APK|}');
    if ApkPage.Values[0] = '' then
      ApkPage.Values[0] := GetPreviousData('Apk-' + ServerName, '');
  end;
  { Inno's figure is ExtraDiskSpaceRequired, the online version's; the offline one also keeps EA's content (3.4 GB). }
  if CurPageID = wpSelectDir then begin
    if InnoDiskText = '' then
      InnoDiskText := WizardForm.DiskSpaceLabel.Caption;
    if Offline then
      WizardForm.DiskSpaceLabel.Caption := 'At least 9.8 GB of free disk space is required.'
    else
      WizardForm.DiskSpaceLabel.Caption := InnoDiskText;
  end;
  if CurPageID = wpFinished then begin
    if Offline then
      WizardForm.FinishedLabel.Caption := 'The game is ready. It plays offline, with your town on this PC.' + #13#10#13#10 +
        'Its first start asks to download about 3 GB: choose Allow. That comes from this PC and takes a few minutes ' +
        'once. After that it starts much faster.'
    else
      WizardForm.FinishedLabel.Caption := 'The game is ready.' + #13#10#13#10 + 'Its first start asks to download ' +
        'the rest of the game from Project Springfield, about 4 GB. After that it starts much faster.';
    { Inno sized the label and placed the Launch box for the one-line text; the box covered the last line (seen in
      Windows Sandbox, 2026-12-10). }
    WizardForm.FinishedLabel.AdjustHeight;
    WizardForm.RunList.Top := WizardForm.FinishedLabel.Top + WizardForm.FinishedLabel.Height + ScaleY(12);
  end;
end;

{ Python and the port's source in the setup's own temporary folder, for checking the APK. }
procedure Prepare;
begin
  if Ready then
    exit;
  ExtractTemporaryFile('source.zip');
  ExtractTemporaryFile('{#PythonZip}');
  ExtractArchive(ExpandConstant('{tmp}\{#PythonZip}'), ExpandConstant('{tmp}\python'), '', True, nil);
  ExtractArchive(ExpandConstant('{tmp}\source.zip'), ExpandConstant('{tmp}\source'), '', True, nil);
  { Beside python.exe, where install.py's downloads look for it. }
  ExtractTemporaryFile('cacert.pem');
  if not CopyFile(ExpandConstant('{tmp}\cacert.pem'), ExpandConstant('{tmp}\python\cacert.pem'), False) then
    RaiseException('the certificates could not be unpacked');
  Ready := True;
end;

procedure OnLine(const S: String; const Error, FirstLine: Boolean);
var
  Part: TArrayOfString;
  Text: String;
  Step, Steps, Percent, I, Before: Integer;
  Weight: array[1..8] of Integer;
begin
  if Pos('PROBLEM: ', S) = 1 then
    Problem := Copy(S, 10, Length(S));
  if Pos('@', S) <> 1 then
    exit;
  { "@STEP STEPS PERCENT TEXT" }
  Part := StringSplit(Copy(S, 2, Length(S)), [' '], stAll);
  if GetArrayLength(Part) < 4 then
    exit;
  Step := StrToIntDef(Part[0], 0);
  Steps := StrToIntDef(Part[1], 0);
  Percent := StrToIntDef(Part[2], -1);
  if (Step < 1) or (Step > Steps) or (Steps > 8) or (Percent < 0) or Stopping then
    exit;
  { How long each step takes, in hundredths of the whole. The offline version's last step, EA's content, depends on
    the internet connection; this guesses about as long as the build. }
  if Steps = 8 then begin
    Weight[1] := 1; Weight[2] := 9; Weight[3] := 1; Weight[4] := 22; Weight[5] := 28; Weight[6] := 1; Weight[7] := 1;
    Weight[8] := 37;
  end else begin
    Weight[1] := 1; Weight[2] := 14; Weight[3] := 2; Weight[4] := 36; Weight[5] := 45; Weight[6] := 2;
  end;
  Before := 0;
  for I := 1 to Step - 1 do
    Before := Before + Weight[I];
  Text := '';
  for I := 3 to GetArrayLength(Part) - 1 do
    Text := Text + ' ' + Part[I];
  BuildPage.SetText(Format('Step %d of %d:%s', [Step, Steps, Text]), Format('%d%% of this step', [Percent]));
  BuildPage.SetProgress(Before * 100 + Weight[Step] * Percent, 10000);
end;

function RunPython(const Params: String): Boolean;
var
  Code: Integer;
begin
  Problem := '';
  Result := ExecAndLogOutput(ExpandConstant('{tmp}\python\python.exe'), '-X utf8 -u ' + Params, '', SW_HIDE,
    ewWaitUntilTerminated, Code, @OnLine) and (Code = 0);
  if not Result and (Problem = '') then
    Problem := 'it ended without giving a reason (code ' + IntToStr(Code) + ')';
end;

function CheckApk: Boolean;
var
  Extra: String;
begin
  Result := False;
  if not FileExists(ApkPage.Values[0]) then begin
    SuppressibleMsgBox('Choose the APK file first.', mbError, MB_OK, IDOK);
    exit;
  end;
  if Offline then
    Extra := ' --vanilla'
  else
    Extra := '';
  WizardForm.NextButton.Enabled := False;
  try
    Prepare;
    Result := RunPython(AddQuotes(ExpandConstant('{tmp}\source\setup\from_apk.py')) + ' ' +
      AddQuotes(ApkPage.Values[0]) + ' --check' + Extra);
  except
    Problem := RemovePeriod(GetExceptionMessage);
  finally
    WizardForm.NextButton.Enabled := True;
  end;
  if not Result then
    SuppressibleMsgBox('This file cannot be used: ' + Problem + '.', mbError, MB_OK, IDOK);
end;

function CheckTown: Boolean;
begin
  Result := (TownPage.Values[0] = '') or FileExists(TownPage.Values[0]);
  if not Result then
    SuppressibleMsgBox('That town file is not there. Choose it again, or leave the box empty for a new town.',
      mbError, MB_OK, IDOK);
end;

{ An empty folder, or one this setup made for the same version: the uninstaller deletes the folders build and app in it. }
{ True when a file can be made in Dir. A folder made only for the test is removed again. }
function CanWrite(Dir: String): Boolean;
var
  Made: Boolean;
begin
  Made := not DirExists(Dir);
  Result := ForceDirectories(Dir) and SaveStringToFile(Dir + '.setup-write-test', 'x', False);
  DeleteFile(Dir + '.setup-write-test');
  if Made then
    RemoveDir(Dir);
end;

function CheckFolder: Boolean;
var
  Dir: String;
  Found: TFindRec;
begin
  Dir := AddBackslash(WizardDirValue);
  { The setup runs without administrator rights, so Program Files and the like are closed to it; say so here, not after
    Install. Nick chose Program Files as a test, 2026-12-10 (it worked only because the sandbox user is an administrator). }
  if not CanWrite(Dir) then begin
    SuppressibleMsgBox('The setup cannot write to this folder: it needs administrator rights there, and the game ' +
      'keeps its settings and your town in its own folder. Choose a folder of your own, such as the one suggested.',
      mbError, MB_OK, IDOK);
    Result := False;
    exit;
  end;
  if (Offline and DirExists(Dir + 'app\work-springfield')) or (not Offline and DirExists(Dir + 'app\towns')) then begin
    SuppressibleMsgBox('This folder holds the other version of the game. Choose another folder for this one.',
      mbError, MB_OK, IDOK);
    Result := False;
    exit;
  end;
  Result := FileExists(Dir + 'build\made-by-setup.txt') or DirExists(Dir + 'app\work-springfield') or
    DirExists(Dir + 'app\towns');
  if Result then
    exit;
  Result := True;
  if FindFirst(Dir + '*', Found) then
    try
      repeat
        if (Found.Name <> '.') and (Found.Name <> '..') then
          Result := False;
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
  if not Result then
    SuppressibleMsgBox('This folder already holds other files. Choose an empty or a new folder.', mbError, MB_OK, IDOK);
end;

procedure StopClick(Sender: TObject);
begin
  if MsgBox('Stop building the game? What is done so far is kept for the next try.', mbConfirmation, MB_YESNO) <> IDYES then
    exit;
  Stopping := True;
  StopButton.Enabled := False;
  BuildPage.SetText('Stopping...', '');
  SaveStringToFile(StopFile, 'stop', False);
end;

function SetTimer(Wnd: HWND; IDEvent, Elapse: LongWord; TimerFunc: LongWord): LongWord;
  external 'SetTimer@user32.dll stdcall';
function KillTimer(Wnd: HWND; IDEvent: LongWord): BOOL;
  external 'KillTimer@user32.dll stdcall';
function EnableWindow(Wnd: HWND; Enable: BOOL): BOOL;
  external 'EnableWindow@user32.dll stdcall';
function IsWindowEnabled(Wnd: HWND): BOOL;
  external 'IsWindowEnabled@user32.dll stdcall';

procedure KeepEnabled(Wnd: HWND; Msg, IDEvent, Time: LongWord);
begin
  if not IsWindowEnabled(WizardForm.Handle) then
    EnableWindow(WizardForm.Handle, True);
end;

function BuildGame: Boolean;
var
  Params, Extra: String;
  Timer: LongWord;
begin
  Result := False;
  Stopping := False;
  StopFile := ExpandConstant('{tmp}\stop.txt');
  DeleteFile(StopFile);
  if StopButton = nil then begin
    StopButton := TNewButton.Create(BuildPage);
    StopButton.Parent := BuildPage.Surface;
    StopButton.Caption := 'Stop';
    StopButton.Width := WizardForm.CancelButton.Width;
    StopButton.Height := WizardForm.CancelButton.Height;
    StopButton.Top := BuildPage.ProgressBar.Top + BuildPage.ProgressBar.Height + ScaleY(16);
    StopButton.OnClick := @StopClick;
  end;
  StopButton.Enabled := True;
  BuildPage.SetText('Getting ready...', '');
  BuildPage.SetProgress(0, 10000);
  BuildPage.Show;
  { While it waits for a program, Inno switches the wizard window off, which leaves Stop unclickable. This timer switches
    it back on; the other buttons stay hidden or off on this page. }
  Timer := SetTimer(0, 0, 200, CreateCallback(@KeepEnabled));
  try
    try
      Prepare;
      if not ForceDirectories(Build('downloads')) then
        RaiseException('the folder could not be made');
      SaveStringToFile(Build('made-by-setup.txt'), '{#Short} {#Version}'#13#10, False);
      if DirExists(Build('source')) and not DelTree(Build('source'), True, True, True) then
        RaiseException('files of the earlier version are in use');
      ExtractArchive(ExpandConstant('{tmp}\source.zip'), Build('source'), '', True, nil);
      Extra := ExpandConstant('{param:DOWNLOADS|}');
      if Extra = '' then begin
        Extra := Build('downloads');
        CopyFile(ExpandConstant('{tmp}\{#PythonZip}'), Build('downloads\{#PythonZip}'), False);
      end;
      Params := AddQuotes(Build('source\setup\install.py')) + ' ' + AddQuotes(ApkPage.Values[0]) + ' ' +
        AddQuotes(RemoveBackslashUnlessRoot(WizardDirValue)) + ' --downloads ' + AddQuotes(Extra) +
        ' --stop-file ' + AddQuotes(StopFile) + ' --lines --jobs ' + ExpandConstant('{param:JOBS|0}') +
        ' --server ' + ServerName;
      if Offline then begin
        if TownPage.Values[0] <> '' then
          Params := Params + ' --town ' + AddQuotes(TownPage.Values[0]);
        if ExpandConstant('{param:CONTENTFROM|}') <> '' then
          Params := Params + ' --content-from ' + AddQuotes(ExpandConstant('{param:CONTENTFROM|}'));
      end;
      Result := RunPython(Params);
    except
      Problem := RemovePeriod(GetExceptionMessage);
    end;
  finally
    KillTimer(0, Timer);
    BuildPage.Hide;
  end;
  if not Result and not Stopping then
    SuppressibleMsgBox('The game could not be built: ' + Problem + '.'#13#10#13#10 +
      'You can click Install to try again; finished steps are not repeated. Details are in'#13#10 + Build('setup.log'),
      mbError, MB_OK, IDOK);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
begin
  Result := True;
  if CurPageID = ApkPage.ID then
    Result := CheckApk
  else if CurPageID = TownPage.ID then
    Result := CheckTown
  else if CurPageID = wpSelectDir then
    Result := CheckFolder
  else if CurPageID = wpReady then
    Result := BuildGame;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  if Offline then
    Result := 'Version:' + NewLine + Space + 'Offline, on this PC' + NewLine + NewLine
  else
    Result := 'Version:' + NewLine + Space + 'Online, on Project Springfield' + NewLine + NewLine;
  Result := Result + 'APK file:' + NewLine + Space + ApkPage.Values[0] + NewLine + NewLine;
  if Offline then
    if TownPage.Values[0] = '' then
      Result := Result + 'Town:' + NewLine + Space + 'a new town' + NewLine + NewLine
    else
      Result := Result + 'Town:' + NewLine + Space + TownPage.Values[0] + NewLine + NewLine;
  Result := Result + MemoDirInfo;
  if MemoTasksInfo <> '' then
    Result := Result + NewLine + NewLine + MemoTasksInfo;
  Result := Result + NewLine + NewLine + 'The setup downloads about 240 MB of free tools (the compiler and libraries).';
  if Offline then
    Result := Result + NewLine + 'Then it downloads the game''s content from EA, about 3.4 GB, and sets up the ' +
      'server that runs on this PC.';
end;

{ --- Uninstall --- }

{ True when the file can be opened for writing within ten seconds (Windows can hold one briefly after a program ends). }
function Free(const Path: String): Boolean;
var
  F: TFileStream;
  I: Integer;
begin
  Result := True;
  if not FileExists(Path) then
    exit;
  for I := 1 to 20 do begin
    try
      F := TFileStream.Create(Path, fmOpenReadWrite or fmShareDenyNone);
      F.Free;
      exit;
    except
      Sleep(500);
    end;
  end;
  Result := False;
end;

function InitializeUninstall: Boolean;
begin
  Result := Free(ExpandConstant('{app}\app\stable\arc_boot.exe')) and Free(ExpandConstant('{app}\app\python\python.exe'));
  if not Result then
    SuppressibleMsgBox('The game or its offline server is running. Close the game and try again.', mbError, MB_OK, IDOK);
end;

function Kept(const Name: String; const KeepTown: Boolean): Boolean;
begin
  Result := (CompareText(Name, 'work-springfield') = 0) or (CompareText(Name, 'work') = 0) or
    (CompareText(Name, 'content') = 0) or (CompareText(Name, 'settings.ini') = 0) or
    (CompareText(Name, 'view.ini') = 0) or (CompareText(Name, 'window.ini') = 0) or
    (KeepTown and (CompareText(Name, 'towns') = 0));
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App, Keep: String;
  KeepTown: Boolean;
  Found: TFindRec;
begin
  if CurUninstallStep <> usUninstall then
    exit;
  App := ExpandConstant('{app}\app\');
  Keep := ExpandConstant('{param:KEEP|}');
  KeepTown := Keep <> 'no';
  if (Keep = '') and DirExists(App + 'towns') then begin
    { The offline town is nowhere else: it is only deleted when the player says so twice. }
    if SuppressibleMsgBox('Keep your town, the game''s content and your settings for a later install?'#13#10#13#10 +
        'Your offline town is only on this PC.', mbConfirmation, MB_YESNO, IDYES) = IDNO then begin
      Keep := 'no';
      KeepTown := SuppressibleMsgBox('Delete your town too? It cannot be brought back afterwards.' + #13#10#13#10 +
        'No keeps the town (in ' + App + 'towns) and deletes the rest.', mbConfirmation, MB_YESNO, IDNO) = IDNO;
    end;
  end else if (Keep = '') and DirExists(App + 'work-springfield') then
    if SuppressibleMsgBox('Keep the downloaded game content, your settings and your sign-in for a later install?'#13#10#13#10 +
        'Your town itself is on the Project Springfield server either way.', mbConfirmation, MB_YESNO, IDYES) = IDNO then
      Keep := 'no';
  DelTree(ExpandConstant('{app}\build'), True, True, True);
  DeleteFile(ExpandConstant('{app}\Tapped Out.exe'));
  DeleteFile(ExpandConstant('{app}\Tapped Out Settings.exe'));
  DeleteFile(ExpandConstant('{app}\README.txt'));
  if (Keep = 'no') and not KeepTown then
    DelTree(ExpandConstant('{app}\app'), True, True, True)
  else if FindFirst(App + '*', Found) then
    try
      repeat
        if (Found.Name <> '.') and (Found.Name <> '..') and not ((Keep <> 'no') and Kept(Found.Name, True)) and
            not (KeepTown and (CompareText(Found.Name, 'towns') = 0)) then
          DelTree(App + Found.Name, Found.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0, True, True);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;
