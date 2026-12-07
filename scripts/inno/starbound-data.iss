const
  BasePak = 'assets\packed.pak';
  ImportSaves = 0;
  ImportSettings = 1;
  ImportMods = 2;
  ImportSongs = 3;
  ReparsePoint = $400;
  InvalidAttributes = $FFFFFFFF;

type
  TTransfer = record
    RelativePath: String;
    IsDirectory: Boolean;
    BackedUp: Boolean;
    Installed: Boolean;
  end;

var
  SourcePage: TInputQueryWizardPage;
  ImportPage: TInputOptionWizardPage;
  CopyPage: TOutputMarqueeProgressWizardPage;
  Transfers: array of TTransfer;
  SourceDir, InstallDir, StagingDir, BackupDir: String;
  DataReady, ImportFailed: Boolean;

function GetFileAttributesW(const Path: String): LongWord;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function Under(const Root, RelativePath: String): String;
begin
  Result := AddBackslash(Root) + RelativePath;
end;

function NormalizeDirectory(const Path: String): String;
begin
  Result := Trim(Path);
  if Result <> '' then begin
    StringChangeEx(Result, '/', '\', True);
    Result := RemoveBackslashUnlessRoot(ExpandFileName(Result));
  end;
end;

function HasBasePak(const Root: String): Boolean;
var
  Size: Int64;
begin
  Result := False;
  if Root <> '' then
    if FileSize64(Under(Root, BasePak), Size) then
      Result := Size > 8;
end;

function NextVdfString(const Vdf: String; var Position: Integer; var Value: String): Boolean;
begin
  Result := False;
  Value := '';
  while Position <= Length(Vdf) do begin
    if Vdf[Position] = '"' then
      Break;
    if Copy(Vdf, Position, 2) = '//' then
      while (Position <= Length(Vdf)) and (Vdf[Position] <> #10) do
        Position := Position + 1
    else
      Position := Position + 1;
  end;
  Position := Position + 1;
  while Position <= Length(Vdf) do begin
    if Vdf[Position] = '"' then begin
      Position := Position + 1;
      Result := True;
      Exit;
    end;
    if (Vdf[Position] = '\') and (Position < Length(Vdf)) then
      if (Vdf[Position + 1] = '\') or (Vdf[Position + 1] = '"') then
        Position := Position + 1;
    Value := Value + Vdf[Position];
    Position := Position + 1;
  end;
end;

function ReadVdf(const Path: String): String;
var
  Bytes: AnsiString;
begin
  Result := '';
  if LoadStringFromFile(Path, Bytes) then
    Result := Utf8Decode(Bytes);
end;

function StarboundInLibrary(const LibraryDir: String): String;
var
  Manifest, InstallName, Key, Value: String;
  Position: Integer;
begin
  InstallName := 'Starbound';
  Manifest := ReadVdf(Under(LibraryDir, 'steamapps\appmanifest_211820.acf'));
  Position := 1;
  while NextVdfString(Manifest, Position, Key) do
    if CompareText(Key, 'installdir') = 0 then begin
      if NextVdfString(Manifest, Position, Value) then
        if (Value <> '') and (ExtractFileName(Value) = Value) and
          (Value <> '.') and (Value <> '..') then
          InstallName := Value;
      Break;
    end;
  Result := NormalizeDirectory(Under(LibraryDir, 'steamapps\common\' + InstallName));
  if not HasBasePak(Result) then
    Result := '';
end;

function FindSteamStarbound: String;
var
  SteamDir, Libraries, Key, LibraryDir: String;
  Position: Integer;
begin
  Result := '';
  if not RegQueryStringValue(HKCU, 'Software\Valve\Steam', 'SteamPath', SteamDir) then
    if not RegQueryStringValue(HKLM32, 'SOFTWARE\Valve\Steam', 'InstallPath', SteamDir) then
      SteamDir := ExpandConstant('{pf32}\Steam');
  SteamDir := NormalizeDirectory(SteamDir);
  if SteamDir = '' then
    Exit;
  Result := StarboundInLibrary(SteamDir);
  if Result <> '' then
    Exit;

  Libraries := ReadVdf(Under(SteamDir, 'steamapps\libraryfolders.vdf'));
  Position := 1;
  while NextVdfString(Libraries, Position, Key) do
    if CompareText(Key, 'path') = 0 then begin
      if not NextVdfString(Libraries, Position, LibraryDir) then
        Exit;
      if LibraryDir <> '' then begin
        Result := StarboundInLibrary(NormalizeDirectory(LibraryDir));
        if Result <> '' then
          Exit;
      end;
    end;
end;

procedure BrowseStarbound(Sender: TObject);
var
  Folder: String;
begin
  Folder := SourcePage.Values[0];
  if BrowseForFolder(CustomMessage('StarboundSourceDescription'), Folder, False) then
    SourcePage.Values[0] := Folder;
end;

procedure InitializeWizard;
var
  DefaultSource, Options: String;
  BrowseButton: TNewButton;
begin
  SourcePage := CreateInputQueryPage(wpSelectDir, CustomMessage('StarboundSource'),
    CustomMessage('StarboundSourceDescription'), CustomMessage('StarboundSourceHelp'));
  SourcePage.Add(CustomMessage('StarboundSource'), False);
  BrowseButton := TNewButton.Create(SourcePage);
  BrowseButton.Parent := SourcePage.Surface;
  BrowseButton.Caption := WizardForm.DirBrowseButton.Caption;
  BrowseButton.Width := WizardForm.DirBrowseButton.Width;
  BrowseButton.Height := WizardForm.DirBrowseButton.Height;
  SourcePage.Edits[0].Width := SourcePage.Edits[0].Width - BrowseButton.Width - ScaleX(8);
  BrowseButton.Left := SourcePage.Edits[0].Left + SourcePage.Edits[0].Width + ScaleX(8);
  BrowseButton.Top := SourcePage.Edits[0].Top + (SourcePage.Edits[0].Height - BrowseButton.Height) div 2;
  BrowseButton.OnClick := @BrowseStarbound;
  DefaultSource := ExpandConstant('{param:STARBOUNDDIR|}');
  if DefaultSource = '' then
    DefaultSource := FindSteamStarbound;
  SourcePage.Values[0] := DefaultSource;

  ImportPage := CreateInputOptionPage(SourcePage.ID, CustomMessage('StarboundImport'),
    CustomMessage('StarboundImportDescription'), CustomMessage('StarboundImportHelp'), False, False);
  ImportPage.Add(CustomMessage('ImportSaves'));
  ImportPage.Add(CustomMessage('ImportSettings'));
  ImportPage.Add(CustomMessage('ImportMods'));
  ImportPage.Add(CustomMessage('ImportSongs'));
  Options := ',' + Lowercase(ExpandConstant('{param:STARBOUNDIMPORT|}')) + ',';
  ImportPage.Values[ImportSaves] := Pos(',saves,', Options) > 0;
  ImportPage.Values[ImportSettings] := Pos(',settings,', Options) > 0;
  ImportPage.Values[ImportMods] := Pos(',mods,', Options) > 0;
  ImportPage.Values[ImportSongs] := Pos(',songs,', Options) > 0;

  CopyPage := CreateOutputMarqueeProgressPage(CustomMessage('ImportCopyTitle'), '');
end;

function ImportSelected: Boolean;
begin
  Result := ImportPage.Values[ImportSaves] or ImportPage.Values[ImportSettings] or
    ImportPage.Values[ImportMods] or ImportPage.Values[ImportSongs];
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := (PageID = ImportPage.ID) and (Trim(SourcePage.Values[0]) = '') and not ImportSelected;
end;

function SourceError(const SelectedSource, Target: String): String;
var
  SourcePrefix, TargetPrefix: String;
begin
  Result := '';
  if FileExists(Under(Target, 'win64\starbound.exe')) or
    FileExists(Under(Target, 'win32\starbound.exe')) then begin
    Result := CustomMessage('StarboundSeparate');
    Exit;
  end;
  if (SelectedSource = '') and HasBasePak(Target) and not ImportSelected then
    Exit;
  if not HasBasePak(SelectedSource) then begin
    Result := CustomMessage('StarboundSourceRequired');
    Exit;
  end;
  SourcePrefix := Lowercase(AddBackslash(SelectedSource));
  TargetPrefix := Lowercase(AddBackslash(Target));
  if (Pos(SourcePrefix, TargetPrefix) = 1) or (Pos(TargetPrefix, SourcePrefix) = 1) then
    Result := CustomMessage('StarboundSeparate');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  ErrorText: String;
begin
  Result := True;
  if CurPageID = SourcePage.ID then begin
    ErrorText := SourceError(NormalizeDirectory(SourcePage.Values[0]), NormalizeDirectory(WizardDirValue));
    Result := ErrorText = '';
    if not Result then
      SuppressibleMsgBox(ErrorText, mbError, MB_OK, IDOK);
  end;
end;

function GameIsRunning: Boolean;
var
  Locator, Services, Processes, Process, Executable: Variant;
  Index: Integer;
  FileName: String;
begin
  Locator := CreateOleObject('WbemScripting.SWbemLocator');
  Services := Locator.ConnectServer('.', 'root\CIMV2');
  Processes := Services.ExecQuery('SELECT ExecutablePath FROM Win32_Process WHERE ' +
    'Name = ''starbound.exe'' OR Name = ''starbound_server.exe''');
  Result := False;
  for Index := 0 to Processes.Count - 1 do begin
    Process := Processes.ItemIndex(Index);
    Executable := Process.ExecutablePath;
    if VarIsNull(Executable) then begin
      Result := True;
      Exit;
    end;
    FileName := Executable;
    if PathStartsWith(FileName, AddBackslash(SourceDir), True) or
      PathStartsWith(FileName, AddBackslash(InstallDir), True) then begin
      Result := True;
      Exit;
    end;
  end;
end;

procedure RequireGamesClosed;
begin
  if ImportSelected then
    if GameIsRunning then
      RaiseException(CustomMessage('ImportCloseGames'));
end;

procedure RequireRegularPath(const Path: String);
var
  Current, Parent: String;
  Attributes: LongWord;
begin
  Current := RemoveBackslashUnlessRoot(Path);
  while Current <> '' do begin
    Attributes := GetFileAttributesW(Current);
    if (Attributes <> InvalidAttributes) and ((Attributes and ReparsePoint) <> 0) then
      RaiseException(FmtMessage(CustomMessage('ImportLinkError'), [Current]));
    Parent := RemoveBackslashUnlessRoot(ExtractFileDir(Current));
    if Parent = Current then
      Break;
    Current := Parent;
  end;
end;

procedure MakeDirectory(const Path: String);
begin
  RequireRegularPath(Path);
  if not ForceDirectories(Path) then
    RaiseException(FmtMessage(CustomMessage('ImportFolderError'), [Path]));
end;

function NewImportDirectory(const Prefix: String): String;
var
  Candidate, Stamp: String;
  Index: Integer;
begin
  MakeDirectory(InstallDir);
  Stamp := GetDateTimeString('yyyymmdd-hhnnss', '-', ':');
  for Index := 0 to 99 do begin
    Candidate := Under(InstallDir, Prefix + Stamp + '-' + IntToStr(Index));
    if CreateDir(Candidate) then begin
      Result := Candidate;
      Exit;
    end;
    if not DirExists(Candidate) and not FileExists(Candidate) then
      Break;
  end;
  RaiseException(FmtMessage(CustomMessage('ImportFolderError'), [Candidate]));
end;

procedure CopyVerifiedFile(const Source, Target: String);
begin
  RequireRegularPath(Source);
  MakeDirectory(ExtractFileDir(Target));
  if not CopyFile(Source, Target, True) then
    RaiseException(FmtMessage(CustomMessage('ImportCopyError'), [Source]));
  if GetSHA256OfFile(Source) <> GetSHA256OfFile(Target) then
    RaiseException(FmtMessage(CustomMessage('ImportCopyError'), [Source]));
end;

procedure CopyVerifiedDirectory(const Source, Target: String);
var
  Entry: TFindRec;
begin
  RequireRegularPath(Source);
  if not DirExists(Source) then
    RaiseException(FmtMessage(CustomMessage('ImportCopyError'), [Source]));
  MakeDirectory(Target);
  if FindFirst(Under(Source, '*'), Entry) then
    try
      repeat
        if (Entry.Name <> '.') and (Entry.Name <> '..') then begin
          if (Entry.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
            CopyVerifiedDirectory(Under(Source, Entry.Name), Under(Target, Entry.Name))
          else
            CopyVerifiedFile(Under(Source, Entry.Name), Under(Target, Entry.Name));
        end;
      until not FindNext(Entry);
    finally
      FindClose(Entry);
    end;
end;

procedure AddTransfer(const RelativePath: String; IsDirectory: Boolean);
var
  Index: Integer;
begin
  Index := GetArrayLength(Transfers);
  SetArrayLength(Transfers, Index + 1);
  Transfers[Index].RelativePath := RelativePath;
  Transfers[Index].IsDirectory := IsDirectory;
end;

procedure SelectTransfer(OptionIndex: Integer; const OptionMessage, RelativePath: String; IsDirectory: Boolean);
var
  Source: String;
begin
  if not ImportPage.Values[OptionIndex] then
    Exit;
  Source := Under(SourceDir, RelativePath);
  if (IsDirectory and not DirExists(Source)) or (not IsDirectory and not FileExists(Source)) then
    RaiseException(FmtMessage(CustomMessage('ImportMissing'), [CustomMessage(OptionMessage)]));
  AddTransfer(RelativePath, IsDirectory);
end;

procedure PlanTransfers;
var
  Index, FirstSave: Integer;
  SavePaths: TArrayOfString;
begin
  SetArrayLength(Transfers, 0);
  if not HasBasePak(InstallDir) then
    AddTransfer(BasePak, False);
  if ImportPage.Values[ImportSaves] then begin
    FirstSave := GetArrayLength(Transfers);
    SavePaths := ['storage\player', 'storage\universe', 'storage\universeclient', 'storage\modstorage'];
    for Index := 0 to GetArrayLength(SavePaths) - 1 do
      if DirExists(Under(SourceDir, SavePaths[Index])) then
        AddTransfer(SavePaths[Index], True);
    if FirstSave = GetArrayLength(Transfers) then
      RaiseException(FmtMessage(CustomMessage('ImportMissing'), [CustomMessage('ImportSaves')]));
  end;
  SelectTransfer(ImportSettings, 'ImportSettings', 'storage\starbound.config', False);
  SelectTransfer(ImportMods, 'ImportMods', 'mods', True);
  SelectTransfer(ImportSongs, 'ImportSongs', 'assets\user', True);
end;

procedure CleanStaging;
begin
  if StagingDir <> '' then begin
    if not DelTree(StagingDir, True, True, True) then
      Log('Could not remove import staging directory: ' + StagingDir);
    StagingDir := '';
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Index: Integer;
  RelativePath, Source, Target: String;
begin
  CleanStaging;
  SourceDir := NormalizeDirectory(SourcePage.Values[0]);
  InstallDir := NormalizeDirectory(WizardDirValue);
  Result := SourceError(SourceDir, InstallDir);
  if Result <> '' then
    Exit;
  try
    RequireGamesClosed;
    PlanTransfers;
    if GetArrayLength(Transfers) = 0 then
      Exit;
    StagingDir := NewImportDirectory('.starbound-import-');
    CopyPage.Show;
    try
      for Index := 0 to GetArrayLength(Transfers) - 1 do begin
        RelativePath := Transfers[Index].RelativePath;
        Source := Under(SourceDir, RelativePath);
        Target := Under(StagingDir, RelativePath);
        RequireRegularPath(Under(InstallDir, RelativePath));
        CopyPage.SetText(CustomMessage('ImportCopyTitle'), RelativePath);
        if Transfers[Index].IsDirectory then
          CopyVerifiedDirectory(Source, Target)
        else
          CopyVerifiedFile(Source, Target);
      end;
      RequireGamesClosed;
    finally
      CopyPage.Hide;
    end;
  except
    Result := GetExceptionMessage;
    CleanStaging;
  end;
end;

procedure MoveOrFail(const Source, Target: String);
begin
  RequireRegularPath(Source);
  RequireRegularPath(Target);
  MakeDirectory(ExtractFileDir(Target));
  if not RenameFile(Source, Target) then
    RaiseException(FmtMessage(CustomMessage('ImportMoveError'), [Source]));
end;

procedure InstallTransfers;
var
  Index: Integer;
  RelativePath, Target: String;
begin
  RequireGamesClosed;
  for Index := 0 to GetArrayLength(Transfers) - 1 do begin
    RelativePath := Transfers[Index].RelativePath;
    Target := Under(InstallDir, RelativePath);
    RequireRegularPath(Target);
    if (RelativePath = BasePak) and HasBasePak(InstallDir) then
      Continue;
    if DirExists(Target) then
      RemoveDir(Target);
    if DirExists(Target) or FileExists(Target) then begin
      if BackupDir = '' then
        BackupDir := NewImportDirectory('Starbound-import-backup-');
      MoveOrFail(Target, Under(BackupDir, RelativePath));
      Transfers[Index].BackedUp := True;
    end;
    MoveOrFail(Under(StagingDir, RelativePath), Target);
    Transfers[Index].Installed := True;
    Log('Imported Starbound data: ' + Target);
  end;
end;

procedure RestoreTransfers;
var
  Index: Integer;
  RelativePath, Target: String;
begin
  for Index := GetArrayLength(Transfers) - 1 downto 0 do begin
    RelativePath := Transfers[Index].RelativePath;
    Target := Under(InstallDir, RelativePath);
    try
      if Transfers[Index].Installed then
        MoveOrFail(Target, Under(StagingDir, RelativePath));
      if Transfers[Index].BackedUp then
        MoveOrFail(Under(BackupDir, RelativePath), Target);
    except
      Log(GetExceptionMessage);
    end;
  end;
end;

procedure CurStepChanged(Step: TSetupStep);
var
  ErrorText: String;
begin
  if Step <> ssPostInstall then
    Exit;
  try
    InstallTransfers;
    if not HasBasePak(InstallDir) then
      RaiseException(CustomMessage('StarboundSourceRequired'));
    DataReady := True;
    if BackupDir <> '' then
      Log(FmtMessage(CustomMessage('ImportBackupHelp'), [BackupDir]));
  except
    ImportFailed := True;
    ErrorText := GetExceptionMessage;
    RestoreTransfers;
    if BackupDir <> '' then
      ErrorText := ErrorText + #13#10 + FmtMessage(CustomMessage('ImportBackupHelp'), [BackupDir]);
    Log(ErrorText);
    SuppressibleMsgBox(ErrorText, mbError, MB_OK, IDOK);
  end;
  CleanStaging;
end;

procedure DeinitializeSetup;
begin
  CleanStaging;
end;

function StarboundDataReady: Boolean;
begin
  Result := DataReady;
end;

function GetCustomSetupExitCode: Integer;
begin
  Result := 0;
  if ImportFailed then
    Result := 16;
end;
