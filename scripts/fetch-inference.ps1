$ErrorActionPreference = 'Stop'
$analysisRoot = Split-Path -Parent $PSScriptRoot
$cache = Join-Path $analysisRoot '.deps/inference-downloads'
New-Item -ItemType Directory -Force -Path $cache | Out-Null
$manifest = Get-Content -LiteralPath (Join-Path $analysisRoot 'models/manifest.json') -Raw | ConvertFrom-Json
function Get-VerifiedAsset($url, $path, $sha) {
    if (-not (Test-Path -LiteralPath $path)) { Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $path }
    if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant() -ne $sha) { throw "SHA-256 check failed: $path" }
}
# ONNX Runtime 1.23.2 (CPU) comes from Microsoft's official NuGet package: the GitHub release zip used before
# now returns 404. Only an SDK that is missing is fetched; the layout under .deps matches the old zip
# (include/, lib/, licence files) and the DLL hash check below proves both sources ship the same binary.
$sdk = Join-Path $analysisRoot '.deps/onnxruntime-win-x64-1.23.2'
if (-not (Test-Path -LiteralPath (Join-Path $sdk 'include/onnxruntime_cxx_api.h'))) {
    $package = Join-Path $cache ('microsoft.ml.onnxruntime.' + $manifest.runtime.version + '.nupkg')
    Get-VerifiedAsset $manifest.runtime.url $package $manifest.runtime.packageSha256
    $unpacked = Join-Path $cache 'onnxruntime-nuget'
    if (Test-Path -LiteralPath $unpacked) { Remove-Item -LiteralPath $unpacked -Recurse -Force }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::ExtractToDirectory($package, $unpacked)
    New-Item -ItemType Directory -Force -Path (Join-Path $sdk 'include'), (Join-Path $sdk 'lib') | Out-Null
    Copy-Item -Path (Join-Path $unpacked 'build/native/include/*') -Destination (Join-Path $sdk 'include') -Force
    Copy-Item -Path (Join-Path $unpacked 'runtimes/win-x64/native/*') -Destination (Join-Path $sdk 'lib') -Force
    foreach ($notice in 'LICENSE', 'ThirdPartyNotices.txt') { Copy-Item -LiteralPath (Join-Path $unpacked $notice) -Destination $sdk -Force }
    Remove-Item -LiteralPath $unpacked -Recurse -Force
}
foreach ($model in $manifest.models) {
    Get-VerifiedAsset $model.url (Join-Path $analysisRoot ('models/' + $model.file)) $model.sha256
}
foreach ($model in $manifest.songModels) {
    $file = Join-Path $analysisRoot ('models/' + $model.file)
    if ((Get-Item -LiteralPath $file).Length -ne $model.bytes -or
        (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant() -ne $model.sha256) {
        throw "Bundled song model integrity check failed: $file"
    }
}
if ((Get-FileHash -LiteralPath (Join-Path $sdk 'lib/onnxruntime.dll') -Algorithm SHA256).Hash.ToLowerInvariant() -ne $manifest.runtime.sha256) { throw 'Runtime DLL integrity check failed' }
if ($manifest.directml) {
    $dmlRoot = Join-Path $analysisRoot '.deps/onnxruntime-directml-1.23.0'
    $dmlNative = Join-Path $dmlRoot 'runtime/runtimes/win-x64/native'
    $dmlLibrary = Join-Path $dmlRoot 'directml/bin/x64-win/DirectML.dll'
    foreach ($package in @($manifest.directml.runtimePackage, $manifest.directml.directmlPackage)) {
        $packageFile = Join-Path $cache $package.file
        Get-VerifiedAsset $package.url $packageFile $package.sha256
        $unpacked = if ($package.file -eq $manifest.directml.runtimePackage.file) { Join-Path $dmlRoot 'runtime' } else { Join-Path $dmlRoot 'directml' }
        if (-not (Test-Path -LiteralPath $unpacked)) {
            Add-Type -AssemblyName System.IO.Compression.FileSystem
            [System.IO.Compression.ZipFile]::ExtractToDirectory($packageFile, $unpacked)
        }
    }
}
foreach ($destination in @((Join-Path $analysisRoot 'app'), (Join-Path $analysisRoot 'build/AIForMusic_artefacts/Release'))) {
    New-Item -ItemType Directory -Force -Path $destination, (Join-Path $destination 'models'), (Join-Path $destination 'licenses') | Out-Null
    Copy-Item -LiteralPath (Join-Path $sdk 'lib/onnxruntime.dll') -Destination $destination -Force
    Copy-Item -LiteralPath (Join-Path $analysisRoot 'models/manifest.json') -Destination (Join-Path $destination 'models') -Force
    foreach ($model in $manifest.models) {
        Copy-Item -LiteralPath (Join-Path $analysisRoot ('models/' + $model.file)) -Destination (Join-Path $destination 'models') -Force
    }
    foreach ($model in $manifest.songModels) {
        Copy-Item -LiteralPath (Join-Path $analysisRoot ('models/' + $model.file)) -Destination (Join-Path $destination 'models') -Force
    }
    Copy-Item -Path (Join-Path $analysisRoot 'third_party/inference/*.txt') -Destination (Join-Path $destination 'licenses') -Force
    Copy-Item -LiteralPath (Join-Path $analysisRoot 'third_party/chordino/COPYING') -Destination (Join-Path $destination 'licenses/Chordino-COPYING.txt') -Force
    if ($manifest.directml) {
        $dmlDestination = Join-Path $destination 'inference/directml'
        New-Item -ItemType Directory -Force -Path $dmlDestination | Out-Null
        foreach ($asset in $manifest.directml.libraries) {
            $source = if ($asset.file -eq 'DirectML.dll') { $dmlLibrary } else { Join-Path $dmlNative $asset.file }
            if ((Get-Item -LiteralPath $source).Length -ne $asset.bytes -or
                (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash.ToLowerInvariant() -ne $asset.sha256) { throw "DirectML DLL integrity check failed: $source" }
            Copy-Item -LiteralPath $source -Destination (Join-Path $dmlDestination $asset.file) -Force
        }
    }
    if (Test-Path -LiteralPath (Join-Path $analysisRoot 'third_party/scnet')) {
        Copy-Item -Path (Join-Path $analysisRoot 'third_party/scnet/*.txt') -Destination (Join-Path $destination 'licenses') -Force
    }
}
