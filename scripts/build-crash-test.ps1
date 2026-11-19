param([int]$Jobs = 2, [switch]$MultiOut)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$setup = Join-Path $projectRoot '.tools\msvc\setup_x64.bat'
$cmakeExe = Join-Path $projectRoot '.tools\python\cmake\data\bin\cmake.exe'
$ninjaExe = Join-Path $projectRoot '.tools\python\bin\ninja.exe'
if (-not (Test-Path -LiteralPath $setup)) { throw 'Native compiler is missing. See DEVELOPMENT.md.' }
if (-not (Test-Path -LiteralPath $cmakeExe)) { throw 'CMake is missing. See DEVELOPMENT.md.' }
# Read compiler environment only; no shell file operations or plugin publication.
$compilerEnvironment = & $env:ComSpec /d /c "call `"$setup`" >nul && set"
foreach ($entry in $compilerEnvironment) {
    $index = $entry.IndexOf('=')
    if ($index -gt 0) { [Environment]::SetEnvironmentVariable($entry.Substring(0, $index), $entry.Substring($index + 1), 'Process') }
}
$buildDirectory = Join-Path $projectRoot 'build'
$fixtureOptions = @('-DAFM_BUILD_CRASH_TEST=ON')
$targets = @('AFMCrashTest_VST3', 'AFMCrashTest_VST', 'AFMChainTest_VST3')
if ($MultiOut) {
    $fixtureOptions += '-DAFM_BUILD_MULTI_OUT_TEST=ON'
    $targets += 'AFMMultiOutTest_VST3'
}
& $cmakeExe -S $projectRoot -B $buildDirectory -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninjaExe" -DCMAKE_BUILD_TYPE=Release @fixtureOptions
if ($LASTEXITCODE -ne 0) { throw 'Crash fixture configuration failed.' }
& $cmakeExe --build $buildDirectory --target @targets --parallel $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Crash fixture build failed.' }
Write-Output (Join-Path $buildDirectory 'AFMCrashTest_artefacts\Release\VST3\AFM Crash Test.vst3')
