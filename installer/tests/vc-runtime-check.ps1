# 运行库检查以 64 位 System32 里的 DLL 为准，不看注册表：安装记录残缺时会误报，用户照提示去重装，
# 又被微软的安装程序以 0x80070666 拒绝。这里把生产函数原样编进探针安装器真跑；用带指定版本号的假 DLL，
# 不碰系统里的运行库。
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
function Get-Routine([string]$Name) {
    $routine = [regex]::Match($iss, "(?s)function $Name\b[^\n]*\n.*?\r?\nend;").Value
    if (-not $routine) { throw "msime_setup.iss is missing $Name" }
    return $routine
}
$routines = @('VCRuntimeProblems', 'System64Dir', 'VCRuntimePrompt' | ForEach-Object { Get-Routine $_ }) -join "`r`n`r`n"
$constants = [regex]::Match($iss, "(?s)  VCRuntimeKey = .*?VCRuntimeMinMinor = \d+;").Value
if (-not $constants) { throw 'msime_setup.iss is missing the VC runtime constants' }
if ((Get-Routine 'InitializeSetup') -notmatch 'Problems := VCRuntimeProblems\(System64Dir\);\s+if Problems = '''' then') {
    throw 'InitializeSetup no longer decides from the DLLs in the 64-bit System32'
}

$work = Join-Path ([IO.Path]::GetTempPath()) ('msime-vc-runtime-' + [Guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Force -Path $work | Out-Null
    $probe = Join-Path $work 'probe.iss'
    @"
[Setup]
AppName=VC runtime probe
AppVersion=1.0
CreateAppDir=no
PrivilegesRequired=lowest
Uninstallable=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=$work
OutputBaseFilename=vc-runtime-probe
[Code]
const
$constants

$routines

function InitializeSetup: Boolean;
var
  Dir: String;
  Work: String;
begin
  Work := AddBackslash(GetEnv('MSIME_PROBE_WORK'));
  Dir := GetEnv('MSIME_PROBE_DIR');
  if Dir = '' then
  begin
    Dir := System64Dir;
    { ntoskrnl.exe 只在 64 位 System32 里有，被重定向到 SysWOW64 就找不到。}
    if FileExists(AddBackslash(Dir) + 'ntoskrnl.exe') then
      SaveStringToFile(Work + 'native.txt', '1', False);
  end;
  SaveStringToFile(Work + 'problems.txt', Utf8Encode(VCRuntimeProblems(Dir)), False);
  SaveStringToFile(Work + 'repair.txt', Utf8Encode(VCRuntimePrompt('', True)), False);
  SaveStringToFile(Work + 'download.txt', Utf8Encode(VCRuntimePrompt('', False)), False);
  Result := False;
end;
"@ | Set-Content -LiteralPath $probe -Encoding utf8BOM
    & (Resolve-Iscc) /Q $probe
    if ($LASTEXITCODE -ne 0) { throw 'ISCC failed to compile the VC runtime probe' }

    function Invoke-Probe([string]$Dir) {
        Get-ChildItem -LiteralPath $work -Filter '*.txt' | Remove-Item -Force
        $env:MSIME_PROBE_WORK = $work
        $env:MSIME_PROBE_DIR = $Dir
        try {
            # InitializeSetup 返回 False 结束探针，退出码非 0；以探针写下的文件为准。
            Start-Process (Join-Path $work 'vc-runtime-probe.exe') -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES' -Wait
        } finally {
            Remove-Item Env:MSIME_PROBE_WORK, Env:MSIME_PROBE_DIR -ErrorAction SilentlyContinue
        }
        return [IO.File]::ReadAllText((Join-Path $work 'problems.txt'))
    }

    $names = @('msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll')
    function New-Runtime([string]$Case, [hashtable]$Versions) {
        $dir = Join-Path $work $Case
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        foreach ($name in $Versions.Keys) {
            # 用系统自带的 csc：PowerShell 7 的 Add-Type 生成的 DLL 没有版本资源。
            $source = Join-Path $work 'fake.cs'
            Set-Content -LiteralPath $source "[assembly: System.Reflection.AssemblyFileVersion(`"$($Versions[$name])`")] public class Fake {}"
            & "$env:SystemRoot\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:library "/out:$(Join-Path $dir $name)" $source | Out-Host
            if ($LASTEXITCODE -ne 0) { throw "csc 没有生成 $name" }
        }
        return $dir
    }
    function Assert-Problems([string]$Case, [string]$Actual, [string[]]$Expected) {
        $lines = @($Actual -split '\r?\n' | ForEach-Object Trim | Where-Object { $_ })
        if (($lines -join '|') -ne ($Expected -join '|')) {
            throw "$Case：期望「$($Expected -join '|')」，实际「$($lines -join '|')」"
        }
    }

    $good = @{}
    foreach ($name in $names) { $good[$name] = '14.40.33810.0' }
    Assert-Problems 'usable' (Invoke-Probe (New-Runtime 'usable' $good)) @()

    $newer = @{}
    foreach ($name in $names) { $newer[$name] = '15.0.1.0' }
    Assert-Problems 'newer major' (Invoke-Probe (New-Runtime 'newer' $newer)) @()

    $old = $good.Clone()
    $old['msvcp140.dll'] = '14.29.30133.0'
    Assert-Problems 'outdated' (Invoke-Probe (New-Runtime 'outdated' $old)) @('msvcp140.dll 版本过旧（14.29.30133）')

    $partial = $good.Clone()
    $partial.Remove('vcruntime140_1.dll')
    $partialDir = New-Runtime 'partial' $partial
    [IO.File]::WriteAllText((Join-Path $partialDir 'vcruntime140.dll'), 'broken')
    Assert-Problems 'partial' (Invoke-Probe $partialDir) @('vcruntime140.dll 已损坏', '缺少 vcruntime140_1.dll')

    # 登记过却不能用：引导修复；没登记过：引导下载，并说明 0x80070666 怎么办。
    if ([IO.File]::ReadAllText((Join-Path $work 'repair.txt')) -notmatch '「修复」') { throw '修复提示没有说怎么修复' }
    if ([IO.File]::ReadAllText((Join-Path $work 'download.txt')) -notmatch '0x80070666') { throw '下载提示没有说明 0x80070666' }

    $system = Invoke-Probe ''
    if (-not (Test-Path -LiteralPath (Join-Path $work 'native.txt'))) { throw 'System64Dir 被重定向到了 SysWOW64' }
    Write-Host "VC runtime check: ok (this machine: $(if ($system) { $system.Trim() } else { 'usable' }))"
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}
