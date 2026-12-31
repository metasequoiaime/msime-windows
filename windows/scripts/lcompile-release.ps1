# Build the TSF DLL without depending on the caller's working directory.
[CmdletBinding()]
param(
    [ValidateSet('32', '64')][string]$Architecture = '64',
    # ALL_BUILD also builds test_windows_ipc_contract and the tests/ subdirectory, neither of which
    # is packaged. Naming the DLL target keeps a local packaging run from paying for them; the test
    # jobs still build ALL_BUILD by passing -Target ALL_BUILD.
    [string]$Target = 'MetasequoiaImeTsf',
    # The Visual Studio generator wires ZERO_CHECK into every target, so a build regenerates itself
    # whenever CMakeLists.txt changes. Re-running configure up front only costs ~10s per build
    # directory without changing the result, so do it once and let ZERO_CHECK handle the rest.
    [switch]$Reconfigure
)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$buildDirectory = Join-Path $projectRoot "build$Architecture-release"
Push-Location $projectRoot
try {
    # A failed configure (e.g. vcpkg install error) still leaves CMakeCache.txt behind, so key off
    # generate.stamp, which is only written once project generation succeeds.
    if ($Reconfigure -or -not (Test-Path -LiteralPath (Join-Path $buildDirectory 'CMakeFiles\generate.stamp'))) {
        cmake "--preset=for$Architecture-release"
        if ($LASTEXITCODE -ne 0) { throw "TSF $Architecture configure failed ($LASTEXITCODE)" }
    }
    # --parallel only runs independent projects side by side; within one project the Visual Studio
    # generator hands every source to a single cl.exe. cl reads extra options from the CL variable,
    # and /MP makes it compile them side by side. UseMultiToolTask is not a substitute: it misreads
    # the tracking logs of earlier builds and skips objects that are missing.
    $savedCl = $env:CL
    $env:CL = "/MP $savedCl".Trim()
    try { cmake --build $buildDirectory --config Release --target $Target --parallel }
    finally { $env:CL = $savedCl }
    if ($LASTEXITCODE -ne 0) { throw "TSF $Architecture build failed ($LASTEXITCODE)" }
} finally { Pop-Location }
