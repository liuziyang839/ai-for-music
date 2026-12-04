param([ValidateRange(1, [int]::MaxValue)][int]$Jobs = 2, [switch]$SkipUI, [switch]$TestMidi, [switch]$StemTests, [switch]$BuiltinTests, [switch]$AnalysisTests, [switch]$PitchTests, [switch]$AraTests, [switch]$PlayersTests, [switch]$MixTests, [switch]$SampleEditorTests)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'ui-build-cache.ps1')
if (-not $PSBoundParameters.ContainsKey('Jobs') -and $env:CMAKE_BUILD_PARALLEL_LEVEL) {
    $parsedJobs = 0
    if (-not [int]::TryParse($env:CMAKE_BUILD_PARALLEL_LEVEL, [ref]$parsedJobs) -or $parsedJobs -lt 1) { throw 'CMAKE_BUILD_PARALLEL_LEVEL must be a positive integer.' }
    $Jobs = $parsedJobs
}
$setup = Join-Path $projectRoot '.tools\msvc\setup_x64.bat'
$cmakeExe = Join-Path $projectRoot '.tools\python\cmake\data\bin\cmake.exe'
$ninjaExe = Join-Path $projectRoot '.tools\python\bin\ninja.exe'
& (Join-Path $PSScriptRoot 'fetch-inference.ps1')
& (Join-Path $PSScriptRoot 'fetch-pitch.ps1')
& (Join-Path $PSScriptRoot 'fetch-ara.ps1')
if (-not (Test-Path -LiteralPath $setup)) { throw 'Native compiler is missing. See README for setup.' }
if (-not (Test-Path -LiteralPath $cmakeExe)) { throw 'CMake is missing. Install cmake and ninja into .tools/python.' }
# The compiler setup only emits environment variables; it does not operate on files.
$compilerEnvironment = & $env:ComSpec /d /c "call `"$setup`" >nul && set"
foreach ($entry in $compilerEnvironment) {
    $index = $entry.IndexOf('=')
    if ($index -gt 0) { [Environment]::SetEnvironmentVariable($entry.Substring(0,$index), $entry.Substring($index+1), 'Process') }
}
$midiTestOption = if ($TestMidi) { 'ON' } else { 'OFF' }
$stemTestOption = if ($StemTests) { 'ON' } else { 'OFF' }
$pitchTestOption = if ($PitchTests) { 'ON' } else { 'OFF' }
$araTestOption = if ($AraTests) { 'ON' } else { 'OFF' }
$sampleEditorTestOption = if ($SampleEditorTests) { 'ON' } else { 'OFF' }
& $cmakeExe -S $projectRoot -B (Join-Path $projectRoot 'build') -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninjaExe" -DCMAKE_BUILD_TYPE=Release "-DAFM_ENABLE_MIDI_TESTS=$midiTestOption" "-DAFM_ENABLE_STEM_TESTS=$stemTestOption" "-DAFM_BUILD_PITCH_BENCH=$pitchTestOption" "-DAFM_BUILD_ARA_TEST=$araTestOption" "-DAFM_BUILD_SAMPLE_EDITOR_TEST=$sampleEditorTestOption"
if ($LASTEXITCODE -ne 0) { throw 'Configuration failed.' }
& $cmakeExe --build (Join-Path $projectRoot 'build') --target AIForMusic --parallel $Jobs
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
if ($BuiltinTests) {
    & $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMBuiltinDSPTest --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'Built-in DSP test build failed.' }
}
if ($PlayersTests) {
    & $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMAiPlayersTest --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'AI players engine test build failed.' }
}
if ($MixTests) {
    & $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMMixAssistantTest --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'Mix assistant DSP test build failed.' }
}
if ($AnalysisTests) {
    & $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMBasicPitchTest --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'Basic Pitch decoder test build failed.' }
}
if ($PitchTests) {
    & $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMPitchEngineBench AFMPitchTuneTest AFMPitchTuneNeuralTest --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'Pitch engine comparison build failed.' }
}
if ($AraTests) {
    & $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMAraTest_VST3 AFMAraFactoryProbe --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'ARA reference fixture build failed.' }
}
if ($SampleEditorTests) {
    & $cmakeExe --build (Join-Path $projectRoot 'build') --target AFMSampleEditorTest_VST3 --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'Sample editor VST3 fixture build failed.' }
}
$applicationDirectory = Join-Path $projectRoot 'app'
New-Item -ItemType Directory -Force -Path $applicationDirectory | Out-Null
Copy-Item -LiteralPath (Join-Path $projectRoot 'build\AIForMusic_artefacts\Release\AIForMusic.exe') -Destination (Join-Path $applicationDirectory 'AIForMusic.exe') -Force
Copy-Item -LiteralPath (Join-Path $projectRoot 'build\AIForMusic_artefacts\Release\AIForMusic.pdb') -Destination (Join-Path $applicationDirectory 'AIForMusic.pdb') -Force
$uiDirectory = Join-Path $projectRoot 'ui'
if ($SkipUI) { Write-Output 'Skipping UI build (-SkipUI).' }
elseif (Test-Path -LiteralPath (Join-Path $uiDirectory 'package.json')) {
    $uiInputHash = Get-UiInputHash $uiDirectory
    $uiCache = Join-Path $projectRoot '.runtime/build-ui-cache.json'
    $uiDist = Join-Path $uiDirectory 'dist'
    $uiDeployed = Join-Path $applicationDirectory 'ui'
    if (Test-UiBuildCache $uiCache $uiInputHash $uiDist $uiDeployed) {
        Write-Output 'Skipping UI build (input and deployed output SHA-256 match).'
        Write-Output (Join-Path $applicationDirectory 'AIForMusic.exe')
        return
    }
    Push-Location $uiDirectory
    try {
        if (-not (Get-Command npm.cmd -ErrorAction SilentlyContinue)) { throw 'npm is not installed.' }
        # Reinstall whenever the lock file changes, not only when node_modules is missing: a pull that adds or
        # bumps a dependency (e.g. vexflow) must not build against stale modules.
        $lockFile = if (Test-Path -LiteralPath 'package-lock.json') { 'package-lock.json' } else { 'package.json' }
        $lockHash = (Get-FileHash -LiteralPath $lockFile -Algorithm SHA256).Hash
        $lockStamp = 'node_modules/.afm-lock-sha256'
        $installed = if (Test-Path -LiteralPath $lockStamp) { (Get-Content -LiteralPath $lockStamp -Raw).Trim() } else { '' }
        if (-not (Test-Path -LiteralPath 'node_modules') -or $installed -ne $lockHash) {
            if ($lockFile -eq 'package-lock.json') { & npm.cmd ci } else { & npm.cmd install }
            if ($LASTEXITCODE -ne 0) { throw 'UI dependency installation failed.' }
            Set-Content -LiteralPath $lockStamp -Value $lockHash -Encoding ascii
        }
        & npm.cmd run build
        if ($LASTEXITCODE -ne 0) { throw 'UI build failed.' }
        if (-not (Test-Path -LiteralPath 'dist\index.html')) { throw 'UI build did not produce dist/index.html.' }
        $destination = Join-Path $applicationDirectory 'ui'
        if (Test-Path -LiteralPath $destination) { Remove-Item -LiteralPath $destination -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $destination | Out-Null
        Copy-Item -Path (Join-Path $uiDirectory 'dist\*') -Destination $destination -Recurse -Force
        Write-UiBuildCache $uiCache $uiInputHash $uiDist
    } catch {
        # Fail loudly: a stale app\ui next to a new AIForMusic.exe is worse than a failed build.
        # Use -SkipUI to build only the native app on purpose.
        throw "Native build succeeded, but the UI build failed (app\ui was not updated): $_"
    }
    finally { Pop-Location }
} else { Write-Warning 'ui/package.json is not ready; skipping the UI build.' }
Write-Output (Join-Path $applicationDirectory 'AIForMusic.exe')
