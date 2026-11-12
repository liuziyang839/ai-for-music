$ErrorActionPreference = 'Stop'
$araProjectRoot = Split-Path -Parent $PSScriptRoot
$araManifest = Get-Content -Encoding UTF8 -LiteralPath (Join-Path $araProjectRoot 'third_party/ara/manifest.json') -Raw | ConvertFrom-Json
$araSdkRoot = [IO.Path]::GetFullPath((Join-Path $araProjectRoot '.deps/ara_sdk'))
$araArchiveRoot = Join-Path $araProjectRoot '.deps/ara-archives'
New-Item -ItemType Directory -Force -Path $araArchiveRoot | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
foreach ($araProperty in $araManifest.parts.PSObject.Properties) {
    $araName = $araProperty.Name
    $araPart = $araProperty.Value
    $araArchive = Join-Path $araArchiveRoot ($araName + '-' + $araPart.commit + '.zip')
    if (-not (Test-Path -LiteralPath $araArchive)) {
        Invoke-WebRequest -UseBasicParsing -Uri $araPart.sourceUrl -OutFile $araArchive
    }
    if ((Get-FileHash -LiteralPath $araArchive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $araPart.archiveSha256) {
        throw "Official $araName archive SHA-256 mismatch"
    }
    $araDestinationRoot = if ($araName -eq 'ARA_SDK') { $araSdkRoot } else { Join-Path $araSdkRoot $araName }
    $araMarker = Join-Path $araSdkRoot ('.afm-' + $araName + '.sha256')
    if (-not (Test-Path -LiteralPath $araMarker) -or (Get-Content -LiteralPath $araMarker -Raw).Trim() -ne $araPart.archiveSha256) {
        $araZip = [IO.Compression.ZipFile]::OpenRead($araArchive)
        try {
            $araBoundary = [IO.Path]::GetFullPath($araDestinationRoot) + [IO.Path]::DirectorySeparatorChar
            foreach ($araEntry in $araZip.Entries) {
                $araRelative = $araEntry.FullName.Substring($araEntry.FullName.IndexOf('/') + 1)
                if (-not $araRelative -or $araEntry.FullName.EndsWith('/')) { continue }
                $araDestination = [IO.Path]::GetFullPath((Join-Path $araDestinationRoot $araRelative))
                if (-not $araDestination.StartsWith($araBoundary, [StringComparison]::OrdinalIgnoreCase)) {
                    throw 'Unsafe ARA SDK archive entry'
                }
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $araDestination) | Out-Null
                [IO.Compression.ZipFileExtensions]::ExtractToFile($araEntry, $araDestination, $true)
            }
        } finally { $araZip.Dispose() }
        [IO.File]::WriteAllText($araMarker, $araPart.archiveSha256)
    }
    $araVerifyFile = Join-Path $araDestinationRoot $araPart.verifyFile
    if ((Get-FileHash -LiteralPath $araVerifyFile -Algorithm SHA256).Hash.ToLowerInvariant() -ne $araPart.verifySha256) {
        throw "Pinned $araName header SHA-256 mismatch"
    }
}
foreach ($araLicenseDestination in @((Join-Path $araProjectRoot 'app/licenses'), (Join-Path $araProjectRoot 'build/AIForMusic_artefacts/Release/licenses'))) {
    New-Item -ItemType Directory -Force -Path $araLicenseDestination | Out-Null
    Copy-Item -Path (Join-Path $araProjectRoot 'third_party/ara/*.txt') -Destination $araLicenseDestination -Force
    Copy-Item -LiteralPath (Join-Path $araProjectRoot 'third_party/ara/manifest.json') -Destination (Join-Path $araLicenseDestination 'ara-manifest.json') -Force
}
