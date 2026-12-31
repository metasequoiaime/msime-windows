type
  TMsimeFileTime = record
    dwLowDateTime: Cardinal;
    dwHighDateTime: Cardinal;
  end;
  TMsimeByHandleFileInformation = record
    dwFileAttributes: Cardinal;
    ftCreationTime: TMsimeFileTime;
    ftLastAccessTime: TMsimeFileTime;
    ftLastWriteTime: TMsimeFileTime;
    dwVolumeSerialNumber: Cardinal;
    nFileSizeHigh: Cardinal;
    nFileSizeLow: Cardinal;
    nNumberOfLinks: Cardinal;
    nFileIndexHigh: Cardinal;
    nFileIndexLow: Cardinal;
  end;

function MsimeCreateFileW(lpFileName: String; dwDesiredAccess, dwShareMode: Cardinal;
  lpSecurityAttributes: DWORD_PTR; dwCreationDisposition, dwFlagsAndAttributes: Cardinal;
  hTemplateFile: THandle): THandle;
  external 'CreateFileW@kernel32.dll stdcall';

function MsimeGetFileInformationByHandle(hFile: THandle;
  var lpFileInformation: TMsimeByHandleFileInformation): Boolean;
  external 'GetFileInformationByHandle@kernel32.dll stdcall';

function MsimeCloseHandle(hObject: THandle): Boolean;
  external 'CloseHandle@kernel32.dll stdcall';

{ 打开目录句柄取卷序列号与文件 ID，用于判断两个不同路径字符串（例如经目录联接的路径与真实路径）
  是否指向同一个物理目录。不带 FILE_FLAG_OPEN_REPARSE_POINT，让系统解析到最终目录。}
function TryGetDirIdentity(const Path: String; var VolumeSerial, IndexHigh, IndexLow: Cardinal): Boolean;
var
  Handle: THandle;
  Info: TMsimeByHandleFileInformation;
begin
  Result := False;
  if (Path = '') or (not DirExists(Path)) then
    Exit;
  { dwDesiredAccess=0 (仅查元数据), FILE_SHARE_READ|WRITE|DELETE=7, OPEN_EXISTING=3,
    FILE_FLAG_BACKUP_SEMANTICS=$02000000 }
  Handle := MsimeCreateFileW(Path, 0, $7, 0, 3, $02000000, 0);
  if MsimeGetFileInformationByHandle(Handle, Info) then
  begin
    VolumeSerial := Info.dwVolumeSerialNumber;
    IndexHigh := Info.nFileIndexHigh;
    IndexLow := Info.nFileIndexLow;
    Result := True;
  end;
  if Handle <> 0 then
    MsimeCloseHandle(Handle);
end;

function SameDirectory(const A, B: String): Boolean;
var
  NormA, NormB: String;
  VolA, HighA, LowA: Cardinal;
  VolB, HighB, LowB: Cardinal;
begin
  NormA := RemoveBackslashUnlessRoot(Trim(A));
  NormB := RemoveBackslashUnlessRoot(Trim(B));
  if (NormA = '') or (NormB = '') then
  begin
    Result := False;
    Exit;
  end;
  if CompareText(NormA, NormB) = 0 then
  begin
    Result := True;
    Exit;
  end;
  Result :=
    TryGetDirIdentity(NormA, VolA, HighA, LowA) and
    TryGetDirIdentity(NormB, VolB, HighB, LowB) and
    (VolA = VolB) and (HighA = HighB) and (LowA = LowB);
end;

{ 升级换目录时，旧配置会迁移到新目录。任一目录已有配置，就跳过安装选项。}
function UserConfigExistsBeforeInstall: Boolean;
begin
  Result := FileExists(UserConfigPath);
  if (not Result) and
     (not SameDirectory(GetDataDir(''), ResolvePreviousDataDir)) then
    Result := FileExists(AddBackslash(ResolvePreviousDataDir) + 'config.toml');
end;

function SameFileContent(const A, B: String): Boolean;
begin
  try
    Result := CompareText(GetSHA256OfFile(A), GetSHA256OfFile(B)) = 0;
  except
    Result := False;
  end;
end;

function MigratedFileConflicts(const OldDir, NewDir, FileName: String): Boolean;
begin
  Result :=
    FileExists(AddBackslash(OldDir) + FileName) and
    FileExists(AddBackslash(NewDir) + FileName) and
    (not SameFileContent(AddBackslash(OldDir) + FileName, AddBackslash(NewDir) + FileName));
end;

{ 迁移前先检查冲突。迁移时再次检查，防止目录内容在停机期间改变。
  两份内容相同说明上次迁移已经复制过去、只是没删掉源文件，重试时不算冲突。
  custom_translations.txt 同样要查：它是用户手写的翻译覆盖表，没有出厂副本，
  robocopy /MOVE 会直接用旧目录那份盖掉目标目录那份。
  msime_user.db 与 stats.db 也要查，它们的 -wal 也要比：它们是用户攒下的词库和统计，同样会被 robocopy /MOVE 直接盖掉，最近的提交可能还在 -wal 里。}
function ConfigMigrationProblem(const OldDir, NewDir: String): String;
begin
  Result := '';
  if (OldDir = '') or SameDirectory(OldDir, NewDir) or
     (not DirExists(OldDir)) then
    Exit;
  if MigratedFileConflicts(OldDir, NewDir, 'config.toml') then
    Result := '目标数据目录已有 config.toml，不能覆盖原有配置。请选择其他数据目录。'
  else if MigratedFileConflicts(OldDir, NewDir, 'custom_translations.txt') then
    Result :=
      '目标数据目录已有内容不同的 custom_translations.txt，不能覆盖原有的自定义翻译。' + #13#10 +
      '请选择其他数据目录，或先手动合并两份文件。'
  else if MigratedFileConflicts(OldDir, NewDir, 'msime_user.db') or
     MigratedFileConflicts(OldDir, NewDir, 'msime_user.db-wal') or
     MigratedFileConflicts(OldDir, NewDir, 'stats.db') or
     MigratedFileConflicts(OldDir, NewDir, 'stats.db-wal') then
    Result :=
      '目标数据目录 ' + NewDir + ' 里已有一份内容不同的用户词库（msime_user.db 或 stats.db），不能用 ' + OldDir + ' 里的那份覆盖它。' + #13#10 +
      '如果它是以前卸载时保留下来的，请先退出输入法，把其中一个目录里的这些文件连同同名的 -wal、-shm 文件一起移走或备份，然后重试。';
end;

{ 冲突检查通过后两份还同时存在，只能是上次迁移留下的相同副本，删掉源文件再搬。}
procedure DropMigratedCopy(const OldDir, NewDir, FileName: String);
begin
  if SameDirectory(OldDir, NewDir) then
    Exit;
  if FileExists(AddBackslash(OldDir) + FileName) and
     FileExists(AddBackslash(NewDir) + FileName) then
    DeleteFile(AddBackslash(OldDir) + FileName);
end;

procedure DropMigratedConfigCopy(const OldDir, NewDir: String);
begin
  if SameDirectory(OldDir, NewDir) then
    Exit;
  DropMigratedCopy(OldDir, NewDir, 'config.toml');
  DropMigratedCopy(OldDir, NewDir, 'custom_translations.txt');
end;

{ 网络页因为旧配置存在而跳过。旧配置没搬过去，新目录就会装上出厂配置，
  用户关掉的云候选会被悄悄打开，所以必须中止安装。}
function ConfigMigrationFailure(const OldDir, NewDir: String): String;
begin
  Result := '';
  if FileExists(AddBackslash(OldDir) + 'config.toml') and
     (not FileExists(AddBackslash(NewDir) + 'config.toml')) then
    Result :=
      '无法把用户配置从 ' + OldDir + ' 移动到 ' + NewDir + '。' + #13#10 +
      '请确认输入法相关进程已全部退出、目标磁盘可写，然后重试安装。' + #13#10 +
      '你的配置仍留在 ' + OldDir + '，本次安装没有改动它。';
end;

{ 自定义翻译没搬过去，新目录里就没有覆盖表，用户只会看到翻译回退成大表释义，不会有任何报错。}
function TranslationMigrationFailure(const OldDir, NewDir: String): String;
begin
  Result := '';
  if FileExists(AddBackslash(OldDir) + 'custom_translations.txt') and
     (not FileExists(AddBackslash(NewDir) + 'custom_translations.txt')) then
    Result :=
      '无法把自定义翻译 custom_translations.txt 从 ' + OldDir + ' 移动到 ' + NewDir + '。' + #13#10 +
      '请确认文件没有被其他程序占用、目标磁盘可写，然后重试安装。' + #13#10 +
      '该文件仍留在 ' + OldDir + '，本次安装没有改动它。';
end;

{ 只改本次安装新生成的 config.toml。写入失败不中止安装：此时文件已经落盘，
  中止只会留下一个缺登录任务和目录权限的半成品。改为提示用户到设置页手动关闭。}
procedure ApplyNetworkChoiceToUserConfig;
var
  Lines: TArrayOfString;
  Index: Integer;
  Trimmed: String;
  InGeneral: Boolean;
  Problem: String;
begin
  if UserConfigExistedBeforeInstall or (NetworkPage = nil) then
    Exit;
  if NetworkPage.Values[CloudCandidatesIndex] then
    Exit;

  Problem := '缺少 cloud_candidates';
  if not LoadStringsFromFile(UserConfigPath, Lines) then
    Problem := '无法读取'
  else
  begin
    InGeneral := False;
    for Index := 0 to GetArrayLength(Lines) - 1 do
    begin
      Trimmed := Trim(Lines[Index]);
      if (Length(Trimmed) > 0) and (Trimmed[1] = '[') then
        InGeneral := (Trimmed = '[general]')
      else if InGeneral and (Pos('cloud_candidates', Trimmed) = 1) then
      begin
        Lines[Index] := 'cloud_candidates = false';
        if SaveStringsToUTF8FileWithoutBOM(UserConfigPath, Lines, False) then
          Exit;
        Problem := '无法保存';
        Break;
      end;
    end;
  end;

  Log('Cannot apply cloud candidates choice to ' + UserConfigPath + ': ' + Problem);
  SuppressibleMsgBox(
    '无法把「不启用云候选」写入 ' + UserConfigPath + '（' + Problem + '）。' + #13#10 +
    '云候选目前仍是开启状态，请在安装完成后到「设置 → 输入」里关闭它。',
    mbError, MB_OK, IDOK);
end;
