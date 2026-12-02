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

$issPath = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\msime_setup.iss')).ProviderPath
$cloudChoicePath = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\cloud_choice.iss')).ProviderPath
$iss = [IO.File]::ReadAllText($issPath)

$markerName = Get-IssConstant $iss 'DataDirMarkerName'
$exclusiveTag = Get-IssConstant $iss 'DataDirExclusiveTag'
$subfolderName = Get-IssConstant $iss 'DataDirSubfolderName'
$markerHeader = [regex]::Match((Get-IssRoutine $iss 'WriteDataDirMarker').Body, "Lines\[0\]\s*:=\s*'([^']*)'").Groups[1].Value
Assert-That ($markerHeader -ne '') 'msime_setup.iss WriteDataDirMarker has no header line'

$routineNames = @(
    'DataDirMarkerPath', 'DataDirHasMarker', 'DataDirMarkerIsExclusive', 'OwnsDataDirExclusively',
    'WriteDataDirMarker', 'IsPathInside', 'DirectoryIsEmpty', 'DataDirRejectionReason', 'AdoptableDataDir'
) + (Get-RangeNames $iss 'IsUserDatabaseFile' 'IsKnownAppDataItem') + @(
    'TryDeleteTree', 'DeleteDiagnosticLogs', 'DeleteKnownAppDataDir', 'RemoveDataDir', 'RemoveRuntimeAppDataItems',
    'UninstallKeepDataRequested', 'UninstallDataDirPrompt', 'UninstallShouldRemoveDataDir',
    'CleanHelpcodesExceptCustom', 'CleanAppDataExceptUserFiles', 'MigrateUserDataDir'
)
$routines = @($routineNames | ForEach-Object { Get-IssRoutine $iss $_ } | Sort-Object Start)
$routinesText = ($routines | ForEach-Object { $_.Body }) -join "`r`n`r`n"

$constantsText = @(
    "  DataDirMarkerName = '$markerName';"
    "  DataDirExclusiveTag = '$exclusiveTag';"
    "  DataDirSubfolderName = '$subfolderName';"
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
  NetworkPage: TInputOptionWizardPage;
  CloudCandidatesIndex: Integer;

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

@@ROUTINES@@

procedure AppendLine(const Path, Line: String);
begin
  SaveStringToFile(Path, Line + #13#10, True);
end;

function ProbeFlag(Value: Boolean): String;
begin
  if Value then
    Result := 'True'
  else
    Result := 'False';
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
begin
  Result := True;
  if CompareText(ExpandConstant('{param:MODE|}'), 'reinstall') <> 0 then
    exit;

  ResultPath := ExpandConstant('{param:RESULT|}');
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
    AppendLine(ResultPath, 'configProblem=' + ConfigProblem);
    if ConfigProblem = '' then
    begin
      MigrationProblem := MigrateUserDataDir(ResolvePreviousDataDir, GetDataDir(''));
      AppendLine(ResultPath, 'migrationProblem=' + MigrationProblem);
      if MigrationProblem = '' then
      begin
        CleanAppDataExceptUserFiles;
        WriteDataDirMarker(GetDataDir(''), DataDirAdoptedEmpty);
        AppendLine(ResultPath, 'finished=True');
      end;
    end;
  end;
  Result := False;
end;
'@

$root =Join-Path ([IO.Path]::GetTempPath()) ('msime-uninstall-keep-data-' + [Guid]::NewGuid().ToString('N'))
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
$userDirectories = @('skins', 'skins\mine', 'helpcodes', 'helpcodes\custom', 'shuangpin', 'shuangpin\custom', 'models', 'models\m')
$factoryFiles = @('msime.db', 'pinyin.txt', 'assets\settings\x.png', 'logs\水杉IME诊断日志-1.log')
$factoryKeys = @('msime.db', 'pinyin.txt', 'assets', 'assets\settings', 'assets\settings\x.png', 'logs', 'logs\水杉IME诊断日志-1.log')
$runtimeKeys = @('logs', 'logs\水杉IME诊断日志-1.log')
$scenarioCount = 0
$uninstallCount = 0
$firstPhaseExitedEarlyCount = 0

function Invoke-Probe([string]$Executable, [string[]]$Arguments, [string]$Step) {
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -WindowStyle Hidden -PassThru
    if (-not $process.WaitForExit($probeTimeoutSeconds * 1000)) {
        & taskkill.exe /PID $process.Id /T /F | Out-Null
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

function Read-KeyValueFile([string]$Path, [string]$What) {
    Assert-That (Test-Path -LiteralPath $Path) "$What was not written: $Path"
    $values = @{}
    foreach ($line in [IO.File]::ReadAllLines($Path)) {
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
    Assert-That (Wait-Until $recorded $probeTimeoutSeconds) `
        "second phase did not reach usPostUninstall within $probeTimeoutSeconds seconds; log: $logPath"
    Assert-That (Wait-Until { -not (Test-Path -LiteralPath $uninstaller) } $probeTimeoutSeconds) `
        "uninstall did not finish within $probeTimeoutSeconds seconds: $App"
    return Read-KeyValueFile $statePath 'second phase state (uninstall-state.txt)'
}

function Assert-UninstallState($State, [string]$Scenario, [string]$KeepRequested, [string]$Removes, [string]$Previous) {
    Assert-That ($State['silent'] -eq 'True') "$Scenario`: second phase did not see UninstallSilent (silent=$($State['silent']))"
    Assert-That ($State['keepRequested'] -eq $KeepRequested) "$Scenario`: keepRequested=$($State['keepRequested']), expected $KeepRequested; the command line did not reach the second phase"
    Assert-That ($State['previous'] -eq $Previous) "$Scenario`: previous=$($State['previous']), expected $Previous; {param:PREVIOUS} did not reach the second phase"
    Assert-That ($State['removes'] -eq $Removes) "$Scenario`: removes=$($State['removes']), expected $Removes"
    Assert-That ($State['postUninstall'] -eq 'True') "$Scenario`: second phase did not reach usPostUninstall"
}

function Invoke-Reinstall([string]$Previous, [string]$Target, [string]$Directory) {
    $resultPath = Join-Path $Directory 'reinstall-result.txt'
    Remove-Item -LiteralPath $resultPath -ErrorAction SilentlyContinue
    $arguments = @('/VERYSILENT', '/NORESTART', '/MODE=reinstall', "/PREVIOUS=$Previous", "/TARGET=$Target", "/RESULT=$resultPath")
    $code = Invoke-Probe $probeSetup $arguments 'reinstall probe'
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

try {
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

    Write-Host "Uninstall keep-data probe passed $scenarioCount scenarios ($uninstallCount silent uninstalls; the first phase exited before the second phase reached usPostUninstall in $firstPhaseExitedEarlyCount of them, so the probe polls for it)"
}
finally {
    if (Test-Path -LiteralPath $root) {
        Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    }
}
