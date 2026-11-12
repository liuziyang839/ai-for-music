$ErrorActionPreference = 'Stop'
$pitchRoot = Split-Path -Parent $PSScriptRoot
$pitchManifest = Get-Content -Encoding UTF8 -LiteralPath (Join-Path $pitchRoot 'third_party/pitch/manifest.json') -Raw | ConvertFrom-Json
$pitchArchive = Join-Path $pitchRoot '.deps/pitch-downloads/rubberband-4.0.0.zip'
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $pitchArchive) | Out-Null
if (-not (Test-Path -LiteralPath $pitchArchive)) {
    Invoke-WebRequest -UseBasicParsing -Uri $pitchManifest.rubberBand.sourceUrl -OutFile $pitchArchive
}
if ((Get-FileHash -LiteralPath $pitchArchive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $pitchManifest.rubberBand.archiveSha256) {
    throw 'Rubber Band official source archive SHA-256 mismatch'
}
if (-not (Test-Path -LiteralPath (Join-Path $pitchRoot '.deps/rubberband-4.0.0/single/RubberBandSingle.cpp'))) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $pitchZip = [IO.Compression.ZipFile]::OpenRead($pitchArchive)
    try {
        $pitchSourceRoot = [IO.Path]::GetFullPath((Join-Path $pitchRoot '.deps/rubberband-4.0.0')) + [IO.Path]::DirectorySeparatorChar
        foreach ($pitchEntry in $pitchZip.Entries) {
            $pitchDestination = [IO.Path]::GetFullPath((Join-Path (Join-Path $pitchRoot '.deps') $pitchEntry.FullName))
            if ($pitchDestination -ne $pitchSourceRoot.TrimEnd('\') -and -not $pitchDestination.StartsWith($pitchSourceRoot, [StringComparison]::OrdinalIgnoreCase)) {
                throw 'Unsafe Rubber Band source archive entry'
            }
        }
    } finally { $pitchZip.Dispose() }
    Expand-Archive -LiteralPath $pitchArchive -DestinationPath (Join-Path $pitchRoot '.deps')
}
foreach ($pitchDestination in @((Join-Path $pitchRoot 'app/licenses'), (Join-Path $pitchRoot 'build/AIForMusic_artefacts/Release/licenses'))) {
    New-Item -ItemType Directory -Force -Path $pitchDestination | Out-Null
    Copy-Item -Path (Join-Path $pitchRoot 'third_party/pitch/*.txt') -Destination $pitchDestination -Force
    Copy-Item -LiteralPath (Join-Path $pitchRoot 'third_party/pitch/manifest.json') -Destination (Join-Path $pitchDestination 'pitch-manifest.json') -Force
}
