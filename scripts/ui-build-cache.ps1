# Content hashes include file names so additions, removals and renames invalidate the cache.
function Get-UiInputHash([string]$Directory) {
    $files = [Collections.Generic.List[string]]::new()
    $pending = [Collections.Generic.Stack[string]]::new()
    $pending.Push($Directory)
    while ($pending.Count -gt 0) {
        foreach ($entry in Get-ChildItem -LiteralPath $pending.Pop() -Force) {
            if ($entry.PSIsContainer) {
                if ($entry.Name -notin @('node_modules', 'dist', '.git')) { $pending.Push($entry.FullName) }
            } else { $files.Add($entry.FullName) }
        }
    }
    $rows = foreach ($file in ($files | Sort-Object)) {
        $relative = $file.Substring($Directory.TrimEnd('\', '/').Length + 1).Replace('\', '/')
        $relative + ' ' + (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash
    }
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes(($rows -join "`n"))))).Replace('-', '').ToLowerInvariant() }
    finally { $sha.Dispose() }
}

function Get-UiOutputHashes([string]$Directory) {
    $hashes = @{}
    if (Test-Path -LiteralPath $Directory) {
        foreach ($file in Get-ChildItem -LiteralPath $Directory -Recurse -File) {
            $relative = $file.FullName.Substring($Directory.TrimEnd('\', '/').Length + 1).Replace('\', '/')
            $hashes[$relative] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        }
    }
    return $hashes
}

function Test-UiBuildCache([string]$CacheFile, [string]$InputHash, [string]$Dist, [string]$Deployed) {
    if (-not (Test-Path -LiteralPath $CacheFile)) { return $false }
    try {
        $cache = Get-Content -Encoding UTF8 -Raw -LiteralPath $CacheFile | ConvertFrom-Json
        if ($cache.inputHash -ne $InputHash -or -not $cache.outputs.'index.html') { return $false }
        $built = Get-UiOutputHashes $Dist
        $deployedHashes = Get-UiOutputHashes $Deployed
        $expected = @($cache.outputs.PSObject.Properties)
        if ($built.Count -ne $expected.Count -or $deployedHashes.Count -ne $expected.Count) { return $false }
        foreach ($entry in $expected) {
            if ($built[$entry.Name] -ne $entry.Value -or $deployedHashes[$entry.Name] -ne $entry.Value) { return $false }
        }
        return $true
    } catch { return $false }
}

function Write-UiBuildCache([string]$CacheFile, [string]$InputHash, [string]$Dist) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $CacheFile) | Out-Null
    $temporary = $CacheFile + '.' + $PID + '.tmp'
    @{ inputHash = $InputHash; outputs = (Get-UiOutputHashes $Dist) } | ConvertTo-Json -Depth 4 | Set-Content -Encoding UTF8 -LiteralPath $temporary
    Move-Item -LiteralPath $temporary -Destination $CacheFile -Force
}
