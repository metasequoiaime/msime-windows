# Drives a built Server through msime-e2e. Each group of scenarios gets its own throwaway data directory and its own
# Server, and only that process is stopped afterwards.
param(
    [Parameter(Mandatory = $true)][string]$ServerExe,
    [Parameter(Mandatory = $true)][string]$ClientExe,
    # A directory holding the locked dictionaries (MetasequoiaImeDict/out). It is only read.
    [Parameter(Mandatory = $true)][string]$DictionaryDir,
    # Runs the groups and their scenarios in a random order; the seed is printed so a failure can be replayed.
    [switch]$Shuffle,
    [int]$Seed = 0,
    # For the whole run. A healthy run takes well under a minute.
    [int]$TimeLimitSeconds = 600
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$server = (Resolve-Path $ServerExe).Path
$client = (Resolve-Path $ClientExe).Path
$dictionaries = (Resolve-Path $DictionaryDir).Path

# Overrides of server/assets/config/config.toml. Cloud and AI candidates need the network; frequency adjustment would
# let one scenario reorder the candidates another one sees.
$common = @{
    'general.cloud_candidates' = 'false'
    'ai_assistant.enabled' = 'false'
    'voice_input.voice_input' = 'false'
    'frequency_adjustment.mode' = '"disabled"'
    'frequency_adjustment.japanese_mode' = '"disabled"'
    'input.schema' = '"quanpin"'
    'general.paging_minus_equal' = 'true'
    'appearance.page_size' = '8'
    'general.diagnostic_log' = 'true'
}
$groups = @{
    'quanpin' = @{ 'utility.quick_phrase_candidates' = 'true' }
    'shuangpin' = @{ 'input.schema' = '"shuangpin"'; 'input.shuangpin_schema' = '"xiaohe"' }
    'wubi' = @{
        'input.schema' = '"wubi"'
        'input.wubi_schema' = '"wubi86"'
        'input.wubi_four_code_auto_commit' = 'true'
        'input.wubi_fifth_code_top_commit' = 'true'
    }
    'japanese' = @{ 'input.mode' = '"japanese"' }
}

function Set-Config([string[]]$Lines, [hashtable]$Settings) {
    $section = ''
    $pending = @{} + $Settings
    for ($i = 0; $i -lt $Lines.Count; $i++) {
        if ($Lines[$i] -match '^\s*\[([\w.]+)\]') { $section = $Matches[1] }
        elseif ($Lines[$i] -match '^\s*(\w+)\s*=') {
            $key = "$section.$($Matches[1])"
            if ($pending.ContainsKey($key)) {
                $Lines[$i] = "$($Matches[1]) = $($pending[$key])"
                $pending.Remove($key)
            }
        }
    }
    if ($pending.Count) { throw "config.toml has no $($pending.Keys -join ', ')" }
    return $Lines
}

function New-DataDirectory([string]$Path, [hashtable]$Settings) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Path 'radical'), (Join-Path $Path 'tmp') | Out-Null
    Copy-Item (Join-Path $dictionaries '*') -Destination $Path -Force
    Copy-Item (Join-Path $repo 'engine/helpcode/helpcodes') -Destination $Path -Recurse -Force
    Copy-Item (Join-Path $repo 'engine/radical/decomposition.txt') -Destination (Join-Path $Path 'radical') -Force
    Copy-Item (Join-Path $repo 'server/assets/tables/*') -Destination $Path -Force
    $lines = Get-Content -LiteralPath (Join-Path $repo 'server/assets/config/config.toml') -Encoding utf8
    Set-Content -LiteralPath (Join-Path $Path 'config.toml') -Value (Set-Config $lines $Settings) -Encoding utf8NoBOM
}

$names = @(& $client --groups)
if ($LASTEXITCODE -ne 0 -or -not $names) { throw "Could not list the scenario groups of $client" }
if ($Shuffle) {
    if (-not $Seed) { $Seed = Get-Random -Minimum 1 -Maximum 1000000 }
    Write-Host "shuffle seed $Seed"
    $names = @($names | Get-Random -Count $names.Count -SetSeed $Seed)
}

$root = Join-Path ([System.IO.Path]::GetTempPath()) "msime-e2e-$PID"
# A failed run keeps its data, and words it learned must not reach this one.
if (Test-Path -LiteralPath $root) { Remove-Item -LiteralPath $root -Recurse -Force }
$saved = @{}
$variables = 'METASEQUOIA_IME_DATA_DIR', 'METASEQUOIA_IME_CONFIG_DIR', 'LOCALAPPDATA', 'TEMP', 'TMP'
foreach ($variable in $variables) { $saved[$variable] = [Environment]::GetEnvironmentVariable($variable) }
$watch = [System.Diagnostics.Stopwatch]::StartNew()
$failed = @()
$succeeded = $false
try {
    foreach ($name in $names) {
        if (-not $groups.ContainsKey($name)) { throw "No configuration for scenario group '$name'" }
        $data = Join-Path $root $name
        $settings = @{} + $common
        foreach ($key in $groups[$name].Keys) { $settings[$key] = $groups[$name][$key] }
        New-DataDirectory $data $settings
        foreach ($variable in $variables) {
            $value = if ($variable -in 'TEMP', 'TMP') { Join-Path $data 'tmp' } else { $data }
            [Environment]::SetEnvironmentVariable($variable, $value)
        }
        Write-Host "group $name"
        $process = Start-Process -FilePath $server -ArgumentList '--watchdog-managed --pipe-probe' `
            -WorkingDirectory (Split-Path $server) -PassThru
        try {
            # A second Server gives up at once on the single-instance mutex; the pipes then belong to the other one.
            if ($process.WaitForExit(200)) {
                throw "Server exited with code $($process.ExitCode); quit the installed input method first"
            }
            $left = [int]($TimeLimitSeconds - $watch.Elapsed.TotalSeconds)
            if ($left -le 0) { throw "The run exceeded $TimeLimitSeconds s before group $name" }
            $arguments = @($name, $process.Id, $left)
            if ($Shuffle) { $arguments += $Seed }
            & $client @arguments
            if ($LASTEXITCODE -ne 0) {
                $failed += $name
                # A CI machine is gone after the job, so the Server's side of the story has to be in the output.
                foreach ($log in Get-ChildItem -Path (Join-Path $data 'logs/*.log') -ErrorAction SilentlyContinue) {
                    Write-Host "--- last lines of $($log.Name)"
                    Get-Content -LiteralPath $log.FullName -Tail 60 -Encoding utf8 | Out-Host
                }
            }
            if ($process.HasExited) { throw "Server exited with code $($process.ExitCode) during group $name" }
        } finally {
            if (-not $process.HasExited) {
                Stop-Process -Id $process.Id -Force
                $process.WaitForExit(10000) | Out-Null
            }
            foreach ($variable in $variables) { [Environment]::SetEnvironmentVariable($variable, $saved[$variable]) }
        }
    }
    $succeeded = -not $failed
} finally {
    # After a failure only the logs and configurations stay; the dictionary copies are hundreds of megabytes. A Server
    # that has just exited can hold a database mapping for a moment longer.
    $discard = if ($succeeded) { $root } else {
        Get-ChildItem -LiteralPath $root -Directory | ForEach-Object { Get-ChildItem -LiteralPath $_.FullName } |
            Where-Object Name -NotIn 'logs', 'config.toml'
    }
    $discard | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host ('end-to-end scenarios took {0:N1} s' -f $watch.Elapsed.TotalSeconds)
if ($failed) { throw "End-to-end scenarios failed in: $($failed -join ', '); logs kept in $root" }
