# 词库生成失败时安装不能半途而废（#1593）：放弃重试后要继续后面的步骤，并把文本源留给 Server 重建。
# 把生产的 KeepDictionarySource / BuildDictionaries / ReplayUserDictionary 原样编进探针安装器静默真跑；
# 只替换结束进程的函数和还原程序的路径，不碰本机装好的输入法。
param([string]$Iscc = '')
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Resolve-Iscc {
    if ($Iscc) { return $Iscc }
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

$iss = [IO.File]::ReadAllText((Join-Path $PSScriptRoot '../msime_setup.iss'))
$header = [IO.File]::ReadAllText((Join-Path $PSScriptRoot '../../server/src/session/dictionary_recovery.h'))
$keptName = [regex]::Match($iss, '(?m)^#define KeptDictionarySourceName "([^"]+)"').Groups[1].Value
$serverName = [regex]::Match($header, 'kKeptSourceDirectory\[\] = L"([^"]+)"').Groups[1].Value
if (-not $keptName -or $keptName -ne $serverName) {
    throw "安装程序留下文本源的目录名「$keptName」与 Server 读取的「$serverName」不一致"
}

# 名单里用字面量（别的探针会单独抽出名单函数），漏了它升级和卸载就清不掉这约 270 MB。
if ($iss -notmatch "(?s)function IsRuntimeAppDataItem\(.*?CompareText\(FileName, '$([regex]::Escape($keptName))'\).*?\nend;") {
    throw "IsRuntimeAppDataItem 名单里没有 $keptName"
}

function Get-Routine([string]$Name) {
    $routine = [regex]::Match($iss, "(?s)(?:function|procedure)\s+$Name\b.*?\r?\nend;").Value
    if (-not $routine) { throw "msime_setup.iss is missing $Name" }
    return $routine
}
$toolPath = "ExpandConstant(`r`n    '{commonpf64}\metasequoiaime\server\{#MyDictionaryBuildName}')"
$build = (Get-Routine 'BuildDictionaries') -replace '\r?\n', "`r`n"
if (-not $build.Contains($toolPath)) { throw 'BuildDictionaries no longer resolves the build tool the way this probe replaces it' }
$build = $build.Replace($toolPath, "GetEnv('MSIME_PROBE_TOOL')")
$routines = @(
    (Get-Routine 'IsReparsePoint'),
    (Get-Routine 'PathOrAncestorIsReparsePoint'),
    (Get-Routine 'SubtreeHasReparsePoint'),
    (Get-Routine 'KeepDictionarySource'),
    $build,
    (Get-Routine 'ReplayUserDictionary')
) -join "`r`n`r`n"

$work = Join-Path ([IO.Path]::GetTempPath()) ('msime-dictionary-failure-' + [Guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Force -Path (Join-Path $work 'source') | Out-Null
    $sources = @('msime.dump', 'english.dump', 'others.dump', 'dict_japanese.tokens', 'dict_japanese.connection')
    foreach ($name in $sources) { [IO.File]::WriteAllText((Join-Path $work "source/$name"), $name) }

    $probe = Join-Path $work 'probe.iss'
    @"
#define KeptDictionarySourceName "$keptName"
#define MyReplayName "unused-replay.exe"
#define MyWatchdogName "unused-watchdog.exe"
#define MyAppExeName "unused-server.exe"
[Setup]
AppName=Dictionary failure probe
AppVersion=1.0
CreateAppDir=no
PrivilegesRequired=lowest
Uninstallable=no
OutputDir=$work
OutputBaseFilename=dictionary-failure-probe
[Files]
Source: "$work\source\*"; DestDir: "{tmp}\dictionary_source"; Flags: ignoreversion deleteafterinstall
[Code]
const
  MsimeInvalidFileAttributes = `$FFFFFFFF;

var
  DictionaryBuildFailed: Boolean;

function GetFileAttributesW(lpFileName: String): Cardinal;
  external 'GetFileAttributesW@kernel32.dll stdcall';

function GetDataDir(Param: String): String;
begin
  Result := GetEnv('MSIME_PROBE_DATA');
end;

procedure StopProcess(const ImageName: String);
begin
end;

procedure TryDeleteTree(const Path: String);
begin
  DelTree(Path, True, True, True);
end;

$routines

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    BuildDictionaries;
    ReplayUserDictionary;
    if DictionaryBuildFailed then
      SaveStringToFile(AddBackslash(GetDataDir('')) + 'continued-failed.txt', '1', False)
    else
      SaveStringToFile(AddBackslash(GetDataDir('')) + 'continued-ok.txt', '1', False);
  end;
end;
"@ | Set-Content -LiteralPath $probe -Encoding utf8BOM
    & (Resolve-Iscc) /Q $probe
    if ($LASTEXITCODE -ne 0) { throw 'ISCC failed to compile the dictionary failure probe' }

    function Invoke-Probe([string]$Case, [string]$Tool) {
        $data = Join-Path $work "data $Case"
        New-Item -ItemType Directory -Force -Path $data | Out-Null
        # 有用户词库时也不能去回放：没有词库可写。
        [IO.File]::WriteAllText((Join-Path $data 'msime_user.db'), 'journal')
        $env:MSIME_PROBE_DATA = $data
        $env:MSIME_PROBE_TOOL = $Tool
        try {
            $process = Start-Process (Join-Path $work 'dictionary-failure-probe.exe') -PassThru -ArgumentList @(
                '/VERYSILENT', '/SUPPRESSMSGBOXES', "/LOG=`"$(Join-Path $work "$Case.log")`"")
            if (-not $process.WaitForExit(60000)) { $process.Kill($true); throw "$Case：探针没有结束" }
        } finally {
            Remove-Item Env:MSIME_PROBE_DATA, Env:MSIME_PROBE_TOOL -ErrorAction SilentlyContinue
        }
        return $data
    }

    # 还原程序被隔离（文件不在）与运行后报错，两种失败都要走到最后并留下完整的文本源。
    foreach ($case in @(
            @{ Name = 'missing'; Tool = Join-Path $work 'quarantined.exe' },
            @{ Name = 'failing'; Tool = Join-Path $env:SystemRoot 'System32\where.exe' })) {
        $data = Invoke-Probe $case.Name $case.Tool
        if (-not (Test-Path -LiteralPath (Join-Path $data 'continued-failed.txt'))) {
            throw "$($case.Name)：词库生成失败后，安装没有继续后面的步骤"
        }
        foreach ($name in $sources) {
            $kept = Join-Path $data "$keptName/$name"
            if (-not (Test-Path -LiteralPath $kept) -or [IO.File]::ReadAllText($kept) -ne $name) {
                throw "$($case.Name)：没有把 $name 留给 Server"
            }
        }
    }

    # 目标目录是目录联接时，必须拒绝通过联接把文本源写到外部目录。
    $junctionData = Join-Path $work 'data junction'
    $externalDir = Join-Path $work 'external-target'
    New-Item -ItemType Directory -Force -Path $junctionData, $externalDir | Out-Null
    $junctionTarget = Join-Path $junctionData $keptName
    New-Item -ItemType Junction -Path $junctionTarget -Target $externalDir | Out-Null
    try {
        [IO.File]::WriteAllText((Join-Path $junctionData 'msime_user.db'), 'journal')
        $env:MSIME_PROBE_DATA = $junctionData
        $env:MSIME_PROBE_TOOL = Join-Path $work 'quarantined.exe'
        try {
            $process = Start-Process (Join-Path $work 'dictionary-failure-probe.exe') -PassThru -ArgumentList @(
                '/VERYSILENT', '/SUPPRESSMSGBOXES', "/LOG=`"$(Join-Path $work 'junction.log')`"")
            if (-not $process.WaitForExit(60000)) { $process.Kill($true); throw 'junction：探针没有结束' }
        } finally {
            Remove-Item Env:MSIME_PROBE_DATA, Env:MSIME_PROBE_TOOL -ErrorAction SilentlyContinue
        }
        if (-not (Test-Path -LiteralPath (Join-Path $junctionData 'continued-failed.txt'))) {
            throw 'junction：词库生成失败后，安装没有继续后面的步骤'
        }
        foreach ($name in $sources) {
            if (Test-Path -LiteralPath (Join-Path $externalDir $name)) {
                throw "junction：KeepDictionarySource 通过目录联接写入了 $name"
            }
        }
    } finally {
        if (Test-Path -LiteralPath $junctionTarget) { [IO.Directory]::Delete($junctionTarget) }
    }

    Write-Host 'dictionary build failure keeps the install going: ok'
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
