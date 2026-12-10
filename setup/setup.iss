; setup.iss -- the setup wizard (Inno Setup 7). Built by make_setup.py, which makes the two archives and gives the version.
;
; The wizard holds the port's source and Python, and no game data. It asks for the player's APK, checks it (from_apk.py
; --check), and then runs install.py, which downloads the compiler, converts the game's code and builds it; that happens
; on the Ready page's Install button, before Inno's own install step, so a failure leaves the player on that page with the
; reason and a second try. Inno's own step only adds the shortcuts and the uninstaller.
;
; Command line, besides Inno's own: /APK=FILE and, for tests, /DOWNLOADS=FOLDER (where the tools already are),
; /JOBS=N (files compiled at a time), /KEEP=yes or no (the uninstaller's question).

#ifndef Version
  #error Run make_setup.py
#endif
#define Name "The Simpsons: Tapped Out: Untapped"
#define Short "Tapped Out Untapped"

[Setup]
AppId={{6C2B8C0E-6B0F-4F5C-9C55-7B0A5D0F4E21}
AppName={#Name}
AppVersion={#Version}
AppVerName={#Name} {#Version}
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
OutputBaseFilename={#Short} Setup {#Version}
; What install.py wants free: the build and the content the game downloads.
ExtraDiskSpaceRequired=6815744000

[Files]
Source: "{#Stage}\source.zip"; Flags: dontcopy
Source: "{#Stage}\{#PythonZip}"; Flags: dontcopy nocompression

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
WelcomeLabel2=This builds [name] on your PC from your own copy of the Android game.%n%nYou need the game's APK file from Project Springfield (teamtsto.org), version 4.70.5.
FinishedLabel=The game is ready.%n%nIts first start asks to download the rest of the game, about 4 GB. After that it starts much faster.
ReadyLabel2a=Click Install to build the game. This takes about 15 minutes on a fast PC and can take an hour on a slower one.
ReadyLabel2b=Click Install to build the game. This takes about 15 minutes on a fast PC and can take an hour on a slower one.

[Code]
var
  ApkPage: TInputFileWizardPage;
  BuildPage: TOutputProgressWizardPage;
  StopButton: TNewButton;
  Problem, StopFile: String;
  Stopping, Ready: Boolean;

function Build(const Path: String): String;
begin
  Result := AddBackslash(WizardDirValue) + 'build\' + Path;
end;

function RemovePeriod(const S: String): String;
begin
  Result := S;
  while (Result <> '') and (Result[Length(Result)] = '.') do
    SetLength(Result, Length(Result) - 1);
end;

procedure InitializeWizard;
begin
  ApkPage := CreateInputFilePage(wpInfoBefore, 'Your game file', 'Where is the APK file of the game?',
    'Choose the APK you downloaded from Project Springfield (teamtsto.org), version 4.70.5. Other versions do not work. ' +
    'The setup only reads the file.');
  ApkPage.Add('APK file:', 'Android app (*.apk)|*.apk|All files (*.*)|*.*', '.apk');
  ApkPage.Values[0] := ExpandConstant('{param:APK|}');
  if ApkPage.Values[0] = '' then
    ApkPage.Values[0] := GetPreviousData('Apk', '');
  BuildPage := CreateOutputProgressPage('Building the game',
    'You can go on using your PC. Stopping is fine too: the next try goes on from there.');
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'Apk', ApkPage.Values[0]);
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
  Ready := True;
end;

procedure OnLine(const S: String; const Error, FirstLine: Boolean);
var
  Part: TArrayOfString;
  Text: String;
  Step, Percent, I, Before: Integer;
  Weight: array[1..6] of Integer;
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
  Percent := StrToIntDef(Part[2], -1);
  if (Step < 1) or (Step > 6) or (Percent < 0) or Stopping then
    exit;
  Weight[1] := 1; Weight[2] := 14; Weight[3] := 2; Weight[4] := 36; Weight[5] := 45; Weight[6] := 2;
  Before := 0;
  for I := 1 to Step - 1 do
    Before := Before + Weight[I];
  Text := '';
  for I := 3 to GetArrayLength(Part) - 1 do
    Text := Text + ' ' + Part[I];
  BuildPage.SetText(Format('Step %d of %s:%s', [Step, Part[1], Text]), Format('%d%% of this step', [Percent]));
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
begin
  Result := False;
  if not FileExists(ApkPage.Values[0]) then begin
    SuppressibleMsgBox('Choose the APK file first.', mbError, MB_OK, IDOK);
    exit;
  end;
  WizardForm.NextButton.Enabled := False;
  try
    Prepare;
    Result := RunPython(AddQuotes(ExpandConstant('{tmp}\source\setup\from_apk.py')) + ' ' + AddQuotes(ApkPage.Values[0]) + ' --check');
  except
    Problem := RemovePeriod(GetExceptionMessage);
  finally
    WizardForm.NextButton.Enabled := True;
  end;
  if not Result then
    SuppressibleMsgBox('This file cannot be used: ' + Problem + '.', mbError, MB_OK, IDOK);
end;

{ An empty folder, or one this setup made: the uninstaller deletes the folders build and app in it. }
function CheckFolder: Boolean;
var
  Dir: String;
  Found: TFindRec;
begin
  Dir := AddBackslash(WizardDirValue);
  Result := FileExists(Dir + 'build\made-by-setup.txt') or DirExists(Dir + 'app\work-springfield');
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
        ' --stop-file ' + AddQuotes(StopFile) + ' --lines --jobs ' + ExpandConstant('{param:JOBS|0}');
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
  else if CurPageID = wpSelectDir then
    Result := CheckFolder
  else if CurPageID = wpReady then
    Result := BuildGame;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := 'APK file:' + NewLine + Space + ApkPage.Values[0] + NewLine + NewLine + MemoDirInfo;
  if MemoTasksInfo <> '' then
    Result := Result + NewLine + NewLine + MemoTasksInfo;
  Result := Result + NewLine + NewLine + 'The setup downloads about 240 MB of free tools (the compiler and libraries).';
end;

{ --- Uninstall --- }

function InitializeUninstall: Boolean;
var
  Exe: String;
  F: TFileStream;
  I: Integer;
begin
  Result := True;
  Exe := ExpandConstant('{app}\app\stable\arc_boot.exe');
  if not FileExists(Exe) then
    exit;
  { Windows can hold the file for a few seconds after the game has closed. }
  for I := 1 to 20 do begin
    try
      F := TFileStream.Create(Exe, fmOpenReadWrite or fmShareDenyNone);
      F.Free;
      exit;
    except
      Sleep(500);
    end;
  end;
  SuppressibleMsgBox('The game is running. Close it and try again.', mbError, MB_OK, IDOK);
  Result := False;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App, Keep: String;
  Found: TFindRec;
begin
  if CurUninstallStep <> usUninstall then
    exit;
  App := ExpandConstant('{app}\app\');
  Keep := ExpandConstant('{param:KEEP|}');
  if (Keep = '') and DirExists(App + 'work-springfield') then
    if SuppressibleMsgBox('Keep the downloaded game content, your settings and your sign-in for a later install?'#13#10#13#10 +
        'Your town itself is on the Project Springfield server either way.', mbConfirmation, MB_YESNO, IDYES) = IDNO then
      Keep := 'no';
  DelTree(ExpandConstant('{app}\build'), True, True, True);
  DeleteFile(ExpandConstant('{app}\Tapped Out.exe'));
  DeleteFile(ExpandConstant('{app}\Tapped Out Settings.exe'));
  DeleteFile(ExpandConstant('{app}\README.txt'));
  if Keep = 'no' then
    DelTree(ExpandConstant('{app}\app'), True, True, True)
  else if FindFirst(App + '*', Found) then
    try
      repeat
        if (Found.Name <> '.') and (Found.Name <> '..') and (CompareText(Found.Name, 'work-springfield') <> 0) and
            (CompareText(Found.Name, 'settings.ini') <> 0) and (CompareText(Found.Name, 'view.ini') <> 0) and
            (CompareText(Found.Name, 'window.ini') <> 0) then
          DelTree(App + Found.Name, Found.Attributes and FILE_ATTRIBUTE_DIRECTORY <> 0, True, True);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;
