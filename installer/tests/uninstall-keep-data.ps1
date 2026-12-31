$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$probeTimeoutSeconds = 60

function Resolve-Iscc {
    $command = Get-Command 'ISCC.exe' -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { return $command.Source }
    foreach ($version in @(7, 6)) {
        foreach ($root in @(${env:ProgramFiles(x86)}, $env:ProgramFiles, (Join-Path $env:LOCALAPPDATA 'Programs'))) {
            if (-not $root) { continue }
            $candidate = Join-Path $root "Inno Setup $version\ISCC.exe"
            if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
        }
    }
    throw '找不到 ISCC.exe'
}

function Assert-That([bool]$Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Get-Sha256([string]$Path) {
    (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}

function Get-IssConstant([string]$Text, [string]$Name) {
    $match = [regex]::Match($Text, "(?m)^\s*$Name\s*=\s*'([^']*)';")
    if (-not $match.Success) { throw "msime_setup.iss is missing the constant $Name" }
    return $match.Groups[1].Value
}

function Get-IssRoutine([string]$Text, [string]$Name) {
    $header = [regex]::Match($Text, "(?m)^(function|procedure)\s+$Name\s*[(;:]")
    if (-not $header.Success) { throw "msime_setup.iss is missing the routine signature: $Name" }
    $end = [regex]::Match($Text.Substring($header.Index), '(?m)^end;[ \t]*\r?$')
    if (-not $end.Success) { throw "msime_setup.iss has no closing end; for the routine: $Name" }
    return [pscustomobject]@{
        Name  = $Name
        Start = $header.Index
        Body  = $Text.Substring($header.Index, $end.Index + $end.Length)
    }
}

function Get-RangeNames([string]$Text, [string]$FirstName, [string]$LastName) {
    $names = @()
    $inside = $false
    foreach ($header in [regex]::Matches($Text, '(?m)^(?:function|procedure)\s+(\w+)')) {
        $name = $header.Groups[1].Value
        if ($name -eq $FirstName) { $inside = $true }
        if ($inside) { $names += $name }
        if ($name -eq $LastName) { break }
    }
    Assert-That ($names.Count -gt 0 -and $names[0] -eq $FirstName -and $names[-1] -eq $LastName) `
        "msime_setup.iss has no routine range from $FirstName to $LastName"
    return $names
}

function Get-ProbeRoutineBody($Routine) {
    if ($Routine.Name -ne 'UninstallShouldRemoveDataDir') { return $Routine.Body }
    foreach ($token in @('MsgBox(', 'UninstallSilent')) {
        $count = [regex]::Matches($Routine.Body, [regex]::Escape($token)).Count
        Assert-That ($count -eq 1) "UninstallShouldRemoveDataDir has $count occurrences of $token; the interactive probe needs exactly one"
    }
    return $Routine.Body.Replace('MsgBox(', 'ProbeMsgBox(').Replace('UninstallSilent', 'ProbeUninstallSilent')
}

$issPath = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\msime_setup.iss')).ProviderPath
$cloudChoicePath = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\cloud_choice.iss')).ProviderPath
$iss = [IO.File]::ReadAllText($issPath)

$markerName = Get-IssConstant $iss 'DataDirMarkerName'
$exclusiveTag = Get-IssConstant $iss 'DataDirExclusiveTag'
$subfolderName = Get-IssConstant $iss 'DataDirSubfolderName'
$markerHeader = [regex]::Match((Get-IssRoutine $iss 'WriteDataDirMarker').Body, "Lines\[0\]\s*:=\s*'([^']*)'").Groups[1].Value
Assert-That ($markerHeader -ne '') 'msime_setup.iss WriteDataDirMarker has no header line'

$routineNames = @(
    'IsReparsePoint', 'PathOrAncestorIsReparsePoint', 'SubtreeHasReparsePoint',
    'DataDirMarkerPath', 'DataDirHasMarker', 'DataDirMarkerIsExclusive', 'OwnsDataDirExclusively',
    'WriteDataDirMarker', 'IsPathInside', 'DirectoryIsEmpty', 'DataDirRejectionReason', 'AdoptableDataDir'
) + (Get-RangeNames $iss 'IsUserDatabaseFile' 'IsKnownAppDataItem') + @(
    'TryDeleteTree', 'DeleteDiagnosticLogs', 'DeleteKnownAppDataDir', 'RemoveDataDir', 'RemoveRuntimeAppDataItems',
    'UninstallKeepDataRequested', 'UninstallDataDirPrompt', 'UninstallShouldRemoveDataDir',
    'CleanHelpcodesExceptCustom', 'CleanAppDataExceptUserFiles', 'MigrateUserDataDir'
)
$routines = @($routineNames | ForEach-Object { Get-IssRoutine $iss $_ } | Sort-Object Start)
$routinesText = (@($routines | ForEach-Object { Get-ProbeRoutineBody $_ })) -join "`r`n`r`n"

$constantsText = @(
    "  DataDirMarkerName = '$markerName';"
    "  DataDirExclusiveTag = '$exclusiveTag';"
    "  DataDirSubfolderName = '$subfolderName';"
    '  MsimeInvalidFileAttributes = $FFFFFFFF;'
) -join "`r`n"

$probeTemplate = @'
[Setup]
AppId=MsimeUninstallKeepDataProbe
AppName=MsimeUninstallKeepDataProbe
AppVersion=1
DefaultDirName={tmp}\MsimeUninstallKeepDataProbe
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
PrivilegesRequired=lowest
CreateUninstallRegKey=no
Uninstallable=yes
Compression=none
OutputBaseFilename=uninstall-keep-data-probe

[Code]
const
@@CONSTANTS@@

var
  DataDirValue: String;
  UserConfigExistedBeforeInstall: Boolean;
  DataDirAdoptedEmpty: Boolean;
  UninstallRemovesDataDir: Boolean;
  ProbeMsgBoxCalls: Integer;
  ProbeMsgBoxButtons: Integer;
  ProbeMsgBoxText: String;
  NetworkPage: TInputOptionWizardPage;
  CloudCandidatesIndex: Integer;

function GetFileAttributesW(lpFileName: String): Cardinal;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function SetFileAttributesW(lpFileName: String; dwFileAttributes: Cardinal): Boolean;
  external 'SetFileAttributesW@kernel32.dll stdcall';

function GetDataDir(Param: String): String;
begin
  if DataDirValue = '' then
    DataDirValue := ExpandConstant('{param:TARGET|}');
  Result := DataDirValue;
end;

function ResolvePreviousDataDir: String;
begin
  Result := ExpandConstant('{param:PREVIOUS|}');
  if Result = '' then
    Result := GetDataDir('');
end;

function UserConfigPath: String;
begin
  Result := AddBackslash(GetDataDir('')) + 'config.toml';
end;

#include "@@CLOUD_CHOICE@@"

function ProbeMsgBox(Text: String; Typ: TMsgBoxType; Buttons: Integer): Integer;
begin
  ProbeMsgBoxCalls := ProbeMsgBoxCalls + 1;
  ProbeMsgBoxButtons := Buttons;
  ProbeMsgBoxText := Text;
  if CompareText(ExpandConstant('{param:ANSWER|no}'), 'yes') = 0 then
    Result := IDYES
  else
    Result := IDNO;
end;

function ProbeUninstallSilent: Boolean;
begin
  if IsUninstaller then
    Result := UninstallSilent
  else
    Result := ExpandConstant('{param:SIMSILENT|0}') = '1';
end;

@@ROUTINES@@

procedure AppendLine(const Path, Line: String);
var
  Lines: TArrayOfString;
begin
  SetArrayLength(Lines, 1);
  Lines[0] := Line;
  SaveStringsToUTF8FileWithoutBOM(Path, Lines, True);
end;

function ProbeFlag(Value: Boolean): String;
begin
  if Value then
    Result := 'True'
  else
    Result := 'False';
end;

function ProbeOneLine(Text: String): String;
begin
  Result := Text;
  StringChange(Result, #13#10, '\n');
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  StatePath: String;
begin
  StatePath := ExpandConstant('{param:STATE|}');
  if CurUninstallStep = usUninstall then
  begin
    UninstallRemovesDataDir := UninstallShouldRemoveDataDir(ResolvePreviousDataDir);
    AppendLine(StatePath, 'previous=' + ResolvePreviousDataDir);
    AppendLine(StatePath, 'keepRequested=' + ProbeFlag(UninstallKeepDataRequested));
    AppendLine(StatePath, 'silent=' + ProbeFlag(UninstallSilent));
    AppendLine(StatePath, 'removes=' + ProbeFlag(UninstallRemovesDataDir));
  end
  else if CurUninstallStep = usPostUninstall then
  begin
    if UninstallRemovesDataDir then
      RemoveDataDir(ResolvePreviousDataDir)
    else
      RemoveRuntimeAppDataItems(ResolvePreviousDataDir);
    AppendLine(StatePath, 'postUninstall=True');
  end;
end;

function InitializeSetup: Boolean;
var
  ResultPath: String;
  Reason: String;
  ConfigProblem: String;
  MigrationProblem: String;
  Lines: TArrayOfString;
begin
  Result := True;
  ResultPath := ExpandConstant('{param:RESULT|}');
  if CompareText(ExpandConstant('{param:MODE|}'), 'decide') = 0 then
  begin
    AppendLine(ResultPath, 'decision=' + ProbeFlag(UninstallShouldRemoveDataDir(ExpandConstant('{param:TARGET|}'))));
    AppendLine(ResultPath, 'msgboxCalls=' + IntToStr(ProbeMsgBoxCalls));
    AppendLine(ResultPath, 'buttons=' + IntToStr(ProbeMsgBoxButtons));
    SetArrayLength(Lines, 1);
    Lines[0] := ProbeMsgBoxText;
    SaveStringsToUTF8FileWithoutBOM(ExpandConstant('{param:TEXT|}'), Lines, False);
    SetArrayLength(Lines, 1);
    Lines[0] := UninstallDataDirPrompt(ExpandConstant('{localappdata}\metasequoiaime'));
    SaveStringsToUTF8FileWithoutBOM(ExpandConstant('{param:DEFAULTTEXT|}'), Lines, False);
    Result := False;
    exit;
  end;
  if CompareText(ExpandConstant('{param:MODE|}'), 'reinstall') <> 0 then
    exit;

  DeleteFile(ResultPath);
  DataDirValue := AdoptableDataDir(GetDataDir(''));
  AppendLine(ResultPath, 'adopted=' + GetDataDir(''));
  Reason := DataDirRejectionReason(GetDataDir(''));
  AppendLine(ResultPath, 'rejection=' + Reason);
  if Reason = '' then
  begin
    UserConfigExistedBeforeInstall := UserConfigExistsBeforeInstall;
    AppendLine(ResultPath, 'configExisted=' + ProbeFlag(UserConfigExistedBeforeInstall));
    DataDirAdoptedEmpty := OwnsDataDirExclusively(GetDataDir('')) or DirectoryIsEmpty(GetDataDir(''));
    ConfigProblem := ConfigMigrationProblem(ResolvePreviousDataDir, GetDataDir(''));
    AppendLine(ResultPath, 'configProblem=' + ProbeOneLine(ConfigProblem));
    MigrationProblem := MigrateUserDataDir(ResolvePreviousDataDir, GetDataDir(''));
    AppendLine(ResultPath, 'migrationProblem=' + ProbeOneLine(MigrationProblem));
    if (ConfigProblem = '') and (MigrationProblem = '') then
    begin
      CleanAppDataExceptUserFiles;
      WriteDataDirMarker(GetDataDir(''), DataDirAdoptedEmpty);
      AppendLine(ResultPath, 'finished=True');
    end;
  end;
  Result := False;
end;
'@

$root = Join-Path ([IO.Path]::GetTempPath()) ('msime-uninstall-keep-data-' + [Guid]::NewGuid().ToString('N'))
Assert-That ($root -notmatch '\s') "temporary path contains spaces, the probe command lines would break: $root"
$forbiddenDefault = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'metasequoiaime'))
$probeDirectory = Join-Path $root 'probe'
$probeScript = Join-Path $probeDirectory 'uninstall-keep-data-probe.iss'
$probeSetup = Join-Path $probeDirectory 'uninstall-keep-data-probe.exe'
$userFiles = @(
    'msime_user.db', 'msime_user.db-wal', 'stats.db', 'config.toml', 'config.base.toml',
    'custom_translations.txt', 'sync_state.json', 'skins\mine\skin.toml', 'helpcodes\custom\x.txt',
    'shuangpin\custom\x.toml', 'models\m\x.bin'
)
$factoryFiles = @('msime.db', 'pinyin.txt', 'assets\settings\x.png', 'logs\水杉IME诊断日志-1.log')
$factoryKeys = @('msime.db', 'pinyin.txt', 'assets', 'assets\settings', 'assets\settings\x.png', 'logs', 'logs\水杉IME诊断日志-1.log')
$runtimeKeys = @('logs', 'logs\水杉IME诊断日志-1.log')
$scenarioCount = 0
$uninstallCount = 0
$firstPhaseExitedEarlyCount = 0
$interactiveCount = 0

function Stop-ProbeProcesses([string]$Needle) {
    Assert-That ($Needle.Length -gt 20) 'refusing to match processes with a short command-line needle'
    Get-CimInstance -ClassName Win32_Process -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -and $_.CommandLine.Contains($Needle) } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
}

function Remove-StaleProbeRoots {
    $cutoff = (Get-Date).AddMinutes(-10)
    foreach ($candidate in @(Get-ChildItem -LiteralPath ([IO.Path]::GetTempPath()) -Directory -Filter 'msime-uninstall-keep-data-*' -ErrorAction SilentlyContinue)) {
        $exe = Join-Path $candidate.FullName 'probe\uninstall-keep-data-probe.exe'
        if (-not (Test-Path -LiteralPath $exe)) { continue }
        if ((Get-Item -LiteralPath $exe).LastWriteTime -gt $cutoff) { continue }
        Stop-ProbeProcesses $candidate.FullName
        Remove-Item -LiteralPath $candidate.FullName -Recurse -Force -ErrorAction SilentlyContinue
    }
}

function Invoke-Probe([string]$Executable, [string[]]$Arguments, [string]$Step) {
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -WindowStyle Hidden -PassThru
    if (-not $process.WaitForExit($probeTimeoutSeconds * 1000)) {
        & taskkill.exe /PID $process.Id /T /F | Out-Null
        Stop-ProbeProcesses $root
        throw "$Step timed out after $probeTimeoutSeconds seconds; a dialog may be waiting: $Executable"
    }
    return $process.ExitCode
}

function Wait-Until([scriptblock]$Condition, [int]$Seconds) {
    $deadline = [DateTime]::UtcNow.AddSeconds($Seconds)
    while (-not (& $Condition)) {
        if ([DateTime]::UtcNow -gt $deadline) { return $false }
        Start-Sleep -Milliseconds 200
    }
    return $true
}

function Assert-Eventually([scriptblock]$Condition, [string]$Message) {
    if (-not (Wait-Until $Condition $probeTimeoutSeconds)) {
        Stop-ProbeProcesses $root
        throw $Message
    }
}

function Read-KeyValueFile([string]$Path, [string]$What) {
    Assert-That (Test-Path -LiteralPath $Path) "$What was not written: $Path"
    $values = @{}
    foreach ($line in [IO.File]::ReadAllLines($Path, [Text.Encoding]::UTF8)) {
        if ($line -match '^([^=]+)=(.*)$') { $values[$Matches[1]] = $Matches[2] }
    }
    return $values
}

function Write-File([string]$Path, [string]$Content) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [IO.File]::WriteAllText($Path, $Content, [Text.UTF8Encoding]::new($false))
}

function Write-Marker([string]$Directory, [string]$Kind) {
    $lines = @($markerHeader)
    if ($Kind -eq 'exclusive') { $lines += $exclusiveTag }
    Write-File (Join-Path $Directory $markerName) (($lines -join "`r`n") + "`r`n")
}

function Write-Fixture([string]$Directory, [string]$Marker, [string[]]$Relatives) {
    foreach ($relative in $Relatives) {
        Write-File (Join-Path $Directory $relative) "content:$relative"
    }
    if ($Marker) { Write-Marker $Directory $Marker }
}

function Get-Snapshot([string]$Directory) {
    $map = [Collections.Generic.Dictionary[string, string]]::new([StringComparer]::OrdinalIgnoreCase)
    if (-not (Test-Path -LiteralPath $Directory -PathType Container)) { return ,$map }
    foreach ($item in Get-ChildItem -LiteralPath $Directory -Recurse -Force) {
        $relative = $item.FullName.Substring($Directory.Length).TrimStart('\')
        if ($item.PSIsContainer) {
            $map[$relative] = 'dir'
        }
        else {
            $map[$relative] = Get-Sha256 $item.FullName
        }
    }
    return ,$map
}

function Get-SnapshotDifferences($Expected, $Actual) {
    $problems = @()
    foreach ($key in $Expected.Keys) {
        if (-not $Actual.ContainsKey($key)) { $problems += "missing $key"; continue }
        if ($Actual[$key] -ne $Expected[$key]) { $problems += "changed $key" }
    }
    foreach ($key in $Actual.Keys) {
        if (-not $Expected.ContainsKey($key)) { $problems += "added $key" }
    }
    return $problems
}

function Assert-Snapshot($Expected, $Actual, [string]$Scenario) {
    $problems = @(Get-SnapshotDifferences $Expected $Actual)
    if ($problems.Count -gt 0) {
        throw "$Scenario`: data directory differs: $(($problems | Select-Object -First 10) -join '; ')"
    }
}

function New-Expected($Source, [string[]]$RemovedKeys) {
    $copy = [Collections.Generic.Dictionary[string, string]]::new($Source, [StringComparer]::OrdinalIgnoreCase)
    foreach ($key in $RemovedKeys) { [void]$copy.Remove($key) }
    return ,$copy
}

function Install-Probe([string]$App, [string]$Directory) {
    $log = Join-Path $Directory 'install.log'
    $code = Invoke-Probe $probeSetup @('/VERYSILENT', '/NORESTART', "/DIR=$App", "/LOG=$log") 'probe install'
    Assert-That ($code -eq 0) "probe install exited with $code; log: $log"
    Assert-That (Test-Path -LiteralPath (Join-Path $App 'unins000.exe')) "probe install did not create unins000.exe in $App"
}

function Invoke-SilentUninstall([string]$App, [string]$Previous, [string]$Keep, [string]$Directory) {
    $statePath = Join-Path $Directory 'uninstall-state.txt'
    $logPath = Join-Path $Directory 'uninstall.log'
    Remove-Item -LiteralPath $statePath -ErrorAction SilentlyContinue
    $arguments = @('/VERYSILENT', '/NORESTART', "/PREVIOUS=$Previous", "/STATE=$statePath", "/LOG=$logPath")
    if ($Keep) { $arguments += $Keep }
    $uninstaller = Join-Path $App 'unins000.exe'
    $code = Invoke-Probe $uninstaller $arguments 'silent uninstall'
    $script:uninstallCount++
    Assert-That ($code -eq 0) "silent uninstall exited with $code; log: $logPath"
    $recorded = { (Test-Path -LiteralPath $statePath) -and [IO.File]::ReadAllText($statePath).Contains('postUninstall=True') }
    if (-not (& $recorded)) { $script:firstPhaseExitedEarlyCount++ }
    Assert-Eventually $recorded "second phase did not reach usPostUninstall within $probeTimeoutSeconds seconds; log: $logPath"
    Assert-Eventually { -not (Test-Path -LiteralPath $uninstaller) } "uninstall did not finish within $probeTimeoutSeconds seconds: $App"
    return Read-KeyValueFile $statePath 'second phase state (uninstall-state.txt)'
}

function Assert-UninstallState($State, [string]$Scenario, [string]$KeepRequested, [string]$Removes, [string]$Previous) {
    Assert-That ($State['silent'] -eq 'True') "$Scenario`: second phase did not see UninstallSilent (silent=$($State['silent']))"
    Assert-That ($State['keepRequested'] -eq $KeepRequested) "$Scenario`: keepRequested=$($State['keepRequested']), expected $KeepRequested; the command line did not reach the second phase"
    Assert-That ($State['previous'] -eq $Previous) "$Scenario`: previous=$($State['previous']), expected $Previous; {param:PREVIOUS} did not reach the second phase"
    Assert-That ($State['removes'] -eq $Removes) "$Scenario`: removes=$($State['removes']), expected $Removes"
    Assert-That ($State['postUninstall'] -eq 'True') "$Scenario`: second phase did not reach usPostUninstall"
}

function Invoke-Reinstall([string]$Previous, [string]$Target, [string]$Directory, [string]$Executable = $probeSetup) {
    $resultPath = Join-Path $Directory 'reinstall-result.txt'
    Remove-Item -LiteralPath $resultPath -ErrorAction SilentlyContinue
    $arguments = @('/VERYSILENT', '/NORESTART', '/MODE=reinstall', "/PREVIOUS=$Previous", "/TARGET=$Target", "/RESULT=$resultPath")
    $code = Invoke-Probe $Executable $arguments 'reinstall probe'
    Assert-That (Test-Path -LiteralPath $resultPath) "reinstall probe wrote no result (exit $code)"
    return Read-KeyValueFile $resultPath 'reinstall result'
}

function Assert-ReinstallResult($Result, [string]$Scenario, [string]$Adopted) {
    Assert-That ($Result['adopted'] -eq $Adopted) "$Scenario`: adopted=$($Result['adopted']), expected $Adopted"
    Assert-That ($Result['rejection'] -eq '') "$Scenario`: rejected: $($Result['rejection'])"
    Assert-That ($Result['configProblem'] -eq '') "$Scenario`: config migration problem: $($Result['configProblem'])"
    Assert-That ($Result['migrationProblem'] -eq '') "$Scenario`: migration problem: $($Result['migrationProblem'])"
    Assert-That ($Result['finished'] -eq 'True') "$Scenario`: reinstall probe did not reach the end of PrepareToInstall"
}

function Assert-UserDictionaryRefused($Result, [string]$Scenario, [string]$PreviousDir, [string]$KeptDir) {
    Assert-That ($Result['finished'] -ne 'True') "$Scenario`: reinstall went ahead over a conflicting user dictionary"
    foreach ($key in @('configProblem', 'migrationProblem')) {
        $problem = $Result[$key]
        Assert-That ($problem.Contains('用户词库')) "$Scenario`: $key did not refuse the user dictionary conflict: [$problem]"
        Assert-That ($problem.Contains($KeptDir)) "$Scenario`: $key does not name the kept directory $KeptDir`: [$problem]"
        Assert-That ($problem.Contains($PreviousDir)) "$Scenario`: $key does not name the previous directory $PreviousDir`: [$problem]"
        Assert-That ($problem.Contains('-wal、-shm')) "$Scenario`: $key does not tell the user to move the -wal and -shm files: [$problem]"
    }
}

function Invoke-Decide([string]$Target, [string]$Directory, [string[]]$Extra) {
    $resultPath = Join-Path $Directory 'decide-result.txt'
    $textPath = Join-Path $Directory 'decide-text.txt'
    $defaultTextPath = Join-Path $Directory 'decide-default-text.txt'
    foreach ($path in @($resultPath, $textPath, $defaultTextPath)) {
        Remove-Item -LiteralPath $path -ErrorAction SilentlyContinue
    }
    $arguments = @('/VERYSILENT', '/NORESTART', '/MODE=decide', "/TARGET=$Target", "/RESULT=$resultPath", "/TEXT=$textPath", "/DEFAULTTEXT=$defaultTextPath") + $Extra
    $code = Invoke-Probe $probeSetup $arguments 'decide probe'
    $result = Read-KeyValueFile $resultPath 'decide result'
    Assert-That ($code -eq 0 -or $code -eq 1) "decide probe exited with $code"
    return [pscustomobject]@{
        Result      = $result
        Text        = [IO.File]::ReadAllText($textPath, [Text.Encoding]::UTF8)
        DefaultText = [IO.File]::ReadAllText($defaultTextPath, [Text.Encoding]::UTF8)
    }
}

function New-Scenario([string]$Name) {
    $directory = Join-Path $root $Name
    New-Item -ItemType Directory -Force -Path $directory | Out-Null
    return [pscustomobject]@{
        Name = $Name
        Dir  = $directory
        App  = Join-Path $directory 'app'
        Data = Join-Path $directory 'data'
    }
}

function Assert-DataDirIsScratch([string]$Path) {
    $full = [IO.Path]::GetFullPath($Path)
    Assert-That ($full.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) "refusing to touch a path outside the scratch root: $full"
    Assert-That ($full -ne $forbiddenDefault) 'refusing to touch the real default data directory'
}

$promptPrimary = '点「否」保留这些数据（推荐），重新安装后接着使用；'
$promptAlternative = '点「是」把它们一起删除。'
$promptReselect = '重新安装时，在「选择数据位置」页选这个目录就能接着用。'
$uiDefaultDirectory = [IO.Path]::GetFullPath((Join-Path $env:LOCALAPPDATA 'metasequoiaime'))

try {
    Remove-StaleProbeRoots
    New-Item -ItemType Directory -Force -Path $probeDirectory | Out-Null
    $probeText = $probeTemplate.Replace('@@CONSTANTS@@', $constantsText).Replace('@@CLOUD_CHOICE@@', $cloudChoicePath).Replace('@@ROUTINES@@', $routinesText)
    [IO.File]::WriteAllText($probeScript, $probeText, [Text.UTF8Encoding]::new($false))

    $compileOutput = & (Resolve-Iscc) "/O$probeDirectory" $probeScript 2>&1 | ForEach-Object { "$_" }
    Assert-That (($LASTEXITCODE -eq 0) -and (Test-Path -LiteralPath $probeSetup)) "ISCC failed to compile the probe: $($compileOutput -join "`n")"

    $s = New-Scenario 'silent-exclusive-removes'
    Assert-DataDirIsScratch $s.Data
    Write-Fixture $s.Data 'exclusive' ($userFiles + $factoryFiles)
    Install-Probe $s.App $s.Dir
    $state = Invoke-SilentUninstall $s.App $s.Data '' $s.Dir
    Assert-UninstallState $state $s.Name 'False' 'True' $s.Data
    Assert-That (-not (Test-Path -LiteralPath $s.Data)) "$($s.Name): data directory still exists after a silent uninstall without /KEEPDATA"
    $scenarioCount++

    $s = New-Scenario 'keepdata-exclusive-keeps'
    Assert-DataDirIsScratch $s.Data
    Write-Fixture $s.Data 'exclusive' ($userFiles + $factoryFiles)
    Install-Probe $s.App $s.Dir
    $before = Get-Snapshot $s.Data
    $state = Invoke-SilentUninstall $s.App $s.Data '/KEEPDATA' $s.Dir
    Assert-UninstallState $state $s.Name 'True' 'False' $s.Data
    Assert-Snapshot (New-Expected $before $runtimeKeys) (Get-Snapshot $s.Data) $s.Name
    $scenarioCount++

    $s = New-Scenario 'dash-keepdata-keeps'
    Assert-DataDirIsScratch $s.Data
    Write-Fixture $s.Data 'exclusive' ($userFiles + $factoryFiles)
    Install-Probe $s.App $s.Dir
    $before = Get-Snapshot $s.Data
    $state = Invoke-SilentUninstall $s.App $s.Data '-keepdata' $s.Dir
    Assert-UninstallState $state $s.Name 'True' 'False' $s.Data
    Assert-Snapshot (New-Expected $before $runtimeKeys) (Get-Snapshot $s.Data) $s.Name
    $scenarioCount++

    $s = New-Scenario 'keepdata-removes-runtime-items-only'
    Assert-DataDirIsScratch $s.Data
    Write-Fixture $s.Data 'exclusive' ($userFiles + $factoryFiles + @('clipboard_history.json', 'msime.db-wal', 'my-backup\msime_user.db', 'notes.txt'))
    Install-Probe $s.App $s.Dir
    $before = Get-Snapshot $s.Data
    $state = Invoke-SilentUninstall $s.App $s.Data '/KEEPDATA' $s.Dir
    Assert-UninstallState $state $s.Name 'True' 'False' $s.Data
    $after = Get-Snapshot $s.Data
    Assert-That (-not $after.ContainsKey('clipboard_history.json')) "$($s.Name): clipboard history survived a keep-data uninstall"
    Assert-That (-not $after.ContainsKey('logs')) "$($s.Name): diagnostic logs survived a keep-data uninstall"
    Assert-Snapshot (New-Expected $before ($runtimeKeys + @('clipboard_history.json', 'msime.db-wal'))) $after $s.Name
    $scenarioCount++

    $s = New-Scenario 'keep-then-reinstall-in-place'
    Assert-DataDirIsScratch $s.Data
    Write-Fixture $s.Data 'exclusive' ($userFiles + $factoryFiles)
    Install-Probe $s.App $s.Dir
    $before = Get-Snapshot $s.Data
    $state = Invoke-SilentUninstall $s.App $s.Data '/KEEPDATA' $s.Dir
    Assert-UninstallState $state $s.Name 'True' 'False' $s.Data
    Assert-Snapshot (New-Expected $before $runtimeKeys) (Get-Snapshot $s.Data) "$($s.Name) after keep uninstall"
    $result = Invoke-Reinstall $s.Data $s.Data $s.Dir
    Assert-ReinstallResult $result $s.Name $s.Data
    Assert-That ($result['configExisted'] -eq 'True') "$($s.Name): UserConfigExistsBeforeInstall was False"
    $expected = New-Expected $before @($factoryKeys)
    Assert-Snapshot $expected (Get-Snapshot $s.Data) "$($s.Name) after reinstall"
    $scenarioCount++

    $sharedConfig = "[general]`ncloud_candidates = true`n"

    $s = New-Scenario 'reinstall-user-dictionary-differs-refused'
    $previousDir = Join-Path $s.Dir 'data-a'
    $keptDir = Join-Path $s.Dir 'data-k'
    Assert-DataDirIsScratch $previousDir
    Assert-DataDirIsScratch $keptDir
    Write-File (Join-Path $previousDir 'config.toml') $sharedConfig
    Write-File (Join-Path $previousDir 'msime_user.db') 'previous user dictionary'
    Write-File (Join-Path $previousDir 'stats.db') 'previous statistics'
    Write-Marker $previousDir 'exclusive'
    Write-File (Join-Path $keptDir 'config.toml') $sharedConfig
    Write-File (Join-Path $keptDir 'msime_user.db') 'kept user dictionary'
    Write-File (Join-Path $keptDir 'stats.db') 'previous statistics'
    Write-Marker $keptDir 'exclusive'
    $beforePrevious = Get-Snapshot $previousDir
    $beforeKept = Get-Snapshot $keptDir
    $result = Invoke-Reinstall $previousDir $keptDir $s.Dir
    Assert-That ($result['adopted'] -eq $keptDir) "$($s.Name): adopted=$($result['adopted']), expected $keptDir"
    Assert-UserDictionaryRefused $result $s.Name $previousDir $keptDir
    Assert-Snapshot $beforePrevious (Get-Snapshot $previousDir) "$($s.Name) previous"
    Assert-Snapshot $beforeKept (Get-Snapshot $keptDir) "$($s.Name) kept"
    $scenarioCount++

    $s = New-Scenario 'reinstall-statistics-differs-refused'
    $previousDir = Join-Path $s.Dir 'data-a'
    $keptDir = Join-Path $s.Dir 'data-k'
    Assert-DataDirIsScratch $previousDir
    Assert-DataDirIsScratch $keptDir
    Write-File (Join-Path $previousDir 'config.toml') $sharedConfig
    Write-File (Join-Path $previousDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $previousDir 'stats.db') 'previous statistics'
    Write-Marker $previousDir 'exclusive'
    Write-File (Join-Path $keptDir 'config.toml') $sharedConfig
    Write-File (Join-Path $keptDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $keptDir 'stats.db') 'kept statistics'
    Write-Marker $keptDir 'exclusive'
    $beforePrevious = Get-Snapshot $previousDir
    $beforeKept = Get-Snapshot $keptDir
    $result = Invoke-Reinstall $previousDir $keptDir $s.Dir
    Assert-UserDictionaryRefused $result $s.Name $previousDir $keptDir
    Assert-Snapshot $beforePrevious (Get-Snapshot $previousDir) "$($s.Name) previous"
    Assert-Snapshot $beforeKept (Get-Snapshot $keptDir) "$($s.Name) kept"
    $scenarioCount++

    $s = New-Scenario 'reinstall-wal-differs-refused'
    $previousDir = Join-Path $s.Dir 'data-a'
    $keptDir = Join-Path $s.Dir 'data-k'
    Assert-DataDirIsScratch $previousDir
    Assert-DataDirIsScratch $keptDir
    Write-File (Join-Path $previousDir 'config.toml') $sharedConfig
    Write-File (Join-Path $previousDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $previousDir 'msime_user.db-wal') 'previous uncheckpointed commits'
    Write-File (Join-Path $previousDir 'stats.db') 'shared statistics'
    Write-Marker $previousDir 'exclusive'
    Write-File (Join-Path $keptDir 'config.toml') $sharedConfig
    Write-File (Join-Path $keptDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $keptDir 'msime_user.db-wal') 'kept uncheckpointed commits'
    Write-File (Join-Path $keptDir 'stats.db') 'shared statistics'
    Write-Marker $keptDir 'exclusive'
    $beforePrevious = Get-Snapshot $previousDir
    $beforeKept = Get-Snapshot $keptDir
    $result = Invoke-Reinstall $previousDir $keptDir $s.Dir
    Assert-That ($result['adopted'] -eq $keptDir) "$($s.Name): adopted=$($result['adopted']), expected $keptDir"
    Assert-UserDictionaryRefused $result $s.Name $previousDir $keptDir
    Assert-Snapshot $beforePrevious (Get-Snapshot $previousDir) "$($s.Name) previous"
    Assert-Snapshot $beforeKept (Get-Snapshot $keptDir) "$($s.Name) kept"
    $scenarioCount++

    $s = New-Scenario 'reinstall-statistics-wal-differs-refused'
    $previousDir = Join-Path $s.Dir 'data-a'
    $keptDir = Join-Path $s.Dir 'data-k'
    Assert-DataDirIsScratch $previousDir
    Assert-DataDirIsScratch $keptDir
    Write-File (Join-Path $previousDir 'config.toml') $sharedConfig
    Write-File (Join-Path $previousDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $previousDir 'stats.db') 'shared statistics'
    Write-File (Join-Path $previousDir 'stats.db-wal') 'previous uncheckpointed statistics'
    Write-Marker $previousDir 'exclusive'
    Write-File (Join-Path $keptDir 'config.toml') $sharedConfig
    Write-File (Join-Path $keptDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $keptDir 'stats.db') 'shared statistics'
    Write-File (Join-Path $keptDir 'stats.db-wal') 'kept uncheckpointed statistics'
    Write-Marker $keptDir 'exclusive'
    $beforePrevious = Get-Snapshot $previousDir
    $beforeKept = Get-Snapshot $keptDir
    $result = Invoke-Reinstall $previousDir $keptDir $s.Dir
    Assert-UserDictionaryRefused $result $s.Name $previousDir $keptDir
    Assert-Snapshot $beforePrevious (Get-Snapshot $previousDir) "$($s.Name) previous"
    Assert-Snapshot $beforeKept (Get-Snapshot $keptDir) "$($s.Name) kept"
    $scenarioCount++

    $s = New-Scenario 'reinstall-user-dictionary-identical-migrates'
    $previousDir = Join-Path $s.Dir 'data-a'
    $keptDir = Join-Path $s.Dir 'data-k'
    Assert-DataDirIsScratch $previousDir
    Assert-DataDirIsScratch $keptDir
    Write-File (Join-Path $previousDir 'config.toml') $sharedConfig
    Write-File (Join-Path $previousDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $previousDir 'stats.db') 'shared statistics'
    Write-File (Join-Path $previousDir 'skins\mine\skin.toml') 'content:previous-skin'
    Write-Marker $previousDir 'exclusive'
    Write-File (Join-Path $keptDir 'config.toml') $sharedConfig
    Write-File (Join-Path $keptDir 'msime_user.db') 'shared user dictionary'
    Write-File (Join-Path $keptDir 'stats.db') 'shared statistics'
    Write-Marker $keptDir 'exclusive'
    $beforePrevious = Get-Snapshot $previousDir
    $beforeKept = Get-Snapshot $keptDir
    $result = Invoke-Reinstall $previousDir $keptDir $s.Dir
    Assert-ReinstallResult $result $s.Name $keptDir
    Assert-That (-not (Test-Path -LiteralPath $previousDir)) "$($s.Name): the previous directory was not removed after migration"
    $afterKept = Get-Snapshot $keptDir
    Assert-That ($afterKept['msime_user.db'] -eq $beforeKept['msime_user.db']) "$($s.Name): kept user dictionary changed"
    Assert-That ($afterKept['stats.db'] -eq $beforeKept['stats.db']) "$($s.Name): kept statistics changed"
    Assert-That ($afterKept['skins\mine\skin.toml'] -eq $beforePrevious['skins\mine\skin.toml']) "$($s.Name): previous skin did not arrive intact"
    $scenarioCount++

    $s = New-Scenario 'decide-interactive-exclusive-answer-no'
    $target = Join-Path $s.Dir 'data'
    Assert-DataDirIsScratch $target
    Write-Fixture $target 'exclusive' @()
    $decided = Invoke-Decide $target $s.Dir @('/ANSWER=no')
    Assert-That ($decided.Result['decision'] -eq 'False') "$($s.Name): kept a data directory that the answer 'no' should keep (decision=$($decided.Result['decision']))"
    Assert-That ($decided.Result['msgboxCalls'] -eq '1') "$($s.Name): the prompt was shown $($decided.Result['msgboxCalls']) times, expected once"
    Assert-That ($decided.Result['buttons'] -eq '260') "$($s.Name): buttons=$($decided.Result['buttons']), expected 260 (MB_YESNO 4 + MB_DEFBUTTON2 0x100)"
    Assert-That ($decided.Text.Contains($target)) "$($s.Name): prompt does not show the data directory"
    Assert-That ($decided.Text.Contains($promptPrimary)) "$($s.Name): prompt lacks the keep sentence"
    Assert-That ($decided.Text.Contains($promptAlternative)) "$($s.Name): prompt lacks the remove sentence"
    Assert-That ($decided.Text.Contains($promptReselect)) "$($s.Name): non-default directory lacks the reselect sentence"
    Assert-That ($decided.DefaultText.Contains($uiDefaultDirectory)) "$($s.Name): default-location prompt does not show the default directory"
    Assert-That ($decided.DefaultText.Contains($promptPrimary) -and $decided.DefaultText.Contains($promptAlternative)) "$($s.Name): default-location prompt lacks the keep or remove sentence"
    Assert-That (-not $decided.DefaultText.Contains($promptReselect)) "$($s.Name): default-location prompt carries the reselect sentence"
    $interactiveCount++
    $scenarioCount++

    $s = New-Scenario 'decide-interactive-exclusive-answer-yes'
    $target = Join-Path $s.Dir 'data'
    Assert-DataDirIsScratch $target
    Write-Fixture $target 'exclusive' @()
    $decided = Invoke-Decide $target $s.Dir @('/ANSWER=yes')
    Assert-That ($decided.Result['decision'] -eq 'True') "$($s.Name): did not remove the data directory after the answer 'yes' (decision=$($decided.Result['decision']))"
    Assert-That ($decided.Result['msgboxCalls'] -eq '1') "$($s.Name): the prompt was shown $($decided.Result['msgboxCalls']) times, expected once"
    $interactiveCount++
    $scenarioCount++

    $s = New-Scenario 'decide-interactive-unmarked-skips-prompt'
    $target = Join-Path $s.Dir 'data'
    Assert-DataDirIsScratch $target
    Write-Fixture $target '' ($userFiles + $factoryFiles)
    $decided = Invoke-Decide $target $s.Dir @('/ANSWER=yes')
    Assert-That ($decided.Result['decision'] -eq 'False') "$($s.Name): an unmarked directory was offered for removal (decision=$($decided.Result['decision']))"
    Assert-That ($decided.Result['msgboxCalls'] -eq '0') "$($s.Name): an unmarked directory showed the prompt ($($decided.Result['msgboxCalls']) times)"
    $interactiveCount++
    $scenarioCount++

    $s = New-Scenario 'reinstall-junction-datadir-rejected'
    $previousDir = Join-Path $s.Dir 'data-prev'
    $externalDir = Join-Path $s.Dir 'external-target'
    $junctionDir = Join-Path $s.Dir 'data-junction'
    Assert-DataDirIsScratch $previousDir
    Assert-DataDirIsScratch $externalDir
    Write-File (Join-Path $previousDir 'config.toml') $sharedConfig
    Write-Marker $previousDir 'exclusive'
    Write-File (Join-Path $externalDir 'canary.txt') 'keep-external-canary'
    New-Item -ItemType Junction -Path $junctionDir -Target $externalDir | Out-Null
    Assert-That (Test-Path -LiteralPath $junctionDir) "$($s.Name): failed to create directory junction"
    try {
        $result = Invoke-Reinstall $previousDir $junctionDir $s.Dir
        Assert-That ($result.ContainsKey('rejection') -and $result['rejection'] -ne '') "$($s.Name): expected junction DataDir to be rejected"
        Assert-That (-not ($result.ContainsKey('finished') -and $result['finished'] -eq 'True')) "$($s.Name): reinstall should not finish for a junction DataDir"
        Assert-That (Test-Path -LiteralPath (Join-Path $externalDir 'canary.txt')) "$($s.Name): external junction target canary was deleted"
    }
    finally {
        if (Test-Path -LiteralPath $junctionDir) { [IO.Directory]::Delete($junctionDir) }
    }
    $scenarioCount++

    $s = New-Scenario 'uninstall-junction-in-datadir-refused'
    $externalDir = Join-Path $s.Dir 'external-canary-dir'
    $logsJunction = Join-Path $s.Data 'logs'
    Assert-DataDirIsScratch $s.Data
    Assert-DataDirIsScratch $externalDir
    Write-Fixture $s.Data 'exclusive' @('config.toml')
    Write-File (Join-Path $externalDir 'canary.txt') 'must-survive-uninstall'
    New-Item -ItemType Junction -Path $logsJunction -Target $externalDir | Out-Null
    Assert-That (Test-Path -LiteralPath $logsJunction) "$($s.Name): failed to create nested directory junction"
    try {
        Install-Probe $s.App $s.Dir
        $state = Invoke-SilentUninstall $s.App $s.Data '' $s.Dir
        Assert-UninstallState $state $s.Name 'False' 'True' $s.Data
        Assert-That (Test-Path -LiteralPath (Join-Path $externalDir 'canary.txt')) "$($s.Name): RemoveDataDir followed nested junction and deleted external canary"
    }
    finally {
        if (Test-Path -LiteralPath $logsJunction) { [IO.Directory]::Delete($logsJunction) }
    }
    $scenarioCount++

    $s = New-Scenario 'reinstall-junction-parent-to-real-path-preserves-data'
    $noGuardScript = Join-Path $probeDirectory 'uninstall-keep-data-noguard-probe.iss'
    $noGuardSetup = Join-Path $probeDirectory 'uninstall-keep-data-noguard-probe.exe'
    $noGuardText = $probeText.Replace(
        "OutputBaseFilename=uninstall-keep-data-probe",
        "RedirectionGuard=no`r`nOutputBaseFilename=uninstall-keep-data-noguard-probe"
    )
    [IO.File]::WriteAllText($noGuardScript, $noGuardText, [Text.UTF8Encoding]::new($false))
    $noGuardCompile = & (Resolve-Iscc) "/O$probeDirectory" $noGuardScript 2>&1 | ForEach-Object { "$_" }
    Assert-That (($LASTEXITCODE -eq 0) -and (Test-Path -LiteralPath $noGuardSetup)) "ISCC failed to compile RedirectionGuard=no probe: $($noGuardCompile -join "`n")"

    $realParent = Join-Path $s.Dir 'real-parent'
    $realData = Join-Path $realParent 'metasequoiaime'
    $linkParent = Join-Path $s.Dir 'link-parent'
    $linkData = Join-Path $linkParent 'metasequoiaime'
    Assert-DataDirIsScratch $realData
    Write-Fixture $realData 'exclusive' ($userFiles + $factoryFiles)
    $beforeReal = Get-Snapshot $realData
    New-Item -ItemType Junction -Path $linkParent -Target $realParent | Out-Null
    Assert-That (Test-Path -LiteralPath $linkData) "$($s.Name): failed to create parent directory junction"
    try {
        $result = Invoke-Reinstall $linkData $realData $s.Dir $noGuardSetup
        Assert-ReinstallResult $result $s.Name $realData
        $afterReal = Get-Snapshot $realData
        foreach ($userFile in $userFiles) {
            Assert-That ($afterReal.ContainsKey($userFile) -and $afterReal[$userFile] -eq $beforeReal[$userFile]) "$($s.Name): user file $userFile was lost when switching from junction parent to real path"
        }
    }
    finally {
        if (Test-Path -LiteralPath $linkParent) { [IO.Directory]::Delete($linkParent) }
    }
    $scenarioCount++

    $s = New-Scenario 'reinstall-old-junction-datadir-to-new-dir-aborts'
    $externalOld = Join-Path $s.Dir 'external-old-data'
    $oldJunction = Join-Path $s.Dir 'old-junction'
    $newTarget = Join-Path $s.Dir 'new-target'
    Assert-DataDirIsScratch $externalOld
    Assert-DataDirIsScratch $newTarget
    Write-Fixture $externalOld 'exclusive' @('config.toml', 'msime_user.db')
    New-Item -ItemType Junction -Path $oldJunction -Target $externalOld | Out-Null
    Assert-That (Test-Path -LiteralPath $oldJunction) "$($s.Name): failed to create old directory junction"
    try {
        $result = Invoke-Reinstall $oldJunction $newTarget $s.Dir
        Assert-That ($result['migrationProblem'] -ne '') "$($s.Name): expected migrationProblem when old DataDir is a junction"
        Assert-That ($result['migrationProblem'].Contains($oldJunction)) "$($s.Name): migrationProblem should name old junction path: [$($result['migrationProblem'])]"
        Assert-That ($result['finished'] -ne 'True') "$($s.Name): reinstall should abort when old DataDir is a junction"
        Assert-That (Test-Path -LiteralPath (Join-Path $externalOld 'config.toml')) "$($s.Name): old junction target config.toml was deleted"
        Assert-That (Test-Path -LiteralPath (Join-Path $externalOld 'msime_user.db')) "$($s.Name): old junction target msime_user.db was deleted"
    }
    finally {
        if (Test-Path -LiteralPath $oldJunction) { [IO.Directory]::Delete($oldJunction) }
    }
    $scenarioCount++

    $s = New-Scenario 'reinstall-old-junction-subdir-aborts'
    $previousDir = Join-Path $s.Dir 'data-prev'
    $externalSkins = Join-Path $s.Dir 'external-skins'
    $skinsJunction = Join-Path $previousDir 'skins'
    $newTarget = Join-Path $s.Dir 'new-target'
    Assert-DataDirIsScratch $previousDir
    Assert-DataDirIsScratch $externalSkins
    Assert-DataDirIsScratch $newTarget
    Write-Fixture $previousDir 'exclusive' @('config.toml', 'msime_user.db')
    Write-File (Join-Path $externalSkins 'mine\skin.toml') 'custom-skin'
    New-Item -ItemType Junction -Path $skinsJunction -Target $externalSkins | Out-Null
    Assert-That (Test-Path -LiteralPath $skinsJunction) "$($s.Name): failed to create skins subdirectory junction"
    try {
        $result = Invoke-Reinstall $previousDir $newTarget $s.Dir
        Assert-That ($result['migrationProblem'] -ne '') "$($s.Name): expected migrationProblem when old skins subdir is a junction"
        Assert-That ($result['migrationProblem'].Contains('skins')) "$($s.Name): migrationProblem should name skipped junction subdir: [$($result['migrationProblem'])]"
        Assert-That ($result['finished'] -ne 'True') "$($s.Name): reinstall should abort when a migrated subdir is a junction"
        Assert-That (Test-Path -LiteralPath (Join-Path $previousDir 'config.toml')) "$($s.Name): old config.toml was moved despite abort"
        Assert-That (Test-Path -LiteralPath (Join-Path $externalSkins 'mine\skin.toml')) "$($s.Name): external skins target was touched"
    }
    finally {
        if (Test-Path -LiteralPath $skinsJunction) { [IO.Directory]::Delete($skinsJunction) }
    }
    $scenarioCount++

    $s = New-Scenario 'uninstall-removes-readonly-file-in-datadir'
    Assert-DataDirIsScratch $s.Data
    Write-Fixture $s.Data 'exclusive' ($userFiles + $factoryFiles)
    $readonlyFile = Join-Path $s.Data 'readonly-leftover.txt'
    Write-File $readonlyFile 'readonly-content'
    Set-ItemProperty -LiteralPath $readonlyFile -Name Attributes -Value ([IO.FileAttributes]::ReadOnly)
    Install-Probe $s.App $s.Dir
    $state = Invoke-SilentUninstall $s.App $s.Data '' $s.Dir
    Assert-UninstallState $state $s.Name 'False' 'True' $s.Data
    Assert-That (-not (Test-Path -LiteralPath $readonlyFile)) "$($s.Name): TryDeleteTree left read-only file behind"
    Assert-That (-not (Test-Path -LiteralPath $s.Data)) "$($s.Name): TryDeleteTree left data directory behind due to read-only file"
    $scenarioCount++

    Write-Host "Uninstall keep-data probe passed $scenarioCount scenarios ($uninstallCount silent uninstalls; $interactiveCount decisions through the replaced interactive branch; the first phase exited before the second phase reached usPostUninstall in $firstPhaseExitedEarlyCount of them, so the probe polls for it)"
}
finally {
    Stop-ProbeProcesses $root
    if (Test-Path -LiteralPath $root) {
        Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    }
}
