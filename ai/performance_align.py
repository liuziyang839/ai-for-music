"""Make bar lines follow a recorded performance (as Logic's Smart Tempo or Cubase's tempo detection do), so a
transcription of that performance lands on musical beats and its score is readable.

The host's beat tracker returns beat times. Two common errors are corrected here from the transcribed notes:
the beat level (trackers often count eighth notes in fast pieces) and the meter/bar phase (bass notes and
strong attacks tend to fall on downbeats). Pure functions; the MCP tool in mcp_server.py applies the result.
"""
from __future__ import annotations

from statistics import median
from typing import Sequence

FAST_BPM, SLOW_BPM = 150.0, 45.0


def tempo_level(beat_seconds: Sequence[float]) -> str:
    """'half' when the tracker counted subdivisions, 'double' when it counted half bars, else 'detected'."""
    intervals = [b - a for a, b in zip(beat_seconds, beat_seconds[1:]) if b > a]
    if not intervals:
        return "detected"
    bpm = 60.0 / median(intervals)
    return "half" if bpm > FAST_BPM else "double" if bpm < SLOW_BPM else "detected"


def accent_weight(pitch: int, velocity: int) -> float:
    return (velocity / 127.0) * (2.5 if pitch < 55 else 0.6)


def _strength(beat_seconds: Sequence[float], notes: Sequence[tuple[float, int, int]], window: float = 0.07) -> list[float]:
    """Accent strength at each beat: weighted onsets within +-window seconds (bass counts most)."""
    onsets = sorted(notes)
    out, j = [], 0
    for beat in beat_seconds:
        while j < len(onsets) and onsets[j][0] < beat - window:
            j += 1
        k, total = j, 0.0
        while k < len(onsets) and onsets[k][0] <= beat + window:
            total += accent_weight(onsets[k][1], onsets[k][2])
            k += 1
        out.append(total)
    return out


def apply_level(beat_seconds: Sequence[float], level: str, notes: Sequence[tuple[float, int, int]]) -> list[float]:
    beats = list(beat_seconds)
    if level == "half":
        strength = _strength(beats, notes)
        parity = max((0, 1), key=lambda p: sum(strength[p::2]))
        return beats[parity::2]
    if level == "double":
        out = []
        for a, b in zip(beats, beats[1:]):
            out += [a, (a + b) / 2]
        return out + beats[-1:]
    return beats


def meter_and_phase(beat_seconds: Sequence[float], notes: Sequence[tuple[float, int, int]],
                    candidates: Sequence[int] = (2, 3, 4)) -> tuple[int, int, float]:
    """Best (beats_per_bar, downbeat_index, contrast): downbeats should carry more accent than other beats."""
    strength = _strength(beat_seconds, notes)
    best = (4, 0, float("-inf"))
    for count in candidates:
        for phase in range(count):
            on = strength[phase::count]
            off = [s for i, s in enumerate(strength) if (i - phase) % count]
            if not on or not off:
                continue
            contrast = sum(on) / len(on) - sum(off) / len(off)
            # Prefer the larger meter only when it is clearly better (3 vs 2 ambiguity, 4 vs 2).
            score = contrast * (1.0 if count != 2 else 0.9)
            if score > best[2]:
                best = (count, phase, score)
    return best


def onset_offset(beat_seconds: Sequence[float], notes: Sequence[tuple[float, int, int]], subdivisions: int = 4) -> float:
    """Constant lag (seconds) between transcribed onsets and tracked beats.

    Onsets are expressed as a phase within their beat; the circular mean at the 16th-note level gives the lag modulo
    one 16th, and the candidate (lag, lag +- one 16th) that puts the most accent closest to the beat itself is kept.
    Positive means the notes come after the beats, so the beats should move later by that amount.
    """
    import cmath
    import math
    beats = list(beat_seconds)
    if len(beats) < 4 or not notes:
        return 0.0
    phases, weights, spans = [], [], []
    j = 0
    for sec, pitch, vel in sorted(notes):
        while j + 1 < len(beats) - 1 and beats[j + 1] <= sec:
            j += 1
        span = beats[j + 1] - beats[j]
        if span <= 0 or not beats[j] <= sec < beats[j + 1]:
            continue
        phases.append((sec - beats[j]) / span)
        weights.append(accent_weight(pitch, vel))
        spans.append(span)
    if not phases:
        return 0.0
    vector = sum(w * cmath.exp(2j * math.pi * subdivisions * p) for p, w in zip(phases, weights))
    base = (cmath.phase(vector) / (2 * math.pi)) / subdivisions          # in beats, within +-1/(2*subdivisions)
    best, best_score = base, -1.0
    for shift in (base - 1 / subdivisions, base, base + 1 / subdivisions):
        score = sum(w for p, w in zip(phases, weights) if abs(((p - shift + 0.5) % 1.0) - 0.5) < 0.5 / subdivisions)
        if score > best_score:
            best, best_score = shift, score
    return best * median(spans)
