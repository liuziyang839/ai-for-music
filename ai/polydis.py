"""Keep chords, change texture with Poly-Dis (Z. Wang et al., "Learning Interpretable Representation for
Controllable Polyphonic Music Generation", ISMIR 2020). This side has no PyTorch: it prepares chord and
texture matrices and runs ai/polydis_worker.py in the separate environment set up by
scripts/setup-polydis.ps1 (paths can be overridden with AFM_POLYDIS_PYTHON and AFM_POLYDIS_WEIGHTS).
"""
from __future__ import annotations

import json
import math
import os
from pathlib import Path
import subprocess
from typing import Any, Sequence

ROOT = Path(__file__).resolve().parents[1]
STEPS_PER_BEAT = 4
SEGMENT_BEATS = 8  # Poly-Dis works on two 4/4 bars
EXAMPLE_TEXTURES = {"example1": "Flowing 16th-note arpeggiated piano (POP909 example 1)",
                    "example2": "Block chords on the beat (POP909 example 2)"}


class PolyDisUnavailable(RuntimeError):
    pass


def python_path() -> Path:
    return Path(os.environ.get("AFM_POLYDIS_PYTHON") or ROOT / ".runtime/polydis-venv/Scripts/python.exe")


def weights_path() -> Path:
    return Path(os.environ.get("AFM_POLYDIS_WEIGHTS") or ROOT / ".runtime/polydis/polydis-v1.pt")


def status() -> dict[str, Any]:
    python, weights = python_path(), weights_path()
    return {"available": python.is_file() and weights.is_file(), "python": str(python), "weights": str(weights),
            "setup": "powershell -ExecutionPolicy Bypass -File scripts/setup-polydis.ps1"}


def chord_row(root: int, pitch_classes: Sequence[int], bass: int | None = None) -> list[float]:
    """36-d Poly-Dis chord: root one-hot, chroma, bass one-hot relative to the root."""
    row = [0.0] * 36
    row[root % 12] = 1.0
    for pc in pitch_classes:
        row[12 + int(pc) % 12] = 1.0
    row[24 + ((bass if bass is not None else root) - root) % 12] = 1.0
    return row


def no_chord_row() -> list[float]:
    return [0.0] * 36


def segments_from_beats(beat_rows: list[list[float]]) -> list[list[list[float]]]:
    """Split per-beat chord rows into 8-beat segments, padding the last one with its final chord."""
    if not beat_rows:
        return []
    rows = list(beat_rows)
    while len(rows) % SEGMENT_BEATS:
        rows.append(rows[-1])
    return [rows[i:i + SEGMENT_BEATS] for i in range(0, len(rows), SEGMENT_BEATS)]


def beat_rows_from_lane(chords: list[dict[str, Any]], start: float, beats: int) -> list[list[float]]:
    """Per-beat rows from the host chord track (startBeat, endBeat, root, pitchClasses, bass)."""
    rows: list[list[float] | None] = [None] * beats
    for chord in chords:
        a = max(0, int(math.floor(chord["startBeat"] - start + 1e-6)))
        b = min(beats, int(math.ceil(chord["endBeat"] - start - 1e-6)))
        for beat in range(a, b):
            rows[beat] = chord_row(int(chord["root"]), chord["pitchClasses"], chord.get("bass"))
    if all(row is None for row in rows):
        raise ValueError("No chords on the chord track in this range; add chords first")
    previous = next(row for row in rows if row is not None)
    for index, row in enumerate(rows):
        rows[index] = previous = row if row is not None else previous
    return rows  # type: ignore[return-value]


def texture_from_notes(notes: list[dict[str, Any]], start: float) -> list[list[float]]:
    """32 x 128 texture roll from the first two bars of notes (absolute beats)."""
    roll = [[0.0] * 128 for _ in range(32)]
    for note in notes:
        step = int(round((note["start"] - start) * STEPS_PER_BEAT))
        if 0 <= step < 32:
            roll[step][int(note["pitch"])] = float(min(32 - step, max(1, round(note["length"] * STEPS_PER_BEAT))))
    if not any(any(row) for row in roll):
        raise ValueError("The texture clip has no notes in its first two bars")
    return roll


def run(segments: list[dict[str, Any]], textures: list[dict[str, Any]], timeout: float = 120.0) -> list[list[list[int]]]:
    """segments: [{"chords": 8 rows, "texture": index}]; returns [[step, pitch, duration], ...] per segment."""
    info = status()
    if not info["available"]:
        raise PolyDisUnavailable(f"Poly-Dis is not set up (need {info['python']} and {info['weights']}); run {info['setup']}")
    request = json.dumps({"weights": info["weights"], "segments": segments, "textures": textures})
    process = subprocess.run([info["python"], str(Path(__file__).with_name("polydis_worker.py"))], input=request,
                             capture_output=True, text=True, timeout=timeout,
                             creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    try:
        reply = json.loads(process.stdout or "{}")
    except json.JSONDecodeError as error:
        raise RuntimeError(f"Poly-Dis worker returned no result: {process.stderr[-500:]}") from error
    if not reply.get("ok"):
        raise RuntimeError(f"Poly-Dis worker failed: {reply.get('error') or process.stderr[-500:]}")
    return reply["segments"]


def to_notes(segment_notes: list[list[list[int]]], length_beats: float, velocity: int = 84) -> list[dict[str, Any]]:
    """Join segments into clip-relative notes (beats), cut at length_beats."""
    notes = []
    for index, segment in enumerate(segment_notes):
        offset = index * SEGMENT_BEATS
        for step, pitch, duration in segment:
            start = offset + step / STEPS_PER_BEAT
            if start >= length_beats - 1e-9:
                continue
            length = min(duration / STEPS_PER_BEAT, length_beats - start)
            notes.append({"pitch": int(pitch), "startBeat": round(start, 6), "lengthBeats": round(length * 0.97, 6),
                          "velocity": velocity + (8 if step % 4 == 0 else 0)})
    notes.sort(key=lambda n: (n["startBeat"], n["pitch"]))
    return notes
