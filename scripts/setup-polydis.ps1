# Sets up the optional Poly-Dis environment used by ai/polydis.py ("keep chords, change texture").
# Everything stays inside this folder's .runtime (CPU PyTorch venv, pip cache, weights) so nothing is
# written to the system drive's pip cache. Weights: Poly-Dis v1 from ZZWaang/icm-deep-music-generation
# (MIT code; trained on POP909), Google Drive file 1cwycGbbivs4EOfqG2euLs56o1g8LncGE.
param([string]$Python = "", [switch]$SkipWeights)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$runtime = Join-Path $root '.runtime'
$venv = Join-Path $runtime 'polydis-venv'
$weights = Join-Path $runtime 'polydis\polydis-v1.pt'
$expected = 'eae8cd37fb0c2d830a14401d6831d50c598550f5f62b61e680d6dd4b35c1b8b7'
$env:PIP_CACHE_DIR = Join-Path $runtime 'pip-cache'

if (-not $Python) {
    $found = Get-Command python -ErrorAction SilentlyContinue
    if (-not $found) { throw 'Python 3.10+ is required; pass -Python <path to python.exe>.' }
    $Python = $found.Source
}
$venvPython = Join-Path $venv 'Scripts\python.exe'
if (-not (Test-Path -LiteralPath $venvPython)) { & $Python -m venv $venv }
& $venvPython -m pip install --upgrade pip
& $venvPython -m pip install torch --index-url https://download.pytorch.org/whl/cpu
& $venvPython -m pip install numpy pretty_midi gdown
& $venvPython -m pip cache purge | Out-Null

if (-not $SkipWeights) {
    New-Item -ItemType Directory -Force (Split-Path -Parent $weights) | Out-Null
    if (-not (Test-Path -LiteralPath $weights)) {
        & $venvPython -m gdown 'https://drive.google.com/uc?id=1cwycGbbivs4EOfqG2euLs56o1g8LncGE' -O $weights
    }
    $hash = (Get-FileHash -LiteralPath $weights -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($hash -ne $expected) { throw "Unexpected Poly-Dis weights hash $hash" }
}
& $venvPython -c "import torch; print('Poly-Dis ready: torch', torch.__version__)"
