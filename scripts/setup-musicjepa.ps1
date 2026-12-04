# Sets up Music-JEPA piano transcription (ai/musicjepa.py). Everything goes under this folder's .runtime:
#   .runtime/torch-cuda      PyTorch env (CUDA 12.6 build if an NVIDIA GPU is present, else CPU); shared with whole-song-gen
#   .runtime/musicjepa/code  official code, github.com/ZZWaang/music-jepa (MIT; see its README for third-party parts)
#   .runtime/musicjepa/checkpoints/music_jepa  Hugging Face ZzWaang/music-jepa (main model + bundle, about 190 MB)
# No pip or Hugging Face cache is written to the system drive.
param([string]$Python = "", [switch]$Cpu)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$runtime = Join-Path $root '.runtime'
$venv = Join-Path $runtime 'torch-cuda'
$code = Join-Path $runtime 'musicjepa\code'
$checkpoints = Join-Path $runtime 'musicjepa\checkpoints'
$env:PIP_CACHE_DIR = Join-Path $runtime 'pip-cache'
$env:HF_HOME = Join-Path $runtime 'hf-home'

if (-not $Python) {
    $found = Get-Command python -ErrorAction SilentlyContinue
    if (-not $found) { throw 'Python 3.10+ is required; pass -Python <path to python.exe>.' }
    $Python = $found.Source
}
$venvPython = Join-Path $venv 'Scripts\python.exe'
if (-not (Test-Path -LiteralPath $venvPython)) { & $Python -m venv $venv }
$gpu = (-not $Cpu) -and (Get-Command nvidia-smi -ErrorAction SilentlyContinue)
$index = if ($gpu) { 'https://download.pytorch.org/whl/cu126' } else { 'https://download.pytorch.org/whl/cpu' }
& $venvPython -m pip install --no-cache-dir --upgrade pip
& $venvPython -m pip install --no-cache-dir torch torchvision --index-url $index
& $venvPython -m pip install --no-cache-dir "lightning~=2.5.5" "timm>=0.9.16,<2" omegaconf librosa soundfile mido huggingface_hub

if (-not (Test-Path -LiteralPath (Join-Path $code 'src'))) {
    git clone --depth 1 https://github.com/ZZWaang/music-jepa.git $code
}
& $venvPython -c "from huggingface_hub import snapshot_download; snapshot_download('ZzWaang/music-jepa', local_dir=r'$checkpoints', allow_patterns=['music_jepa/*'])"
& $venvPython -c "import torch; print('Music-JEPA ready: torch', torch.__version__, 'cuda', torch.cuda.is_available())"
