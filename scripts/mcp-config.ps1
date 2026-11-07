$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$pythonExecutable = (Get-Command python -ErrorAction Stop).Source
$config = @{ mcpServers = @{ 'ai-for-music' = @{
    command = $pythonExecutable
    args = @((Join-Path $projectRoot 'ai\mcp_server.py'))
    env = @{ AI_FOR_MUSIC_ENDPOINT = (Join-Path $projectRoot '.runtime\session.json') }
} } }
$outputPath = Join-Path $projectRoot 'ai\mcp-config.local.json'
$config | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $outputPath -Encoding utf8
Write-Output $outputPath
