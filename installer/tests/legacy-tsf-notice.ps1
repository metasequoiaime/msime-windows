# 升级前已启动的宿主进程还加载着旧版 TSF DLL 时，安装器无法替换它；完成页会提示重启这些应用。
# 完成页逻辑用「旧版本目录删不掉」作为判断依据。这里把判断函数原样抠出来，编进探针安装器真跑：
# 只有当前版本目录时不能报，多出一个旧版本目录时要报。
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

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

$work = Join-Path ([IO.Path]::GetTempPath()) ('msime-legacy-tsf-' + [Guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    $iss = [IO.File]::ReadAllText((Join-Path $PSScriptRoot '../msime_setup.iss'))
    $routine = [regex]::Match($iss, '(?s)function LegacyVersionDirStillPresentIn\(.*?\r?\nend;').Value
    if (-not $routine) { throw 'msime_setup.iss is missing LegacyVersionDirStillPresentIn' }
    if ($iss -notmatch '(?m)^procedure CurPageChanged\(') { throw 'msime_setup.iss is missing CurPageChanged' }

    $probe = Join-Path $work 'probe.iss'
    @"
[Setup]
AppName=Legacy TSF probe
AppVersion=1.0
CreateAppDir=no
PrivilegesRequired=lowest
Uninstallable=no
OutputDir=$work
OutputBaseFilename=legacy-tsf-probe
[Code]
var
  VersionDirName: String;

$routine

function InitializeSetup: Boolean;
var
  Root: String;
begin
  Root := GetEnv('MSIME_PROBE_ROOT');
  VersionDirName := 'msime_v1.2.3';
  if LegacyVersionDirStillPresentIn(Root) then
    SaveStringToFile(Root + '\present.txt', '1', False)
  else
    SaveStringToFile(Root + '\clean.txt', '1', False);
  Result := False;
end;
"@ | Set-Content -Path $probe -Encoding UTF8
    & (Resolve-Iscc) /Q $probe
    if ($LASTEXITCODE -ne 0) { throw 'ISCC failed to compile the legacy TSF probe' }
    $probeExe = Join-Path $work 'legacy-tsf-probe.exe'

    function Invoke-Probe([string]$Root) {
        $env:MSIME_PROBE_ROOT = $Root
        try {
            $process = Start-Process $probeExe -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES' -PassThru -Wait
        } finally {
            Remove-Item Env:MSIME_PROBE_ROOT -ErrorAction SilentlyContinue
        }
        if ($process.ExitCode -ne 0) { throw "Probe exited with $($process.ExitCode)" }
    }

    $clean = Join-Path $work 'clean'
    New-Item -ItemType Directory -Force -Path (Join-Path $clean 'msime_v1.2.3') | Out-Null
    Invoke-Probe $clean
    if (-not (Test-Path -LiteralPath (Join-Path $clean 'clean.txt'))) { throw 'Probe did not run for the clean case' }
    if (Test-Path -LiteralPath (Join-Path $clean 'present.txt')) { throw 'Only the current version dir exists but an old version was reported' }

    $stale = Join-Path $work 'stale'
    New-Item -ItemType Directory -Force -Path (Join-Path $stale 'msime_v1.2.3') | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $stale 'msime_v1.1.0') | Out-Null
    Invoke-Probe $stale
    if (-not (Test-Path -LiteralPath (Join-Path $stale 'present.txt'))) { throw 'A remaining old version dir was not detected' }

    Write-Host 'legacy TSF version dir notice: ok'
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
