"""Inter-phrase latent similarity (ILS) from the TOMI paper, equations (1)-(4).

ILS = (mean similarity of same-label element pairs - mean of different-label pairs) / pooled std,
i.e. Cohen's d between the two groups of a cosine self-similarity matrix, diagonal excluded.
Elements here are bars of rendered audio; labels are phrase labels (section types by default).

Features: log-mel spectrogram ("MS") and raw waveform ("WF"), both computed with numpy only.
MERT embeddings (the paper's third feature) are not included.
"""
from __future__ import annotations

import math
from typing import Any, Sequence

import numpy as np


def _mono(audio: np.ndarray) -> np.ndarray:
    return audio.mean(axis=1) if audio.ndim == 2 else audio


def mel_filterbank(sample_rate: int, n_fft: int, n_mels: int = 64, fmin: float = 30.0, fmax: float | None = None) -> np.ndarray:
    fmax = fmax or min(16000.0, sample_rate / 2)
    hz_to_mel = lambda hz: 2595.0 * np.log10(1.0 + hz / 700.0)  # noqa: E731
    mel_to_hz = lambda mel: 700.0 * (10 ** (mel / 2595.0) - 1.0)  # noqa: E731
    mels = np.linspace(hz_to_mel(fmin), hz_to_mel(fmax), n_mels + 2)
    hz = mel_to_hz(mels)
    bins = np.fft.rfftfreq(n_fft, 1.0 / sample_rate)
    bank = np.zeros((n_mels, bins.size))
    for index in range(n_mels):
        low, centre, high = hz[index], hz[index + 1], hz[index + 2]
        rising = (bins - low) / max(centre - low, 1e-9)
        falling = (high - bins) / max(high - centre, 1e-9)
        bank[index] = np.clip(np.minimum(rising, falling), 0, None)
    return bank


def log_mel(signal: np.ndarray, sample_rate: int, n_fft: int = 2048, hop: int = 512, n_mels: int = 64) -> np.ndarray:
    """(frames, n_mels) log-mel power spectrogram."""
    if signal.size < n_fft:
        signal = np.pad(signal, (0, n_fft - signal.size))
    frames = 1 + (signal.size - n_fft) // hop
    window = np.hanning(n_fft)
    strides = (signal.strides[0] * hop, signal.strides[0])
    chunks = np.lib.stride_tricks.as_strided(signal, shape=(frames, n_fft), strides=strides)
    power = np.abs(np.fft.rfft(chunks * window, axis=1)) ** 2
    return np.log(power @ mel_filterbank(sample_rate, n_fft, n_mels).T + 1e-8)


def _resample_rows(matrix: np.ndarray, rows: int) -> np.ndarray:
    if matrix.shape[0] == rows:
        return matrix
    source = np.linspace(0, 1, matrix.shape[0])
    target = np.linspace(0, 1, rows)
    return np.stack([np.interp(target, source, matrix[:, column]) for column in range(matrix.shape[1])], axis=1)


def bar_features(audio: np.ndarray, sample_rate: int, bar_seconds: Sequence[tuple[float, float]],
                 frames_per_bar: int = 32, waveform_rate: int = 8000) -> dict[str, np.ndarray]:
    """Feature vectors per bar: flattened log-mel and decimated waveform."""
    mono = _mono(np.asarray(audio, dtype=np.float64))
    hop = 512
    spectrogram = log_mel(mono, sample_rate, hop=hop)
    factor = max(1, int(round(sample_rate / waveform_rate)))
    usable = mono[: mono.size - mono.size % factor]
    decimated = usable.reshape(-1, factor).mean(axis=1)
    mel_rows, wave_rows = [], []
    lengths = [int(round((end - start) * sample_rate / factor)) for start, end in bar_seconds]
    wave_length = max(lengths) if lengths else 0
    for start, end in bar_seconds:
        a, b = int(start * sample_rate / hop), max(int(start * sample_rate / hop) + 1, int(end * sample_rate / hop))
        block = spectrogram[a:b] if a < spectrogram.shape[0] else np.zeros((1, spectrogram.shape[1]))
        if block.shape[0] == 0:
            block = np.zeros((1, spectrogram.shape[1]))
        mel_rows.append(_resample_rows(block, frames_per_bar).ravel())
        w0 = int(start * sample_rate / factor)
        piece = decimated[w0:w0 + wave_length]
        wave_rows.append(np.pad(piece, (0, wave_length - piece.size)))
    return {"mel": np.array(mel_rows), "waveform": np.array(wave_rows)}


def cosine_matrix(features: np.ndarray) -> np.ndarray:
    norms = np.linalg.norm(features, axis=1, keepdims=True)
    unit = features / np.maximum(norms, 1e-12)
    return np.clip(unit @ unit.T, -1.0, 1.0)


def ils(similarity: np.ndarray, labels: Sequence[str | None]) -> dict[str, Any]:
    """Cohen's d between same-label and different-label off-diagonal similarities (TOMI eqs. 1-4)."""
    keep = [index for index, label in enumerate(labels) if label is not None]
    if len(keep) < 2:
        raise ValueError("Need at least two labelled elements")
    sub = similarity[np.ix_(keep, keep)]
    names = [labels[index] for index in keep]
    same_mask = np.array([[a == b for b in names] for a in names])
    off = ~np.eye(len(keep), dtype=bool)
    same, diff = sub[same_mask & off], sub[~same_mask & off]
    if same.size < 2 or diff.size < 2:
        raise ValueError("Need repeated labels and at least two different labels")
    n_same, n_diff = same.size, diff.size
    s_same, s_diff = same.var(ddof=1), diff.var(ddof=1)
    pooled = math.sqrt(((n_same - 1) * s_same + (n_diff - 1) * s_diff) / (n_same + n_diff - 2))
    score = (same.mean() - diff.mean()) / pooled if pooled > 0 else float("inf")
    return {"ils": float(score), "same_mean": float(same.mean()), "diff_mean": float(diff.mean()),
            "pooled_std": float(pooled), "n_same": int(n_same), "n_diff": int(n_diff)}


def structure_consistency(audio: np.ndarray, sample_rate: int, bar_seconds: Sequence[tuple[float, float]],
                          labels: Sequence[str | None], include_matrix: bool = True) -> dict[str, Any]:
    features = bar_features(audio, sample_rate, bar_seconds)
    result: dict[str, Any] = {"bars": len(bar_seconds), "labels": list(labels)}
    for name, key in (("mel", "ils_ms"), ("waveform", "ils_wf")):
        matrix = cosine_matrix(features[name])
        result[key] = ils(matrix, labels)
        if include_matrix and len(bar_seconds) <= 256:
            result[f"matrix_{name}"] = np.round(matrix, 3).tolist()
    return result
