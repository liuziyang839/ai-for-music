param([int]$Jobs = 2)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$setup = Join-Path $projectRoot '.tools\msvc\setup_x64.bat'
$cmakeExe = Join-Path $projectRoot '.tools\python\cmake\data\bin\cmake.exe'
$compilerEnvironment = & $env:ComSpec /d /c "call `"$setup`" >nul && set"
foreach ($entry in $compilerEnvironment) {
    $index = $entry.IndexOf('=')
    if ($index -gt 0) { [Environment]::SetEnvironmentVariable($entry.Substring(0,$index), $entry.Substring($index+1), 'Process') }
}
& $cmakeExe -S $projectRoot -B (Join-Path $projectRoot 'build') -DAFM_BUILD_ISOLATION_PROBE=ON
if ($LASTEXITCODE -ne 0) { throw 'Probe configuration failed.' }
& $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMIsolationProbe --parallel $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Probe build failed.' }
