"""Offline rendering through the host's own built-in effects, for experiments.

Runs audio through AI for Music's built-in processors without starting the host:
the same C++ DSP code (src/BuiltinDynamicsDSP.cpp, src/BuiltinMixingDSP.cpp,
src/BuiltinAnalysisDSP.cpp) compiled into the AFMBuiltinDSPTest fixture
(scripts/build.ps1 -BuiltinTests). What you render here is what the host plays.

    import numpy as np, afm_fx
    out = afm_fx.render(audio, 48000, [
        ("afm_compressor", {"threshold": -18, "ratio": 4}),
        ("afm_delay", {"division": 6, "feedback": 40}),          # 1/8 dotted at the bpm below
        ("afm_reverb", {"decay": 2.0, "mix": .25}),
    ], bpm=96, tail_seconds=3)

    # sweep one parameter (runs in parallel)
    outs = afm_fx.sweep(audio, 48000, "afm_compressor", "ratio", [1, 2, 4, 8], base={"threshold": -24})

Parameters are in each device's own units (dB, ms, Hz, %, s; choices by index),
exactly as get_plugin_parameters reports them in the host. Unknown names or
out-of-range values raise an error instead of being clamped.
"""
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from typing import Any, Iterable, Sequence

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = Path(os.environ.get('AFM_FX_FIXTURE', ROOT / 'build/AFMBuiltinDSPTest_artefacts/Release/AFMBuiltinDSPTest.exe'))
# Scratch lives on the repo's drive (E:), not the system temp folder on C:.
SCRATCH = Path(os.environ.get('AFM_FX_SCRATCH', ROOT / '.runtime/afm-fx'))

DEVICES = ('afm_compressor', 'afm_multiband', 'afm_limiter', 'afm_gate', 'afm_deesser', 'afm_transient',
           'afm_saturator', 'afm_imager', 'afm_reverb', 'afm_delay', 'afm_modulation', 'afm_utility',
           'afm_dynamic_eq', 'afm_spectral_eq')
# Quarter notes per delay "division" choice: 1/32, 1/16T, 1/16, 1/16D, 1/8T, 1/8, 1/8D, 1/4T, 1/4, 1/4D, 1/2, 1/1.
DELAY_DIVISIONS = (1 / 8, 1 / 6, 1 / 4, 3 / 8, 1 / 3, 1 / 2, 3 / 4, 2 / 3, 1, 3 / 2, 2, 4)
FIXTURE_BPM = 120.0


def delay_ms(parameters: dict[str, float], bpm: float) -> float:
    """DelayDSP::delayMs: free time, or the chosen note division at `bpm`, clamped to 1..4000 ms."""
    if parameters.get('sync', 1) < .5:
        return float(min(4000, max(1, parameters.get('time', 375))))
    division = DELAY_DIVISIONS[int(round(parameters.get('division', 6)))]
    return float(min(4000, max(1, division * 60000 / max(20.0, bpm))))


def _stereo(audio: np.ndarray) -> np.ndarray:
    audio = np.asarray(audio, dtype=np.float32)
    if audio.ndim == 1:
        audio = np.column_stack([audio, audio])
    if audio.ndim != 2 or audio.shape[1] != 2:
        raise ValueError('audio must be (frames,) or (frames, 2)')
    if not np.all(np.isfinite(audio)):
        raise ValueError('audio contains NaN or inf')
    return audio


def _run_stage(kind: str, audio: np.ndarray, key: np.ndarray, parameters: dict[str, Any], rate: int,
               block: int, workdir: Path, index: int) -> tuple[np.ndarray, dict]:
    prefix = workdir / f'{index}'
    np.column_stack([audio, key]).astype('<f4').tofile(prefix.with_suffix('.input'))
    request = dict(type=kind, parameters=parameters, sampleRate=rate, blockSize=block,
                   input=str(prefix.with_suffix('.input')), output=str(prefix.with_suffix('.output')))
    prefix.with_suffix('.json').write_text(json.dumps(request), encoding='utf8')
    result = subprocess.run([str(FIXTURE), str(prefix.with_suffix('.json'))], capture_output=True, text=True,
                            timeout=600, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    if result.returncode != 0:
        raise RuntimeError(f'{kind}: {result.stderr.strip() or result.stdout.strip()}')
    output = np.fromfile(prefix.with_suffix('.output'), dtype='<f4')
    output = output.reshape(-1, 2) if output.size == audio.size else output.reshape(len(audio), -1)[:, :2]
    return output.astype(np.float32), json.loads(result.stdout) if result.stdout.strip() else {}


def render(audio: np.ndarray, rate: int, chain: Sequence[tuple[str, dict[str, Any]]], *, bpm: float = 120,
           sidechain: np.ndarray | None = None, tail_seconds: float = 0, block: int = 128,
           return_metrics: bool = False):
    """Run `audio` through `chain` (a list of (device type, {parameter: value})) and return (frames, 2) float32.

    sidechain feeds the key input of devices that have one (compressor, gate, de-esser, multiband, dynamic EQ);
    without it they key from their own input, as in the host. tail_seconds appends silence so delay and reverb
    tails are kept. With return_metrics=True, also returns each stage's fixture report (gain reduction,
    correlation, CPU timing...).
    """
    if not FIXTURE.is_file():
        raise FileNotFoundError(f'{FIXTURE} is missing; build it with scripts/build.ps1 -BuiltinTests')
    if not 8000 <= rate <= 192000:
        raise ValueError('rate must be 8000..192000')
    audio = _stereo(audio)
    tail = int(round(tail_seconds * rate))
    if tail:
        audio = np.concatenate([audio, np.zeros((tail, 2), np.float32)])
    key = None
    if sidechain is not None:
        key = _stereo(sidechain)
        key = np.concatenate([key, np.zeros((len(audio) - len(key), 2), np.float32)]) if len(key) < len(audio) else key[:len(audio)]
    SCRATCH.mkdir(parents=True, exist_ok=True)
    workdir = Path(tempfile.mkdtemp(dir=SCRATCH))
    metrics = []
    try:
        for index, (kind, parameters) in enumerate(chain):
            if kind not in DEVICES:
                raise ValueError(f'unknown device {kind!r}; choose from {", ".join(DEVICES)}')
            parameters = dict(parameters)
            if kind == 'afm_delay' and parameters.get('sync', 1) >= .5 and bpm != FIXTURE_BPM:
                # The fixture plays at 120 bpm; pass the synced time as an equivalent free time.
                parameters = {**parameters, 'sync': 0, 'time': delay_ms(parameters, bpm)}
            audio, report = _run_stage(kind, audio, audio if key is None else key, parameters, rate, block, workdir, index)
            metrics.append(dict(device=kind, **report))
    finally:
        shutil.rmtree(workdir, ignore_errors=True)
    return (audio, metrics) if return_metrics else audio


def sweep(audio: np.ndarray, rate: int, kind: str, parameter: str, values: Iterable[float], *,
          base: dict[str, Any] | None = None, workers: int = 4, **render_options) -> list[np.ndarray]:
    """Render one device once per value of `parameter` (other settings from `base`), in parallel."""
    values = list(values)
    def one(value):
        return render(audio, rate, [(kind, {**(base or {}), parameter: value})], **render_options)
    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        return list(pool.map(one, values))


def render_many(audio: np.ndarray, rate: int, chains: Sequence[Sequence[tuple[str, dict[str, Any]]]], *,
                workers: int = 4, **render_options) -> list[np.ndarray]:
    """Render several whole chains on the same audio, in parallel (e.g. a random parameter search)."""
    with ThreadPoolExecutor(max_workers=max(1, workers)) as pool:
        return list(pool.map(lambda chain: render(audio, rate, chain, **render_options), chains))
