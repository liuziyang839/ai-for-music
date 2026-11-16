"""End-to-end acceptance suite for P2 Cross-Track Multi-Channel Patterns (pattern.*)."""
from __future__ import annotations

import argparse
import asyncio
from contextlib import contextmanager
import copy
import hashlib
import json
import os
from pathlib import Path
import shutil
import site
import struct
import subprocess
import sys
import time
import traceback
import xml.etree.ElementTree as ET
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "ai"))
if (ROOT / ".tools" / "python").is_dir():
    site.addsitedir(str(ROOT / ".tools" / "python"))

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

from integration import wait_for_job
from realtime_lock import realtime_suite
from test_drums import continuity, finish_capture, peak_at
from test_pdc import capture_blocks, metrics as device_metrics
from test_scenes import advance, pulse_file
from test_v3 import native_host as _raw_native_host, pcm, rms, stable


@contextmanager
def managed_host(exe: Path, **kwargs):
    workspace_path: Path | None = None
    try:
        with _raw_native_host(exe, **kwargs) as h:
            workspace_path = h.workspace
            yield h
    finally:
        if workspace_path is not None and workspace_path.exists():
            shutil.rmtree(workspace_path, ignore_errors=True)


def clip_on(h, track_id: str, clip_id: str) -> dict:
    return next(c for c in h.track(track_id)["clips"] if c["id"] == clip_id)


def clips_for_instance(h, instance_id: str) -> dict[str, dict]:
    found: dict[str, dict] = {}
    state = h.read()
    for t in state["tracks"]:
        for c in t["clips"]:
            if c.get("patternInstanceId") == instance_id:
                found[t["id"]] = c
    return found


def scene_cells_for_instance(h, scene_id: str, instance_id: str) -> dict[str, dict]:
    rows = h.read("scene.get")["scenes"]
    row = next(r for r in rows if r["id"] == scene_id)
    return {
        cell["trackId"]: cell["clip"]
        for cell in row["cells"]
        if cell["clip"].get("patternInstanceId") == instance_id
    }


def note_tuples(notes: list[dict]) -> list[tuple]:
    return sorted(
        (
            n["pitch"],
            round(float(n["startBeat"]), 6),
            round(float(n["lengthBeats"]), 6),
            n["velocity"],
            round(float(n.get("chance", 1.0)), 6),
            int(n.get("velocityRange", 0)),
            bool(n.get("muted", False)),
        )
        for n in notes
    )


def read_float_wav(path: str | Path) -> tuple[int, list[list[float]]]:
    data = Path(path).read_bytes()
    assert data[:4] == b"RIFF" and data[8:12] == b"WAVE", f"Invalid WAV header: {path}"
    fmt = None
    tag = None
    samples = None
    offset = 12
    while offset + 8 <= len(data):
        chunk, size = struct.unpack_from("<4sI", data, offset)
        payload = data[offset + 8 : offset + 8 + size]
        if chunk == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", payload)
            tag = struct.unpack_from("<I", payload, 24)[0] if fmt[0] == 0xFFFE else fmt[0]
            if tag == 1:
                return pcm(path)
            assert tag == 3 and fmt[5] == 32, f"Expected 32-bit float WAV, got fmt={fmt}, tag={tag}"
        elif chunk == b"data" and tag == 3:
            samples = [s[0] for s in struct.iter_unpack("<f", payload)]
        offset += 8 + size + (size % 2)
    assert fmt is not None and samples is not None
    num_channels = fmt[1]
    sample_rate = fmt[2]
    return sample_rate, [samples[ch::num_channels] for ch in range(num_channels)]


def max_abs_delta(ch_a: list[list[float]], ch_b: list[list[float]]) -> float:
    assert len(ch_a) == len(ch_b), (len(ch_a), len(ch_b))
    peak_diff = 0.0
    for a, b in zip(ch_a, ch_b):
        assert len(a) == len(b), (len(a), len(b))
        for va, vb in zip(a, b):
            d = abs(va - vb)
            if d > peak_diff:
                peak_diff = d
    return peak_diff


def assert_rejected(h, method: str, params: dict, expected_substring: str) -> str:
    before = h.read()
    resp = h.client.request(method, params, expected_revision=before["revision"])
    after = h.read()
    assert not resp["ok"], f"Expected {method} to fail, got: {resp}"
    assert expected_substring.lower() in resp["error"].lower(), (expected_substring, resp["error"])
    for key in ("revision", "tracks", "scenes", "patterns", "drumPatterns", "undo", "redo"):
        if key in before or key in after:
            assert stable(before.get(key)) == stable(after.get(key)), f"State mutated on {key} after failed {method}"
    return resp["error"]


def setup_three_instrument_tracks(h, *, deterministic_audio: bool = False) -> tuple[str, str, str]:
    bass = h.edit("track.add", {"name": "Synth Bass", "kind": "instrument", "color": "#3b82f6"})["trackId"]
    keys = h.edit("track.add", {"name": "Electric Keys", "kind": "instrument", "color": "#10b981"})["trackId"]
    if deterministic_audio:
        # 4OSC randomizes oscillator start phase via juce::Random on each render;
        # use chromatic afm_sampler + drum_rack for bit-exact sample-identity comparisons.
        bass_wav = pulse_file(h.workspace / "bass_tone.wav", 0.55, seconds=0.8, onset=0.0, duration=0.75, frequency=110)
        keys_wav = pulse_file(h.workspace / "keys_tone.wav", 0.45, seconds=1.2, onset=0.0, duration=1.15, frequency=440)
        h.edit("sampler.load", {"trackId": bass, "path": str(bass_wav), "mode": "classic"})
        h.edit("sampler.load", {"trackId": keys, "path": str(keys_wav), "mode": "classic"})
    drums = h.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "Kit Drums"})["trackId"]
    kick_wav = pulse_file(h.workspace / "kick.wav", 0.6, seconds=0.18, onset=0.0, duration=0.15, frequency=110)
    snare_wav = pulse_file(h.workspace / "snare.wav", 0.5, seconds=0.14, onset=0.0, duration=0.12, frequency=330)
    hat_wav = pulse_file(h.workspace / "hat.wav", 0.4, seconds=0.08, onset=0.0, duration=0.06, frequency=1200)
    h.edit("drum.pad_set", {"trackId": drums, "note": 36, "path": str(kick_wav)})
    h.edit("drum.pad_set", {"trackId": drums, "note": 38, "path": str(snare_wav)})
    h.edit("drum.pad_set", {"trackId": drums, "note": 42, "path": str(hat_wav)})
    return bass, keys, drums


def gate_placement_and_sync(exe: Path) -> dict:
    with managed_host(exe) as h:
        assert h.read().get("patterns") == []
        assert h.read("pattern.get") == []
        bass, keys, drums = setup_three_instrument_tracks(h)

        default_pat = h.edit("pattern.save", {})
        assert default_pat["lengthBeats"] == 16.0
        assert default_pat["name"] == "Pattern 1"
        assert default_pat["instanceCount"] == 0
        pat_id = default_pat["id"]

        bass_notes = [
            {"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.75, "velocity": 108},
            {"pitch": 36, "startBeat": 1.5, "lengthBeats": 0.5, "velocity": 98},
            {"pitch": 43, "startBeat": 2.0, "lengthBeats": 1.0, "velocity": 104},
        ]
        keys_notes = [
            {"pitch": 60, "startBeat": 0.0, "lengthBeats": 2.0, "velocity": 88},
            {"pitch": 64, "startBeat": 0.0, "lengthBeats": 2.0, "velocity": 84},
            {"pitch": 67, "startBeat": 0.0, "lengthBeats": 2.0, "velocity": 86},
        ]
        drum_notes = [
            {"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.25, "velocity": 115},
            {"pitch": 42, "startBeat": 0.5, "lengthBeats": 0.2, "velocity": 82},
            {"pitch": 38, "startBeat": 1.0, "lengthBeats": 0.25, "velocity": 110},
            {"pitch": 42, "startBeat": 1.5, "lengthBeats": 0.2, "velocity": 80},
            {"pitch": 36, "startBeat": 2.0, "lengthBeats": 0.25, "velocity": 112},
            {"pitch": 38, "startBeat": 3.0, "lengthBeats": 0.25, "velocity": 112},
        ]

        saved = h.edit("pattern.save", {
            "patternId": pat_id,
            "name": "Main Groove",
            "color": "#4a90e2",
            "lengthBeats": 4.0,
            "lanes": [
                {"trackId": bass, "notes": bass_notes},
                {"trackId": keys, "notes": keys_notes},
                {"trackId": drums, "notes": drum_notes},
            ],
        })
        assert saved["lengthBeats"] == 4.0
        assert [l["trackId"] for l in saved["lanes"]] == [bass, keys, drums]

        p1 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 0.0})
        p2 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 8.0})
        scene_id = h.edit("scene.save", {"name": "Hook Row"})["sceneId"]
        p3 = h.edit("pattern.place", {"patternId": pat_id, "sceneId": scene_id})

        inst1, inst2, inst3 = p1["instanceId"], p2["instanceId"], p3["instanceId"]
        assert len({inst1, inst2, inst3}) == 3
        summary = h.read()["patterns"]
        assert len(summary) == 1 and summary[0]["instanceCount"] == 3
        assert summary[0]["lanes"] == [
            {"trackId": bass, "noteCount": 3},
            {"trackId": keys, "noteCount": 3},
            {"trackId": drums, "noteCount": 6},
        ]

        c1 = clips_for_instance(h, inst1)
        c2 = clips_for_instance(h, inst2)
        c3 = scene_cells_for_instance(h, scene_id, inst3)
        assert set(c1) == set(c2) == set(c3) == {bass, keys, drums}
        for group in (c1, c2, c3):
            for tid, clip in group.items():
                assert clip["patternId"] == pat_id
                assert "drumPatternId" not in clip

        sync_base = h.read("session.sync", {"baseRevision": -1})["state"]["syncRevision"]

        updated_keys = [
            {"pitch": 62, "startBeat": 0.0, "lengthBeats": 1.5, "velocity": 96, "chance": 0.75, "velocityRange": -10},
            {"pitch": 65, "startBeat": 1.5, "lengthBeats": 1.5, "velocity": 92},
            {"pitch": 69, "startBeat": 3.0, "lengthBeats": 1.0, "velocity": 100},
            {"pitch": 72, "startBeat": 3.5, "lengthBeats": 0.5, "velocity": 90},
        ]
        h.edit("midi.set_notes", {"clipId": c1[keys]["id"], "notes": updated_keys})

        patch = h.read("session.sync", {"baseRevision": sync_base})
        assert patch["kind"] == "patch", patch
        assert patch["state"]["fields"]["patterns"][0]["lanes"][1] == {"trackId": keys, "noteCount": 4}, patch

        for clip in (
            clips_for_instance(h, inst1)[keys],
            clips_for_instance(h, inst2)[keys],
            scene_cells_for_instance(h, scene_id, inst3)[keys],
        ):
            assert note_tuples(clip["notes"]) == note_tuples(updated_keys)
        detail = h.read("pattern.get", {"patternId": pat_id})
        lane_map = {l["trackId"]: l["notes"] for l in detail["lanes"]}
        assert note_tuples(lane_map[keys]) == note_tuples(updated_keys)

        # Single undo restores all 3 placements + pattern definition.
        h.edit("edit.undo")
        for clip in (
            clips_for_instance(h, inst1)[keys],
            clips_for_instance(h, inst2)[keys],
            scene_cells_for_instance(h, scene_id, inst3)[keys],
        ):
            assert note_tuples(clip["notes"]) == note_tuples(keys_notes)
        assert h.read()["patterns"][0]["lanes"][1]["noteCount"] == 3

        # Single redo reapplies across all 3 placements + pattern definition.
        h.edit("edit.redo")
        for clip in (
            clips_for_instance(h, inst1)[keys],
            clips_for_instance(h, inst2)[keys],
            scene_cells_for_instance(h, scene_id, inst3)[keys],
        ):
            assert note_tuples(clip["notes"]) == note_tuples(updated_keys)

        # Verify step/tool edits on a scene cell also propagate to timeline placements.
        h.edit("midi.step_set", {
            "clipId": scene_cells_for_instance(h, scene_id, inst3)[drums]["id"],
            "pitch": 42, "startBeat": 2.5, "enabled": True, "lengthBeats": 0.2, "velocity": 95,
        })
        assert len(clips_for_instance(h, inst1)[drums]["notes"]) == 7
        assert len(clips_for_instance(h, inst2)[drums]["notes"]) == 7
        h.edit("edit.undo")
        assert len(clips_for_instance(h, inst1)[drums]["notes"]) == 6

        return {
            "lanes": 3,
            "placements": 3,
            "incrementalSyncMode": patch["kind"],
            "singleUndoRedoVerified": True,
        }


def gate_group_operations(exe: Path) -> dict:
    with managed_host(exe) as h:
        bass, keys, drums = setup_three_instrument_tracks(h)
        pat = h.edit("pattern.save", {
            "name": "Group Test",
            "lengthBeats": 4.0,
            "lanes": [
                {"trackId": bass, "notes": [
                    {"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.5, "velocity": 100},
                    {"pitch": 38, "startBeat": 1.0, "lengthBeats": 1.0, "velocity": 100},
                    {"pitch": 40, "startBeat": 3.5, "lengthBeats": 0.5, "velocity": 100},
                ]},
                {"trackId": keys, "notes": [{"pitch": 60, "startBeat": 0.5, "lengthBeats": 2.0, "velocity": 90}]},
                {"trackId": drums, "notes": [{"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.25, "velocity": 110}]},
            ],
        })
        pat_id = pat["id"]
        inst1 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 0.0})["instanceId"]
        inst2 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 8.0})["instanceId"]
        scene_id = h.edit("scene.save", {"name": "Scene 1"})["sceneId"]
        inst_scene = h.edit("pattern.place", {"patternId": pat_id, "sceneId": scene_id})["instanceId"]

        # Move whole instance
        moved = h.edit("pattern.move_instance", {"instanceId": inst2, "startBeat": 12.0})
        assert moved["startBeat"] == 12.0 and moved["lengthBeats"] == 4.0
        for c in clips_for_instance(h, inst2).values():
            assert (c["startBeat"], c["lengthBeats"], c["offsetBeats"]) == (12.0, 4.0, 0.0)

        # Duplicate whole instance
        duped = h.edit("pattern.duplicate_instance", {"instanceId": inst2, "startBeat": 20.0})
        inst3 = duped["instanceId"]
        assert inst3 not in (inst1, inst2)
        for c in clips_for_instance(h, inst3).values():
            assert (c["startBeat"], c["lengthBeats"], c["offsetBeats"]) == (20.0, 4.0, 0.0)
        assert h.read()["patterns"][0]["instanceCount"] == 4

        # Trim left + right edges on inst2
        trimmed = h.edit("pattern.trim_instance", {"instanceId": inst2, "startBeat": 12.5, "endBeat": 15.5})
        assert (trimmed["startBeat"], trimmed["endBeat"], trimmed["lengthBeats"], trimmed["offsetBeats"]) == (12.5, 15.5, 3.0, 0.5)
        for c in clips_for_instance(h, inst2).values():
            assert (c["startBeat"], c["lengthBeats"], c["offsetBeats"]) == (12.5, 3.0, 0.5)
        # Bass clip in trimmed [0.5, 3.5] window only exposes the middle note (at pattern beat 1.0 -> clip-relative 0.5)
        assert note_tuples(clips_for_instance(h, inst2)[bass]["notes"]) == [
            (38, 0.5, 1.0, 100, 1.0, 0, False),
        ]

        # Editing notes on a trimmed placement preserves notes outside [0.5, 3.5] in the Pattern!
        h.edit("midi.set_notes", {
            "clipId": clips_for_instance(h, inst2)[bass]["id"],
            "notes": [{"pitch": 41, "startBeat": 0.5, "lengthBeats": 1.0, "velocity": 105}],
        })
        actual_inst1_notes = note_tuples(clips_for_instance(h, inst1)[bass]["notes"])
        expected_inst1_notes = sorted([
            (36, 0.0, 0.5, 100, 1.0, 0, False),
            (41, 1.0, 1.0, 105, 1.0, 0, False),
            (40, 3.5, 0.5, 100, 1.0, 0, False),
        ])
        assert actual_inst1_notes == expected_inst1_notes, f"{actual_inst1_notes} != {expected_inst1_notes}"

        # Changing pattern lengthBeats resizes untrimmed instances while keeping trimmed inst2 trimmed!
        h.edit("pattern.save", {"patternId": pat_id, "lengthBeats": 6.0})
        assert clips_for_instance(h, inst1)[bass]["lengthBeats"] == 6.0
        assert clips_for_instance(h, inst3)[bass]["lengthBeats"] == 6.0
        assert scene_cells_for_instance(h, scene_id, inst_scene)[bass]["lengthBeats"] == 6.0
        assert (
            clips_for_instance(h, inst2)[bass]["startBeat"],
            clips_for_instance(h, inst2)[bass]["lengthBeats"],
            clips_for_instance(h, inst2)[bass]["offsetBeats"],
        ) == (12.5, 3.0, 0.5)
        h.edit("edit.undo")

        # Ordinary clip.move on a single member moves the entire group synchronously.
        single_bass_clip = clips_for_instance(h, inst3)[bass]["id"]
        h.edit("clip.move", {"clipId": single_bass_clip, "startBeat": 24.0})
        for c in clips_for_instance(h, inst3).values():
            assert (c["startBeat"], c["lengthBeats"]) == (24.0, 4.0)
        assert_rejected(h, "clip.move", {"clipId": single_bass_clip, "startBeat": 24.0, "trackId": keys}, "assigned lane tracks")

        # Ordinary clip.resize on a single member trims the entire group synchronously.
        h.edit("clip.resize", {"clipId": single_bass_clip, "startBeat": 24.25, "lengthBeats": 3.5})
        for c in clips_for_instance(h, inst3).values():
            assert (c["startBeat"], c["lengthBeats"], c["offsetBeats"]) == (24.25, 3.5, 0.25)

        # clip.split and clip.merge are rejected without changing revision.
        assert_rejected(h, "clip.split", {"clipId": single_bass_clip, "beat": 25.0}, "Detach the pattern instance")
        assert_rejected(h, "clip.merge", {"clipIds": [clips_for_instance(h, inst1)[bass]["id"], single_bass_clip]}, "Detach the pattern instance")

        # Ordinary clip.delete on one member deletes the whole group; undo restores; pattern.remove_instance deletes.
        h.edit("clip.delete", {"clipIds": [single_bass_clip]})
        assert clips_for_instance(h, inst3) == {}
        assert h.read()["patterns"][0]["instanceCount"] == 3
        h.edit("edit.undo")
        assert len(clips_for_instance(h, inst3)) == 3
        removed = h.edit("pattern.remove_instance", {"instanceId": inst3})
        assert removed["removedClips"] == 3
        assert clips_for_instance(h, inst3) == {}

        return {
            "groupMoveSync": True,
            "groupDuplicateSync": True,
            "trimPreservesOffsetAndResize": True,
            "clipSplitRejectedAtomically": True,
            "groupDeleteSync": True,
        }


def gate_lane_changes_and_track_delete(exe: Path) -> dict:
    with managed_host(exe) as h:
        bass, keys, drums = setup_three_instrument_tracks(h)
        lead = h.edit("track.add", {"name": "Lead Synth", "kind": "instrument"})["trackId"]
        pat_id = h.edit("pattern.save", {
            "name": "Expandable",
            "lengthBeats": 4.0,
            "lanes": [
                {"trackId": bass, "notes": [{"pitch": 36, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 100}]},
                {"trackId": keys, "notes": [{"pitch": 60, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 90}]},
                {"trackId": drums, "notes": [{"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.25, "velocity": 110}]},
            ],
        })["id"]
        inst1 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 0.0})["instanceId"]
        inst2 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 8.0})["instanceId"]
        h.edit("pattern.trim_instance", {"instanceId": inst2, "startBeat": 8.5, "endBeat": 11.5})
        scene_id = h.edit("scene.save", {"name": "Row A"})["sceneId"]
        inst_scene = h.edit("pattern.place", {"patternId": pat_id, "sceneId": scene_id})["instanceId"]

        # Timeline conflict on lead at [9, 10] rejects lane_set atomically.
        blocker = h.edit("midi.add", {"trackId": lead, "name": "Blocker", "startBeat": 9.0, "lengthBeats": 1.0, "notes": []})["clipId"]
        assert_rejected(h, "pattern.lane_set", {
            "patternId": pat_id, "trackId": lead,
            "notes": [{"pitch": 72, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 100}],
        }, "overlap")
        h.edit("clip.delete", {"clipIds": [blocker]})

        # Occupied scene cell on lead also rejects lane_set atomically.
        h.edit("scene.cell_set", {"sceneId": scene_id, "trackId": lead, "lengthBeats": 4.0})
        assert_rejected(h, "pattern.lane_set", {
            "patternId": pat_id, "trackId": lead,
            "notes": [{"pitch": 72, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 100}],
        }, "occupied")
        h.edit("scene.cell_set", {"sceneId": scene_id, "trackId": lead, "clipId": None})

        # Now lane_set succeeds and populates all 3 placements (including trimmed window on inst2!).
        lead_notes = [
            {"pitch": 72, "startBeat": 0.0, "lengthBeats": 0.5, "velocity": 95},
            {"pitch": 76, "startBeat": 1.0, "lengthBeats": 1.0, "velocity": 100},
        ]
        h.edit("pattern.lane_set", {"patternId": pat_id, "trackId": lead, "notes": lead_notes})
        assert len(clips_for_instance(h, inst1)) == 4
        assert (
            clips_for_instance(h, inst2)[lead]["startBeat"],
            clips_for_instance(h, inst2)[lead]["lengthBeats"],
            clips_for_instance(h, inst2)[lead]["offsetBeats"],
        ) == (8.5, 3.0, 0.5)
        assert len(scene_cells_for_instance(h, scene_id, inst_scene)) == 4

        # pattern.lane_remove removes lead's clips from all 3 placements; undo restores.
        h.edit("pattern.lane_remove", {"patternId": pat_id, "trackId": lead})
        assert lead not in clips_for_instance(h, inst1)
        assert lead not in clips_for_instance(h, inst2)
        assert lead not in scene_cells_for_instance(h, scene_id, inst_scene)
        h.edit("edit.undo")
        assert lead in clips_for_instance(h, inst1)
        assert lead in scene_cells_for_instance(h, scene_id, inst_scene)

        # Deleting a track deletes its lane and clips in one transaction; one undo restores everything!
        snapshot_before_delete = stable(h.read())
        detail_before_delete = stable(h.read("pattern.get", {"patternId": pat_id}))
        h.edit("track.delete", {"trackId": lead})
        assert [l["trackId"] for l in h.read("pattern.get", {"patternId": pat_id})["lanes"]] == [bass, keys, drums]
        assert all(t["id"] != lead for t in h.read()["tracks"])

        h.edit("edit.undo")
        assert stable(h.read("pattern.get", {"patternId": pat_id})) == detail_before_delete
        assert stable(h.read()["tracks"]) == snapshot_before_delete["tracks"]
        assert stable(h.read()["scenes"]) == snapshot_before_delete["scenes"]

        return {
            "addedLanePopulatesTimelineAndScene": True,
            "conflictRejectedAtomically": True,
            "trackDeleteAndSingleUndoRestored": True,
        }


def gate_make_unique_detach_and_remove(exe: Path) -> dict:
    with managed_host(exe) as h:
        bass, keys, drums = setup_three_instrument_tracks(h)
        orig_notes = [{"pitch": 48, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 100}]
        pat_id = h.edit("pattern.save", {
            "name": "Verse",
            "lengthBeats": 4.0,
            "lanes": [
                {"trackId": bass, "notes": orig_notes},
                {"trackId": keys, "notes": [{"pitch": 60, "startBeat": 0.0, "lengthBeats": 2.0, "velocity": 85}]},
            ],
        })["id"]
        inst1 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 0.0})["instanceId"]
        inst2 = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 8.0})["instanceId"]

        # make_unique clones pattern for inst2 only.
        uniq = h.edit("pattern.make_unique", {"instanceId": inst2, "name": "Verse Fill"})
        uniq_pat_id = uniq["patternId"]
        assert uniq_pat_id != pat_id
        patterns_by_id = {p["id"]: p for p in h.read()["patterns"]}
        assert patterns_by_id[pat_id]["instanceCount"] == 1
        assert patterns_by_id[uniq_pat_id]["instanceCount"] == 1

        fill_notes = [
            {"pitch": 48, "startBeat": 0.0, "lengthBeats": 0.5, "velocity": 110},
            {"pitch": 55, "startBeat": 2.0, "lengthBeats": 1.0, "velocity": 115},
        ]
        h.edit("midi.set_notes", {"clipId": clips_for_instance(h, inst2)[bass]["id"], "notes": fill_notes})
        assert note_tuples(clips_for_instance(h, inst1)[bass]["notes"]) == note_tuples(orig_notes)
        assert note_tuples(clips_for_instance(h, inst2)[bass]["notes"]) == note_tuples(fill_notes)

        # Cannot remove a pattern while placements still exist.
        assert_rejected(h, "pattern.remove", {"patternId": uniq_pat_id}, "Remove or detach every placement")

        # Detach converts inst2 into ordinary MIDI clips; notes stay identical; edits no longer touch uniq_pat_id.
        detached_ids = h.edit("pattern.detach", {"instanceId": inst2})["clipIds"]
        assert len(detached_ids) == 2
        bass_clip_after = clip_on(h, bass, detached_ids[0])
        assert "patternId" not in bass_clip_after and "patternInstanceId" not in bass_clip_after
        assert note_tuples(bass_clip_after["notes"]) == note_tuples(fill_notes)

        h.edit("midi.set_notes", {
            "clipId": bass_clip_after["id"],
            "notes": [{"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.25, "velocity": 90}],
        })
        assert note_tuples(h.read("pattern.get", {"patternId": uniq_pat_id})["lanes"][0]["notes"]) == note_tuples(fill_notes)

        # Now uniq_pat_id has 0 placements and can be removed cleanly (and undone!).
        h.edit("pattern.remove", {"patternId": uniq_pat_id})
        assert [p["id"] for p in h.read()["patterns"]] == [pat_id]
        h.edit("edit.undo")
        assert len(h.read()["patterns"]) == 2
        h.edit("edit.redo")
        assert [p["id"] for p in h.read()["patterns"]] == [pat_id]

        return {
            "makeUniqueIsolated": True,
            "detachPreservesNotesAndUnlinks": True,
            "removeGuardsActivePlacements": True,
        }


def gate_render_sample_identity(exe: Path) -> dict:
    with managed_host(exe) as h:
        bass, keys, drums = setup_three_instrument_tracks(h, deterministic_audio=True)
        template_dir = h.workspace / "BaseTemplate"
        h.edit("project.save_as", {"path": str(template_dir)})
        template_file = str(template_dir / "project.aimusic")
        # Switch active project folder to BranchA immediately so BaseTemplate stays untouched on disk.
        h.edit("project.save_as", {"path": str(h.workspace / "BranchA")})

        bass_notes = [
            {"pitch": 36, "startBeat": 0.0, "lengthBeats": 1.5, "velocity": 108},
            {"pitch": 41, "startBeat": 2.0, "lengthBeats": 1.5, "velocity": 102},
            {"pitch": 43, "startBeat": 4.0, "lengthBeats": 2.0, "velocity": 110},
            {"pitch": 36, "startBeat": 6.0, "lengthBeats": 1.5, "velocity": 105},
        ]
        keys_notes = [
            {"pitch": 60, "startBeat": 0.0, "lengthBeats": 3.5, "velocity": 88},
            {"pitch": 64, "startBeat": 0.0, "lengthBeats": 3.5, "velocity": 84},
            {"pitch": 67, "startBeat": 0.0, "lengthBeats": 3.5, "velocity": 86},
            {"pitch": 65, "startBeat": 4.0, "lengthBeats": 3.5, "velocity": 90},
            {"pitch": 69, "startBeat": 4.0, "lengthBeats": 3.5, "velocity": 85},
        ]
        drum_notes = [
            {"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.25, "velocity": 118},
            {"pitch": 42, "startBeat": 1.0, "lengthBeats": 0.2, "velocity": 84},
            {"pitch": 38, "startBeat": 2.0, "lengthBeats": 0.25, "velocity": 112},
            {"pitch": 42, "startBeat": 3.0, "lengthBeats": 0.2, "velocity": 80},
            {"pitch": 36, "startBeat": 4.0, "lengthBeats": 0.25, "velocity": 118},
            {"pitch": 38, "startBeat": 6.0, "lengthBeats": 0.25, "velocity": 114},
        ]

        # Branch A: Multi-track Pattern placement (full at 0..8 + trimmed at 8.5..11.5 with offset 0.5)
        pat_id = h.edit("pattern.save", {
            "name": "Render Ref",
            "lengthBeats": 8.0,
            "lanes": [
                {"trackId": bass, "notes": bass_notes},
                {"trackId": keys, "notes": keys_notes},
                {"trackId": drums, "notes": drum_notes},
            ],
        })["id"]
        h.edit("pattern.place", {"patternId": pat_id, "startBeat": 0.0})
        inst_trim = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 8.0})["instanceId"]
        h.edit("pattern.trim_instance", {"instanceId": inst_trim, "startBeat": 8.5, "endBeat": 11.5})

        mix_pat_job = wait_for_job(h.client, h.edit("render.start", {
            "startBeat": 0.0, "endBeat": 12.0, "sampleRate": 48000, "bitDepth": 32,
        })["jobId"])
        _, mix_pat_ch = read_float_wav(mix_pat_job["path"])
        assert rms(mix_pat_ch[0]) > 0.01

        stems_pat_job = wait_for_job(h.client, h.edit("render.stems", {
            "mode": "tracks", "startBeat": 0.0, "endBeat": 12.0,
            "trackIds": [bass, keys, drums], "includeMix": True, "sampleRate": 48000, "bitDepth": 32,
        })["jobId"])
        stems_pat = {row.get("trackId", "mix"): read_float_wav(row["path"])[1] for row in stems_pat_job["files"]}

        freeze_pat: dict[str, list[list[float]]] = {}
        for tid in (bass, keys, drums):
            wait_for_job(h.client, h.edit("track.freeze", {"trackId": tid, "mode": "pre_fader", "tailSeconds": 0.0})["jobId"])
            freeze_file = h.track(tid)["clips"][0]["file"]
            freeze_pat[tid] = read_float_wav(freeze_file)[1]
            h.edit("track.unfreeze", {"trackId": tid})

        # Branch B: Reopen exact same template and create ordinary MIDI clips with identical notes & trim!
        h.edit("project.open", {"path": template_file})
        for tid, notes in ((bass, bass_notes), (keys, keys_notes), (drums, drum_notes)):
            h.edit("midi.add", {"trackId": tid, "name": "Render Ref", "startBeat": 0.0, "lengthBeats": 8.0, "notes": notes})
            c2 = h.edit("midi.add", {"trackId": tid, "name": "Render Ref", "startBeat": 8.0, "lengthBeats": 8.0, "notes": notes})["clipId"]
            h.edit("clip.resize", {"clipId": c2, "startBeat": 8.5, "lengthBeats": 3.0})

        mix_ord_job = wait_for_job(h.client, h.edit("render.start", {
            "startBeat": 0.0, "endBeat": 12.0, "sampleRate": 48000, "bitDepth": 32,
        })["jobId"])
        _, mix_ord_ch = read_float_wav(mix_ord_job["path"])

        stems_ord_job = wait_for_job(h.client, h.edit("render.stems", {
            "mode": "tracks", "startBeat": 0.0, "endBeat": 12.0,
            "trackIds": [bass, keys, drums], "includeMix": True, "sampleRate": 48000, "bitDepth": 32,
        })["jobId"])
        stems_ord = {row.get("trackId", "mix"): read_float_wav(row["path"])[1] for row in stems_ord_job["files"]}

        freeze_ord: dict[str, list[list[float]]] = {}
        for tid in (bass, keys, drums):
            wait_for_job(h.client, h.edit("track.freeze", {"trackId": tid, "mode": "pre_fader", "tailSeconds": 0.0})["jobId"])
            freeze_file = h.track(tid)["clips"][0]["file"]
            freeze_ord[tid] = read_float_wav(freeze_file)[1]
            h.edit("track.unfreeze", {"trackId": tid})

        mix_delta = max_abs_delta(mix_pat_ch, mix_ord_ch)
        stems_delta = max(max_abs_delta(stems_pat[k], stems_ord[k]) for k in stems_pat)
        freeze_delta = max(max_abs_delta(freeze_pat[tid], freeze_ord[tid]) for tid in (bass, keys, drums))

        assert mix_delta == 0.0, f"mix_max_delta={mix_delta}"
        assert stems_delta == 0.0, f"stems_max_delta={stems_delta}"
        assert freeze_delta == 0.0, f"freeze_max_delta={freeze_delta}"

        return {
            "mix_max_delta": mix_delta,
            "stems_max_delta": stems_delta,
            "freeze_max_delta": freeze_delta,
            "framesCompared": len(mix_pat_ch[0]),
        }


def gate_live_playback_and_recording(exe: Path) -> dict:
    with managed_host(exe, inputs=True, audio_config={}, midi_script=[]) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        drums = h.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "Live Drums"})["trackId"]
        perc = h.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "Live Perc"})["trackId"]
        bass = h.edit("track.add", {"name": "Live Bass", "kind": "instrument"})["trackId"]
        h.edit("track.gain", {"trackId": drums, "db": 0})
        h.edit("track.gain", {"trackId": perc, "db": 0})
        h.edit("track.gain", {"trackId": bass, "db": -36})

        pulse = pulse_file(h.workspace / "live-hit.wav", 0.5, seconds=0.03, onset=0.0, duration=0.02, frequency=1000)
        h.edit("drum.pad_set", {"trackId": drums, "note": 36, "path": str(pulse)})
        h.edit("drum.pad_set", {"trackId": perc, "note": 42, "path": str(pulse)})

        pat = h.edit("pattern.save", {
            "name": "Live Loop",
            "lengthBeats": 4.0,
            "lanes": [
                {"trackId": drums, "notes": []},
                {"trackId": perc, "notes": []},
                {"trackId": bass, "notes": []},
            ],
        })
        pat_id = pat["id"]
        placements = [h.edit("pattern.place", {"patternId": pat_id, "startBeat": float(i * 4)}) for i in range(4)]
        scene_id = h.edit("scene.save", {"name": "Live Scene"})["sceneId"]

        baseline = device_metrics(h)
        h.edit("transport.seek", {"beat": 0.0})
        h.edit("transport.play")

        # At beat 1: edit lane notes in-place via midi.set_notes -> next hit at beat 3 has velocity 110.
        advance(h, 1.0)
        first_drum_clip = clips_for_instance(h, placements[0]["instanceId"])[drums]["id"]
        h.edit("midi.set_notes", {
            "clipId": first_drum_clip,
            "notes": [{"pitch": 36, "startBeat": 3.0, "lengthBeats": 0.25, "velocity": 110}],
        })
        assert all(
            len(clips_for_instance(h, pl["instanceId"])[drums]["notes"]) == 1
            for pl in placements
        )

        # At beat 5: edit via pattern.lane_set -> next hit at beat 7 has velocity 40.
        advance(h, 5.0)
        h.edit("pattern.lane_set", {
            "patternId": pat_id,
            "trackId": drums,
            "notes": [{"pitch": 36, "startBeat": 3.0, "lengthBeats": 0.25, "velocity": 40}],
        })

        # At beat 8.5: move 4th instance (from beat 12 -> 12.5, shifting its hit from beat 15 -> 15.5)
        # AND place a new instance at beat 16 (whose hit lands at beat 19) AND place into a scene!
        advance(h, 8.5)
        before_pos = h.read()["positionBeats"]
        h.edit("pattern.move_instance", {"instanceId": placements[3]["instanceId"], "startBeat": 12.5})
        placed_live = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 16.5})
        h.edit("pattern.place", {"patternId": pat_id, "sceneId": scene_id})
        live_state = h.read()
        assert live_state["playing"] and live_state["positionBeats"] >= before_pos

        # Clear note before beat 11? Keep velocity 40 so beat 11 plays 40, beat 15 is silent (moved!), beat 15.5 plays 40, beat 19.5 plays 40!
        advance(h, 20.5)
        final = finish_capture(h)
        blocks = capture_blocks(h)
        cont = continuity(blocks)
        lat = final["outputLatencySamples"]

        p_beat3 = peak_at(blocks, 3.0, lat)
        p_beat7 = peak_at(blocks, 7.0, lat)
        p_beat15_old = peak_at(blocks, 15.0, lat)
        p_beat15_moved = peak_at(blocks, 15.5, lat)
        p_beat19_placed = peak_at(blocks, 19.5, lat)

        assert p_beat3 > 0.05, p_beat3
        assert p_beat7 > 0.01 and abs(p_beat7 / p_beat3 - 40.0 / 110.0) < 0.02, (p_beat3, p_beat7)
        assert p_beat15_old < 1e-5, p_beat15_old
        assert p_beat15_moved > 0.01 and abs(p_beat15_moved / p_beat3 - 40.0 / 110.0) < 0.02, p_beat15_moved
        assert p_beat19_placed > 0.01, p_beat19_placed
        overruns = final["callbackOverruns"] - baseline["callbackOverruns"]
        assert overruns == 0, final
        assert final["captureOverflows"] == 0, final

        # Recording rejection checks
        rec_track = h.edit("track.add", {"kind": "instrument", "name": "Armed Rec"})["trackId"]
        h.edit("track.arm", {"trackId": rec_track, "enabled": True})
        h.edit("transport.seek", {"beat": 64.0})
        h.edit("transport.record")
        assert h.read()["recording"]

        rejected_methods = []
        for method, params in (
            ("pattern.save", {"patternId": pat_id, "name": "Blocked"}),
            ("pattern.lane_set", {"patternId": pat_id, "trackId": drums, "notes": []}),
            ("pattern.lane_remove", {"patternId": pat_id, "trackId": perc}),
            ("pattern.place", {"patternId": pat_id, "startBeat": 32.0}),
            ("pattern.move_instance", {"instanceId": placed_live["instanceId"], "startBeat": 28.0}),
            ("pattern.duplicate_instance", {"instanceId": placed_live["instanceId"], "startBeat": 28.0}),
            ("pattern.trim_instance", {"instanceId": placed_live["instanceId"], "endBeat": 19.0}),
            ("pattern.make_unique", {"instanceId": placed_live["instanceId"]}),
            ("pattern.detach", {"instanceId": placed_live["instanceId"]}),
            ("pattern.remove_instance", {"instanceId": placed_live["instanceId"]}),
            ("pattern.remove", {"patternId": pat_id}),
        ):
            assert_rejected(h, method, params, "recording")
            rejected_methods.append(method)
        h.edit("transport.stop")

        return {
            "callbackOverruns": overruns,
            "captureOverflows": final["captureOverflows"],
            "continuity": cont,
            "peaks": {
                "beat3_vel110": p_beat3,
                "beat7_vel40": p_beat7,
                "beat15_oldSilent": p_beat15_old,
                "beat15_5_moved": p_beat15_moved,
                "beat19_5_livePlaced": p_beat19_placed,
            },
            "velocityRatio": p_beat7 / p_beat3,
            "recordingRejectedMethods": rejected_methods,
        }


def gate_from_clips(exe: Path) -> dict:
    with managed_host(exe) as h:
        bass, keys, drums = setup_three_instrument_tracks(h, deterministic_audio=True)
        c_bass = h.edit("midi.add", {
            "trackId": bass, "name": "B", "startBeat": 4.0, "lengthBeats": 4.0,
            "notes": [
                {"pitch": 36, "startBeat": 0.0, "lengthBeats": 1.0, "velocity": 108},
                {"pitch": 43, "startBeat": 2.0, "lengthBeats": 1.5, "velocity": 102},
            ],
        })["clipId"]
        c_keys = h.edit("midi.add", {
            "trackId": keys, "name": "K", "startBeat": 4.0, "lengthBeats": 4.0,
            "notes": [
                {"pitch": 60, "startBeat": 0.25, "lengthBeats": 2.5, "velocity": 88},
                {"pitch": 67, "startBeat": 0.25, "lengthBeats": 2.5, "velocity": 84},
            ],
        })["clipId"]
        c_drums = h.edit("midi.add", {
            "trackId": drums, "name": "D", "startBeat": 4.0, "lengthBeats": 4.0,
            "notes": [
                {"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.25, "velocity": 115},
                {"pitch": 38, "startBeat": 1.0, "lengthBeats": 0.25, "velocity": 110},
                {"pitch": 42, "startBeat": 2.5, "lengthBeats": 0.2, "velocity": 86},
            ],
        })["clipId"]

        before_render = wait_for_job(h.client, h.edit("render.start", {
            "startBeat": 0.0, "endBeat": 10.0, "sampleRate": 48000, "bitDepth": 32,
        })["jobId"])
        _, ch_before = read_float_wav(before_render["path"])
        assert rms(ch_before[0]) > 0.01

        synth = h.edit("pattern.from_clips", {
            "clipIds": [c_drums, c_bass, c_keys],
            "name": "Synthesized Loop",
            "color": "#e67e22",
        })
        assert synth["startBeat"] == 4.0 and synth["lengthBeats"] == 4.0
        assert [l["trackId"] for l in synth["pattern"]["lanes"]] == [bass, keys, drums]
        assert len(clips_for_instance(h, synth["instanceId"])) == 3

        after_render = wait_for_job(h.client, h.edit("render.start", {
            "startBeat": 0.0, "endBeat": 10.0, "sampleRate": 48000, "bitDepth": 32,
        })["jobId"])
        _, ch_after = read_float_wav(after_render["path"])

        delta = max_abs_delta(ch_before, ch_after)
        assert delta == 0.0, f"from_clips_max_delta={delta}"

        # Single undo restores original ordinary clips and empty pattern library.
        h.edit("edit.undo")
        assert h.read()["patterns"] == []
        assert [h.track(t)["clips"][0]["id"] for t in (bass, keys, drums)] == [c_bass, c_keys, c_drums]
        h.edit("edit.redo")
        assert len(h.read()["patterns"]) == 1

        return {
            "from_clips_max_delta": delta,
            "framesCompared": len(ch_before[0]),
            "undoRedoVerified": True,
        }


def gate_project_persistence_and_legacy(exe: Path) -> dict:
    with managed_host(exe) as h:
        bass, keys, drums = setup_three_instrument_tracks(h)
        pat = h.edit("pattern.save", {
            "name": "Saved Pattern",
            "color": "#9b59b6",
            "lengthBeats": 8.0,
            "lanes": [
                {"trackId": bass, "notes": [{"pitch": 36, "startBeat": 0.0, "lengthBeats": 2.0, "velocity": 100}]},
                {"trackId": keys, "notes": [{"pitch": 64, "startBeat": 1.0, "lengthBeats": 3.0, "velocity": 90}]},
                {"trackId": drums, "notes": [{"pitch": 36, "startBeat": 0.0, "lengthBeats": 0.25, "velocity": 115}]},
            ],
        })
        pat_id = pat["id"]
        inst_full = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 0.0})["instanceId"]
        inst_trim = h.edit("pattern.place", {"patternId": pat_id, "startBeat": 12.0})["instanceId"]
        h.edit("pattern.trim_instance", {"instanceId": inst_trim, "startBeat": 13.0, "endBeat": 17.0})
        scene_id = h.edit("scene.save", {"name": "Persist Row"})["sceneId"]
        inst_scene = h.edit("pattern.place", {"patternId": pat_id, "sceneId": scene_id})["instanceId"]

        saved_dir = h.workspace / "PersistedSong"
        h.edit("project.save_as", {"path": str(saved_dir)})
        saved_path = str(saved_dir / "project.aimusic")

        expected_patterns = stable(h.read()["patterns"])
        expected_detail = stable(h.read("pattern.get", {"patternId": pat_id}))
        expected_tracks = stable(h.read()["tracks"])
        expected_scenes = stable(h.read()["scenes"])

        h.edit("project.new")
        assert h.read()["patterns"] == []

        h.edit("project.open", {"path": saved_path})
        assert stable(h.read()["patterns"]) == expected_patterns
        assert stable(h.read("pattern.get", {"patternId": pat_id})) == expected_detail
        assert stable(h.read()["tracks"]) == expected_tracks
        assert stable(h.read()["scenes"]) == expected_scenes

        # Verify trimmed flag survived reopen when pattern length changes!
        h.edit("pattern.save", {"patternId": pat_id, "lengthBeats": 10.0})
        assert clips_for_instance(h, inst_full)[bass]["lengthBeats"] == 10.0
        assert (
            clips_for_instance(h, inst_trim)[bass]["startBeat"],
            clips_for_instance(h, inst_trim)[bass]["lengthBeats"],
            clips_for_instance(h, inst_trim)[bass]["offsetBeats"],
        ) == (13.0, 4.0, 1.0)
        assert scene_cells_for_instance(h, scene_id, inst_scene)[bass]["lengthBeats"] == 10.0

        # Legacy golden project without any Pattern opens clip-for-clip unchanged.
        fixture = ROOT / "tests/fixtures/builtin-legacy-golden.zip"
        legacy_dir = h.workspace / "LegacyGolden"
        with zipfile.ZipFile(fixture) as archive:
            manifest = json.loads(archive.read("manifest.json"))
            for relative, digest in manifest["files"].items():
                target = (legacy_dir / relative).resolve()
                assert target.is_relative_to(legacy_dir.resolve())
                data = archive.read(relative)
                assert hashlib.sha256(data).hexdigest() == digest
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
        edit_xml = ET.parse(legacy_dir / "project/session.tracktionedit").getroot()
        clip_xml = edit_xml.find("TRACK/MIDICLIP")
        expected_legacy_notes = [
            (int(n.attrib["p"]), round(float(n.attrib["b"]), 6), round(float(n.attrib["l"]), 6), int(n.attrib["v"]))
            for n in clip_xml.findall("SEQUENCE/NOTE")
        ]

        h.edit("project.open", {"path": str(legacy_dir / manifest["projectPath"])})
        legacy_state = h.read()
        assert legacy_state["patterns"] == []
        assert h.read("pattern.get") == []
        for t in legacy_state["tracks"]:
            for c in t["clips"]:
                assert "patternId" not in c and "patternInstanceId" not in c
        legacy_clip = h.track(manifest["trackId"])["clips"][0]
        actual_legacy_notes = [
            (n["pitch"], round(float(n["startBeat"]), 6), round(float(n["lengthBeats"]), 6), n["velocity"])
            for n in legacy_clip["notes"]
        ]
        assert sorted(actual_legacy_notes) == sorted(expected_legacy_notes)

        return {
            "reopenPreservesPatternsInstancesAndTrim": True,
            "legacyGoldenClipsUnchanged": len(actual_legacy_notes),
        }


async def _run_mcp_e2e_async(endpoint: Path, host_bridge) -> dict:
    env = dict(os.environ)
    env["AI_FOR_MUSIC_ENDPOINT"] = str(endpoint)
    env["AFM_DISABLE_HARDWARE_MIDI"] = "1"
    params = StdioServerParameters(
        command=sys.executable,
        args=[str((ROOT / "ai/mcp_server.py").resolve())],
        env=env,
    )

    async def call_ok(client: ClientSession, name: str, args: dict | None = None) -> dict:
        res = await client.call_tool(name, args or {})
        assert not res.isError, f"MCP tool {name} failed unexpectedly: {res.content[0].text if res.content else res}"
        assert res.structuredContent is not None, f"Missing structuredContent on {name}"
        return res.structuredContent

    async def call_err(client: ClientSession, name: str, args: dict, substr: str) -> str:
        rev_before = host_bridge.read()["revision"]
        res = await client.call_tool(name, args)
        rev_after = host_bridge.read()["revision"]
        assert res.isError, f"Expected MCP tool {name} to fail for {args}, got {res}"
        text = res.content[0].text if res.content else ""
        assert substr.lower() in text.lower(), (substr, text)
        assert rev_before == rev_after, f"Revision changed from {rev_before} to {rev_after} on rejected {name}"
        return text

    async with stdio_client(params) as (read, write):
        async with ClientSession(read, write) as client:
            await client.initialize()
            tools = await client.list_tools()
            tool_names = {t.name for t in tools.tools}
            expected_tools = {
                "pattern.get", "pattern.save", "pattern.lane_set", "pattern.lane_remove",
                "pattern.place", "pattern.move_instance", "pattern.duplicate_instance",
                "pattern.trim_instance", "pattern.remove_instance", "pattern.make_unique",
                "pattern.detach", "pattern.remove", "pattern.from_clips",
            }
            assert expected_tools <= tool_names

            t_bass = (await call_ok(client, "add_track", {"name": "MCP Bass", "kind": "instrument"}))["track_id"]
            t_keys = (await call_ok(client, "add_track", {"name": "MCP Keys", "kind": "instrument"}))["track_id"]
            t_audio = (await call_ok(client, "add_track", {"name": "MCP Audio", "kind": "audio"}))["track_id"]
            t_group = (await call_ok(client, "add_track", {"name": "MCP Group", "kind": "group"}))["track_id"]

            saved = await call_ok(client, "pattern.save", {
                "name": "MCP Riff",
                "color": "#2ecc71",
                "length_beats": 4.0,
                "lanes": [
                    {"track_id": t_bass, "notes": [{"pitch": "C2", "start_beat": 0.0, "length_beats": 1.0, "velocity": 105}]},
                ],
            })
            pat_id = saved["pattern_id"]

            await call_ok(client, "pattern.lane_set", {
                "pattern_id": pat_id,
                "track_id": t_keys,
                "notes": [{"pitch": "G4", "start_beat": 0.5, "length_beats": 1.5, "velocity": 92}],
            })
            got = await call_ok(client, "pattern.get", {"pattern_id": pat_id})
            assert len(got["pattern"]["lanes"]) == 2

            pl1 = await call_ok(client, "pattern.place", {"pattern_id": pat_id, "start_beat": 0.0})
            scene_res = await call_ok(client, "edit_scene_grid", {"command": {"action": "save", "name": "MCP Scene"}})
            scene_id = scene_res["scene_id"]
            pl_scene = await call_ok(client, "pattern.place", {"pattern_id": pat_id, "scene_id": scene_id})
            assert pl_scene["scene_id"] == scene_id

            duped = await call_ok(client, "pattern.duplicate_instance", {"instance_id": pl1["instance_id"], "start_beat": 8.0})
            moved = await call_ok(client, "pattern.move_instance", {"instance_id": duped["instance_id"], "start_beat": 12.0})
            assert moved["start_beat"] == 12.0
            trimmed = await call_ok(client, "pattern.trim_instance", {
                "instance_id": duped["instance_id"], "start_beat": 12.5, "end_beat": 15.5,
            })
            assert (trimmed["length_beats"], trimmed["offset_beats"]) == (3.0, 0.5)

            # In-place write_notes via MCP syncs to all placements!
            await call_ok(client, "write_notes", {
                "clip_id": pl1["clip_ids"][0],
                "notes": [
                    {"pitch": "C2", "start_beat": 0.0, "length_beats": 1.0, "velocity": 105},
                    {"pitch": "G2", "start_beat": 2.0, "length_beats": 1.0, "velocity": 100},
                ],
            })
            scene_notes = await call_ok(client, "get_clip_notes", {"clip_id": pl_scene["clip_ids"][0]})
            assert len(scene_notes["notes"]) == 2 and scene_notes["pattern_id"] == pat_id

            # Invalid parameter rejections (nonexistent track, audio/group track, overlap, out-of-bounds length)
            await call_err(client, "pattern.lane_set", {"pattern_id": pat_id, "track_id": "nonexistent-track", "notes": []}, "Track not found")
            await call_err(client, "pattern.lane_set", {"pattern_id": pat_id, "track_id": t_audio, "notes": []}, "instrument track")
            await call_err(client, "pattern.lane_set", {"pattern_id": pat_id, "track_id": t_group, "notes": []}, "instrument track")
            await call_err(client, "pattern.place", {"pattern_id": pat_id, "start_beat": 2.0}, "overlap")
            await call_err(client, "pattern.place", {"pattern_id": pat_id, "scene_id": scene_id}, "occupied")
            await call_err(client, "pattern.save", {"pattern_id": pat_id, "length_beats": 0.01}, "0.0625")
            await call_err(client, "pattern.save", {"pattern_id": pat_id, "length_beats": 5000.0}, "4096")
            await call_err(client, "pattern.trim_instance", {"instance_id": pl1["instance_id"], "end_beat": 9.0}, "past the pattern length")

            # Make unique, detach, lane_remove, remove_instance, remove, and from_clips
            uniq = await call_ok(client, "pattern.make_unique", {"instance_id": duped["instance_id"], "name": "MCP Unique"})
            detached = await call_ok(client, "pattern.detach", {"instance_id": duped["instance_id"]})
            await call_ok(client, "pattern.remove", {"pattern_id": uniq["pattern_id"]})
            await call_ok(client, "pattern.lane_remove", {"pattern_id": pat_id, "track_id": t_keys})
            await call_ok(client, "pattern.remove_instance", {"instance_id": pl_scene["instance_id"]})

            # Synthesize from the detached ordinary MIDI clips!
            from_clips = await call_ok(client, "pattern.from_clips", {
                "clip_ids": detached["clip_ids"],
                "name": "From Detached",
            })
            assert from_clips["length_beats"] == 3.0

            proj = await call_ok(client, "get_project", {})
            assert len(proj["patterns"]) == 2

            # Recording state rejection via MCP
            host_bridge.edit("track.arm", {"trackId": t_bass, "enabled": True})
            host_bridge.edit("transport.seek", {"beat": 64.0})
            host_bridge.edit("transport.record")
            assert host_bridge.read()["recording"]
            await call_err(client, "pattern.save", {"pattern_id": pat_id, "name": "WhileRec"}, "recording")
            await call_err(client, "pattern.place", {"pattern_id": pat_id, "start_beat": 32.0}, "recording")
            host_bridge.edit("transport.stop")

            return {
                "toolsVerified": sorted(expected_tools),
                "invalidCasesRejected": 10,
            }


def gate_mcp_end_to_end(exe: Path) -> dict:
    with managed_host(exe, inputs=True, midi_script=[]) as h:
        return asyncio.run(_run_mcp_e2e_async(h.workspace / ".runtime/session.json", h))


@realtime_suite("live_playback_and_recording")
def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", help="Comma-separated gate names")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/multi-pattern.json")
    args = parser.parse_args()

    cases = {
        "placement_and_sync": lambda: gate_placement_and_sync(args.exe),
        "group_operations": lambda: gate_group_operations(args.exe),
        "lane_changes_and_track_delete": lambda: gate_lane_changes_and_track_delete(args.exe),
        "make_unique_detach_and_remove": lambda: gate_make_unique_detach_and_remove(args.exe),
        "render_sample_identity": lambda: gate_render_sample_identity(args.exe),
        "live_playback_and_recording": lambda: gate_live_playback_and_recording(args.exe),
        "from_clips": lambda: gate_from_clips(args.exe),
        "project_persistence_and_legacy": lambda: gate_project_persistence_and_legacy(args.exe),
        "mcp_end_to_end": lambda: gate_mcp_end_to_end(args.exe),
    }
    selected = [s.strip() for s in args.only.split(",")] if args.only else list(cases)
    assert set(selected) <= set(cases), selected

    report = {
        "passed": False,
        "executableSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest(),
        "baseCommit": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "cases": {},
        "unverified": [],
    }
    args.report.parent.mkdir(parents=True, exist_ok=True)

    for name in selected:
        print("START multi-pattern", name, flush=True)
        started = time.monotonic()
        try:
            report["cases"][name] = {"passed": True, "metrics": cases[name]()}
        except Exception:
            report["cases"][name] = {"passed": False, "error": traceback.format_exc()}
        report["cases"][name]["seconds"] = round(time.monotonic() - started, 3)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print("DONE multi-pattern", name, report["cases"][name]["passed"], flush=True)

    report["passed"] = all(row["passed"] for row in report["cases"].values())
    report["complete"] = set(selected) == set(cases)
    report["unverified"] = [name for name in cases if name not in selected]
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
