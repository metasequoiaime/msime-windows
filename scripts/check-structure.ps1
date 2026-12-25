$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot 'ci/check-structure.py'
foreach ($python in 'python', 'python3') {
    if (-not (Get-Command $python -CommandType Application -ErrorAction SilentlyContinue)) { continue }
    $usable = $false
    try {
        & $python -c 'pass' 2>&1 | Out-Null
        $usable = $LASTEXITCODE -eq 0
    } catch {}
    if ($usable) {
        $ErrorActionPreference = 'Continue'
        & $python $script @args
        exit $LASTEXITCODE
    }
}
Write-Error '结构检查需要 Python 3.11 或更新版本，PATH 上没有找到 python 或 python3'
exit 1
