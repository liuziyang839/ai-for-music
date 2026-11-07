param([switch]$AcceptCompilerLicense)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$toolsDirectory = Join-Path $projectRoot '.tools'
New-Item -ItemType Directory -Force -Path $toolsDirectory | Out-Null
$webviewVersion = '1.0.3485.44'
$webviewDirectory = Join-Path $projectRoot '.deps\webview2'
$webviewPackage = Join-Path $webviewDirectory "Microsoft.Web.WebView2.$webviewVersion"
$webviewMarker = Join-Path $webviewDirectory 'afm-package-version.txt'
if (-not (Test-Path -LiteralPath (Join-Path $webviewPackage 'build\native\include\WebView2.h')) -or
    -not (Test-Path -LiteralPath (Join-Path $webviewPackage 'build\native\x64\WebView2LoaderStatic.lib')) -or
    -not (Test-Path -LiteralPath $webviewMarker) -or
    (Get-Content -LiteralPath $webviewMarker -Raw).Trim() -ne $webviewVersion) {
    $packageFile = Join-Path $toolsDirectory "Microsoft.Web.WebView2.$webviewVersion.nupkg"
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $packageArchive = $null
    if (Test-Path -LiteralPath $packageFile) {
        try { $packageArchive = [IO.Compression.ZipFile]::OpenRead($packageFile) } catch { $packageArchive = $null }
    }
    if ($null -eq $packageArchive) {
        Invoke-WebRequest -Uri "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/$webviewVersion" -OutFile $packageFile
        $packageArchive = [IO.Compression.ZipFile]::OpenRead($packageFile)
    }
    New-Item -ItemType Directory -Force -Path $webviewPackage | Out-Null
    try {
        $packageRoot = [IO.Path]::GetFullPath($webviewPackage) + [IO.Path]::DirectorySeparatorChar
        foreach ($entry in $packageArchive.Entries) {
            $targetPath = [IO.Path]::GetFullPath((Join-Path $webviewPackage $entry.FullName))
            if (-not $targetPath.StartsWith($packageRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid WebView2 archive entry.' }
            if ($entry.Name.Length -eq 0) { New-Item -ItemType Directory -Force -Path $targetPath | Out-Null }
            else {
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $targetPath) | Out-Null
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $targetPath, $true)
            }
        }
    } finally { $packageArchive.Dispose() }
    if (-not (Test-Path -LiteralPath (Join-Path $webviewPackage 'build\native\x64\WebView2LoaderStatic.lib'))) { throw 'WebView2 SDK extraction is incomplete.' }
    Set-Content -LiteralPath $webviewMarker -Value $webviewVersion -Encoding ascii
}
$lockData = Get-Content -LiteralPath (Join-Path $projectRoot 'dependencies.lock.json') -Raw | ConvertFrom-Json
$engineDirectory = Join-Path $projectRoot '.deps\tracktion_engine'
if (-not (Test-Path -LiteralPath (Join-Path $engineDirectory '.git'))) {
    & git clone --no-checkout $lockData.tracktion_engine.url $engineDirectory
    if ($LASTEXITCODE -ne 0) { throw 'Could not download the audio engine.' }
    & git -C $engineDirectory checkout --detach $lockData.tracktion_engine.commit
    if ($LASTEXITCODE -ne 0) { throw 'Could not select the locked engine revision.' }
}
$actualCommit = & git -C $engineDirectory rev-parse HEAD
if ($actualCommit.Trim() -ne $lockData.tracktion_engine.commit) { throw 'Engine revision differs from dependencies.lock.json. Resolve this before building.' }
& git -C $engineDirectory config submodule.modules/juce.url $lockData.juce.url
& git -C $engineDirectory submodule update --init --depth 1
if ($LASTEXITCODE -ne 0) { throw 'Could not download the JUCE revision selected by the engine.' }
& python -m pip install --target (Join-Path $toolsDirectory 'python') --index-url https://pypi.org/simple --timeout 30 'cmake==4.2.3' 'ninja==1.13.0' -r (Join-Path $projectRoot 'ai\requirements.txt')
if ($LASTEXITCODE -ne 0) { throw 'Could not install the local build and MCP dependencies.' }
if (-not (Test-Path -LiteralPath (Join-Path $toolsDirectory 'msvc\setup_x64.bat'))) {
    if (-not $AcceptCompilerLicense) { throw 'Compiler setup requires acceptance of the Microsoft compiler terms. Rerun with -AcceptCompilerLicense after reviewing them.' }
    $helper = Join-Path $toolsDirectory 'portable-msvc.py'
    Invoke-WebRequest -Uri 'https://gist.githubusercontent.com/mmozeiko/7f3162ec2988e81e56d5c4e22cde9977/raw/portable-msvc.py' -OutFile $helper
    $expectedHash = '1791CCCCA594FF083CE8D3E0A139E6156D2C312E24332A909E608010F0230A51'
    if ((Get-FileHash -LiteralPath $helper -Algorithm SHA256).Hash -ne $expectedHash) { throw 'Compiler helper changed. Review and update its expected hash before executing it.' }
    Push-Location $toolsDirectory
    try {
        & python -u $helper --vs 2022 --msvc-version 14.44 --sdk-version 26100 --accept-license
        if ($LASTEXITCODE -ne 0) { throw 'Compiler setup failed. Cached packages can be reused on retry.' }
    } finally { Pop-Location }
}
