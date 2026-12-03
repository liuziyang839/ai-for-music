"""Melody skeleton for a project MIDI clip, using Ziyu Wang's melody reduction algorithm.

Wang, Min & Xia, "Whole-Song Hierarchical Generation of Symbolic Music Using Cascaded
Diffusion Models", ICLR 2024; code: github.com/ZZWaang/melody-reduction-algo (MIT), vendored
in ai/melody_reduction. Inputs follow that repository: a monophonic melody on a 16th-note
grid, chords at beat resolution and phrase labels; 3/4 or 4/4 without meter changes.
Here chords come from the project chord track and phrases from section markers.
"""
from __future__ import annotations

import math
from typing import Any

import numpy as np

try:
    from .melody_reduction import McpMusic, TrAlgo
except ImportError:  # running from ai/
    from melody_reduction import McpMusic, TrAlgo  # type: ignore

STEPS_PER_BEAT = 4


class SkeletonError(ValueError):
    pass


def monophonic(notes: list[dict[str, Any]]) -> list[tuple[float, int, float]]:
    """Top voice: one note per onset (the highest), each cut at the next onset."""
    by_onset: dict[float, dict[str, Any]] = {}
    for note in notes:
        onset = round(float(note["start"]), 6)
        if onset not in by_onset or note["pitch"] > by_onset[onset]["pitch"]:
            by_onset[onset] = note
    onsets = sorted(by_onset)
    out = []
    for index, onset in enumerate(onsets):
        note = by_onset[onset]
        end = onset + float(note["length"])
        if index + 1 < len(onsets):
            end = min(end, onsets[index + 1])
        out.append((onset, int(note["pitch"]), end - onset))
    return out


def chord_matrix(chords: list[dict[str, Any]], start: float, end: float) -> np.ndarray:
    """Rows [start_beat, root, 12 chroma, bass_interval, duration_beats] covering [start, end) in whole beats."""
    total = int(round(end - start))
    if not chords:
        raise SkeletonError("The chord track is empty. Add chords (chord track, chord assistant or chord detection) first.")
    timeline: list[dict[str, Any] | None] = [None] * total
    for chord in sorted(chords, key=lambda c: c["startBeat"]):
        a = max(0, int(math.floor(chord["startBeat"] - start + 1e-6)))
        b = min(total, int(math.ceil(chord["endBeat"] - start - 1e-6)))
        for beat in range(a, b):
            timeline[beat] = chord
    first = next((c for c in timeline if c is not None), None)
    if first is None:
        raise SkeletonError("No chords overlap this melody. Add chords to the chord track for its range first.")
    previous = first
    for beat in range(total):  # gaps keep the previous chord
        if timeline[beat] is None:
            timeline[beat] = previous
        previous = timeline[beat]
    rows, beat = [], 0
    while beat < total:
        chord = timeline[beat]
        length = 1
        while beat + length < total and timeline[beat + length] is chord:
            length += 1
        chroma = np.zeros(12, dtype=np.int64)
        chroma[[int(pc) % 12 for pc in chord["pitchClasses"]]] = 1
        root = int(chord["root"]) % 12
        bass = (int(chord["bass"]) - root) % 12 if chord.get("bass") is not None else 0
        rows.append([beat, root, *chroma.tolist(), bass, length])
        beat += length
    return np.array(rows, dtype=np.int64)


def phrase_labels(markers: list[dict[str, Any]], start: float, bars: int, beats_per_bar: int, phrase_bars: int) -> list[dict[str, Any]]:
    """Phrases from markers that fall inside the range (bar-aligned); otherwise fixed-length phrases."""
    cuts = sorted({int(round((m["startBeat"] - start) / beats_per_bar)) for m in markers
                   if start - 1e-6 <= m["startBeat"] < start + bars * beats_per_bar - 1e-6})
    cuts = [c for c in cuts if 0 < c < bars]
    if not cuts and phrase_bars < bars:
        cuts = list(range(phrase_bars, bars, phrase_bars))
    edges = [0, *cuts, bars]
    names = {int(round((m["startBeat"] - start) / beats_per_bar)): m["name"] for m in markers}
    phrases = []
    for a, b in zip(edges, edges[1:]):
        name = str(names.get(a, "A"))
        phrases.append({"name": name, "type": (name[:1] or "A").upper(), "lgth": b - a, "start": a})
    return phrases


def reduce_clip(notes: list[dict[str, Any]], chords: list[dict[str, Any]], markers: list[dict[str, Any]],
                clip_start: float, clip_end: float, beats_per_bar: int, phrase_bars: int = 4) -> dict[str, Any]:
    """notes use absolute beats {'pitch','start','length'}; returns skeleton notes in absolute beats."""
    if beats_per_bar not in (3, 4):
        raise SkeletonError("The melody reduction algorithm supports 3/4 and 4/4 only")
    start = math.floor(clip_start / beats_per_bar + 1e-9) * beats_per_bar
    end = math.ceil(clip_end / beats_per_bar - 1e-9) * beats_per_bar
    bars = int(round((end - start) / beats_per_bar))
    melody = []
    for onset, pitch, length in monophonic(notes):
        step = int(round((onset - start) * STEPS_PER_BEAT))
        duration = max(1, int(round(length * STEPS_PER_BEAT)))
        if 0 <= step < bars * beats_per_bar * STEPS_PER_BEAT:
            melody.append([step, pitch, duration])
    if len(melody) < 2:
        raise SkeletonError("The clip needs at least two melody notes")
    note_mat = np.array(melody, dtype=np.int64)
    chord_mat = chord_matrix(chords, start, end)
    music = McpMusic(melody=note_mat, chord=chord_mat,
                     phrase_label=phrase_labels(markers, start, bars, beats_per_bar, phrase_bars),
                     num_beat_per_measure=beats_per_bar, num_step_per_beat=STEPS_PER_BEAT,
                     clean_chord_unit=beats_per_bar)
    algo, reduced = TrAlgo(), []
    for phrase in music.segment_data_to_phrases():
        _, _, mats = algo.run(phrase["note_mat"], phrase["chord_mat"], phrase["start_measure"],
                              beats_per_bar, STEPS_PER_BEAT, 1, False)
        reduced.append(mats[0])
    result = np.concatenate(reduced, 0) if reduced else np.zeros((0, 3), dtype=np.int64)
    skeleton = [{"pitch": int(p), "start": start + s / STEPS_PER_BEAT, "length": d / STEPS_PER_BEAT}
                for s, p, d in result.tolist() if d > 0]
    return {"start_beat": start, "end_beat": end, "bars": bars, "melody_notes": len(melody), "skeleton": skeleton,
            "phrases": [(str(p["phrase_name"]), int(p["phrase_length"])) for p in music.song_dict["phrases"]]}
