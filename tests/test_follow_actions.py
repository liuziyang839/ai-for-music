"""Acceptance suite for Follow Actions & Probability (Cells, Scenes, Seeds, Exports, MIDI Note Chance, Live Safety, MCP)."""
from __future__ import annotations

import argparse
import asyncio
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
import traceback
import wave

from integration import wait_for_job
from realtime_lock import realtime_suite
from test_drums import continuity, finish_capture
from test_pdc import capture_blocks, metrics as device_metrics
from test_scenes import advance
from test_stems import float_wav
from test_v3 import ROOT, native_host, stable, wait_until

sys.path.insert(0, str(ROOT / ".tools/python"))
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

RATE = 48000


def write_stereo_wav(path: Path, left_i16: list[int], right_i16: list[int] | None = None, *, rate: int = RATE) -> Path:
    if right_i16 is None:
        right_i16 = left_i16
    assert len(left_i16) == len(right_i16)
    buf = bytearray(len(left_i16) * 4)
    for idx, (lv, rv) in enumerate(zip(left_i16, right_i16)):
        struct.pack_into("<hh", buf, idx * 4, lv, rv)
    with wave.open(str(path), "wb") as writer:
        writer.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        writer.writeframes(buf)
    return path


def const_wav(path: Path, level: float, *, seconds: float = 4.0, pulse_frames: int | None = None,
              channel: str = "both") -> Path:
    total = round(seconds * RATE)
    amp = max(-32767, min(32767, round(level * 32767)))
    active = total if pulse_frames is None else min(total, pulse_frames)
    samples = [amp if i < active else 0 for i in range(total)]
    zeros = [0] * total
    if channel == "left":
        return write_stereo_wav(path, samples, zeros)
    if channel == "right":
        return write_stereo_wav(path, zeros, samples)
    return write_stereo_wav(path, samples)


def sine_wav(path: Path, freq_hz: float, *, amplitude: float = 0.4, seconds: float = 4.0) -> Path:
    total = round(seconds * RATE)
    samples = [round(amplitude * 32767 * math.sin(math.tau * freq_hz * i / RATE)) for i in range(total)]
    return write_stereo_wav(path, samples)


def wav_audio_sha256(path: Path) -> str:
    """Hash exact RIFF fmt + data audio chunks (excluding BWAV OriginationTime wall-clock metadata)."""
    raw = path.read_bytes()
    assert raw[:4] == b"RIFF" and raw[8:12] == b"WAVE"
    hasher = hashlib.sha256()
    found_data = False
    offset = 12
    while offset + 8 <= len(raw):
        chunk, size = struct.unpack_from("<4sI", raw, offset)
        payload = raw[offset + 8:offset + 8 + size]
        if chunk in (b"fmt ", b"data"):
            hasher.update(chunk)
            hasher.update(payload)
            if chunk == b"data":
                found_data = True
        offset += 8 + size + size % 2
    assert found_data, f"No data chunk in {path}"
    return hasher.hexdigest()


def render_stereo(h, *, start_beat: float = 0.0, end_beat: float | None = None, scene_id: str | None = None) -> tuple[list[float], list[float], Path]:
    params: dict[str, object] = {
        "startBeat": start_beat,
        "format": "wav",
        "bitDepth": 32,
        "sampleRate": RATE,
    }
    if end_beat is not None:
        params["endBeat"] = end_beat
    if scene_id is not None:
        params["sceneId"] = scene_id
    job = wait_for_job(h.client, h.edit("render.start", params)["jobId"])
    assert job.get("ok"), job
    out_path = Path(job["path"])
    sr, interleaved = float_wav(out_path)
    assert sr == RATE
    return interleaved[0::2], interleaved[1::2], out_path


def populate_audio_cells(h, track_id: str, scene_ids: list[str], wav_paths: list[Path], *,
                         length_beats: float | None = None, loop: bool = True) -> list[str]:
    h.edit("track.gain", {"trackId": track_id, "db": 0})
    h.edit("track.gain", {"trackId": "master", "db": 0})
    temp_ids: list[str] = []
    cell_ids: list[str] = []
    for idx, (sid, wpath) in enumerate(zip(scene_ids, wav_paths)):
        beat_pos = 400.0 + idx * 32.0
        src_id = h.edit("audio.import", {"trackId": track_id, "path": str(wpath), "startBeat": beat_pos})["clipId"]
        h.edit("clip.audio_set", {"clipId": src_id, "gainDb": 0, "fadeInMs": 0, "fadeOutMs": 0})
        if length_beats is not None:
            h.edit("clip.resize", {"clipId": src_id, "startBeat": beat_pos, "lengthBeats": length_beats})
        cell_id = h.edit("scene.cell_set", {"sceneId": sid, "trackId": track_id, "clipId": src_id, "loop": loop})["clipId"]
        temp_ids.append(src_id)
        cell_ids.append(cell_id)
    if temp_ids:
        h.edit("clip.delete", {"clipIds": temp_ids})
    return cell_ids


def first_frame_at_or_above(samples: list[float], threshold: float, start: int = 0) -> int:
    for idx in range(start, len(samples)):
        if samples[idx] >= threshold:
            return idx
    raise AssertionError(f"No sample >= {threshold} found starting from {start}")


def classify_level(val: float, levels: list[float], tol: float = 0.04) -> int:
    if abs(val) < tol:
        return -1
    for idx, target in enumerate(levels):
        if abs(val - target) <= tol:
            return idx
    raise AssertionError(f"Sample value {val:.5f} did not match any expected level {levels}")


def gate1_exact_switching(exe: Path) -> dict:
    with native_host(exe) as h:
        h.edit("tempo.set", {"beat": 0, "bpm": 120})  # 24,000 samples / beat at 48 kHz
        t1 = h.edit("track.add", {"name": "Exact Switch", "kind": "audio"})["trackId"]
        s0 = h.edit("scene.save", {"name": "Row 0"})["sceneId"]
        s1 = h.edit("scene.save", {"name": "Row 1"})["sceneId"]

        w0 = const_wav(h.workspace / "cell0_pulse.wav", 0.25, seconds=4.0, pulse_frames=64)
        w1 = const_wav(h.workspace / "cell1_pulse.wav", 0.75, seconds=4.0, pulse_frames=64)
        populate_audio_cells(h, t1, [s0, s1], [w0, w1], length_beats=4.0, loop=True)

        # 1a. Linked 4-beat follow, A=100% next -> switches at exact beat 4 (sample 96000).
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t1, "actionA": "next", "chanceA": 1.0, "linked": True, "loops": 1})
        left, _, _ = render_stereo(h, start_beat=0, end_beat=8, scene_id=s0)
        onset_cell1 = first_frame_at_or_above(left, 0.60, 100)
        err_4beat = onset_cell1 - 96000
        assert left[16] > 0.24 and err_4beat == 0 and abs(left[95999]) < 1e-6 and abs(left[96000] - 0.75) < 0.01, (
            left[16], onset_cell1, left[95999], left[96000]
        )

        # 1b. loops=3 on a 2-beat clip -> plays 3 cycles (0, 48000, 96000) and switches at beat 6 (sample 144000).
        # Note: Tracktion SlotControlNode applies a 40-sample anti-click crossfade when a slot wraps/retriggers onto itself
        # (starting at exact sample 48000 and 96000, reaching full amplitude at +40), then switches to s1 at exact sample 144000!
        populate_audio_cells(h, t1, [s0, s1], [w0, w1], length_beats=2.0, loop=True)
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t1, "actionA": "next", "chanceA": 1.0, "linked": True, "loops": 3})
        left_loops, _, _ = render_stereo(h, start_beat=0, end_beat=8, scene_id=s0)
        assert left_loops[16] > 0.24
        assert abs(left_loops[47999]) < 1e-6 and left_loops[48001] > 0.004 and left_loops[48040] > 0.24
        assert abs(left_loops[95999]) < 1e-6 and left_loops[96001] > 0.004 and left_loops[96040] > 0.24
        onset_loops = first_frame_at_or_above(left_loops, 0.60, 100)
        err_loops = onset_loops - 144000
        assert err_loops == 0 and abs(left_loops[143999]) < 1e-6 and abs(left_loops[144000] - 0.75) < 0.01, onset_loops

        # 1c. Unlinked followBeats=1.5, loops=2 -> switches at beat 3.0 (sample 72000).
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t1, "actionA": "next", "chanceA": 1.0,
                                    "linked": False, "followBeats": 1.5, "loops": 2})
        left_unlinked, _, _ = render_stereo(h, start_beat=0, end_beat=6, scene_id=s0)
        onset_unlinked = first_frame_at_or_above(left_unlinked, 0.60, 100)
        err_unlinked = onset_unlinked - 72000
        assert err_unlinked == 0 and abs(left_unlinked[71999]) < 1e-6, onset_unlinked

        # 1d. Follow quantize="bar": followBeats=2.5 snaps transition to bar boundary beat 4.0 (sample 96000).
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t1, "actionA": "next", "chanceA": 1.0,
                                    "linked": False, "followBeats": 2.5, "loops": 1, "quantize": "bar"})
        left_quant, _, _ = render_stereo(h, start_beat=0, end_beat=6, scene_id=s0)
        onset_quant = first_frame_at_or_above(left_quant, 0.60, 100)
        err_quant = onset_quant - 96000
        assert err_quant == 0 and abs(left_quant[95999]) < 1e-6, onset_quant

        # 1e. Phase-aligned continuous sine wave across transition: zero clicks, pops, or dropped samples.
        sine_480 = sine_wav(h.workspace / "sine480.wav", 480.0, amplitude=0.4, seconds=4.0)
        sine_960 = sine_wav(h.workspace / "sine960.wav", 960.0, amplitude=0.4, seconds=4.0)
        populate_audio_cells(h, t1, [s0, s1], [sine_480, sine_960], length_beats=4.0, loop=True)
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t1, "actionA": "next", "chanceA": 1.0, "linked": True, "loops": 1})
        left_sine, _, _ = render_stereo(h, start_beat=0, end_beat=8, scene_id=s0)
        boundary_window = left_sine[96000 - 256:96000 + 256]
        max_step = max(abs(b - a) for a, b in zip(boundary_window, boundary_window[1:]))
        # Analytical max step for 0.4 * sin(2*pi*960/48000) is 0.4 * 2*pi/50 ≈ 0.05026. Any click/drop spikes >> 0.1.
        assert max_step < 0.06, f"Detected click/discontinuity across boundary: max_step={max_step}"

        return {
            "beat4ErrorSamples": err_4beat,
            "loops3Beat6ErrorSamples": err_loops,
            "unlinkedBeat3ErrorSamples": err_unlinked,
            "barQuantizedErrorSamples": err_quant,
            "boundarySineMaxStep": round(max_step, 6),
        }


def gate2_probability_and_seed(exe: Path) -> dict:
    with native_host(exe) as h:
        # 240 BPM -> 12,000 samples/beat; followBeats=0.25 -> 3,000 samples per transition.
        h.edit("tempo.set", {"beat": 0, "bpm": 240})
        t1 = h.edit("track.add", {"name": "Bernoulli", "kind": "audio"})["trackId"]
        s0 = h.edit("scene.save", {"name": "State A"})["sceneId"]
        s1 = h.edit("scene.save", {"name": "State B"})["sceneId"]

        levels = [0.25, 0.75]
        w0 = const_wav(h.workspace / "prob_a.wav", levels[0], seconds=1.0)
        w1 = const_wav(h.workspace / "prob_b.wav", levels[1], seconds=1.0)
        populate_audio_cells(h, t1, [s0, s1], [w0, w1], length_beats=1.0, loop=True)

        # Configure both cells identically: A=70% -> first (row 0), B=30% -> last (row 1) every 0.25 beats.
        for sid in (s0, s1):
            h.edit("scene.follow_set", {
                "sceneId": sid, "trackId": t1,
                "actionA": "first", "actionB": "last", "chanceA": 0.70,
                "linked": False, "followBeats": 0.25, "loops": 1,
            })

        def run_trials(seed_val: int) -> tuple[list[int], str]:
            h.edit("scene.follow_seed", {"seed": seed_val})
            # 1 initial window (0..0.25) + 1000 transition windows (0.25..250.25) = 250.25 beats.
            left, _, wav_path = render_stereo(h, start_beat=0, end_beat=250.25, scene_id=s0)
            digest = wav_audio_sha256(wav_path)
            outcomes = [classify_level(left[step * 3000 + 1500], levels) for step in range(1, 1001)]
            return outcomes, digest

        seq_1, sha_1 = run_trials(20261115)
        seq_1_repeat, sha_1_repeat = run_trials(20261115)
        seq_2, sha_2 = run_trials(87654321)

        ratio_1 = sum(1 for x in seq_1 if x == 0) / len(seq_1)
        ratio_2 = sum(1 for x in seq_2 if x == 0) / len(seq_2)
        rerolled = h.edit("scene.follow_seed", {"reroll": True})["seed"]

        assert len(seq_1) == 1000
        assert 0.66 <= ratio_1 <= 0.74, f"Seed 1 A-ratio {ratio_1:.4f} outside 70% ± 4%"
        assert 0.66 <= ratio_2 <= 0.74, f"Seed 2 A-ratio {ratio_2:.4f} outside 70% ± 4%"
        assert seq_1 == seq_1_repeat and sha_1 == sha_1_repeat, "Same seed did not produce identical sequence & audio"
        assert seq_1 != seq_2 and sha_1 != sha_2, "Different seeds produced identical sequences"
        assert 1 <= rerolled <= 0xFFFFFFFF and rerolled != 87654321

        return {
            "transitions": 1000,
            "seed1RatioA": round(ratio_1, 4),
            "seed2RatioA": round(ratio_2, 4),
            "sameSeedBitIdentical": sha_1 == sha_1_repeat,
            "differentSeedDiverges": seq_1 != seq_2,
            "rerolledSeed": rerolled,
        }


def gate3_all_actions(exe: Path) -> dict:
    with native_host(exe) as h:
        h.edit("tempo.set", {"beat": 0, "bpm": 240})  # 1 beat = 12,000 samples; 0.5 beat = 6,000 samples
        t1 = h.edit("track.add", {"name": "Col 1", "kind": "audio"})["trackId"]
        t2 = h.edit("track.add", {"name": "Col 2", "kind": "audio"})["trackId"]

        scenes = [h.edit("scene.save", {"name": f"S{i}"})["sceneId"] for i in range(5)]
        levels = [0.20, 0.40, 0.60, 0.80]
        wavs_l = [const_wav(h.workspace / f"lvl_l_{i}.wav", lvl, seconds=2.0, channel="left") for i, lvl in enumerate(levels)]
        wavs_r = [const_wav(h.workspace / f"lvl_r_{i}.wav", lvl, seconds=2.0, channel="right") for i, lvl in enumerate(levels[:2])]
        # Populate rows 0..3 on t1, leaving row 4 empty to verify wrap skips empty cells & jump-to-empty stops.
        populate_audio_cells(h, t1, scenes[:4], wavs_l, length_beats=1.0, loop=True)
        # Populate rows 0..1 on t2 to verify column isolation.
        populate_audio_cells(h, t2, scenes[:2], wavs_r, length_beats=1.0, loop=True)

        def clear_follows():
            for sid in scenes[:4]:
                h.edit("scene.follow_set", {"sceneId": sid, "trackId": t1, "enabled": False})
            for sid in scenes[:2]:
                h.edit("scene.follow_set", {"sceneId": sid, "trackId": t2, "enabled": False})

        # 3a. next (with wrap 0 -> 1 -> 2 -> 3 -> 0, skipping empty S4) + independent column on t2 (0 -> 0 via again)
        clear_follows()
        for sid in scenes[:4]:
            h.edit("scene.follow_set", {"sceneId": sid, "trackId": t1, "action": "next", "linked": True, "loops": 1})
        h.edit("scene.follow_set", {"sceneId": scenes[0], "trackId": t2, "action": "again", "linked": True, "loops": 1})
        left, right, _ = render_stereo(h, start_beat=0, end_beat=6, scene_id=scenes[0])
        next_seq = [classify_level(left[b * 12000 + 6000], levels) for b in range(6)]
        col2_seq = [classify_level(right[b * 12000 + 6000], levels) for b in range(6)]
        assert next_seq == [0, 1, 2, 3, 0, 1], next_seq
        assert col2_seq == [0, 0, 0, 0, 0, 0], col2_seq

        # 3b. previous (wraps 0 -> 3 -> 2 -> 1 -> 0)
        clear_follows()
        for sid in scenes[:4]:
            h.edit("scene.follow_set", {"sceneId": sid, "trackId": t1, "action": "previous", "linked": True, "loops": 1})
        left, _, _ = render_stereo(h, start_beat=0, end_beat=5, scene_id=scenes[0])
        prev_seq = [classify_level(left[b * 12000 + 6000], levels) for b in range(5)]
        assert prev_seq == [0, 3, 2, 1, 0], prev_seq

        # 3c. first & last & stop (Tracktion SlotControlNode applies a 40-sample anti-click stop ramp starting at exact sample 36000)
        clear_follows()
        h.edit("scene.follow_set", {"sceneId": scenes[2], "trackId": t1, "action": "first", "linked": True, "loops": 1})
        h.edit("scene.follow_set", {"sceneId": scenes[0], "trackId": t1, "action": "last", "linked": True, "loops": 1})
        h.edit("scene.follow_set", {"sceneId": scenes[3], "trackId": t1, "action": "stop", "linked": True, "loops": 1})
        left, _, _ = render_stereo(h, start_beat=0, end_beat=4, scene_id=scenes[2])
        fls_seq = [classify_level(left[b * 12000 + 6000], levels) for b in range(4)]
        assert fls_seq == [2, 0, 3, -1], fls_seq
        # Verify stop begins at exact sample 36000 (0-sample error: 36001 is already 39/40 of 35999) and reaches 0.0 at 36040:
        assert abs(left[35999] - levels[3]) < 0.02
        assert abs(left[36001] - left[35999] * (39.0 / 40.0)) < 1e-3 and abs(left[36040]) < 1e-6

        # 3d. jump to populated cell (0 -> 2) and jump to empty cell (2 -> 4 stops at exact beat boundary 24000)
        clear_follows()
        h.edit("scene.follow_set", {"sceneId": scenes[0], "trackId": t1, "action": "jump", "jumpIndex": 2, "linked": True, "loops": 1})
        h.edit("scene.follow_set", {"sceneId": scenes[2], "trackId": t1, "action": "jump", "jumpIndex": 4, "linked": True, "loops": 1})
        left, _, _ = render_stereo(h, start_beat=0, end_beat=3, scene_id=scenes[0])
        jump_seq = [classify_level(left[b * 12000 + 6000], levels) for b in range(3)]
        assert jump_seq == [0, 2, -1], jump_seq
        assert abs(left[24001] - left[23999] * (39.0 / 40.0)) < 1e-3 and abs(left[24040]) < 1e-6

        # 3e. none vs again on a non-looped 2-beat cell with an initial pulse:
        # With followBeats=1.0, 'none' lets the one-shot go silent after its pulse, whereas 'again' re-triggers the pulse every 1.0 beat!
        pulse_shot = const_wav(h.workspace / "shot.wav", 0.5, seconds=1.0, pulse_frames=128, channel="left")
        src_id = h.edit("audio.import", {"trackId": t1, "path": str(pulse_shot), "startBeat": 500})["clipId"]
        h.edit("clip.audio_set", {"clipId": src_id, "gainDb": 0, "fadeInMs": 0, "fadeOutMs": 0})
        h.edit("clip.resize", {"clipId": src_id, "startBeat": 500, "lengthBeats": 2.0})
        h.edit("scene.cell_set", {"sceneId": scenes[0], "trackId": t1, "clipId": src_id, "loop": False})
        h.edit("clip.delete", {"clipIds": [src_id]})

        clear_follows()
        left_none, _, _ = render_stereo(h, start_beat=0, end_beat=3, scene_id=scenes[0])
        assert left_none[16] > 0.45 and abs(left_none[12000]) < 1e-6 and abs(left_none[24000]) < 1e-6

        h.edit("scene.follow_set", {"sceneId": scenes[0], "trackId": t1, "action": "again", "linked": False, "followBeats": 1.0, "loops": 1})
        left_again, _, _ = render_stereo(h, start_beat=0, end_beat=3, scene_id=scenes[0])
        assert left_again[16] > 0.45
        assert abs(left_again[11999]) < 1e-6 and left_again[12001] > 0.01 and left_again[12040] > 0.48
        assert abs(left_again[23999]) < 1e-6 and left_again[24001] > 0.01 and left_again[24040] > 0.48

        # Restore constant wavs in rows 0..3 for 'any' vs 'other' statistical/invariant verification.
        populate_audio_cells(h, t1, scenes[:4], wavs_l, length_beats=1.0, loop=True)
        h.edit("scene.follow_seed", {"seed": 314159})

        # 3f. any across 120 transitions (0.25 beats = 3000 samples each): must visit all 4 cells AND include self-repeats.
        for sid in scenes[:4]:
            h.edit("scene.follow_set", {"sceneId": sid, "trackId": t1, "action": "any", "linked": False, "followBeats": 0.25, "loops": 1})
        left_any, _, _ = render_stereo(h, start_beat=0, end_beat=30.25, scene_id=scenes[0])
        any_seq = [classify_level(left_any[step * 3000 + 1500], levels) for step in range(121)]
        any_self_repeats = sum(1 for a, b in zip(any_seq, any_seq[1:]) if a == b)
        assert set(any_seq) == {0, 1, 2, 3} and any_self_repeats > 5, (set(any_seq), any_self_repeats)

        # 3g. other across 120 transitions: must visit all 4 cells and NEVER repeat self (0/120 self-repeats).
        for sid in scenes[:4]:
            h.edit("scene.follow_set", {"sceneId": sid, "trackId": t1, "action": "other", "linked": False, "followBeats": 0.25, "loops": 1})
        left_other, _, _ = render_stereo(h, start_beat=0, end_beat=30.25, scene_id=scenes[0])
        other_seq = [classify_level(left_other[step * 3000 + 1500], levels) for step in range(121)]
        other_self_repeats = sum(1 for a, b in zip(other_seq, other_seq[1:]) if a == b)
        assert set(other_seq) == {0, 1, 2, 3} and other_self_repeats == 0, (set(other_seq), other_self_repeats)

        return {
            "nextWrapSequence": next_seq,
            "previousWrapSequence": prev_seq,
            "firstLastStopSequence": fls_seq,
            "jumpAndEmptyStopSequence": jump_seq,
            "againRetriggersExact": True,
            "anySelfRepeatsIn120": any_self_repeats,
            "otherSelfRepeatsIn120": other_self_repeats,
            "columnIsolationVerified": True,
        }


def gate4_scene_follow(exe: Path) -> dict:
    with native_host(exe) as h:
        h.edit("tempo.set", {"beat": 0, "bpm": 120})  # 4/4: 1 bar = 4 beats = 96,000 samples
        t_left = h.edit("track.add", {"name": "Left Audio", "kind": "audio"})["trackId"]
        t_right = h.edit("track.add", {"name": "Right Audio", "kind": "audio"})["trackId"]
        t_extra = h.edit("track.add", {"name": "Stop Empty Track", "kind": "audio"})["trackId"]

        s0 = h.edit("scene.save", {"name": "Intro 2 Bars", "stopEmpty": True})["sceneId"]
        s1 = h.edit("scene.save", {"name": "Chorus 1 Bar", "stopEmpty": True})["sceneId"]
        s2 = h.edit("scene.save", {"name": "Outro Stop", "stopEmpty": True})["sceneId"]

        w_low_l = const_wav(h.workspace / "sc_low_l.wav", 0.20, seconds=1.0, pulse_frames=2048, channel="left")
        w_mid_l = const_wav(h.workspace / "sc_mid_l.wav", 0.50, seconds=1.0, pulse_frames=2048, channel="left")
        w_hi_l = const_wav(h.workspace / "sc_hi_l.wav", 0.75, seconds=1.0, pulse_frames=2048, channel="left")
        w_low_r = const_wav(h.workspace / "sc_low_r.wav", 0.20, seconds=1.0, pulse_frames=2048, channel="right")
        w_mid_r = const_wav(h.workspace / "sc_mid_r.wav", 0.50, seconds=1.0, pulse_frames=2048, channel="right")
        w_hi_r = const_wav(h.workspace / "sc_hi_r.wav", 0.75, seconds=1.0, pulse_frames=2048, channel="right")
        w_extra_l = const_wav(h.workspace / "sc_extra_l.wav", 0.15, seconds=1.0, pulse_frames=2048, channel="left")

        populate_audio_cells(h, t_left, [s0, s1, s2], [w_low_l, w_mid_l, w_hi_l], length_beats=2.0, loop=True)
        populate_audio_cells(h, t_right, [s0, s1, s2], [w_low_r, w_hi_r, w_mid_r], length_beats=2.0, loop=True)
        # t_extra only has a cell in s0; when s1 launches with stopEmpty=True, t_extra must stop at the exact same sample!
        populate_audio_cells(h, t_extra, [s0], [w_extra_l], length_beats=2.0, loop=True)

        # S0: after 2 bars (8 beats = sample 192000) -> next (S1)
        # S1: after 1 bar (4 beats = sample 288000) -> jump to S2 (index 2)
        # S2: after 1 bar (4 beats = sample 384000) -> stop
        h.edit("scene.follow_set", {"sceneId": s0, "bars": 2, "action": "next"})
        h.edit("scene.follow_set", {"sceneId": s1, "bars": 1, "action": "jump", "jumpIndex": 2})
        h.edit("scene.follow_set", {"sceneId": s2, "bars": 1, "action": "stop"})

        left, right, _ = render_stereo(h, start_beat=0, end_beat=20, scene_id=s0)
        # S0 pulses at 0, 48000, 96000, 144000: left = 0.20 + 0.15 = 0.35, right = 0.20 (with 40-sample loop anti-click ramp on wrap)
        assert abs(left[16] - 0.35) < 0.02 and abs(right[16] - 0.20) < 0.02
        assert abs(left[143999]) < 1e-6 and left[144001] > 0.005 and abs(left[144040] - 0.35) < 0.02
        assert abs(right[143999]) < 1e-6 and right[144001] > 0.003 and abs(right[144040] - 0.20) < 0.02

        # At exact sample 192000 (S1): t_extra stops (stopEmpty=True), left switches to 0.50, right switches to 0.75 with 0-sample error!
        left_switch_s1 = first_frame_at_or_above(left, 0.45, 191990)
        right_switch_s1 = first_frame_at_or_above(right, 0.70, 191990)
        assert left_switch_s1 == 192000 and right_switch_s1 == 192000, (left_switch_s1, right_switch_s1)
        assert abs(left[191999]) < 1e-6 and abs(left[192000] - 0.50) < 0.02
        assert abs(right[191999]) < 1e-6 and abs(right[192000] - 0.75) < 0.02

        # At exact sample 288000 (S2): left switches to 0.75, right switches to 0.50 with 0-sample error!
        left_switch_s2 = first_frame_at_or_above(left, 0.70, 287990)
        right_switch_s2 = first_frame_at_or_above(right, 0.45, 287990)
        assert left_switch_s2 == 288000 and right_switch_s2 == 288000, (left_switch_s2, right_switch_s2)
        assert abs(left[287999]) < 1e-6 and abs(left[288000] - 0.75) < 0.02
        assert abs(right[287999]) < 1e-6 and abs(right[288000] - 0.50) < 0.02

        # S2's 2nd loop pulse fires at 336000 (beat 14), then at exact sample 384000 (beat 16) 'stop' suppresses S2's 3rd loop pulse completely!
        assert abs(left[335999]) < 1e-6 and left[336001] > 0.01 and abs(left[336040] - 0.75) < 0.02
        assert abs(right[335999]) < 1e-6 and right[336001] > 0.008 and abs(right[336040] - 0.50) < 0.02
        assert max(abs(x) for x in left[384000:]) < 1e-6 and max(abs(x) for x in right[384000:]) < 1e-6

        return {
            "s0ToS1LeftSample": left_switch_s1,
            "s0ToS1RightSample": right_switch_s1,
            "interTrackSkewSamples": abs(left_switch_s1 - right_switch_s1),
            "s1ToS2Sample": left_switch_s2,
            "stopExactSample": 384000,
        }


def gate5_export_consistency(exe: Path) -> dict:
    with native_host(exe, inputs=True, audio_config={}) as h:
        h.edit("tempo.set", {"beat": 0, "bpm": 120})  # 0.5 beat = 12,000 samples (250 ms)
        t1 = h.edit("track.add", {"name": "Export Sync", "kind": "audio"})["trackId"]
        scenes = [h.edit("scene.save", {"name": f"Row {i}"})["sceneId"] for i in range(3)]
        levels = [0.25, 0.50, 0.75]
        wavs = [const_wav(h.workspace / f"exp_{i}.wav", lvl, seconds=2.0) for i, lvl in enumerate(levels)]
        cell_ids = populate_audio_cells(h, t1, scenes, wavs, length_beats=0.5, loop=True)

        h.edit("scene.follow_seed", {"seed": 135792468})
        for sid in scenes:
            h.edit("scene.follow_set", {
                "sceneId": sid, "trackId": t1,
                "actionA": "next", "actionB": "other", "chanceA": 0.55,
                "linked": True, "loops": 1,
            })

        # 1. Live playback + scene capture over 12 windows (6.0 beats)
        h.edit("transport.seek", {"beat": 0})
        h.edit("scene.capture_begin")
        launch_res = h.edit("scene.launch", {"sceneId": scenes[0], "quantize": "immediate"})
        launch_beat = launch_res["beat"]
        advance(h, launch_beat + 6.4)
        h.edit("scene.capture_end")
        h.edit("transport.stop")

        written = h.edit("scene.capture_write", {"startBeat": 64})
        captured_clips = sorted(
            [c for c in h.track(t1)["clips"] if c["id"] in written["clipIds"]],
            key=lambda c: c["startBeat"],
        )
        assert captured_clips, "Scene capture produced no clips"
        cap_first = captured_clips[0]["startBeat"]
        # Render the captured timeline range [cap_first, cap_first + 6] to read the exact live performance sequence, then undo it!
        live_left, _, _ = render_stereo(h, start_beat=cap_first, end_beat=cap_first + 6.0)
        live_seq = [classify_level(live_left[w * 12000 + 6000], levels) for w in range(12)]
        h.edit("edit.undo")  # Remove written capture clips cleanly

        # 2. Offline Mix Export (render.start with sceneId)
        mix_left, _, _ = render_stereo(h, start_beat=0, end_beat=6, scene_id=scenes[0])
        mix_seq = [classify_level(mix_left[w * 12000 + 6000], levels) for w in range(12)]

        # 3. Offline Stem Export (render.stems with sceneId)
        stem_job = wait_for_job(h.client, h.edit("render.stems", {
            "mode": "tracks", "sceneId": scenes[0], "startBeat": 0, "endBeat": 6,
            "sampleRate": RATE, "bitDepth": 32, "format": "wav", "includeMix": False,
        })["jobId"])
        assert stem_job.get("ok"), stem_job
        _, stem_interleaved = float_wav(Path(stem_job["files"][0]["path"]))
        stem_left = stem_interleaved[0::2]
        stem_seq = [classify_level(stem_left[w * 12000 + 6000], levels) for w in range(12)]

        # 4. Track Bounce (track.bounce with sceneId)
        bounce_job = wait_for_job(h.client, h.edit("track.bounce", {
            "trackId": t1, "sceneId": scenes[0], "startBeat": 0, "endBeat": 6, "muteSource": False,
        })["jobId"])
        assert bounce_job.get("ok"), bounce_job
        _, bounce_interleaved = float_wav(Path(bounce_job["path"]))
        bounce_left = bounce_interleaved[0::2]
        bounce_seq = [classify_level(bounce_left[w * 12000 + 6000], levels) for w in range(12)]
        h.edit("edit.undo")

        # 5. Track Freeze (track.freeze with sceneId)
        freeze_job = wait_for_job(h.client, h.edit("track.freeze", {
            "trackId": t1, "sceneId": scenes[0], "endBeat": 6,
        })["jobId"])
        assert freeze_job.get("ok"), freeze_job
        _, freeze_interleaved = float_wav(Path(freeze_job["path"]))
        freeze_left = freeze_interleaved[0::2]
        freeze_seq = [classify_level(freeze_left[w * 12000 + 6000], levels) for w in range(12)]
        h.edit("track.unfreeze", {"trackId": t1})

        assert len(set(mix_seq)) >= 2, f"Sequence was degenerate: {mix_seq}"
        assert live_seq == mix_seq == stem_seq == bounce_seq == freeze_seq, {
            "live": live_seq, "mix": mix_seq, "stems": stem_seq, "bounce": bounce_seq, "freeze": freeze_seq,
        }

        return {
            "sequence": mix_seq,
            "capturedClipCount": len(captured_clips),
            "cellIdsCount": len(cell_ids),
            "allExportsMatchLive": True,
        }


def gate6_midi_note_probability(exe: Path) -> dict:
    with native_host(exe) as h:
        # 240 BPM -> 12,000 samples/beat; 0.25 beat = 3,000 samples (62.5 ms) per note slot.
        h.edit("tempo.set", {"beat": 0, "bpm": 240})
        track = h.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "Prob Kit"})["trackId"]
        h.edit("track.gain", {"trackId": track, "db": 0})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        hit_wav = const_wav(h.workspace / "vel_probe.wav", 0.80, seconds=0.04, pulse_frames=256)
        h.edit("drum.pad_set", {"trackId": track, "note": 60, "path": str(hit_wav), "gainDb": 0})

        def slot_peak(samples: list[float], slot_idx: int) -> float:
            s0 = slot_idx * 3000
            return max(abs(x) for x in samples[s0:s0 + 1500])

        # Calibrate exact peak amplitude for velocity=100, chance=1.0, velocityRange=0
        cal_clip = h.edit("midi.add", {
            "trackId": track, "startBeat": 0, "lengthBeats": 1,
            "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": 0.1, "velocity": 100}],
        })["clipId"]
        cal_left, _, legacy_wav_1 = render_stereo(h, start_beat=0, end_beat=1)
        peak_v100 = slot_peak(cal_left, 0)
        legacy_sha_baseline = wav_audio_sha256(legacy_wav_1)
        assert peak_v100 > 0.1, peak_v100
        h.edit("clip.delete", {"clipIds": [cal_clip]})

        # 6a. 1000 notes at chance=0.5 -> played count in 50% ± 4% (460..540), deterministic across runs
        notes_1000 = [{"pitch": 60, "startBeat": i * 0.25, "lengthBeats": 0.1, "velocity": 100, "chance": 0.5}
                      for i in range(1000)]
        prob_clip = h.edit("midi.add", {
            "trackId": track, "startBeat": 0, "lengthBeats": 250, "seed": 2026, "notes": notes_1000,
        })["clipId"]
        left_run1, _, wav_run1 = render_stereo(h, start_beat=0, end_beat=250)
        left_run2, _, wav_run2 = render_stereo(h, start_beat=0, end_beat=250)
        sha_run1 = wav_audio_sha256(wav_run1)
        sha_run2 = wav_audio_sha256(wav_run2)
        played_mask_1 = [slot_peak(left_run1, i) > peak_v100 * 0.5 for i in range(1000)]
        played_count = sum(played_mask_1)
        assert 460 <= played_count <= 540, f"Played {played_count}/1000 outside 50% ± 4%"
        assert sha_run1 == sha_run2, "Same clip seed did not render bit-identically"

        # Reroll seed -> different played mask, still ~50%
        reroll_res = h.edit("midi.note_chance_set", {"clipId": prob_clip, "reroll": True})
        assert reroll_res["seed"] != 2026
        left_reroll, _, _ = render_stereo(h, start_beat=0, end_beat=250)
        played_mask_reroll = [slot_peak(left_reroll, i) > peak_v100 * 0.5 for i in range(1000)]
        assert played_mask_reroll != played_mask_1
        h.edit("clip.delete", {"clipIds": [prob_clip]})

        # 6b. Looped scene cell MIDI clip with chance=0.5 evaluates independent note coin flips per loop cycle!
        loop_scene = h.edit("scene.save", {"name": "Loop Prob"})["sceneId"]
        loop_cell = h.edit("scene.cell_set", {"sceneId": loop_scene, "trackId": track, "lengthBeats": 1.0, "loop": True})["clipId"]
        h.edit("midi.set_notes", {
            "clipId": loop_cell, "seed": 77,
            "notes": [{"pitch": 60, "startBeat": i * 0.25, "lengthBeats": 0.1, "velocity": 100, "chance": 0.5} for i in range(4)],
        })
        loop_left, _, _ = render_stereo(h, start_beat=0, end_beat=16, scene_id=loop_scene)
        cycle_patterns = [
            tuple(slot_peak(loop_left, c * 4 + i) > peak_v100 * 0.5 for i in range(4))
            for c in range(16)
        ]
        assert len(set(cycle_patterns)) >= 4, f"Looped clip did not vary across cycles: {cycle_patterns}"

        # 6c. velocityRange bounds & uniformity: base velocity=70, velocityRange=-30 -> uniform integers in [40..70]
        vel_notes = [{"pitch": 60, "startBeat": i * 0.25, "lengthBeats": 0.1, "velocity": 70, "velocityRange": -30}
                     for i in range(400)]
        vel_clip = h.edit("midi.add", {
            "trackId": track, "startBeat": 0, "lengthBeats": 100, "seed": 4242, "notes": vel_notes,
        })["clipId"]
        vel_left, _, _ = render_stereo(h, start_beat=0, end_beat=100)
        velocities = [round(slot_peak(vel_left, i) / peak_v100 * 100) for i in range(400)]
        assert min(velocities) >= 40 and max(velocities) <= 70, (min(velocities), max(velocities))
        assert len(set(velocities)) >= 25, len(set(velocities))
        mean_vel = sum(velocities) / len(velocities)
        assert 52.0 <= mean_vel <= 58.0, mean_vel

        # Positive velocityRange clamping at 127: velocity=110, velocityRange=+40 -> [110..127]
        h.edit("midi.set_notes", {
            "clipId": vel_clip, "seed": 9090,
            "notes": [{"pitch": 60, "startBeat": i * 0.25, "lengthBeats": 0.1, "velocity": 110, "velocityRange": 40}
                      for i in range(120)],
        })
        clamp_left, _, _ = render_stereo(h, start_beat=0, end_beat=30)
        clamp_vels = [round(slot_peak(clamp_left, i) / peak_v100 * 100) for i in range(120)]
        assert min(clamp_vels) >= 110 and max(clamp_vels) <= 127 and 127 in clamp_vels, (min(clamp_vels), max(clamp_vels))
        h.edit("clip.delete", {"clipIds": [vel_clip]})

        # 6d. Legacy compatibility: setting chance=0.5, velocityRange=25 and then resetting to chance=1.0, velocityRange=0
        # produces 100% bit-identical audio to the untouched calibration clip!
        leg_clip = h.edit("midi.add", {
            "trackId": track, "startBeat": 0, "lengthBeats": 1,
            "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": 0.1, "velocity": 100, "chance": 0.5, "velocityRange": 25}],
        })["clipId"]
        h.edit("midi.note_chance_set", {"clipId": leg_clip, "chance": 1.0, "velocityRange": 0, "seed": 0})
        _, _, legacy_wav_after = render_stereo(h, start_beat=0, end_beat=1)
        assert wav_audio_sha256(legacy_wav_after) == legacy_sha_baseline

        return {
            "playedOf1000AtHalfChance": played_count,
            "sameClipSeedBitIdentical": sha_run1 == sha_run2,
            "distinctLoopCyclePatterns": len(set(cycle_patterns)),
            "velocityRangeMin": min(velocities),
            "velocityRangeMax": max(velocities),
            "velocityRangeMean": round(mean_vel, 2),
            "legacyBitIdentical": True,
        }


def gate7_persistence_and_live_safety(exe: Path) -> dict:
    # Part A: Undo, redo, save, and reopen round-trip
    with native_host(exe) as h:
        h.edit("tempo.set", {"beat": 0, "bpm": 120})
        t_audio = h.edit("track.add", {"name": "Persist Audio", "kind": "audio"})["trackId"]
        t_midi = h.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "Persist MIDI"})["trackId"]
        hit_wav = const_wav(h.workspace / "persist_hit.wav", 0.6, seconds=0.2, pulse_frames=256)
        h.edit("drum.pad_set", {"trackId": t_midi, "note": 60, "path": str(hit_wav)})

        s0 = h.edit("scene.save", {"name": "Persist S0"})["sceneId"]
        s1 = h.edit("scene.save", {"name": "Persist S1"})["sceneId"]
        populate_audio_cells(h, t_audio, [s0, s1], [
            const_wav(h.workspace / "p0.wav", 0.3, seconds=2.0),
            const_wav(h.workspace / "p1.wav", 0.7, seconds=2.0),
        ], length_beats=2.0, loop=True)

        mclip = h.edit("midi.add", {
            "trackId": t_midi, "startBeat": 0, "lengthBeats": 4, "seed": 555,
            "notes": [{"pitch": 60, "startBeat": i * 0.5, "lengthBeats": 0.2, "velocity": 90,
                       "chance": 0.6, "velocityRange": -15} for i in range(8)],
        })["clipId"]

        h.edit("scene.follow_seed", {"seed": 7654321})
        h.edit("scene.follow_set", {"sceneId": s0, "bars": 1, "actionA": "next", "actionB": "again", "chanceA": 0.75})
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t_audio, "actionA": "next", "actionB": "other",
                                    "chanceA": 0.65, "linked": False, "followBeats": 1.0, "loops": 2})

        def capture_settings():
            st = h.read()
            sc = h.read("scene.get")
            mc = next(c for c in h.track(t_midi)["clips"] if c["id"] == mclip)
            return {
                "followSeed": st.get("sceneFollowSeed"),
                "sceneGetSeed": sc.get("followSeed"),
                "sceneFollow": sc["scenes"][0]["follow"],
                "cellFollow": sc["scenes"][0]["cells"][0]["follow"],
                "clipSeed": mc.get("seed"),
                "notes": mc.get("notes"),
            }

        expected_settings = capture_settings()
        _, _, pre_save_scene_wav = render_stereo(h, start_beat=0, end_beat=4, scene_id=s0)
        _, _, pre_save_midi_wav = render_stereo(h, start_beat=0, end_beat=4)
        pre_scene_sha = wav_audio_sha256(pre_save_scene_wav)
        pre_midi_sha = wav_audio_sha256(pre_save_midi_wav)

        # Undo cell follow, scene follow, follow seed, and midi.add -> then redo all 4!
        h.edit("edit.undo")
        assert not h.read("scene.get")["scenes"][0]["cells"][0]["follow"]["enabled"]
        h.edit("edit.undo")
        assert not h.read("scene.get")["scenes"][0]["follow"]["enabled"]
        h.edit("edit.undo")
        assert h.read()["sceneFollowSeed"] == 0
        h.edit("edit.redo")
        h.edit("edit.redo")
        h.edit("edit.redo")
        assert stable(capture_settings()) == stable(expected_settings)

        # Save, switch to a brand-new blank project, and reopen!
        project_path = h.read()["projectPath"]
        h.edit("project.save")
        h.edit("project.new", {"name": "BlankCheck"})
        assert h.read().get("sceneFollowSeed", 0) == 0
        h.edit("project.open", {"path": project_path})
        assert stable(capture_settings()) == stable(expected_settings)

        _, _, post_open_scene_wav = render_stereo(h, start_beat=0, end_beat=4, scene_id=s0)
        _, _, post_open_midi_wav = render_stereo(h, start_beat=0, end_beat=4)
        assert wav_audio_sha256(post_open_scene_wav) == pre_scene_sha
        assert wav_audio_sha256(post_open_midi_wav) == pre_midi_sha

    # Part B: Live playback follow-action edits with zero audio callback overruns and zero discontinuities
    with native_host(exe, inputs=True, audio_config={}) as h:
        h.edit("tempo.set", {"beat": 0, "bpm": 120})  # 1 beat = 0.5s = 24,000 samples
        t1 = h.edit("track.add", {"name": "Live Follow", "kind": "audio"})["trackId"]
        s0 = h.edit("scene.save", {"name": "Loop Low"})["sceneId"]
        s1 = h.edit("scene.save", {"name": "Switch High"})["sceneId"]
        levels = [0.25, 0.75]
        populate_audio_cells(h, t1, [s0, s1], [
            const_wav(h.workspace / "live_low.wav", levels[0], seconds=2.0),
            const_wav(h.workspace / "live_hi.wav", levels[1], seconds=2.0),
        ], length_beats=2.0, loop=True)

        # Initially s0 repeats itself ('again' every 2 beats); s1 stays ('again' every 2 beats).
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t1, "action": "again", "linked": True, "loops": 1})
        h.edit("scene.follow_set", {"sceneId": s1, "trackId": t1, "action": "again", "linked": True, "loops": 1})

        h.edit("transport.seek", {"beat": 0})
        baseline = device_metrics(h)
        first_frame = baseline["frames"]
        h.edit("scene.capture_begin")
        launch_beat = h.edit("scene.launch", {"sceneId": s0, "quantize": "immediate"})["beat"]

        # Wait until mid-cycle (past launch_beat + 0.6, well before the beat-2 boundary), then mutate live!
        advance(h, launch_beat + 0.6)
        h.edit("scene.follow_set", {"sceneId": s0, "trackId": t1, "action": "next", "linked": True, "loops": 1})
        for i in range(10):
            h.edit("scene.follow_seed", {"seed": 1000 + i})
            time.sleep(0.015)
        assert h.read()["playing"], "Live follow edits interrupted transport playback"

        # Advance past the transition boundary (launch_beat + 3.2) so s0 finishes its 2-beat cycle and switches to s1!
        advance(h, launch_beat + 3.4)
        h.edit("scene.capture_end")
        final = finish_capture(h)
        blocks = capture_blocks(h, first_frame)
        cont = continuity(blocks)

        overruns = final["callbackOverruns"] - baseline["callbackOverruns"]
        assert overruns == 0 and final["captureOverflows"] == 0, final

        written = h.edit("scene.capture_write", {"startBeat": 32})
        runs = sorted(
            [c for c in h.track(t1)["clips"] if c["id"] in written["clipIds"]],
            key=lambda c: c["startBeat"],
        )
        # First captured clip is s0 (~2.0 beats), second captured clip is s1 (~1.4+ beats) triggered on the next transition!
        assert len(runs) >= 2 and abs(runs[0]["lengthBeats"] - 2.0) < 0.05, runs
        # The live edit must take effect on the very next boundary: the second run starts
        # exactly where the first ends and plays the other scene's file (s1), not s0 again.
        assert abs(runs[1]["startBeat"] - runs[0]["startBeat"] - 2.0) < 0.05, runs
        origin = lambda c: next((c[k] for k in ("source", "file", "sourcePath", "path", "name") if c.get(k)), None)
        assert origin(runs[0]) and origin(runs[1]) and origin(runs[0]) != origin(runs[1]), runs

        return {
            "undoRedoSaveReopenBitIdentical": True,
            "liveTransitionClipLengths": [round(r["lengthBeats"], 4) for r in runs],
            "callbackOverruns": overruns,
            "captureOverflows": final["captureOverflows"],
            "continuityBlockCount": cont["blockCount"],
            "maximumCallbackMicros": final["maxProcessingMicros"],
        }


def gate8_mcp_e2e(exe: Path) -> dict:
    async def run_mcp(endpoint_path: Path) -> dict:
        env = dict(os.environ)
        env["AFM_DISABLE_HARDWARE_MIDI"] = "1"
        env["AI_FOR_MUSIC_ENDPOINT"] = str(endpoint_path)
        params = StdioServerParameters(
            command=sys.executable,
            args=[str((ROOT / "ai/mcp_server.py").resolve())],
            env=env,
        )
        async with stdio_client(params) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream) as client:
                await client.initialize()
                tools_resp = await client.list_tools()
                tool_names = {t.name for t in tools_resp.tools}
                assert {"scene.follow_set", "scene.follow_seed", "midi.note_chance_set"} <= tool_names

                async def ok_call(name: str, arguments: dict) -> dict:
                    res = await client.call_tool(name, arguments)
                    assert not res.isError, f"{name} failed: {res.content}"
                    return json.loads(res.content[0].text)

                async def bad_call(name: str, arguments: dict) -> str:
                    res = await client.call_tool(name, arguments)
                    assert res.isError, f"Expected {name}({arguments}) to fail validation"
                    return res.content[0].text

                grid = await ok_call("get_scene_grid", {})
                scene_id = grid["scenes"][0]["id"]
                track_id = grid["scenes"][0]["cells"][0]["track_id"]
                cell_clip_id = grid["scenes"][0]["cells"][0]["clip"]["id"]

                seeded = await ok_call("scene.follow_seed", {"seed": 998877})
                assert seeded["seed"] == 998877

                cell_res = await ok_call("scene.follow_set", {
                    "scene_id": scene_id, "track_id": track_id,
                    "action_a": "next", "action_b": "again", "chance_a": 0.8,
                    "linked": False, "follow_beats": 2.0, "loops": 2,
                })
                assert cell_res["follow"]["action_a"] == "next" and cell_res["follow"]["loops"] == 2

                row_res = await ok_call("scene.follow_set", {
                    "scene_id": scene_id, "action": "next", "bars": 2,
                })
                assert row_res["follow"]["bars"] == 2

                chance_res = await ok_call("midi.note_chance_set", {
                    "clip_id": cell_clip_id, "chance": 0.5, "velocity_range": 16, "seed": 1234,
                })
                assert chance_res["seed"] == 1234 and chance_res["changed_notes"] == 2

                notes_after = await ok_call("get_clip_notes", {"clip_id": cell_clip_id})
                assert notes_after["seed"] == 1234
                assert all(n["chance"] == 0.5 and n["velocity_range"] == 16 for n in notes_after["notes"])

                rendered = await ok_call("render_and_analyze", {"scene_id": scene_id, "end_beat": 4.0})
                assert Path(rendered["path"]).exists()

                rev_before = (await ok_call("get_scene_grid", {}))["revision"]
                for invalid_tool, invalid_args in [
                    ("scene.follow_set", {"scene_id": scene_id, "track_id": track_id, "bars": 2, "action": "next"}),
                    ("scene.follow_set", {"scene_id": scene_id, "follow_beats": 2.0, "action": "next"}),
                    ("scene.follow_set", {"scene_id": scene_id, "chance_a": 1.5, "action": "next"}),
                    ("scene.follow_seed", {"seed": -5}),
                    ("scene.follow_seed", {"seed": 10, "reroll": True}),
                    ("midi.note_chance_set", {"clip_id": cell_clip_id, "chance": 2.0}),
                    ("midi.note_chance_set", {"clip_id": cell_clip_id, "velocity_range": -200}),
                    ("midi.note_chance_set", {"clip_id": cell_clip_id, "chance": 0.5, "note_indices": [99]}),
                ]:
                    await bad_call(invalid_tool, invalid_args)
                rev_after = (await ok_call("get_scene_grid", {}))["revision"]
                assert rev_after == rev_before, (rev_before, rev_after)

                return {
                    "toolCount": len(tool_names),
                    "verifiedTools": ["scene.follow_set", "scene.follow_seed", "midi.note_chance_set"],
                    "invalidRejectionsVerified": 8,
                }

    with native_host(exe) as h:
        track = h.edit("plugin.builtin", {"newTrack": True, "type": "4osc", "name": "MCP Synth"})["trackId"]
        s0 = h.edit("scene.save", {"name": "MCP S0"})["sceneId"]
        s1 = h.edit("scene.save", {"name": "MCP S1"})["sceneId"]
        for sid, pitch in ((s0, 60), (s1, 67)):
            cid = h.edit("scene.cell_set", {"sceneId": sid, "trackId": track, "lengthBeats": 2.0, "loop": True})["clipId"]
            h.edit("midi.set_notes", {
                "clipId": cid,
                "notes": [
                    {"pitch": pitch, "startBeat": 0.0, "lengthBeats": 0.5, "velocity": 100},
                    {"pitch": pitch + 4, "startBeat": 1.0, "lengthBeats": 0.5, "velocity": 100},
                ],
            })
        return asyncio.run(run_mcp(h.workspace / ".runtime/session.json"))


@realtime_suite("gate5_export_consistency", "gate7_persistence_and_live_safety")
def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", help="Comma-separated gate names")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/follow-actions.json")
    args = parser.parse_args()

    cases = {
        "gate1_exact_switching": lambda: gate1_exact_switching(args.exe),
        "gate2_probability_and_seed": lambda: gate2_probability_and_seed(args.exe),
        "gate3_all_actions": lambda: gate3_all_actions(args.exe),
        "gate4_scene_follow": lambda: gate4_scene_follow(args.exe),
        "gate5_export_consistency": lambda: gate5_export_consistency(args.exe),
        "gate6_midi_note_probability": lambda: gate6_midi_note_probability(args.exe),
        "gate7_persistence_and_live_safety": lambda: gate7_persistence_and_live_safety(args.exe),
        "gate8_mcp_e2e": lambda: gate8_mcp_e2e(args.exe),
    }
    selected = args.only.split(",") if args.only else list(cases)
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
        print("START follow-actions", name, flush=True)
        started = time.monotonic()
        try:
            report["cases"][name] = {"passed": True, "metrics": cases[name]()}
        except Exception:
            report["cases"][name] = {"passed": False, "error": traceback.format_exc()}
        report["cases"][name]["seconds"] = round(time.monotonic() - started, 3)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print("DONE follow-actions", name, report["cases"][name]["passed"], flush=True)

    report["passed"] = all(row["passed"] for row in report["cases"].values())
    report["complete"] = set(selected) == set(cases)
    report["unverified"] = [name for name in cases if name not in selected]
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
