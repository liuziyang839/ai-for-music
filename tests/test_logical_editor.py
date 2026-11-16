"""Acceptance suite for P2 MIDI Logical Editor / Transform (`midi.logical`, `logical.*`, MCP)."""
from __future__ import annotations

import argparse
import asyncio
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import site
import sys
import time
import traceback
import uuid
from xml.etree import ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
if (ROOT / ".tools/python").is_dir():
    site.addsitedir(str(ROOT / ".tools/python"))
sys.path.insert(0, str(ROOT / "tests"))

from realtime_lock import RealtimeLock
from test_v3 import native_host, stable, wait_until

DEFAULT_REPORT = ROOT / ".runtime/logical-editor.json"

SCALES = {
    "off": [],
    "major": [0, 2, 4, 5, 7, 9, 11],
    "minor": [0, 2, 3, 5, 7, 8, 10],
    "dorian": [0, 2, 3, 5, 7, 9, 10],
    "phrygian": [0, 1, 3, 5, 7, 8, 10],
    "lydian": [0, 2, 4, 6, 7, 9, 11],
    "mixolydian": [0, 2, 4, 5, 7, 9, 10],
    "locrian": [0, 1, 3, 5, 6, 8, 10],
    "harmonic": [0, 2, 3, 5, 7, 8, 11],
    "melodic": [0, 2, 3, 5, 7, 9, 11],
    "pentaMajor": [0, 2, 4, 7, 9],
    "pentaMinor": [0, 3, 5, 7, 10],
    "blues": [0, 3, 5, 6, 7, 10],
}

TICK = 1.0 / 960.0
EPS = 1.0e-9
CLAMP_EPS = 1.0e-12


class MT19937:
    """Exact 32-bit Mersenne Twister matching C++11 std::mt19937."""

    def __init__(self, seed: int = 0):
        self.mt = [0] * 624
        self.index = 624
        self.mt[0] = seed & 0xFFFFFFFF
        for i in range(1, 624):
            self.mt[i] = (1812433253 * (self.mt[i - 1] ^ (self.mt[i - 1] >> 30)) + i) & 0xFFFFFFFF

    def __call__(self) -> int:
        if self.index >= 624:
            for i in range(624):
                y = (self.mt[i] & 0x80000000) + (self.mt[(i + 1) % 624] & 0x7FFFFFFF)
                self.mt[i] = self.mt[(i + 397) % 624] ^ (y >> 1)
                if y & 1:
                    self.mt[i] ^= 0x9908B0DF
            self.index = 0
        y = self.mt[self.index]
        self.index += 1
        y ^= y >> 11
        y ^= (y << 7) & 0x9D2C5680
        y ^= (y << 15) & 0xEFC60000
        y ^= y >> 18
        return y & 0xFFFFFFFF


def half_up_round(x: float) -> int:
    return int(math.floor(x + 0.5))


def unit_random(rng: MT19937) -> float:
    return float(rng()) / 4294967295.0


def symmetric_random(rng: MT19937, spread: float) -> float:
    return (2.0 * unit_random(rng) - 1.0) * spread


def scale_pitches(root: int, mode: str) -> list[int]:
    steps = SCALES[mode]
    return [p for p in range(128) if not steps or ((p - root) % 12) in steps]


def nearest_scale_pitch(pitch: int, pitches: list[int]) -> int:
    c = max(0, min(127, pitch))
    return min(pitches, key=lambda p: abs(p - c))


def ref_bar_beat(time_sigs: list[dict], edit_beat: float) -> float:
    idx = 0
    for i, ts in enumerate(time_sigs):
        if ts["beat"] <= edit_beat + 1e-8:
            idx = i
        else:
            break
    ts = time_sigs[idx]
    meter_beat_len = 4.0 / ts["denominator"]
    bar_len = ts["numerator"] * meter_beat_len
    bar_start = ts["beat"] + math.floor((edit_beat - ts["beat"] + 1e-8) / bar_len) * bar_len
    return max(0.0, (edit_beat - bar_start) / meter_beat_len) + 1.0


def ref_chord_infos(notes: list[dict], onset_order: list[int], tolerance: float) -> list[tuple[int, int]]:
    infos = [(0, 1)] * len(notes)
    i = 0
    while i < len(onset_order):
        anchor = notes[onset_order[i]]["startBeat"]
        j = i + 1
        while j < len(onset_order) and notes[onset_order[j]]["startBeat"] - anchor <= tolerance + EPS:
            j += 1
        group = list(onset_order[i:j])
        group.sort(key=lambda k: (notes[k]["pitch"], notes[k]["startBeat"], k))
        sz = len(group)
        for rank, k in enumerate(group):
            infos[k] = (rank, sz)
        i = j
    return infos


def cmp_int(actual: int, op: str, v1: int, v2: int = 0) -> bool:
    if op == "eq":
        return actual == v1
    if op == "ne":
        return actual != v1
    if op == "lt":
        return actual < v1
    if op == "le":
        return actual <= v1
    if op == "gt":
        return actual > v1
    if op == "ge":
        return actual >= v1
    if op == "inside":
        return v1 <= v2 and v1 <= actual <= v2
    if op == "outside":
        return not (v1 <= v2 and v1 <= actual <= v2)
    raise ValueError(op)


def cmp_real(actual: float, op: str, v1: float, v2: float = 0.0) -> bool:
    if op == "eq":
        return abs(actual - v1) <= EPS
    if op == "ne":
        return abs(actual - v1) > EPS
    if op == "lt":
        return actual < v1 - EPS
    if op == "le":
        return actual <= v1 + EPS
    if op == "gt":
        return actual > v1 + EPS
    if op == "ge":
        return actual >= v1 - EPS
    if op == "inside":
        return (v1 - EPS) <= actual <= (v2 + EPS)
    if op == "outside":
        return actual < (v1 - EPS) or actual > (v2 + EPS)
    raise ValueError(op)


def ref_logical_clip(
    visible_notes: list[dict],
    clip_start: float,
    clip_length: float,
    scale_root: int,
    scale_mode: str,
    time_sigs: list[dict],
    mode: str,
    conditions: list[dict],
    actions: list[dict],
    note_indices: list[int] | None = None,
    seed: int = 0,
) -> dict:
    """Independent Python reference implementation of midi.logical for one clip."""
    in_scope = set(range(len(visible_notes))) if note_indices is None else set(note_indices)
    onset_order = list(range(len(visible_notes)))
    onset_order.sort(key=lambda k: (visible_notes[k]["startBeat"], visible_notes[k]["pitch"], k))
    onset_rank = {k: r for r, k in enumerate(onset_order)}

    pitches_in_scale = set(scale_pitches(scale_root, scale_mode)) if scale_mode != "off" else set()
    pitches_list = sorted(pitches_in_scale)

    chord_cache: dict[int, list[tuple[int, int]]] = {}
    for c in conditions:
        if c["property"] in ("chordRank", "chordSize"):
            tol = float(c.get("tolerance", 1.0 / 64.0))
            key = round(tol * 1_000_000_000)
            if key not in chord_cache:
                chord_cache[key] = ref_chord_infos(visible_notes, onset_order, tol)

    matched: list[int] = []
    for i, n in enumerate(visible_notes):
        if i not in in_scope:
            continue
        ok = True
        for c in conditions:
            prop = c["property"]
            op = c["op"]
            if prop == "pitch":
                res = (n["pitch"] in c["values"]) if op == "in" else cmp_int(n["pitch"], op, int(c["value"]), int(c.get("value2", 0)))
            elif prop == "pitchClass":
                pc = n["pitch"] % 12
                res = (pc in c["values"]) if op == "in" else cmp_int(pc, op, int(c["value"]), int(c.get("value2", 0)))
            elif prop == "velocity":
                res = cmp_int(n["velocity"], op, int(c["value"]), int(c.get("value2", 0)))
            elif prop == "length":
                res = cmp_real(float(n["lengthBeats"]), op, float(c["value"]), float(c.get("value2", 0.0)))
            elif prop == "position":
                res = cmp_real(float(n["startBeat"]), op, float(c["value"]), float(c.get("value2", 0.0)))
            elif prop == "beatPosition":
                grid = float(c["grid"])
                phase = math.fmod(float(n["startBeat"]), grid)
                if phase < 0.0:
                    phase += grid
                if phase >= grid - EPS or abs(phase) <= EPS:
                    phase = 0.0
                res = cmp_real(phase, op, float(c["value"]), float(c.get("value2", 0.0)))
            elif prop == "barBeat":
                bb = ref_bar_beat(time_sigs, clip_start + float(n["startBeat"]))
                res = cmp_real(bb, op, float(c["value"]), float(c.get("value2", 0.0)))
            elif prop == "chance":
                ch = float(n.get("chance", 1.0))
                res = cmp_real(ch, op, float(c["value"]), float(c.get("value2", 0.0)))
            elif prop == "muted":
                res = bool(n.get("muted", False)) == bool(c["value"])
            elif prop == "inScale":
                res = (n["pitch"] in pitches_in_scale) == bool(c["value"])
            elif prop == "chordRank":
                tol = float(c.get("tolerance", 1.0 / 64.0))
                rk, sz = chord_cache[round(tol * 1_000_000_000)][i]
                rv1 = int(c["value"])
                rv2 = int(c.get("value2", 0))
                v1 = (sz + rv1) if rv1 < 0 else rv1
                v2 = (sz + rv2) if rv2 < 0 else rv2
                res = cmp_int(rk, op, v1, v2)
            elif prop == "chordSize":
                tol = float(c.get("tolerance", 1.0 / 64.0))
                _, sz = chord_cache[round(tol * 1_000_000_000)][i]
                res = cmp_int(sz, op, int(c["value"]), int(c.get("value2", 0)))
            elif prop == "index":
                idx_val = onset_rank[i]
                if op == "every":
                    period = int(c["value"])
                    target_mod = int(c.get("value2", 0))
                    res = (idx_val % period) == target_mod
                else:
                    res = cmp_int(idx_val, op, int(c["value"]), int(c.get("value2", 0)))
            else:
                raise ValueError(prop)
            if c.get("not", False):
                res = not res
            if not res:
                ok = False
                break
        if ok:
            matched.append(i)

    if mode == "select":
        return {"matched": matched, "changed": 0, "clamped": 0, "notes": copy.deepcopy(visible_notes)}

    matched_set = set(matched)
    if mode == "delete":
        kept = [copy.deepcopy(n) for idx, n in enumerate(visible_notes) if idx not in matched_set]
        return {"matched": matched, "changed": len(matched), "clamped": 0, "notes": kept}

    rng = MT19937(seed)
    min_len = min(TICK, clip_length)
    max_start = max(0.0, clip_length - min_len)
    clamped = 0
    changed = 0
    transformed_by_idx: dict[int, dict] = {}

    for m_idx in matched:
        orig = visible_notes[m_idx]
        start = float(orig["startBeat"])
        length = float(orig["lengthBeats"])
        pitch = int(orig["pitch"])
        vel = int(orig["velocity"])
        chance = float(orig.get("chance", 1.0))
        muted = bool(orig.get("muted", False))
        was_clamped = False

        for act in actions:
            ap, ao = act["property"], act["op"]
            if ap == "pitch":
                if ao == "set":
                    pitch = int(act["value"])
                elif ao == "add":
                    pitch += int(act["value"])
                elif ao == "mirror":
                    pitch = half_up_round(2.0 * float(act["value"]) - pitch)
                elif ao == "random":
                    lo, hi = int(act["value"]), int(act["value2"])
                    span = hi - lo + 1
                    pitch += lo + int(math.floor((float(rng()) / 4294967296.0) * span))
                elif ao == "toScale":
                    if pitch < 0 or pitch > 127:
                        pitch = max(0, min(127, pitch))
                        was_clamped = True
                    pitch = nearest_scale_pitch(pitch, pitches_list)
            elif ap == "velocity":
                if ao == "set":
                    vel = int(act["value"])
                elif ao == "add":
                    vel = half_up_round(vel + float(act["value"]))
                elif ao == "multiply":
                    vel = half_up_round(vel * (float(act["value"]) / 100.0))
                elif ao == "compress":
                    vel = half_up_round(float(act["value"]) + (vel - float(act["value"])) * float(act["value2"]))
                elif ao == "limit":
                    vel = max(int(act["value"]), min(int(act["value2"]), vel))
                elif ao == "random":
                    vel = half_up_round(vel + symmetric_random(rng, float(act["value"])))
            elif ap == "length":
                if ao == "set":
                    length = float(act["value"])
                elif ao == "add":
                    length += float(act["value"])
                elif ao == "multiply":
                    length *= float(act["value"]) / 100.0
                elif ao == "limit":
                    length = max(float(act["value"]), min(float(act["value2"]), length))
                elif ao == "random":
                    length += symmetric_random(rng, float(act["value"])) * TICK
            elif ap == "position":
                if ao == "add":
                    start += float(act["value"])
                elif ao == "random":
                    start += symmetric_random(rng, float(act["value"])) * TICK
                elif ao == "multiply":
                    start *= float(act["value"]) / 100.0
            elif ap == "chance":
                if ao == "set":
                    chance = float(act["value"])
                elif ao == "add":
                    chance += float(act["value"])
            elif ap == "muted":
                if ao == "set":
                    muted = bool(act["value"])
                elif ao == "toggle":
                    muted = not muted

        if pitch < 0 or pitch > 127:
            pitch = max(0, min(127, pitch))
            was_clamped = True
        if vel < 1 or vel > 127:
            vel = max(1, min(127, vel))
            was_clamped = True
        if start < -CLAMP_EPS or start > max_start + CLAMP_EPS:
            start = max(0.0, min(max_start, start))
            was_clamped = True
        else:
            start = max(0.0, min(max_start, start))
        max_len = max(min_len, clip_length - start)
        if length < min_len - CLAMP_EPS or length > max_len + CLAMP_EPS:
            length = max(min_len, min(max_len, length))
            was_clamped = True
        else:
            length = max(min_len, min(max_len, length))
        if chance < -CLAMP_EPS or chance > 1.0 + CLAMP_EPS:
            chance = max(0.0, min(1.0, chance))
            was_clamped = True
        else:
            chance = max(0.0, min(1.0, chance))

        if was_clamped:
            clamped += 1

        diff = (
            abs(start - float(orig["startBeat"])) > CLAMP_EPS
            or abs(length - float(orig["lengthBeats"])) > CLAMP_EPS
            or pitch != int(orig["pitch"])
            or vel != int(orig["velocity"])
            or abs(chance - float(orig.get("chance", 1.0))) > EPS
            or muted != bool(orig.get("muted", False))
        )
        if mode == "copy" or diff:
            changed += 1

        item = {
            "pitch": pitch,
            "startBeat": start,
            "lengthBeats": length,
            "velocity": vel,
            "chance": chance,
            "muted": muted,
        }
        transformed_by_idx[m_idx] = item

    out_notes: list[dict] = []
    for idx, orig in enumerate(visible_notes):
        base = {
            "pitch": int(orig["pitch"]),
            "startBeat": float(orig["startBeat"]),
            "lengthBeats": float(orig["lengthBeats"]),
            "velocity": int(orig["velocity"]),
            "chance": float(orig.get("chance", 1.0)),
            "muted": bool(orig.get("muted", False)),
        }
        if idx not in transformed_by_idx:
            out_notes.append(base)
        elif mode == "transform":
            out_notes.append(transformed_by_idx[idx])
        elif mode == "copy":
            out_notes.append(base)
            out_notes.append(transformed_by_idx[idx])

    return {"matched": matched, "changed": changed, "clamped": clamped, "notes": out_notes}


def make_note(pitch: int, start: float, length: float = 0.25, velocity: int = 90,
              chance: float = 1.0, muted: bool = False, velocity_range: int = 0) -> dict:
    n: dict = {"pitch": pitch, "startBeat": start, "lengthBeats": length, "velocity": velocity}
    if abs(chance - 1.0) > EPS:
        n["chance"] = chance
    if muted:
        n["muted"] = True
    if velocity_range != 0:
        n["velocityRange"] = velocity_range
    return n


def get_clip(host, cid: str) -> dict:
    state = host.read()
    for t in state["tracks"]:
        for c in t["clips"]:
            if c["id"] == cid:
                return c
    for s in state.get("scenes", []):
        for cell in s.get("cells", []):
            if cell["clip"] and cell["clip"]["id"] == cid:
                return cell["clip"]
    raise KeyError(cid)


def canonical_note_tuples(notes: list[dict]) -> list[tuple]:
    rows = []
    for n in notes:
        rows.append((
            round(float(n["startBeat"]) * 960.0, 4),
            int(n["pitch"]),
            round(float(n["lengthBeats"]) * 960.0, 4),
            int(n["velocity"]),
            round(float(n.get("chance", 1.0)), 6),
            bool(n.get("muted", False)),
        ))
    rows.sort()
    return rows


def assert_notes_match_ref(actual_notes: list[dict], ref_notes: list[dict], label: str = "") -> None:
    assert len(actual_notes) == len(ref_notes), (label, len(actual_notes), len(ref_notes), actual_notes, ref_notes)
    # Sort both by (round_ticks_1e6, pitch, velocity) if timestamps coincide so unstable std::sort ties never false-fail,
    # while checking <= 1 tick timing tolerance on every note.
    act_sorted = sorted(actual_notes, key=lambda n: (round(float(n["startBeat"]), 9), int(n["pitch"]), int(n["velocity"]), round(float(n["lengthBeats"]), 9)))
    ref_sorted = sorted(ref_notes, key=lambda n: (round(float(n["startBeat"]), 9), int(n["pitch"]), int(n["velocity"]), round(float(n["lengthBeats"]), 9)))
    for i, (a, b) in enumerate(zip(act_sorted, ref_sorted)):
        assert int(a["pitch"]) == int(b["pitch"]), (label, i, "pitch", a, b)
        assert int(a["velocity"]) == int(b["velocity"]), (label, i, "velocity", a, b)
        assert abs(float(a["startBeat"]) - float(b["startBeat"])) <= TICK + 1e-9, (label, i, "startBeat", a, b)
        assert abs(float(a["lengthBeats"]) - float(b["lengthBeats"])) <= TICK + 1e-9, (label, i, "lengthBeats", a, b)
        assert abs(float(a.get("chance", 1.0)) - float(b.get("chance", 1.0))) <= 1e-6, (label, i, "chance", a, b)
        assert bool(a.get("muted", False)) == bool(b.get("muted", False)), (label, i, "muted", a, b)


def test_conditions(exe: Path) -> dict:
    with native_host(exe) as host:
        track = host.edit("track.add", {"name": "Cond", "kind": "instrument", "instrument": False})["trackId"]
        # Rich clip spanning 16 beats across variable time signatures:
        # Beat 0..8: 4/4 (2 bars: 0..4, 4..8)
        # Beat 8..11: 3/4 (1 bar: 8..11)
        # Beat 11..14.5: 7/8 (1 bar: 11..14.5, 7 eighth-note beats of 0.5 quarter-notes each -> barBeat 1..7)
        host.edit("timesig.set", {"numerator": 4, "denominator": 4})
        host.edit("timesig.set", {"beat": 8.0, "numerator": 3, "denominator": 4})
        host.edit("timesig.set", {"beat": 11.0, "numerator": 7, "denominator": 8})

        notes = [
            # Bar 1 (4/4): 3-note C major chord at 0.0 (with tolerance test at +0.01 <= 1/64=0.015625)
            make_note(48, 0.0, 0.5, 40, chance=0.25, muted=False),
            make_note(52, 0.008, 0.5, 75, chance=0.5, muted=False),
            make_note(55, 0.015625, 0.5, 110, chance=1.0, muted=False),  # exact 1/64 boundary -> in chord!
            # Just outside 1/64 tolerance from 0.0 (0.015625 + 2 ticks) -> standalone monophonic note!
            make_note(61, 0.015625 + 2 * TICK, 0.1, 18, chance=0.8, muted=True),  # C#4 out of C major
            # Offbeats & sub-beats in Bar 1
            make_note(62, 0.25, 0.25, 65, chance=0.6, muted=False),
            make_note(64, 0.5, 0.25, 85, chance=1.0, muted=False),
            make_note(66, 0.75, 0.125, 95, chance=0.4, muted=True),  # F#4 out of C major
            make_note(67, 1.5, 1.0, 100, chance=1.0, muted=False),
            # Bar 2 (4/4, starts at beat 4.0): 4-note chord at beat 4.0 (barBeat == 1.0)
            make_note(36, 4.0, 1.0, 120, chance=1.0, muted=False),
            make_note(60, 4.0, 1.0, 90, chance=0.9, muted=False),
            make_note(64, 4.0, 1.0, 88, chance=0.7, muted=False),
            make_note(71, 4.0, 1.0, 115, chance=0.3, muted=False),
            # Bar 3 (3/4, starts at beat 8.0): beats 8.0 (barBeat 1), 9.0 (barBeat 2), 10.0 (barBeat 3)
            make_note(69, 8.0, 0.5, 102, chance=1.0, muted=False),
            make_note(70, 9.0, 0.5, 55, chance=0.5, muted=False),  # Bb4 out of C major
            make_note(72, 10.0, 0.5, 80, chance=1.0, muted=False),
            # Bar 4 (7/8, starts at beat 11.0): eighth notes every 0.5 quarter-beats -> barBeat 1, 2, 3, 5, 7
            make_note(60, 11.0, 0.25, 105, chance=1.0, muted=False),   # barBeat 1
            make_note(62, 11.5, 0.25, 70, chance=1.0, muted=False),    # barBeat 2
            make_note(64, 12.0, 0.25, 72, chance=1.0, muted=False),    # barBeat 3
            make_note(67, 13.0, 0.25, 78, chance=1.0, muted=False),    # barBeat 5
            make_note(72, 14.0, 0.25, 112, chance=0.15, muted=False),  # barBeat 7
        ]
        cid = host.edit("midi.add", {"trackId": track, "name": "CondClip", "startBeat": 0.0, "lengthBeats": 16.0, "notes": notes})["clipId"]
        # Apply muted flags via midi.set_notes (validatedNotes -> replaceMidiNotes supports muted)
        cur_notes = get_clip(host, cid)["notes"]
        for i, src in enumerate(notes):
            cur_notes[i]["muted"] = bool(src.get("muted", False))
        host.edit("midi.set_notes", {"clipId": cid, "notes": cur_notes})

        # Verify inScale rejects when scale is off
        rev_before = host.read()["revision"]
        bad_scale = host.client.request(
            "midi.logical",
            {"targets": [{"clipId": cid}], "mode": "select", "conditions": [{"property": "inScale", "op": "eq", "value": True}]},
        )
        assert not bad_scale["ok"] and "Condition 1" in bad_scale["error"] and "off" in bad_scale["error"], bad_scale
        assert host.read()["revision"] == rev_before

        # Set project key to C major (root=0, mode='major')
        host.edit("project.key", {"root": 0, "mode": "major"})
        state = host.read()
        time_sigs = state["timeSignatureMap"]
        visible = get_clip(host, cid)["notes"]

        # Exhaustive matrix: EVERY property x EVERY valid op
        cases: list[list[dict]] = [
            [],  # empty conditions = match all
            # pitch (9 ops)
            [{"property": "pitch", "op": "eq", "value": 60}],
            [{"property": "pitch", "op": "ne", "value": 60}],
            [{"property": "pitch", "op": "lt", "value": 60}],
            [{"property": "pitch", "op": "le", "value": 60}],
            [{"property": "pitch", "op": "gt", "value": 64}],
            [{"property": "pitch", "op": "ge", "value": 64}],
            [{"property": "pitch", "op": "inside", "value": 60, "value2": 69}],
            [{"property": "pitch", "op": "outside", "value": 60, "value2": 69}],
            [{"property": "pitch", "op": "in", "values": [36, 60, 71]}],
            # pitchClass (9 ops)
            [{"property": "pitchClass", "op": "eq", "value": 0}],
            [{"property": "pitchClass", "op": "ne", "value": 0}],
            [{"property": "pitchClass", "op": "lt", "value": 4}],
            [{"property": "pitchClass", "op": "le", "value": 4}],
            [{"property": "pitchClass", "op": "gt", "value": 7}],
            [{"property": "pitchClass", "op": "ge", "value": 7}],
            [{"property": "pitchClass", "op": "inside", "value": 2, "value2": 7}],
            [{"property": "pitchClass", "op": "outside", "value": 2, "value2": 7}],
            [{"property": "pitchClass", "op": "in", "values": [1, 6, 10]}],
            # velocity (8 ops)
            [{"property": "velocity", "op": "eq", "value": 90}],
            [{"property": "velocity", "op": "ne", "value": 90}],
            [{"property": "velocity", "op": "lt", "value": 60}],
            [{"property": "velocity", "op": "le", "value": 75}],
            [{"property": "velocity", "op": "gt", "value": 100}],
            [{"property": "velocity", "op": "ge", "value": 100}],
            [{"property": "velocity", "op": "inside", "value": 70, "value2": 100}],
            [{"property": "velocity", "op": "outside", "value": 70, "value2": 100}],
            # length (8 ops)
            [{"property": "length", "op": "eq", "value": 0.25}],
            [{"property": "length", "op": "ne", "value": 0.25}],
            [{"property": "length", "op": "lt", "value": 0.25}],
            [{"property": "length", "op": "le", "value": 0.25}],
            [{"property": "length", "op": "gt", "value": 0.5}],
            [{"property": "length", "op": "ge", "value": 0.5}],
            [{"property": "length", "op": "inside", "value": 0.125, "value2": 0.5}],
            [{"property": "length", "op": "outside", "value": 0.125, "value2": 0.5}],
            # position (8 ops)
            [{"property": "position", "op": "eq", "value": 4.0}],
            [{"property": "position", "op": "ne", "value": 4.0}],
            [{"property": "position", "op": "lt", "value": 1.0}],
            [{"property": "position", "op": "le", "value": 4.0}],
            [{"property": "position", "op": "gt", "value": 8.0}],
            [{"property": "position", "op": "ge", "value": 8.0}],
            [{"property": "position", "op": "inside", "value": 1.5, "value2": 10.0}],
            [{"property": "position", "op": "outside", "value": 1.5, "value2": 10.0}],
            # beatPosition (8 ops, grid=0.5 and grid=1.0)
            [{"property": "beatPosition", "op": "eq", "grid": 0.5, "value": 0.0}],
            [{"property": "beatPosition", "op": "ne", "grid": 0.5, "value": 0.0}],
            [{"property": "beatPosition", "op": "lt", "grid": 0.5, "value": 0.25}],
            [{"property": "beatPosition", "op": "le", "grid": 0.5, "value": 0.25}],
            [{"property": "beatPosition", "op": "gt", "grid": 1.0, "value": 0.4}],
            [{"property": "beatPosition", "op": "ge", "grid": 0.5, "value": 0.25}],
            [{"property": "beatPosition", "op": "inside", "grid": 1.0, "value": 0.25, "value2": 0.75}],
            [{"property": "beatPosition", "op": "outside", "grid": 1.0, "value": 0.25, "value2": 0.75}],
            # barBeat across 4/4, 3/4, 7/8 (8 ops)
            [{"property": "barBeat", "op": "eq", "value": 1.0}],
            [{"property": "barBeat", "op": "ne", "value": 1.0}],
            [{"property": "barBeat", "op": "lt", "value": 2.0}],
            [{"property": "barBeat", "op": "le", "value": 3.0}],
            [{"property": "barBeat", "op": "gt", "value": 3.0}],
            [{"property": "barBeat", "op": "ge", "value": 5.0}],
            [{"property": "barBeat", "op": "inside", "value": 2.0, "value2": 5.0}],
            [{"property": "barBeat", "op": "outside", "value": 2.0, "value2": 5.0}],
            # chance (8 ops)
            [{"property": "chance", "op": "eq", "value": 1.0}],
            [{"property": "chance", "op": "ne", "value": 1.0}],
            [{"property": "chance", "op": "lt", "value": 0.5}],
            [{"property": "chance", "op": "le", "value": 0.5}],
            [{"property": "chance", "op": "gt", "value": 0.5}],
            [{"property": "chance", "op": "ge", "value": 0.7}],
            [{"property": "chance", "op": "inside", "value": 0.3, "value2": 0.8}],
            [{"property": "chance", "op": "outside", "value": 0.3, "value2": 0.8}],
            # muted (1 op + bool values)
            [{"property": "muted", "op": "eq", "value": True}],
            [{"property": "muted", "op": "eq", "value": False}],
            # inScale (1 op + bool values)
            [{"property": "inScale", "op": "eq", "value": True}],
            [{"property": "inScale", "op": "eq", "value": False}],
            # chordRank (8 ops + negative -1 + custom tolerance)
            [{"property": "chordRank", "op": "eq", "value": 0}],
            [{"property": "chordRank", "op": "eq", "value": -1}],
            [{"property": "chordRank", "op": "ne", "value": -1}],
            [{"property": "chordRank", "op": "lt", "value": 2}],
            [{"property": "chordRank", "op": "le", "value": 1}],
            [{"property": "chordRank", "op": "gt", "value": 0}],
            [{"property": "chordRank", "op": "ge", "value": 2}],
            [{"property": "chordRank", "op": "inside", "value": 1, "value2": 2}],
            [{"property": "chordRank", "op": "inside", "value": 1, "value2": -1}],
            [{"property": "chordRank", "op": "outside", "value": 1, "value2": 2}],
            [{"property": "chordRank", "op": "eq", "value": 2, "tolerance": 0.005}],  # custom tighter tolerance splits 0.015625 away!
            # chordSize (8 ops + custom tolerance)
            [{"property": "chordSize", "op": "eq", "value": 3}],
            [{"property": "chordSize", "op": "ne", "value": 1}],
            [{"property": "chordSize", "op": "lt", "value": 3}],
            [{"property": "chordSize", "op": "le", "value": 3}],
            [{"property": "chordSize", "op": "gt", "value": 1}],
            [{"property": "chordSize", "op": "ge", "value": 3}],
            [{"property": "chordSize", "op": "inside", "value": 2, "value2": 3}],
            [{"property": "chordSize", "op": "outside", "value": 2, "value2": 3}],
            [{"property": "chordSize", "op": "eq", "value": 2, "tolerance": 0.01}],
            # index (9 ops including every)
            [{"property": "index", "op": "eq", "value": 0}],
            [{"property": "index", "op": "ne", "value": 0}],
            [{"property": "index", "op": "lt", "value": 5}],
            [{"property": "index", "op": "le", "value": 5}],
            [{"property": "index", "op": "gt", "value": 12}],
            [{"property": "index", "op": "ge", "value": 12}],
            [{"property": "index", "op": "inside", "value": 3, "value2": 8}],
            [{"property": "index", "op": "outside", "value": 3, "value2": 8}],
            [{"property": "index", "op": "every", "value": 3, "value2": 1}],
            [{"property": "index", "op": "every", "value": 4, "value2": 0}],
            # Multi-condition AND + `not` negation
            [
                {"property": "inScale", "op": "eq", "value": True},
                {"property": "muted", "op": "eq", "value": True, "not": True},
                {"property": "velocity", "op": "ge", "value": 75},
                {"property": "barBeat", "op": "eq", "value": 1.0, "not": True},
            ],
        ]

        checked = 0
        for conds in cases:
            res = host.read("midi.logical", {"targets": [{"clipId": cid}], "mode": "select", "conditions": conds})
            expected = ref_logical_clip(visible, 0.0, 16.0, 0, "major", time_sigs, "select", conds, [])
            assert res["clips"][0]["matched"] == expected["matched"], (conds, res["clips"][0]["matched"], expected["matched"])
            assert res["matchedCount"] == len(expected["matched"])
            assert res["changed"] == 0
            checked += 1
            # Also test `not: True` inversion on single-condition cases
            if len(conds) == 1 and "not" not in conds[0]:
                neg_conds = [{**conds[0], "not": True}]
                neg_res = host.read("midi.logical", {"targets": [{"clipId": cid}], "mode": "select", "conditions": neg_conds})
                neg_exp = ref_logical_clip(visible, 0.0, 16.0, 0, "major", time_sigs, "select", neg_conds, [])
                assert neg_res["clips"][0]["matched"] == neg_exp["matched"], (neg_conds, neg_res, neg_exp)
                assert set(neg_res["clips"][0]["matched"]) | set(res["clips"][0]["matched"]) == set(range(len(visible)))
                assert not (set(neg_res["clips"][0]["matched"]) & set(res["clips"][0]["matched"]))
                checked += 1

        # Test explicit noteIndices subset scoping
        subset = [0, 2, 5, 8, 12, 17]
        sub_conds = [{"property": "velocity", "op": "ge", "value": 80}]
        sub_res = host.read("midi.logical", {"targets": [{"clipId": cid, "noteIndices": subset}], "mode": "select", "conditions": sub_conds})
        sub_exp = ref_logical_clip(visible, 0.0, 16.0, 0, "major", time_sigs, "select", sub_conds, [], note_indices=subset)
        assert sub_res["clips"][0]["matched"] == sub_exp["matched"]

        # Test clip-level scale override (`AFM_SCALE` overrides `project.key`)
        # Override clip to F# pentatonic minor (root=6, mode='pentaMinor' -> 6, 9, 11, 1, 4)
        host.edit("project.key", {"clipId": cid, "root": 6, "mode": "pentaMinor"})
        scale_res = host.read("midi.logical", {"targets": [{"clipId": cid}], "mode": "select",
                                               "conditions": [{"property": "inScale", "op": "eq", "value": True}]})
        scale_exp = ref_logical_clip(visible, 0.0, 16.0, 6, "pentaMinor", time_sigs, "select",
                                     [{"property": "inScale", "op": "eq", "value": True}], [])
        assert scale_res["clips"][0]["matched"] == scale_exp["matched"]
        checked += 2

        return {"conditionQueriesChecked": checked, "variableTimeSignatures": len(time_sigs), "clipScaleOverride": True}


def test_actions(exe: Path) -> dict:
    with native_host(exe) as host:
        track = host.edit("track.add", {"name": "Act", "kind": "instrument", "instrument": False})["trackId"]
        host.edit("project.key", {"root": 2, "mode": "minor"})  # D minor: 2, 4, 5, 7, 9, 10, 0
        time_sigs = host.read()["timeSignatureMap"]

        seed_notes = [
            make_note(12, 0.0, 0.05, 15, chance=0.2, muted=False),
            make_note(60, 0.5, 0.25, 64, chance=0.5, muted=False),
            make_note(61, 1.25, 0.5, 92, chance=0.85, muted=True),
            make_note(66, 2.0, 1.0, 118, chance=1.0, muted=False),
            make_note(121, 3.5, 0.4, 125, chance=0.95, muted=False),
        ]
        cid = host.edit("midi.add", {"trackId": track, "name": "ActClip", "startBeat": 0.0, "lengthBeats": 4.0, "notes": seed_notes})["clipId"]

        def reset_clip():
            host.edit("midi.set_notes", {"clipId": cid, "notes": copy.deepcopy(seed_notes)})
            return get_clip(host, cid)["notes"]

        action_cases: list[tuple[str, list[dict], int]] = [
            # pitch (5 ops)
            ("pitch.set", [{"property": "pitch", "op": "set", "value": 64}], 0),
            ("pitch.add_clamp_hi", [{"property": "pitch", "op": "add", "value": 12}], 0),
            ("pitch.add_clamp_lo", [{"property": "pitch", "op": "add", "value": -20}], 0),
            ("pitch.mirror", [{"property": "pitch", "op": "mirror", "value": 60}], 0),
            ("pitch.random", [{"property": "pitch", "op": "random", "value": -7, "value2": 7}], 42),
            ("pitch.toScale", [{"property": "pitch", "op": "toScale"}], 0),
            # velocity (6 ops)
            ("velocity.set", [{"property": "velocity", "op": "set", "value": 88}], 0),
            ("velocity.add_clamp", [{"property": "velocity", "op": "add", "value": 20}], 0),
            ("velocity.add_neg_clamp", [{"property": "velocity", "op": "add", "value": -30}], 0),
            ("velocity.multiply", [{"property": "velocity", "op": "multiply", "value": 125}], 0),
            ("velocity.compress", [{"property": "velocity", "op": "compress", "value": 80, "value2": 0.5}], 0),
            ("velocity.limit", [{"property": "velocity", "op": "limit", "value": 40, "value2": 100}], 0),
            ("velocity.random", [{"property": "velocity", "op": "random", "value": 12}], 101),
            # length (5 ops)
            ("length.set", [{"property": "length", "op": "set", "value": 0.25}], 0),
            ("length.add_clamp_min", [{"property": "length", "op": "add", "value": -0.2}], 0),
            ("length.add_clamp_end", [{"property": "length", "op": "add", "value": 0.8}], 0),
            ("length.multiply", [{"property": "length", "op": "multiply", "value": 150}], 0),
            ("length.limit", [{"property": "length", "op": "limit", "value": 0.125, "value2": 0.5}], 0),
            ("length.random", [{"property": "length", "op": "random", "value": 25}], 202),
            # position (3 ops)
            ("position.add_pos_clamp", [{"property": "position", "op": "add", "value": 0.75}], 0),
            ("position.add_neg_clamp", [{"property": "position", "op": "add", "value": -0.75}], 0),
            ("position.multiply", [{"property": "position", "op": "multiply", "value": 50}], 0),
            ("position.random", [{"property": "position", "op": "random", "value": 18}], 303),
            # chance (2 ops)
            ("chance.set", [{"property": "chance", "op": "set", "value": 0.65}], 0),
            ("chance.add_clamp", [{"property": "chance", "op": "add", "value": 0.25}], 0),
            ("chance.sub_clamp", [{"property": "chance", "op": "add", "value": -0.5}], 0),
            # muted (2 ops)
            ("muted.set_true", [{"property": "muted", "op": "set", "value": True}], 0),
            ("muted.set_false", [{"property": "muted", "op": "set", "value": False}], 0),
            ("muted.toggle", [{"property": "muted", "op": "toggle"}], 0),
            # Sequential multi-action stacking on the same properties
            ("stacked_chain", [
                {"property": "pitch", "op": "add", "value": 5},
                {"property": "pitch", "op": "toScale"},
                {"property": "velocity", "op": "multiply", "value": 110},
                {"property": "velocity", "op": "limit", "value": 50, "value2": 115},
                {"property": "position", "op": "add", "value": 0.125},
                {"property": "length", "op": "multiply", "value": 80},
                {"property": "chance", "op": "add", "value": -0.1},
                {"property": "muted", "op": "toggle"},
            ], 777),
        ]

        clamped_observations = {}
        for label, acts, seed in action_cases:
            before_notes = reset_clip()
            res = host.edit("midi.logical", {
                "targets": [{"clipId": cid}],
                "mode": "transform",
                "conditions": [],
                "actions": acts,
                "seed": seed,
            })
            after_notes = get_clip(host, cid)["notes"]
            expected = ref_logical_clip(before_notes, 0.0, 4.0, 2, "minor", time_sigs, "transform", [], acts, seed=seed)
            assert res["clamped"] == expected["clamped"], (label, res["clamped"], expected["clamped"])
            assert res["changed"] == expected["changed"], (label, res["changed"], expected["changed"])
            assert res["matchedCount"] == len(before_notes)
            assert_notes_match_ref(after_notes, expected["notes"], label)
            clamped_observations[label] = res["clamped"]

        # Verify positive clamp counts occurred on clamp cases and zero on non-clamp limit
        assert clamped_observations["pitch.add_clamp_hi"] == 1
        assert clamped_observations["velocity.add_clamp"] == 2
        assert clamped_observations["velocity.limit"] == 0
        assert clamped_observations["length.add_clamp_min"] == 1
        assert clamped_observations["position.add_pos_clamp"] == 1
        assert clamped_observations["chance.add_clamp"] == 3

        # Deterministic seed repeatability vs distinct seed divergence
        rand_actions = [
            {"property": "pitch", "op": "random", "value": -5, "value2": 5},
            {"property": "velocity", "op": "random", "value": 20},
            {"property": "position", "op": "random", "value": 30},
            {"property": "length", "op": "random", "value": 30},
        ]
        reset_clip()
        host.edit("midi.logical", {"targets": [{"clipId": cid}], "mode": "transform", "conditions": [], "actions": rand_actions, "seed": 123456})
        run1 = canonical_note_tuples(get_clip(host, cid)["notes"])
        reset_clip()
        host.edit("midi.logical", {"targets": [{"clipId": cid}], "mode": "transform", "conditions": [], "actions": rand_actions, "seed": 123456})
        run2 = canonical_note_tuples(get_clip(host, cid)["notes"])
        reset_clip()
        host.edit("midi.logical", {"targets": [{"clipId": cid}], "mode": "transform", "conditions": [], "actions": rand_actions, "seed": 654321})
        run3 = canonical_note_tuples(get_clip(host, cid)["notes"])
        assert run1 == run2, "Identical seed must produce identical notes"
        assert run1 != run3, "Different seeds must produce different notes"

        return {"actionCasesChecked": len(action_cases), "seedDeterministic": True, "clampedVerified": clamped_observations}


def test_modes_and_clips(exe: Path) -> dict:
    with native_host(exe) as host:
        t1 = host.edit("track.add", {"name": "Inst 1", "kind": "instrument", "instrument": False})["trackId"]
        t2 = host.edit("track.add", {"name": "Inst 2", "kind": "instrument", "instrument": False})["trackId"]

        c1_notes = [make_note(60, 0.0, 0.5, 50), make_note(64, 1.0, 0.5, 95, chance=0.75), make_note(67, 2.0, 0.5, 110)]
        c2_notes = [make_note(48, 0.0, 1.0, 45), make_note(55, 2.0, 1.0, 100)]
        c1 = host.edit("midi.add", {"trackId": t1, "name": "Clip 1", "startBeat": 0.0, "lengthBeats": 4.0, "notes": c1_notes})["clipId"]
        c2 = host.edit("midi.add", {"trackId": t2, "name": "Clip 2", "startBeat": 0.0, "lengthBeats": 4.0, "notes": c2_notes})["clipId"]
        # Assign initial noteIds via velocity edit so we verify exact noteId preservation on undo/redo
        host.edit("midi.velocity", {"clipId": c1, "mode": "fixed", "value": 50, "noteIndices": [0]})
        host.edit("midi.velocity", {"clipId": c2, "mode": "fixed", "value": 45, "noteIndices": [0]})

        # Create a redo item on stack, then run `select` mode -> revision AND redo stack must remain intact!
        host.edit("track.rename", {"trackId": t1, "name": "Renamed"})
        host.edit("edit.undo")
        state_before_select = host.read()
        assert state_before_select["canRedo"] is True

        sel = host.read("midi.logical", {
            "targets": [{"clipId": c1}, {"clipId": c2}],
            "mode": "select",
            "conditions": [{"property": "velocity", "op": "ge", "value": 90}],
            "actions": [],
        })
        state_after_select = host.read()
        assert state_after_select["revision"] == state_before_select["revision"]
        assert state_after_select["canRedo"] is True and state_after_select["redo"] == state_before_select["redo"]
        assert sel["clips"][0]["matched"] == [1, 2]
        assert sel["clips"][1]["matched"] == [1]
        assert sel["matchedCount"] == 3 and sel["changed"] == 0

        # Multi-clip batch single-step undo/redo across transform, copy, delete
        for mode, conds, acts in [
            ("transform", [{"property": "velocity", "op": "ge", "value": 90}], [{"property": "pitch", "op": "add", "value": 7}]),
            ("copy", [{"property": "velocity", "op": "ge", "value": 90}], [{"property": "pitch", "op": "add", "value": 12}]),
            ("delete", [{"property": "velocity", "op": "lt", "value": 60}], []),
        ]:
            snap_before = (get_clip(host, c1)["notes"], get_clip(host, c2)["notes"])
            rev0 = host.read()["revision"]
            res = host.edit("midi.logical", {
                "targets": [{"clipId": c1}, {"clipId": c2}],
                "mode": mode,
                "conditions": conds,
                "actions": acts,
            })
            assert host.read()["revision"] == rev0 + 1
            assert res["revision"] == rev0 + 1
            snap_after = (get_clip(host, c1)["notes"], get_clip(host, c2)["notes"])
            assert snap_after != snap_before
            if mode == "copy":
                # Copied notes must receive distinct fresh noteIds
                all_ids = [n["noteId"] for n in snap_after[0] if "noteId" in n]
                assert len(all_ids) == len(set(all_ids)) and len(res["clips"][0]["noteIds"]) > 0

            # Single undo restores exact byte-identical note snapshots (including noteId & metadata)
            host.edit("edit.undo")
            assert (get_clip(host, c1)["notes"], get_clip(host, c2)["notes"]) == snap_before, (mode, "undo")
            # Single redo restores exact post-edit snapshots (including identical generated noteIds)
            host.edit("edit.redo")
            assert (get_clip(host, c1)["notes"], get_clip(host, c2)["notes"]) == snap_after, (mode, "redo")
            host.edit("edit.undo")

        # Invalid rule atomic rollback & 1-based Condition / Action error diagnostics
        snap_guard = (get_clip(host, c1)["notes"], get_clip(host, c2)["notes"])
        rev_guard = host.read()["revision"]
        invalid_cases = [
            (
                {"targets": [{"clipId": c1}], "mode": "select", "conditions": [
                    {"property": "pitch", "op": "ge", "value": 36},
                    {"property": "muted", "op": "eq", "value": False},
                    {"property": "velocity", "op": "in", "values": [50, 95]},
                ]},
                'Condition 3: op "in" is not valid for velocity',
            ),
            (
                {"targets": [{"clipId": c1}], "mode": "select", "conditions": [
                    {"property": "muted", "op": "lt", "value": True},
                ]},
                'Condition 1: op "lt" is not valid for muted',
            ),
            (
                {"targets": [{"clipId": c1}], "mode": "select", "conditions": [
                    {"property": "pitch", "op": "every", "value": 2, "value2": 0},
                ]},
                'Condition 1: op "every" is not valid for pitch',
            ),
            (
                {"targets": [{"clipId": c1}], "mode": "transform", "conditions": [], "actions": [
                    {"property": "pitch", "op": "add", "value": 12},
                    {"property": "position", "op": "set", "value": 1.0},
                ]},
                'Action 2: op "set" is not valid for position',
            ),
            (
                {"targets": [{"clipId": c1}], "mode": "select", "conditions": [], "actions": [
                    {"property": "pitch", "op": "add", "value": 12},
                ]},
                "actions must be empty in select or delete mode",
            ),
            (
                {"targets": [{"clipId": c1}], "mode": "transform", "conditions": [], "actions": []},
                "transform and copy modes require 1..16 actions",
            ),
        ]
        for payload, expected_err in invalid_cases:
            resp = host.client.request("midi.logical", payload, expected_revision=rev_guard)
            assert not resp["ok"] and expected_err in resp["error"], (expected_err, resp)
            assert host.read()["revision"] == rev_guard
            assert (get_clip(host, c1)["notes"], get_clip(host, c2)["notes"]) == snap_guard

        # Clip eligibility parity with midi.velocity / midi.humanize:
        # 1. Scene cell MIDI clip -> allowed
        scene_id = host.edit("scene.save", {"name": "S1"})["sceneId"]
        cell_cid = host.edit("scene.cell_set", {"sceneId": scene_id, "trackId": t1, "clipId": c1})["clipId"]
        host.edit("midi.logical", {"targets": [{"clipId": cell_cid}], "mode": "transform",
                                   "conditions": [], "actions": [{"property": "velocity", "op": "set", "value": 77}]})
        assert all(n["velocity"] == 77 for n in get_clip(host, cell_cid)["notes"])

        # 2. Cross-track Pattern instance -> allowed & syncs across placements!
        pat_clip = host.edit("midi.add", {"trackId": t1, "name": "PatSrc", "startBeat": 8.0, "lengthBeats": 4.0,
                                          "notes": [make_note(60, 0.0, 0.5, 80)]})["clipId"]
        from_clips = host.edit("pattern.from_clips", {"clipIds": [pat_clip], "name": "Hook"})
        inst1_cid = from_clips["clipIds"][0]
        inst2_cid = host.edit("pattern.place", {"patternId": from_clips["patternId"], "startBeat": 16.0})["clipIds"][0]
        host.edit("midi.logical", {"targets": [{"clipId": inst1_cid}], "mode": "transform",
                                   "conditions": [], "actions": [{"property": "pitch", "op": "add", "value": 12}]})
        assert get_clip(host, inst1_cid)["notes"][0]["pitch"] == 72
        assert get_clip(host, inst2_cid)["notes"][0]["pitch"] == 72

        # 3. Audio clip -> rejected ("MIDI clip required")
        audio_track = host.edit("track.add", {"name": "Audio", "kind": "audio"})["trackId"]
        from test_scenes import pulse_file
        wav = pulse_file(host.workspace / "p.wav", 0.5, seconds=0.5)
        audio_cid = host.edit("audio.import", {"trackId": audio_track, "path": str(wav), "startBeat": 0.0})["clipId"]
        r_audio = host.client.request("midi.logical", {"targets": [{"clipId": audio_cid}], "mode": "select"}, expected_revision=host.read()["revision"])
        assert not r_audio["ok"] and "MIDI clip required" in r_audio["error"]

        # 4. Linked Drum Pattern -> rejected ("Detach the drum pattern before editing its MIDI notes")
        drum_track = host.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "Drums"})["trackId"]
        dp_id = host.edit("drum.pattern_save", {"name": "Beat", "lanes": [{"note": 36, "cycle": 0, "steps": [{"index": 0, "velocity": 100}]}]})["id"]
        dp_cid = host.edit("drum.pattern_place", {"patternId": dp_id, "trackId": drum_track, "startBeat": 0.0, "linked": True})["clipId"]
        r_dp = host.client.request("midi.logical", {"targets": [{"clipId": dp_cid}], "mode": "select"}, expected_revision=host.read()["revision"])
        assert not r_dp["ok"] and "Detach the drum pattern before editing its MIDI notes" in r_dp["error"]

        # 5. Linked Harmony part -> rejected ("Detach the harmony part before editing its notes")
        host.edit("harmony.replace", {"chords": [{"startBeat": 0.0, "endBeat": 4.0, "root": 0, "quality": "major"}]})
        harm_track = host.edit("track.add", {"name": "Harm", "kind": "instrument"})["trackId"]
        harm_cid = host.edit("harmony.generate", {"trackId": harm_track, "startBeat": 0.0, "endBeat": 4.0, "linked": True})["clipId"]
        r_harm = host.client.request("midi.logical", {"targets": [{"clipId": harm_cid}], "mode": "select"}, expected_revision=host.read()["revision"])
        assert not r_harm["ok"] and "Detach the harmony part before editing its notes" in r_harm["error"]

        # 6. AI Session Player clip -> rejected ("请先转为 MIDI，再编辑演奏员音符")
        player_cid = host.edit("players.create", {"kind": "keyboard", "startBeat": 0.0, "lengthBeats": 8.0})["clipId"]
        r_player = host.client.request("midi.logical", {"targets": [{"clipId": player_cid}], "mode": "select"}, expected_revision=host.read()["revision"])
        assert not r_player["ok"] and "请先转为 MIDI，再编辑演奏员音符" in r_player["error"]

        return {
            "selectPreservesRevisionAndRedo": True,
            "multiClipSingleUndoRedo": True,
            "invalidDiagnosticsChecked": len(invalid_cases),
            "clipEligibilityChecked": ["ordinary", "sceneCell", "patternInstance", "audioRejected", "drumPatternRejected", "harmonyRejected", "playerRejected"],
        }


def test_metadata(exe: Path) -> dict:
    import mido

    def build_source_midi(path: Path, orig_starts: list[float]) -> None:
        tpb = 960
        mf = mido.MidiFile(type=1, ticks_per_beat=tpb)
        conductor = mido.MidiTrack([
            mido.MetaMessage("track_name", name="Conductor", time=0),
            mido.MetaMessage("set_tempo", tempo=500000, time=0),
            mido.MetaMessage("time_signature", numerator=4, denominator=4, time=0),
            mido.MetaMessage("end_of_track", time=4 * tpb),
        ])
        events = [
            (round(orig_starts[0] * tpb), mido.Message("note_on", channel=0, note=60, velocity=85)),
            (round((orig_starts[0] + 0.3) * tpb), mido.Message("note_off", channel=0, note=60, velocity=17)),
            (round(orig_starts[1] * tpb), mido.Message("note_on", channel=0, note=64, velocity=95)),
            (round((orig_starts[1] + 0.35) * tpb), mido.Message("note_off", channel=0, note=64, velocity=23)),
            (round(0.5 * tpb), mido.Message("control_change", channel=0, control=1, value=45)),
            (round(1.5 * tpb), mido.Message("control_change", channel=0, control=64, value=127)),
            (round(2.0 * tpb), mido.Message("pitchwheel", channel=0, pitch=257)),
        ]
        tr = mido.MidiTrack([mido.MetaMessage("track_name", name="MetaSynth", time=0)])
        prev = 0
        for tick, msg in sorted(events, key=lambda item: item[0]):
            tr.append(msg.copy(time=tick - prev))
            prev = tick
        tr.append(mido.MetaMessage("end_of_track", time=max(0, 4 * tpb - prev)))
        mf.tracks.extend([conductor, tr])
        mf.save(path)

    def inspect_exported_midi(path_str: str) -> tuple[list[tuple], list[tuple]]:
        mf = mido.MidiFile(path_str)
        controls = []
        notes = []
        for tr in mf.tracks:
            now = 0
            active: dict[tuple[int, int], list[tuple[float, int]]] = {}
            for msg in tr:
                now += msg.time
                beat = round(now / mf.ticks_per_beat, 8)
                if msg.type == "note_on" and msg.velocity:
                    active.setdefault((msg.channel, msg.note), []).append((beat, msg.velocity))
                elif msg.type == "note_off" or (msg.type == "note_on" and not msg.velocity):
                    start_b, on_vel = active[(msg.channel, msg.note)].pop(0)
                    notes.append((msg.note, start_b, round(beat - start_b, 8), on_vel, msg.velocity))
                elif msg.type in ("control_change", "pitchwheel"):
                    d = msg.dict()
                    d.pop("time", None)
                    controls.append((beat, d))
        return controls, sorted(notes)

    with native_host(exe) as host:
        orig_starts = [0.13, 1.11]
        src_mid = host.workspace / "meta_source.mid"
        build_source_midi(src_mid, orig_starts)
        imp = host.edit("midi.import", {"path": str(src_mid), "adoptTempo": True, "adoptTimeSignatures": True})
        cid = imp["clipIds"][0]
        pre_quantize = get_clip(host, cid)["notes"]

        # Attach per-note chance and velocityRange
        host.edit("midi.note_chance_set", {"clipId": cid, "noteIndices": [0], "chance": 0.75, "velocityRange": -12})
        host.edit("midi.note_chance_set", {"clipId": cid, "noteIndices": [1], "chance": 0.9, "velocityRange": 10})

        # Quantize first so AFM_ORIGINAL_START and AFM_ORIGINAL_LENGTH are stored on notes
        host.edit("midi.quantize", {"clipId": cid, "grid": 0.25})
        assert [round(n["startBeat"], 4) for n in get_clip(host, cid)["notes"]] == [0.25, 1.0]

        before_export = host.edit("midi.export")["path"]
        before_controls, before_notes = inspect_exported_midi(before_export)
        assert len(before_controls) == 3
        assert [n[4] for n in before_notes] == [17, 23], f"Expected release velocities [17, 23], got {before_notes}"

        # Transform position, length, pitch, velocity via midi.logical
        host.edit("midi.logical", {
            "targets": [{"clipId": cid}],
            "mode": "transform",
            "conditions": [],
            "actions": [
                {"property": "position", "op": "add", "value": 0.25},
                {"property": "length", "op": "multiply", "value": 120},
                {"property": "pitch", "op": "add", "value": 2},
                {"property": "velocity", "op": "add", "value": 10},
            ],
        })

        after_export = host.edit("midi.export")["path"]
        after_controls, after_notes = inspect_exported_midi(after_export)
        assert before_controls == after_controls, "CC and pitch bend events must be preserved verbatim"
        assert [n[4] for n in after_notes] == [17, 23], "Release velocities must be preserved across transform"
        assert [n[0] for n in after_notes] == [62, 66]

        clip_notes = get_clip(host, cid)["notes"]
        assert [n.get("velocityRange") for n in clip_notes] == [-12, 10]
        assert [n.get("chance") for n in clip_notes] == [0.75, 0.9]

        # Verify midi.restore_timing still restores exact pre-quantization timing!
        host.edit("midi.restore_timing", {"clipId": cid})
        restored = get_clip(host, cid)["notes"]
        assert abs(restored[0]["startBeat"] - pre_quantize[0]["startBeat"]) < 1e-9 and abs(restored[0]["lengthBeats"] - pre_quantize[0]["lengthBeats"]) < 1e-9
        assert abs(restored[1]["startBeat"] - pre_quantize[1]["startBeat"]) < 1e-9 and abs(restored[1]["lengthBeats"] - pre_quantize[1]["lengthBeats"]) < 1e-9

        return {"ccAndPitchBendPreserved": True, "releaseVelocityPreserved": True, "restoreTimingAfterTransform": True}


def test_preview(exe: Path) -> dict:
    with native_host(exe) as host:
        track = host.edit("track.add", {"name": "Prev", "kind": "instrument", "instrument": False})["trackId"]
        base_notes = [
            make_note(58, 0.0, 0.25, 45, chance=0.5),
            make_note(62, 0.5, 0.5, 85, chance=1.0),
            make_note(65, 1.0, 0.5, 120, chance=0.8),
            make_note(69, 2.0, 1.5, 100, chance=1.0),
        ]
        cid = host.edit("midi.add", {"trackId": track, "name": "PrevClip", "startBeat": 0.0, "lengthBeats": 4.0, "notes": base_notes})["clipId"]
        # Create a redo item so we also verify preview never wipes redo stack
        host.edit("track.rename", {"trackId": track, "name": "Prev2"})
        host.edit("edit.undo")

        scenarios = [
            ("transform", [{"property": "velocity", "op": "ge", "value": 80}], [
                {"property": "pitch", "op": "random", "value": -5, "value2": 12},
                {"property": "velocity", "op": "add", "value": 18},
                {"property": "position", "op": "random", "value": 15},
            ], 9876),
            ("copy", [{"property": "pitch", "op": "ge", "value": 62}], [
                {"property": "pitch", "op": "add", "value": 12},
                {"property": "position", "op": "add", "value": 1.25},
            ], 0),
            ("delete", [{"property": "velocity", "op": "lt", "value": 90}], [], 0),
            ("select", [{"property": "chance", "op": "lt", "value": 1.0}], [], 0),
        ]

        for mode, conds, acts, seed in scenarios:
            host.edit("midi.set_notes", {"clipId": cid, "notes": copy.deepcopy(base_notes)})
            host.edit("track.rename", {"trackId": track, "name": f"Tmp-{mode}"})
            host.edit("edit.undo")
            before_state = host.read()
            assert before_state["canRedo"] is True

            prev = host.read("midi.logical", {
                "targets": [{"clipId": cid}],
                "mode": mode,
                "conditions": conds,
                "actions": acts,
                "preview": True,
                "seed": seed,
            })
            mid_state = host.read()
            assert mid_state["revision"] == before_state["revision"], "preview must not advance revision"
            assert mid_state["canRedo"] is True and mid_state["undo"] == before_state["undo"], "preview must not touch undo/redo"
            assert get_clip(host, cid)["notes"] == before_state["tracks"][0]["clips"][0]["notes"]

            # Execute for real and verify note-for-note equality with preview!
            exec_fn = host.read if mode == "select" else host.edit
            applied = exec_fn("midi.logical", {
                "targets": [{"clipId": cid}],
                "mode": mode,
                "conditions": conds,
                "actions": acts,
                "preview": False,
                "seed": seed,
            })
            assert "notes" not in applied["clips"][0], "non-preview response omits notes array"
            assert applied["matchedCount"] == prev["matchedCount"]
            assert applied["changed"] == prev["changed"]
            assert applied["clamped"] == prev["clamped"]
            assert applied["clips"][0]["matched"] == prev["clips"][0]["matched"]

            actual_notes = get_clip(host, cid)["notes"]
            preview_notes = prev["clips"][0]["notes"]
            assert len(actual_notes) == len(preview_notes)
            for a, p_note in zip(actual_notes, preview_notes):
                for key in ("pitch", "startBeat", "lengthBeats", "velocity"):
                    assert a[key] == p_note[key], (mode, key, a, p_note)
                assert a.get("chance", 1.0) == p_note.get("chance", 1.0)
                assert bool(a.get("muted", False)) == bool(p_note.get("muted", False))

        return {"modesVerified": len(scenarios), "revisionAndRedoPreserved": True}


def test_presets(exe: Path) -> dict:
    shared_settings = ROOT / ".runtime" / f"logical-settings-{uuid.uuid4().hex[:8]}"
    shared_settings.mkdir(parents=True, exist_ok=True)

    fixture_notes = [
        make_note(30, 0.0, 0.5, 15),      # < C2 (36), ghost vel < 20, barBeat 1
        make_note(48, 0.0, 0.5, 85),      # chord lowest (with 52, 55; note 30 also at 0.0 so 30 is lowest!)
        make_note(52, 0.0, 0.5, 90),
        make_note(55, 0.0, 0.5, 118),     # chord highest at 0.0
        make_note(61, 0.25, 0.0625, 75),  # C#4 out of C major, beatPosition 0.25 in 0.5 grid, length < 1/32 (0.125)
        make_note(64, 0.5, 0.25, 65),     # on-grid 0.5
        make_note(67, 0.75, 0.5, 105),    # beatPosition 0.25 in 0.5 grid
        make_note(90, 4.0, 1.0, 95),      # > C6 (84), barBeat 1 of bar 2
    ]

    with native_host(exe, settings_dir=shared_settings) as host:
        catalog = host.read("logical.presets")
        factory = catalog["factory"]
        assert len(factory) >= 14, len(factory)
        assert catalog["user"] == []

        track = host.edit("track.add", {"name": "Presets", "kind": "instrument", "instrument": False})["trackId"]
        host.edit("project.key", {"root": 0, "mode": "major"})
        time_sigs = host.read()["timeSignatureMap"]
        cid = host.edit("midi.add", {"trackId": track, "name": "PresetClip", "startBeat": 0.0, "lengthBeats": 8.0, "notes": fixture_notes})["clipId"]

        # Verify EVERY factory preset against Python reference implementation!
        factory_names = []
        for preset in factory:
            fname = preset["name"]
            factory_names.append(fname)
            assert preset.get("description") and isinstance(preset["description"], str)
            host.edit("midi.set_notes", {"clipId": cid, "notes": copy.deepcopy(fixture_notes)})
            before_notes = get_clip(host, cid)["notes"]
            expected = ref_logical_clip(
                before_notes, 0.0, 8.0, 0, "major", time_sigs,
                preset["mode"], preset["conditions"], preset["actions"], seed=31415,
            )
            call_fn = host.read if preset["mode"] == "select" else host.edit
            res = call_fn("midi.logical", {"targets": [{"clipId": cid}], "presetName": fname, "seed": 31415})
            assert res["clips"][0]["matched"] == expected["matched"], (fname, res, expected)
            assert res["changed"] == expected["changed"], (fname, res, expected)
            assert res["clamped"] == expected["clamped"], (fname, res, expected)
            assert_notes_match_ref(get_clip(host, cid)["notes"], expected["notes"], fname)

        # Factory presets reject overwrite & delete
        for fname in (factory_names[0], factory_names[-1]):
            r_ow = host.client.request("logical.preset_save", {"name": fname, "preset": {"mode": "select", "conditions": [], "actions": []}})
            assert not r_ow["ok"] and "Factory preset" in r_ow["error"]
            r_del = host.client.request("logical.preset_delete", {"name": fname})
            assert not r_del["ok"] and "Factory preset" in r_del["error"]

        # Save, overwrite, delete user presets; verify revision is untouched
        rev0 = host.read()["revision"]
        p1 = host.read("logical.preset_save", {
            "name": "我的反拍抽稀",
            "preset": {
                "mode": "delete",
                "conditions": [{"property": "index", "op": "every", "value": 2, "value2": 1}],
                "actions": [],
                "description": "每隔一个音符删除",
            },
        })
        assert p1["name"] == "我的反拍抽稀"
        assert host.read()["revision"] == rev0

        # Overwrite same name with updated mode/actions
        p1_updated = host.read("logical.preset_save", {
            "name": "我的反拍抽稀",
            "preset": {
                "mode": "transform",
                "conditions": [{"property": "index", "op": "every", "value": 2, "value2": 1}],
                "actions": [{"property": "velocity", "op": "multiply", "value": 60}],
                "description": "每隔一个音符衰减到 60%",
            },
        })
        assert p1_updated["mode"] == "transform"
        users = host.read("logical.presets")["user"]
        assert len(users) == 1 and users[0]["mode"] == "transform"

        host.read("logical.preset_save", {
            "name": "临时预设",
            "preset": {"mode": "select", "conditions": [{"property": "pitch", "op": "eq", "value": 60}], "actions": []},
        })
        assert len(host.read("logical.presets")["user"]) == 2
        del_res = host.read("logical.preset_delete", {"name": "临时预设"})
        assert del_res["deleted"] is True
        assert [u["name"] for u in host.read("logical.presets")["user"]] == ["我的反拍抽稀"]

        # Switch to a brand-new project -> cross-project user preset remains!
        host.edit("project.new")
        assert [u["name"] for u in host.read("logical.presets")["user"]] == ["我的反拍抽稀"]

    # Restart a brand-new native host process pointing at the same settings_dir -> user preset persists on disk!
    with native_host(exe, settings_dir=shared_settings) as host2:
        reloaded = host2.read("logical.presets")
        assert len(reloaded["factory"]) == len(factory_names)
        assert len(reloaded["user"]) == 1
        assert reloaded["user"][0]["name"] == "我的反拍抽稀"
        assert reloaded["user"][0]["actions"] == [{"property": "velocity", "op": "multiply", "value": 60.0}]

    return {"factoryCount": len(factory_names), "factoryNames": factory_names, "persistedAcrossRestart": True}


def test_live_playback(exe: Path) -> dict:
    with RealtimeLock(lane="logical-editor"):
        with native_host(exe, inputs=True, audio_config={"loopback": True}) as host:
            track = host.edit("track.add", {"name": "Live", "kind": "instrument"})["trackId"]
            notes = [make_note(48 + (i % 12), i * 0.25, 0.2, 85) for i in range(64)]
            cid = host.edit("midi.add", {"trackId": track, "name": "LiveClip", "startBeat": 0.0, "lengthBeats": 16.0, "notes": notes})["clipId"]
            host.edit("transport.loop", {"enabled": True, "startBeat": 0.0, "endBeat": 16.0})
            host.edit("transport.play")
            before = wait_until(
                lambda: host.metrics() if "callbackOverruns" in host.metrics() and host.metrics().get("frames", 0) > 4800 else None,
                "Playback audio metrics did not start",
            )
            for step in range(8):
                host.edit("midi.logical", {
                    "targets": [{"clipId": cid}],
                    "mode": "transform",
                    "conditions": [{"property": "index", "op": "every", "value": 2, "value2": step % 2}],
                    "actions": [
                        {"property": "velocity", "op": "random", "value": 6},
                        {"property": "pitch", "op": "add", "value": 1 if step % 2 == 0 else -1},
                    ],
                    "seed": 100 + step,
                })
                assert host.read()["playing"] is True
            wait_until(lambda: host.metrics().get("frames", 0) > before["frames"] + 12000, "Playback frames did not advance")
            after = host.metrics()
            still_playing = host.read()["playing"]
            host.edit("transport.stop")
            overruns = after["callbackOverruns"] - before["callbackOverruns"]
            assert still_playing is True
            assert overruns == 0, (before, after)
            return {
                "liveTransforms": 8,
                "keptPlaying": still_playing,
                "callbackOverruns": overruns,
                "framesAdvanced": after["frames"] - before["frames"],
            }


def test_scale_20k(exe: Path) -> dict:
    with RealtimeLock(lane="logical-editor"):
        with native_host(exe) as host:
            track = host.edit("track.add", {"name": "Scale20k", "kind": "instrument", "instrument": False})["trackId"]
            # Build two 10,000-note clips and merge them into a single 20,000-note clip!
            batch1 = [make_note(36 + (i % 60), i * 0.0625, 0.05, 40 + (i % 80)) for i in range(10000)]
            batch2 = [make_note(36 + ((i + 7) % 60), i * 0.0625, 0.05, 40 + ((i + 13) % 80)) for i in range(10000)]
            c_a = host.edit("midi.add", {"trackId": track, "name": "PartA", "startBeat": 0.0, "lengthBeats": 625.0, "notes": batch1})["clipId"]
            c_b = host.edit("midi.add", {"trackId": track, "name": "PartB", "startBeat": 625.0, "lengthBeats": 625.0, "notes": batch2})["clipId"]
            merged_id = host.edit("clip.merge", {"clipIds": [c_a, c_b], "name": "20kClip"})["clipId"]
            assert len(get_clip(host, merged_id)["notes"]) == 20000

            rule_conds = [
                {"property": "velocity", "op": "ge", "value": 60},
                {"property": "pitchClass", "op": "in", "values": [0, 2, 4, 5, 7, 9, 11]},
            ]
            rule_acts = [
                {"property": "velocity", "op": "compress", "value": 90, "value2": 0.75},
                {"property": "pitch", "op": "add", "value": 2},
                {"property": "length", "op": "multiply", "value": 110},
            ]

            # Warm socket once with a trivial read, then time 20,000-note preview (< 200 ms) and transform (< 500 ms)!
            host.read("logical.presets")

            t0 = time.perf_counter()
            prev_resp = host.read("midi.logical", {
                "targets": [{"clipId": merged_id}],
                "mode": "transform",
                "conditions": rule_conds,
                "actions": rule_acts,
                "preview": True,
            })
            preview_ms = (time.perf_counter() - t0) * 1000.0
            assert len(prev_resp["clips"][0]["notes"]) == 20000
            assert prev_resp["matchedCount"] > 5000

            rev_now = host.read()["revision"]
            t1 = time.perf_counter()
            tx_raw = host.client.request("midi.logical", {
                "targets": [{"clipId": merged_id}],
                "mode": "transform",
                "conditions": rule_conds,
                "actions": rule_acts,
                "preview": False,
            }, expected_revision=rev_now)
            transform_ms = (time.perf_counter() - t1) * 1000.0
            assert tx_raw["ok"], tx_raw
            tx_resp = tx_raw["result"]
            assert tx_resp["matchedCount"] == prev_resp["matchedCount"]
            assert tx_resp["changed"] == prev_resp["changed"]

            assert preview_ms <= 200.0, f"20k preview took {preview_ms:.2f} ms (> 200 ms)"
            assert transform_ms <= 500.0, f"20k transform took {transform_ms:.2f} ms (> 500 ms)"

            # Verify single-step undo on the 20,000-note clip
            host.edit("edit.undo")
            assert get_clip(host, merged_id)["notes"][0]["pitch"] == 36

            return {
                "noteCount": 20000,
                "matchedCount": tx_resp["matchedCount"],
                "changed": tx_resp["changed"],
                "previewMs": round(preview_ms, 3),
                "transformMs": round(transform_ms, 3),
                "previewLimitMs": 200,
                "transformLimitMs": 500,
            }


def test_mcp_e2e(exe: Path) -> dict:
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client

    with native_host(exe) as host:
        track = host.edit("track.add", {"name": "MCP", "kind": "instrument", "instrument": False})["trackId"]
        cid = host.edit("midi.add", {
            "trackId": track,
            "name": "MCPClip",
            "startBeat": 0.0,
            "lengthBeats": 4.0,
            "notes": [
                make_note(60, 0.0, 0.5, 15),
                make_note(64, 0.5, 0.5, 85),
                make_note(67, 1.0, 0.5, 105),
            ],
        })["clipId"]

        async def run_session():
            env = dict(os.environ, AI_FOR_MUSIC_ENDPOINT=str(host.workspace / ".runtime/session.json"))
            params = StdioServerParameters(command=sys.executable, args=[str(ROOT / "ai/mcp_server.py")], env=env)
            async with stdio_client(params) as (read, write):
                async with ClientSession(read, write) as client:
                    await client.initialize()
                    tools = {t.name for t in (await client.list_tools()).tools}
                    for req_tool in ("midi_logical", "midi_logical_presets", "midi_logical_preset_save", "midi_logical_preset_delete"):
                        assert req_tool in tools, req_tool

                    # 1. List presets
                    r_presets = await client.call_tool("midi_logical_presets", {})
                    assert not r_presets.isError
                    presets_data = json.loads(r_presets.content[0].text)
                    assert len(presets_data["factory"]) >= 14

                    # 2. Save user preset
                    r_save = await client.call_tool("midi_logical_preset_save", {
                        "name": "MCP 高八度复制",
                        "preset": {
                            "mode": "copy",
                            "conditions": [{"property": "velocity", "op": "ge", "value": 80}],
                            "actions": [{"property": "pitch", "op": "add", "value": 12}],
                            "description": "MCP E2E test preset",
                        },
                    })
                    assert not r_save.isError

                    # 3. Preview via presetName (does not mutate)
                    rev0 = host.read()["revision"]
                    r_prev = await client.call_tool("midi_logical", {
                        "targets": [{"clipId": cid}],
                        "presetName": "MCP 高八度复制",
                        "preview": True,
                    })
                    assert not r_prev.isError
                    prev_payload = json.loads(r_prev.content[0].text)
                    assert prev_payload["matchedCount"] == 2 and len(prev_payload["clips"][0]["notes"]) == 5
                    assert host.read()["revision"] == rev0

                    # 4. Execute via presetName + undo/redo
                    r_exec = await client.call_tool("midi_logical", {
                        "targets": [{"clipId": cid}],
                        "presetName": "MCP 高八度复制",
                    })
                    assert not r_exec.isError
                    assert len(get_clip(host, cid)["notes"]) == 5
                    host.edit("edit.undo")
                    assert len(get_clip(host, cid)["notes"]) == 3

                    # 5. Execute factory preset ("删除弱力度幽灵音")
                    r_fac = await client.call_tool("midi_logical", {
                        "targets": [{"clip_id": cid}],
                        "preset_name": "删除弱力度幽灵音",
                    })
                    assert not r_fac.isError
                    assert [n["pitch"] for n in get_clip(host, cid)["notes"]] == [64, 67]

                    # 6. Delete user preset
                    r_del = await client.call_tool("midi_logical_preset_delete", {"name": "MCP 高八度复制"})
                    assert not r_del.isError
                    assert json.loads(r_del.content[0].text)["deleted"] is True

                    # 7. Invalid MCP calls must return isError=True without mutating project
                    snap = get_clip(host, cid)["notes"]
                    rev_stable = host.read()["revision"]
                    invalid_calls = [
                        ("midi_logical", {"targets": [{"clipId": cid}], "presetName": "删除弱力度幽灵音", "conditions": []}),
                        ("midi_logical", {"targets": [{"clipId": cid}], "mode": "delete", "conditions": [{"property": "velocity", "op": "in", "values": [80]}]}),
                        ("midi_logical", {"targets": [{"clipId": cid}], "mode": "select", "conditions": [{"property": "inScale", "op": "eq", "value": True}]}),
                        ("midi_logical_preset_delete", {"name": "删除弱力度幽灵音"}),
                        ("midi_logical_preset_save", {"name": "删除弱力度幽灵音", "preset": {"mode": "select", "conditions": [], "actions": []}}),
                    ]
                    for tname, targs in invalid_calls:
                        bad = await client.call_tool(tname, targs)
                        assert bad.isError, (tname, targs, bad)
                    assert host.read()["revision"] == rev_stable
                    assert get_clip(host, cid)["notes"] == snap

        asyncio.run(run_session())
        return {"toolsVerified": 4, "presetNamePath": True, "invalidRejected": 5}


CASES = {
    "conditions": test_conditions,
    "actions": test_actions,
    "modes": test_modes_and_clips,
    "metadata": test_metadata,
    "preview": test_preview,
    "presets": test_presets,
    "live_playback": test_live_playback,
    "scale_20k": test_scale_20k,
    "mcp": test_mcp_e2e,
}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", default=",".join(CASES))
    parser.add_argument("--report", type=Path, default=DEFAULT_REPORT)
    args = parser.parse_args()

    digest = hashlib.sha256(args.exe.read_bytes()).hexdigest()
    selected = [name.strip() for name in args.only.split(",") if name.strip()]
    report = {
        "passed": False,
        "executable": str(args.exe),
        "executableSha256": digest,
        "selectedCases": selected,
        "cases": {},
    }
    args.report.parent.mkdir(parents=True, exist_ok=True)

    for name in selected:
        print(f"START {name}", flush=True)
        started = time.monotonic()
        try:
            metrics = CASES[name](args.exe)
            case = {"passed": True, "seconds": round(time.monotonic() - started, 3), "metrics": metrics}
        except Exception:
            case = {"passed": False, "seconds": round(time.monotonic() - started, 3), "error": traceback.format_exc()}
        report["cases"][name] = case
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(f"DONE {name} {json.dumps(case, ensure_ascii=False)}", flush=True)

    report["passed"] = set(selected) == set(CASES) and all(c["passed"] for c in report["cases"].values())
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return 0 if all(c["passed"] for c in report["cases"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
