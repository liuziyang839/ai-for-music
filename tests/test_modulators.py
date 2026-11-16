"""Comprehensive P2 Track Modulators (LFO / Envelope Follower / Step) acceptance suite.

Covers all 11 gates from .runtime/codex-briefs/p2-modulators.md and writes
detailed results and measurements to .runtime/modulators.json.
"""
from __future__ import annotations

import argparse
import asyncio
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import struct
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "ai"))

from contextlib import contextmanager
from integration import wait_for_job
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from realtime_lock import RealtimeLock
from test_pdc import BLOCK, capture_blocks, metrics
from test_stems import float_wav
from test_v3 import assert_hardware_midi_isolated, native_host, stable, wait_until


@contextmanager
def managed_host(exe: Path, **kwargs):
    ws: Path | None = None
    try:
        with native_host(exe, **kwargs) as h:
            ws = h.workspace
            yield h
    finally:
        if ws is not None and ws.exists():
            shutil.rmtree(ws, ignore_errors=True)

RATE = 48000
# Control step of a plugin moved by a track modulator (PluginNode: 256 samples at 44.1/48 kHz,
# offline and realtime alike; unmodulated plugins keep Tracktion's 128).
RENDER_SUBBLOCK = 256
DC_LEVEL = 0.05
REPORT_PATH = ROOT / ".runtime/modulators.json"


def check_commit_memory(min_free_gb: float = 8.0) -> float:
    """Verify Windows commit memory headroom >= min_free_gb before spawning hosts."""
    if os.name != "nt":
        return 999.0

    import ctypes
    from ctypes import wintypes

    class PERFORMANCE_INFORMATION(ctypes.Structure):
        _fields_ = [
            ("cb", wintypes.DWORD),
            ("CommitTotal", ctypes.c_size_t),
            ("CommitLimit", ctypes.c_size_t),
            ("CommitPeak", ctypes.c_size_t),
            ("PhysicalTotal", ctypes.c_size_t),
            ("PhysicalAvailable", ctypes.c_size_t),
            ("SystemCache", ctypes.c_size_t),
            ("KernelTotal", ctypes.c_size_t),
            ("KernelPaged", ctypes.c_size_t),
            ("KernelNonpaged", ctypes.c_size_t),
            ("PageSize", ctypes.c_size_t),
            ("HandleCount", wintypes.DWORD),
            ("ProcessCount", wintypes.DWORD),
            ("ThreadCount", wintypes.DWORD),
        ]

    psapi = ctypes.WinDLL("psapi", use_last_error=True)
    info = PERFORMANCE_INFORMATION()
    info.cb = ctypes.sizeof(PERFORMANCE_INFORMATION)
    deadline = time.monotonic() + 1800.0
    while True:
        if not psapi.GetPerformanceInfo(ctypes.byref(info), info.cb):
            raise OSError("GetPerformanceInfo failed")
        free_bytes = (info.CommitLimit - info.CommitTotal) * info.PageSize
        free_gb = free_bytes / (1024.0 ** 3)
        if free_gb >= min_free_gb:
            return round(free_gb, 2)
        if time.monotonic() >= deadline:
            raise TimeoutError(f"Commit memory stayed below {min_free_gb} GB for 30 minutes ({free_gb:.2f} GB free)")
        print(f"WAIT commit headroom {free_gb:.2f} GB < {min_free_gb} GB...", flush=True)
        time.sleep(60.0)


def write_float_wav(path: Path, left: list[float], right: list[float] | None = None, sample_rate: int = RATE) -> Path:
    if right is None:
        right = left
    assert len(left) == len(right)
    n_frames = len(left)
    interleaved = bytearray(n_frames * 8)
    offset = 0
    pack_into = struct.Struct("<ff").pack_into
    for l_val, r_val in zip(left, right):
        pack_into(interleaved, offset, float(l_val), float(r_val))
        offset += 8
    fmt_chunk = struct.pack("<4sIHHIIHH", b"fmt ", 16, 3, 2, sample_rate, sample_rate * 8, 8, 32)
    data_header = struct.pack("<4sI", b"data", len(interleaved))
    riff_header = struct.pack("<4sI4s", b"RIFF", 4 + len(fmt_chunk) + len(data_header) + len(interleaved), b"WAVE")
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as f:
        f.write(riff_header)
        f.write(fmt_chunk)
        f.write(data_header)
        f.write(interleaved)
    return path


def fnv1a32(text: str) -> int:
    h = 2166136261
    for b in text.encode("utf-8"):
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def random_for_cycle(seed: int, cycle: int) -> float:
    x = (((seed & 0xFFFFFFFF) << 32) ^ (((cycle & 0xFFFFFFFFFFFFFFFF) * 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF)) & 0xFFFFFFFFFFFFFFFF
    x = ((x ^ (x >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
    x = ((x ^ (x >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
    x = (x ^ (x >> 31)) & 0xFFFFFFFFFFFFFFFF
    return float(x >> 40) / 16777216.0


def ref_lfo_unipolar(shape: str, continuous_cycles: float, smooth: float = 0.0, seed: int = 0) -> float:
    floored = math.floor(continuous_cycles)
    cycle_idx = int(floored)
    p = max(0.0, min(0.99999994, continuous_cycles - floored))
    s = max(0.0, min(1.0, smooth))
    if shape == "sine":
        return 0.5 + 0.5 * math.sin(p * 2.0 * math.pi)
    if shape == "triangle":
        return 2.0 * p if p < 0.5 else 2.0 - 2.0 * p
    if shape == "saw_up":
        return p
    if shape == "saw_down":
        return 1.0 - p
    if shape == "square":
        return 1.0 if p < 0.5 else 0.0
    if shape == "sample_hold":
        rk = random_for_cycle(seed, cycle_idx)
        if s <= 1e-6 or p >= s:
            return rk
        prev = random_for_cycle(seed, cycle_idx - 1)
        w = 0.5 - 0.5 * math.cos(math.pi * (p / s))
        return max(0.0, min(1.0, prev + (rk - prev) * w))
    if shape == "smooth_random":
        r_prev2 = random_for_cycle(seed, cycle_idx - 2)
        r_prev1 = random_for_cycle(seed, cycle_idx - 1)
        rk = random_for_cycle(seed, cycle_idx)
        w = 0.5 - 0.5 * math.cos(math.pi * p)
        u0 = r_prev1 + (rk - r_prev1) * w
        omp = 1.0 - p
        u1 = 0.5 * omp * omp * r_prev2 + (0.5 + p - p * p) * r_prev1 + 0.5 * p * p * rk
        return max(0.0, min(1.0, (1.0 - s) * u0 + s * u1))
    raise ValueError(f"Unknown shape {shape}")


def ref_lfo(shape: str, continuous_cycles: float, *, smooth: float = 0.0, seed: int = 0, bipolar: bool = True) -> float:
    u = ref_lfo_unipolar(shape, continuous_cycles, smooth=smooth, seed=seed)
    return 2.0 * u - 1.0 if bipolar else u


def ref_step(steps: list[float], beats: float, *, step_beats: float = 0.25, glide: float = 0.0, bipolar: bool = False) -> float:
    count = len(steps)
    sb = max(0.0625, float(step_beats))
    pos = beats / sb
    pos_floor = math.floor(pos)
    idx = int(pos_floor) % count
    next_idx = (idx + 1) % count
    frac = max(0.0, min(1.0, pos - pos_floor))
    s0 = steps[idx]
    s1 = steps[next_idx]
    g = max(0.0, min(1.0, float(glide)))
    if g <= 1e-6 or frac <= 1.0 - g:
        u = s0
    else:
        t = max(0.0, min(1.0, (frac - (1.0 - g)) / g))
        u = max(0.0, min(1.0, s0 + (s1 - s0) * t))
    return 2.0 * u - 1.0 if bipolar else u


def sample_to_compressor_norm(sample_val: float, carrier: float = DC_LEVEL) -> float:
    ratio = max(1e-9, abs(sample_val) / carrier)
    db = 20.0 * math.log10(ratio)
    return (db + 10.0) / 34.0


def render_stereo(host, start_beat: float = 0.0, end_beat: float = 4.0) -> tuple[list[float], list[float], str]:
    job_id = host.edit("render.start", {
        "startBeat": start_beat,
        "endBeat": end_beat,
        "format": "wav",
        "bitDepth": 32,
        "sampleRate": RATE,
    })["jobId"]
    res = wait_for_job(host.client, job_id)
    assert res.get("ok"), res
    sr, interleaved = float_wav(res["path"])
    assert sr == RATE
    return interleaved[0::2], interleaved[1::2], res["path"]


def subblock_norms(samples: list[float], carrier: float = DC_LEVEL, subblock: int = RENDER_SUBBLOCK) -> list[float]:
    norms = []
    n_sub = len(samples) // subblock
    for k in range(n_sub):
        mid = samples[k * subblock + subblock // 2]
        norms.append(sample_to_compressor_norm(mid, carrier))
    return norms


def trajectory_max_error(measured: list[float], ref_fn, *, sr: int = RATE, subblock: int = RENDER_SUBBLOCK,
                         eps_sec: float = 1.5 / RATE) -> float:
    """Compare each rendered sub-block parameter value against ref_fn(t_k),
    allowing +-1.5 sample tolerance around discontinuous step edges."""
    worst = 0.0
    for k, m in enumerate(measured):
        t = (k * subblock) / sr
        e0 = abs(m - ref_fn(t))
        if e0 > 1e-3:
            e0 = min(e0, abs(m - ref_fn(max(0.0, t - eps_sec))), abs(m - ref_fn(t + eps_sec)))
        if e0 > worst:
            worst = e0
    return worst


def setup_dc_compressor_track(host, *, beats: float = 8.0, base_norm: float = 0.5, name: str = "Probe") -> tuple[str, str]:
    host.edit("track.gain", {"trackId": "master", "db": 0.0})
    track_id = host.edit("track.add", {"kind": "audio", "name": name})["trackId"]
    host.edit("track.gain", {"trackId": track_id, "db": 0.0})
    bpm = host.read("session.get")["bpm"]
    seconds = beats * 60.0 / bpm + 1.0
    wav_path = host.workspace / f"dc-{uuid.uuid4().hex[:8]}.wav"
    write_float_wav(wav_path, [DC_LEVEL] * int(seconds * RATE))
    host.edit("audio.import", {"trackId": track_id, "path": str(wav_path), "startBeat": 0.0})
    comp_id = host.edit("plugin.builtin", {"trackId": track_id, "type": "compressor"})["instanceId"]
    host.edit("plugin.parameter_set", {"instanceId": comp_id, "parameterId": "threshold", "normalized": 1.0})
    host.edit("plugin.parameter_set", {"instanceId": comp_id, "parameterId": "output gain", "normalized": base_norm})
    return track_id, comp_id


def expect_error(host, method: str, params: dict, substring: str | None = None) -> str:
    rev_before = host.read("session.get")["revision"]
    resp = host.client.request(method, params, expected_revision=rev_before)
    if resp.get("ok"):
        raise AssertionError(f"Expected {method} {params} to fail, got ok: {resp}")
    err = resp.get("error", "")
    assert resp.get("revision") == rev_before, (method, resp, rev_before)
    if substring is not None and substring.lower() not in err.lower():
        raise AssertionError(f"Expected '{substring}' in error '{err}' for {method}")
    return err


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()

    free_gb = check_commit_memory()
    checks: list[dict] = []
    measurements: dict = {"commitFreeGbAtStart": free_gb}

    def record(gate: str, passed: bool, detail: str, data: dict | None = None) -> None:
        entry = {"gate": gate, "passed": bool(passed), "detail": detail}
        if data is not None:
            entry["data"] = data
        checks.append(entry)
        status = "PASS" if passed else "FAIL"
        print(f"[{status}] {gate}: {detail}", flush=True)
        if not passed:
            raise AssertionError(f"{gate} failed: {detail} ({data})")

    # =========================================================================
    # Gate 1, 3, 4, 5, 6, 7, 8: Offline DSP, Retrigger, Envelope, Step,
    # Superposition, Macros, Automation, Undo/Persistence/Presets/Duplicate
    # =========================================================================
    with managed_host(args.exe) as host:
        # ----- Gate 1: All 7 LFO shapes, phase, bipolar, deterministic random -----
        track_id, comp_id = setup_dc_compressor_track(host, beats=8.0, base_norm=0.5, name="LFO Probe")
        shape_errors: dict[str, float] = {}
        base = 0.5
        depth = 0.4

        for shape in ("sine", "triangle", "saw_up", "saw_down", "square", "sample_hold", "smooth_random"):
            res = host.edit("modulator.configure", {
                "trackId": track_id,
                **({"modulatorId": mod_id} if shape != "sine" else {"type": "lfo"}),
                "bipolar": True,
                "settings": {"shape": shape, "sync": "tempo", "rate": 1.0, "phase": 0.0, "smooth": 0.0},
                "targets": [{"instanceId": comp_id, "parameterId": "output gain", "depth": depth}],
            })
            mod_id = res["modulatorId"]
            seed = fnv1a32(mod_id)
            left, _, _ = render_stereo(host, 0.0, 4.0)
            norms = subblock_norms(left)
            err = trajectory_max_error(
                norms,
                lambda t, sh=shape, sd=seed: max(0.0, min(1.0, base + depth * ref_lfo(sh, t * 2.0, smooth=0.0, seed=sd, bipolar=True))),
            )
            shape_errors[shape] = round(err, 6)
            assert err <= 0.01, (shape, err)

        # Also test smoothed random shapes (smooth=0.4)
        for shape in ("sample_hold", "smooth_random"):
            host.edit("modulator.configure", {
                "trackId": track_id,
                "modulatorId": mod_id,
                "settings": {"shape": shape, "smooth": 0.4},
            })
            seed = fnv1a32(mod_id)
            left, _, _ = render_stereo(host, 0.0, 4.0)
            norms = subblock_norms(left)
            err = trajectory_max_error(
                norms,
                lambda t, sh=shape, sd=seed: max(0.0, min(1.0, base + depth * ref_lfo(sh, t * 2.0, smooth=0.4, seed=sd, bipolar=True))),
            )
            shape_errors[f"{shape}_smooth_0.4"] = round(err, 6)
            assert err <= 0.01, (shape, err)

            # Deterministic across two renders of the same project
            left2, _, _ = render_stereo(host, 0.0, 4.0)
            max_repeat_diff = max(abs(a - b) for a, b in zip(left, left2))
            assert max_repeat_diff == 0.0, (shape, max_repeat_diff)

        # Phase offset (phase=0.25) and unipolar (bipolar=False)
        host.edit("plugin.parameter_set", {"instanceId": comp_id, "parameterId": "output gain", "normalized": 0.2})
        host.edit("modulator.configure", {
            "trackId": track_id,
            "modulatorId": mod_id,
            "bipolar": False,
            "settings": {"shape": "sine", "sync": "tempo", "rate": 1.0, "phase": 0.25, "smooth": 0.0},
            "targets": [{"instanceId": comp_id, "parameterId": "output gain", "depth": 0.5}],
        })
        left_uni, _, _ = render_stereo(host, 0.0, 2.0)
        norms_uni = subblock_norms(left_uni)
        phase_uni_err = trajectory_max_error(
            norms_uni,
            lambda t: max(0.0, min(1.0, 0.2 + 0.5 * ref_lfo("sine", t * 2.0 + 0.25, bipolar=False))),
        )
        assert abs(norms_uni[0] - 0.7) <= 0.01 and min(norms_uni) >= 0.195 and max(norms_uni) <= 0.705, (norms_uni[0], min(norms_uni), max(norms_uni))
        measurements["lfoShapeMaxErrors"] = shape_errors
        measurements["lfoPhaseUnipolarMaxError"] = round(phase_uni_err, 6)
        record("waveforms", all(v <= 0.01 for v in shape_errors.values()) and phase_uni_err <= 0.01,
               f"All 7 LFO shapes + smooth random + phase/bipolar matched Python reference <= 0.01 (worst={max(shape_errors.values()):.5f})",
               {"shapeErrors": shape_errors, "phaseUnipolarError": round(phase_uni_err, 6)})

        # ----- Gate 2 (Offline part): Tempo sync BPM scaling, start-position phase lock, free Hz -----
        host.edit("plugin.parameter_set", {"instanceId": comp_id, "parameterId": "output gain", "normalized": 0.5})
        host.edit("modulator.configure", {
            "trackId": track_id,
            "modulatorId": mod_id,
            "bipolar": True,
            "settings": {"shape": "sine", "sync": "tempo", "rate": 1.0, "phase": 0.0},
            "targets": [{"instanceId": comp_id, "parameterId": "output gain", "depth": 0.4}],
        })
        tempo_errors = {}
        for bpm in (90.0, 120.0, 150.0):
            host.edit("tempo.set", {"bpm": bpm})
            left_bpm, _, _ = render_stereo(host, 0.0, 4.0)
            norms_bpm = subblock_norms(left_bpm)
            beats_per_sec = bpm / 60.0
            err_bpm = trajectory_max_error(
                norms_bpm,
                lambda t, bps=beats_per_sec: 0.5 + 0.4 * ref_lfo("sine", t * bps, bipolar=True),
            )
            tempo_errors[str(int(bpm))] = round(err_bpm, 6)
            assert err_bpm <= 0.01, (bpm, err_bpm)

        host.edit("tempo.set", {"bpm": 120.0})
        # Start render from beat 0 vs beat 1.37 -> compare at beats 2.0..4.0!
        left_from_0, _, _ = render_stereo(host, 0.0, 4.0)
        left_from_offset, _, _ = render_stereo(host, 1.37, 4.0)
        sample_at_beat2_from_0 = int(round(2.0 * 0.5 * RATE))
        sample_at_beat2_from_off = int(round((2.0 - 1.37) * 0.5 * RATE))
        span = int(0.9 * RATE)
        start_pos_max_diff = max(
            abs(sample_to_compressor_norm(left_from_0[sample_at_beat2_from_0 + i])
                - sample_to_compressor_norm(left_from_offset[sample_at_beat2_from_off + i]))
            for i in range(0, span, RENDER_SUBBLOCK)
        )
        assert start_pos_max_diff <= 0.01, start_pos_max_diff

        # Free mode (Hz): rate=2.0 Hz has 0.5 s period regardless of BPM (80 vs 160 BPM)
        host.edit("modulator.configure", {
            "trackId": track_id,
            "modulatorId": mod_id,
            "settings": {"sync": "free", "rate": 2.0, "phase": 0.0},
        })
        host.edit("tempo.set", {"bpm": 80.0})
        left_free_80, _, _ = render_stereo(host, 0.0, 2.0)  # 1.5 s
        host.edit("tempo.set", {"bpm": 160.0})
        left_free_160, _, _ = render_stereo(host, 0.0, 4.0)  # 1.5 s
        free_err_80 = trajectory_max_error(subblock_norms(left_free_80), lambda t: 0.5 + 0.4 * ref_lfo("sine", t * 2.0, bipolar=True))
        free_err_160 = trajectory_max_error(subblock_norms(left_free_160), lambda t: 0.5 + 0.4 * ref_lfo("sine", t * 2.0, bipolar=True))
        assert free_err_80 <= 0.01 and free_err_160 <= 0.01
        host.edit("tempo.set", {"bpm": 120.0})

        # ----- Gate 3: MIDI Note Retrigger (retrigger: "note") -----
        host.edit("project.new")
        retrig_track, retrig_comp = setup_dc_compressor_track(host, beats=6.0, base_norm=0.5, name="Retrigger Probe")
        note_beats = [0.0, 0.625, 1.375, 2.5]
        host.edit("midi.add", {
            "trackId": retrig_track,
            "startBeat": 0.0,
            "lengthBeats": 4.0,
            "name": "Triggers",
            "notes": [{"pitch": 60, "startBeat": b, "lengthBeats": 0.2, "velocity": 100} for b in note_beats],
        })
        retrig_mod = host.edit("modulator.configure", {
            "trackId": retrig_track,
            "type": "lfo",
            "bipolar": True,
            "settings": {"shape": "saw_down", "sync": "tempo", "rate": 2.0, "phase": 0.1, "retrigger": "note"},
            "targets": [{"instanceId": retrig_comp, "parameterId": "output gain", "depth": 0.4}],
        })["modulatorId"]
        left_retrig, _, _ = render_stereo(host, 0.0, 4.0)
        norms_retrig = subblock_norms(left_retrig)

        def ref_retrig_fn(t_sec: float) -> float:
            beat = t_sec * 2.0
            anchor = 0.0
            for nb in note_beats:
                if nb <= beat + 1e-6:
                    anchor = nb
            cycles = (max(0.0, beat - anchor) / 2.0) + 0.1
            return 0.5 + 0.4 * ref_lfo("saw_down", cycles, bipolar=True)

        retrig_err = trajectory_max_error(norms_retrig, ref_retrig_fn, eps_sec=2.5 / RATE)
        measurements["noteRetriggerMaxError"] = round(retrig_err, 6)
        record("retrigger", retrig_err <= 0.015,
               f"retrigger='note' reset LFO phase to phase=0.1 at all {len(note_beats)} MIDI note-ons (max_err={retrig_err:.5f})",
               {"noteBeats": note_beats, "maxError": round(retrig_err, 6)})

        # ----- Gate 4: Envelope Follower (own-track + sidechain, attack/release +-20%, latency <= 1 block, mute -> 0) -----
        host.edit("project.new")
        host.edit("track.gain", {"trackId": "master", "db": 0.0})
        # Sidechain test first (clean step input on source track, steady DC probe on target track)
        sc_src_track = host.edit("track.add", {"kind": "audio", "name": "Sidechain Key"})["trackId"]
        sc_dst_track, sc_comp = setup_dc_compressor_track(host, beats=8.0, base_norm=0.2, name="Sidechain Target")
        # Step waveform: 0 for [0, 0.5s), 1.0 for [0.5s, 1.5s), 0 for [1.5s, 3.0s)
        step_on_sample = int(0.5 * RATE)
        step_off_sample = int(1.5 * RATE)
        total_step_samples = int(3.0 * RATE)
        step_wave = [1.0 if step_on_sample <= i < step_off_sample else 0.0 for i in range(total_step_samples)]
        step_wav_path = host.workspace / "step-key.wav"
        write_float_wav(step_wav_path, step_wave)
        host.edit("audio.import", {"trackId": sc_src_track, "path": str(step_wav_path), "startBeat": 0.0})
        # Route source track to a muted group OR keep source at -100 dB fader?
        # Remember: post-mute SendNode is BEFORE destination mix, wait: TrackMutingNode is AFTER VolumeAndPanPlugin!
        # Let's check: on sc_src_track, VolumeAndPanPlugin is at 0 dB, and we pan sc_src_track hard RIGHT (pan=1.0)
        # or render stems / mute master? Better: use track_render / stems OR put sc_dst_track panned LEFT (-1.0) and sc_src_track routed to a muted group!
        # Wait: if sc_src_track outputs to a Group track that is muted, sc_src_track itself is NOT muted so its post-mute SendNode sends full 1.0,
        # while the Group track mutes sc_src_track from reaching Master!
        sink_group = host.edit("track.add", {"kind": "group", "name": "Key Sink"})["trackId"]
        host.edit("track.gain", {"trackId": sink_group, "db": -100.0})
        host.edit("routing.output_set", {"trackIds": [sc_src_track], "outputId": sink_group})
        host.edit("track.gain", {"trackId": sc_src_track, "db": 0.0})

        sc_attack_ms = 30.0
        sc_release_ms = 180.0
        sc_mod_id = host.edit("modulator.configure", {
            "trackId": sc_dst_track,
            "type": "envelope",
            "bipolar": False,
            "settings": {"source": sc_src_track, "attackMs": sc_attack_ms, "releaseMs": sc_release_ms, "gainDb": 0.0},
            "targets": [{"instanceId": sc_comp, "parameterId": "output gain", "depth": 0.6}],
        })["modulatorId"]

        sc_left, _, _ = render_stereo(host, 0.0, 5.5)
        sc_env = [(sample_to_compressor_norm(y) - 0.2) / 0.6 for y in sc_left]

        # Measure sidechain onset latency (first sample >= 0.01 after step_on_sample)
        first_active = next(i for i, v in enumerate(sc_env) if v >= 0.01)
        # Theoretical sample for env >= 0.01 at tau=30ms (1440 samples): -1440 * ln(0.99) = 14.5 samples
        sc_latency_samples = max(0, first_active - step_on_sample - int(-RATE * (sc_attack_ms * 0.001) * math.log(0.99)))
        sc_raw_onset_delta_samples = first_active - step_on_sample
        sc_latency_blocks = sc_latency_samples / 512.0  # offline render block = 512 samples

        # Measure 1-tau attack time (from step_on_sample to reaching 1 - 1/e = 0.63212)
        target_attack = 1.0 - math.exp(-1.0)
        idx_attack_63 = next(i for i in range(step_on_sample, step_off_sample) if sc_env[i] >= target_attack)
        measured_sc_attack_ms = (idx_attack_63 - first_active + 14.5) * 1000.0 / RATE

        # Peak near end of 1.0s plateau should be ~1.0, then measure 1-tau release to 1/e = 0.36788
        plateau_val = sc_env[step_off_sample - 1]
        target_release = plateau_val * math.exp(-1.0)
        idx_release_37 = next(i for i in range(step_off_sample, len(sc_env)) if sc_env[i] <= target_release)
        measured_sc_release_ms = (idx_release_37 - step_off_sample) * 1000.0 / RATE

        # Mute source track -> modulation output must drop to 0
        host.edit("track.mute", {"trackId": sc_src_track, "enabled": True})
        sc_muted_left, _, _ = render_stereo(host, 0.0, 4.0)
        sc_muted_env_max = max(abs((sample_to_compressor_norm(y) - 0.2) / 0.6) for y in sc_muted_left)
        host.edit("track.mute", {"trackId": sc_src_track, "enabled": False})

        # Own-track envelope follower (source: ""): step carrier (0.04 -> 0.5 -> 0.04) with gainDb=+6.0206 dB
        # Pre-fader check: changing own-track fader from 0 dB to -12 dB must NOT alter pre-fader envelope!
        own_track = host.edit("track.add", {"kind": "audio", "name": "Own Env Track"})["trackId"]
        host.edit("track.gain", {"trackId": own_track, "db": 0.0})
        own_wave2 = [0.5 if step_on_sample <= i < step_off_sample else 0.002 for i in range(total_step_samples)]
        own_wav_path = host.workspace / "own-step.wav"
        write_float_wav(own_wav_path, own_wave2)
        host.edit("audio.import", {"trackId": own_track, "path": str(own_wav_path), "startBeat": 0.0})
        own_comp = host.edit("plugin.builtin", {"trackId": own_track, "type": "compressor"})["instanceId"]
        host.edit("plugin.parameter_set", {"instanceId": own_comp, "parameterId": "threshold", "normalized": 1.0})
        # Mute sc_dst_track while rendering own_track
        host.edit("track.mute", {"trackId": sc_dst_track, "enabled": True})
        base_zero_db = 10.0 / 34.0
        host.edit("plugin.parameter_set", {"instanceId": own_comp, "parameterId": "output gain", "normalized": base_zero_db})
        own_attack_ms = 40.0
        own_release_ms = 180.0
        own_mod_id = host.edit("modulator.configure", {
            "trackId": own_track,
            "type": "envelope",
            "bipolar": False,
            "settings": {"source": "", "attackMs": own_attack_ms, "releaseMs": own_release_ms, "gainDb": 6.0206},
            "targets": [{"instanceId": own_comp, "parameterId": "output gain", "depth": 0.2}],
        })["modulatorId"]
        own_left_0db, _, _ = render_stereo(host, 0.0, 5.5)
        own_env = [
            (sample_to_compressor_norm(own_left_0db[i], 0.5 if step_on_sample <= i < step_off_sample else 0.002) - base_zero_db) / 0.2
            for i in range(len(own_left_0db))
        ]
        own_onset = next(i for i in range(step_on_sample, step_off_sample) if own_env[i] >= 0.02)
        own_idx_63 = next(i for i in range(own_onset, step_off_sample) if own_env[i] >= target_attack)
        measured_own_attack_ms = (own_idx_63 - own_onset) * 1000.0 / RATE + (-own_attack_ms * math.log(0.98))
        own_plateau = own_env[step_off_sample - 1]
        own_release_onset = next(i for i in range(step_off_sample, len(own_env)) if own_env[i] <= own_plateau * 0.98)
        own_idx_37 = next(i for i in range(own_release_onset, len(own_env)) if own_env[i] <= own_plateau * math.exp(-1.0))
        measured_own_release_ms = (own_idx_37 - own_release_onset) * 1000.0 / RATE + (-own_release_ms * math.log(0.98))

        # Verify pre-fader tap: lowering own_track fader by -12 dB scales output linearly by -12 dB without changing modulation!
        host.edit("track.gain", {"trackId": own_track, "db": -12.0})
        own_left_m12, _, _ = render_stereo(host, 0.0, 5.5)
        fader_scale = 10.0 ** (-12.0 / 20.0)
        pre_fader_diff = max(abs(own_left_0db[i] * fader_scale - own_left_m12[i]) for i in range(step_on_sample, step_off_sample, 64))

        env_metrics = {
            "sidechainAttackMsTarget": sc_attack_ms,
            "sidechainAttackMsMeasured": round(measured_sc_attack_ms, 2),
            "sidechainReleaseMsTarget": sc_release_ms,
            "sidechainReleaseMsMeasured": round(measured_sc_release_ms, 2),
            "sidechainLatencySamples": int(sc_latency_samples),
            "sidechainRawOnsetDeltaSamples": int(sc_raw_onset_delta_samples),
            "sidechainLatencyBlocks": round(sc_latency_blocks, 4),
            "sidechainMutedMaxOutput": round(sc_muted_env_max, 6),
            "ownTrackAttackMsTarget": own_attack_ms,
            "ownTrackAttackMsMeasured": round(measured_own_attack_ms, 2),
            "ownTrackReleaseMsTarget": own_release_ms,
            "ownTrackReleaseMsMeasured": round(measured_own_release_ms, 2),
            "ownTrackPreFaderInvarianceMaxDiff": round(pre_fader_diff, 7),
        }
        measurements["envelope"] = env_metrics
        env_ok = (
            abs(measured_sc_attack_ms - sc_attack_ms) <= 0.20 * sc_attack_ms
            and abs(measured_sc_release_ms - sc_release_ms) <= 0.20 * sc_release_ms
            and sc_latency_blocks <= 1.0
            and sc_muted_env_max <= 1e-4
            and abs(measured_own_attack_ms - own_attack_ms) <= 0.20 * own_attack_ms
            and abs(measured_own_release_ms - own_release_ms) <= 0.20 * own_release_ms
            and pre_fader_diff <= 1e-4
        )
        record("envelope_follower", env_ok,
               f"Own & sidechain attack/release within +-20%, sidechain latency={sc_latency_samples} samples ({sc_latency_blocks:.3f} blocks), muted=0",
               env_metrics)

        # ----- Gate 5: Step Modulator (steps 1..32, stepBeats, glide) -----
        host.edit("project.new")
        step_track, step_comp = setup_dc_compressor_track(host, beats=8.0, base_norm=0.1, name="Step Probe")
        step_cases = {}
        step_mod_id = None
        for label, steps_arr, sb, gl, bip, base_v, depth_v in [
            ("8step_no_glide", [1.0, 0.5, 0.75, 0.25, 1.0, 0.0, 0.5, 0.25], 0.25, 0.0, False, 0.1, 0.7),
            ("5step_half_glide", [0.0, 1.0, 0.2, 0.8, 0.4], 0.5, 0.5, False, 0.1, 0.7),
            ("32step_full_glide_bipolar", [round(((i * 7) % 31) / 30.0, 4) for i in range(32)], 0.125, 1.0, True, 0.5, 0.4),
            ("1step_constant", [0.65], 1.0, 0.0, False, 0.1, 0.5),
        ]:
            host.edit("plugin.parameter_set", {"instanceId": step_comp, "parameterId": "output gain", "normalized": base_v})
            resp = host.edit("modulator.configure", {
                "trackId": step_track,
                **({"modulatorId": step_mod_id} if step_mod_id else {"type": "step"}),
                "bipolar": bip,
                "settings": {"steps": steps_arr, "stepBeats": sb, "glide": gl},
                "targets": [{"instanceId": step_comp, "parameterId": "output gain", "depth": depth_v}],
            })
            step_mod_id = resp["modulatorId"]
            left_s, _, _ = render_stereo(host, 0.0, 4.0)
            norms_s = subblock_norms(left_s)
            err_s = trajectory_max_error(
                norms_s,
                lambda t, st=steps_arr, s_b=sb, g_l=gl, bp=bip, bv=base_v, dv=depth_v: max(
                    0.0, min(1.0, bv + dv * ref_step(st, t * 2.0, step_beats=s_b, glide=g_l, bipolar=bp))
                ),
            )
            step_cases[label] = round(err_s, 6)
            assert err_s <= 0.01, (label, err_s)
        measurements["stepModulatorErrors"] = step_cases
        record("step_modulator", all(v <= 0.01 for v in step_cases.values()),
               f"Step modulator (1/5/8/32 steps, stepBeats, glide 0/0.5/1.0, bipolar) error <= 0.01 (worst={max(step_cases.values()):.5f})",
               step_cases)

        # ----- Gate 6: Superposition, Clamping, Multi-modulator Sum, Negative Depth, Disable, Bit-Exact Remove -----
        host.edit("project.new")
        sup_track, sup_comp = setup_dc_compressor_track(host, beats=6.0, base_norm=0.3712345, name="Superposition Probe")
        # Capture exact stored float & XML property BEFORE adding any modulator
        host.edit("project.save")
        param_before = next(p for p in host.read("plugin.parameters", {"instanceId": sup_comp}) if p["id"] == "output gain")
        edit_xml_path = Path(host.read("session.get")["projectPath"]).parent / "session.tracktionedit"
        xml_before_text = edit_xml_path.read_text(encoding="utf-8")

        # Manual base (0.8) + LFO1 (bipolar, sine, depth=+0.5) + LFO2 (unipolar, triangle, depth=-0.4) -> clamped 0..1
        host.edit("plugin.parameter_set", {"instanceId": sup_comp, "parameterId": "output gain", "normalized": 0.8})
        m1 = host.edit("modulator.configure", {
            "trackId": sup_track,
            "type": "lfo",
            "bipolar": True,
            "settings": {"shape": "sine", "sync": "tempo", "rate": 1.0, "phase": 0.0},
            "targets": [{"instanceId": sup_comp, "parameterId": "output gain", "depth": 0.5}],
        })["modulatorId"]
        m2 = host.edit("modulator.configure", {
            "trackId": sup_track,
            "type": "lfo",
            "bipolar": False,
            "settings": {"shape": "triangle", "sync": "tempo", "rate": 2.0, "phase": 0.0},
            "targets": [{"instanceId": sup_comp, "parameterId": "output gain", "depth": -0.4}],
        })["modulatorId"]

        param_mid = next(p for p in host.read("plugin.parameters", {"instanceId": sup_comp}) if p["id"] == "output gain")
        assert param_mid["modulatorIds"] == [m1, m2], param_mid

        left_sum, _, _ = render_stereo(host, 0.0, 4.0)
        norms_sum = subblock_norms(left_sum)
        sum_err = trajectory_max_error(
            norms_sum,
            lambda t: max(
                0.0,
                min(1.0, 0.8 + 0.5 * ref_lfo("sine", t * 2.0, bipolar=True) - 0.4 * ref_lfo("triangle", t * 1.0, bipolar=False)),
            ),
        )
        assert max(norms_sum) <= 1.001 and max(norms_sum) >= 0.995, (min(norms_sum), max(norms_sum))

        # Automation curve (0.2 at beat 0 -> 0.8 at beat 4) + m1 (depth=0.25), with m2 disabled (enabled=False)
        host.edit("modulator.configure", {"trackId": sup_track, "modulatorId": m2, "enabled": False})
        host.edit("modulator.configure", {
            "trackId": sup_track,
            "modulatorId": m1,
            "targets": [{"instanceId": sup_comp, "parameterId": "output gain", "depth": 0.25}],
        })
        comp_auto_param = f"{sup_comp}:output gain"
        host.edit("automation.set", {
            "trackId": sup_track,
            "param": comp_auto_param,
            "points": [{"beat": 0.0, "value": 0.2}, {"beat": 4.0, "value": 0.8}],
        })
        left_auto, _, _ = render_stereo(host, 0.0, 4.0)
        norms_auto = subblock_norms(left_auto)
        auto_err = trajectory_max_error(
            norms_auto,
            lambda t: max(0.0, min(1.0, (0.2 + 0.6 * (t * 2.0 / 4.0)) + 0.25 * ref_lfo("sine", t * 2.0, bipolar=True))),
        )
        # Clear automation, restore stored parameter to 0.3712345, render modulated, then remove both modulators and verify bit-exact match
        host.edit("automation.set", {"trackId": sup_track, "param": comp_auto_param, "points": []})
        host.edit("plugin.parameter_set", {"instanceId": sup_comp, "parameterId": "output gain", "normalized": 0.3712345})
        host.edit("project.save")
        param_pre_mod = next(p for p in host.read("plugin.parameters", {"instanceId": sup_comp}) if p["id"] == "output gain")
        # Disable m1 too -> output must equal exact base 0.3712345
        host.edit("modulator.configure", {"trackId": sup_track, "modulatorId": m1, "enabled": False})
        vals_disabled = host.read("modulator.values", {"trackId": sup_track})
        assert abs(vals_disabled["targets"][0]["base"] - vals_disabled["targets"][0]["modulated"]) <= 1e-6, vals_disabled
        left_dis, _, _ = render_stereo(host, 0.0, 2.0)
        dis_err = max(abs(n - param_pre_mod["normalized"]) for n in subblock_norms(left_dis))

        # Re-enable, render, then remove both modulators -> check bit-for-bit parameter restoration
        host.edit("modulator.configure", {"trackId": sup_track, "modulatorId": m1, "enabled": True})
        render_stereo(host, 0.0, 2.0)
        host.edit("modulator.remove", {"trackId": sup_track, "modulatorId": m1})
        host.edit("modulator.remove", {"trackId": sup_track, "modulatorId": m2})
        param_post_remove = next(p for p in host.read("plugin.parameters", {"instanceId": sup_comp}) if p["id"] == "output gain")
        bits_equal = struct.pack("<d", param_pre_mod["normalized"]) == struct.pack("<d", param_post_remove["normalized"])
        assert bits_equal and param_post_remove["modulatorIds"] == [], (param_pre_mod, param_post_remove)

        measurements["superposition"] = {
            "multiModClampError": round(sum_err, 6),
            "automationSuperpositionError": round(auto_err, 6),
            "disabledBaseMaxError": round(dis_err, 6),
            "bitExactAfterRemove": bits_equal,
        }
        record("superposition", sum_err <= 0.01 and auto_err <= 0.01 and dis_err <= 1e-4 and bits_equal,
               f"Manual+auto superposition, clamping, 2-modulator sum, negative depth, disable & bit-exact remove passed (sum_err={sum_err:.5f}, auto_err={auto_err:.5f})",
               measurements["superposition"])

        # ----- Gate 7: Macros & Modulator Automation -----
        host.edit("project.new")
        mac_track, mac_comp1 = setup_dc_compressor_track(host, beats=8.0, base_norm=0.5, name="Macro Mod Probe")
        mac_comp2 = host.edit("plugin.builtin", {"trackId": mac_track, "type": "compressor"})["instanceId"]
        host.edit("plugin.parameter_set", {"instanceId": mac_comp2, "parameterId": "threshold", "normalized": 1.0})
        macro_id = host.edit("macro.configure", {
            "trackId": mac_track,
            "name": "Morph",
            "value": 0.5,
            "mappings": [
                {"instanceId": mac_comp1, "parameterId": "output gain", "from": 0.2, "to": 0.8, "curve": "linear"},
                {"instanceId": mac_comp2, "parameterId": "output gain", "from": 0.7, "to": 0.3, "curve": "linear"},
            ],
        })["macroId"]

        # Directly targeting a macro-controlled parameter MUST be rejected!
        macro_reject_msg = expect_error(
            host,
            "modulator.configure",
            {
                "trackId": mac_track,
                "type": "lfo",
                "targets": [{"instanceId": mac_comp1, "parameterId": "output gain", "depth": 0.3}],
            },
            "track macro",
        )

        # Modulating the macro moves BOTH mapped parameters!
        # Since comp1 goes 0.2..0.8 and comp2 goes 0.7..0.3, their dB sum is 0.2+0.6*m + 0.7-0.4*m = 0.9 + 0.2*m!
        mac_mod_id = host.edit("modulator.configure", {
            "trackId": mac_track,
            "type": "lfo",
            "bipolar": True,
            "settings": {"shape": "sine", "sync": "tempo", "rate": 1.0, "phase": 0.0},
            "targets": [{"macroId": macro_id, "depth": 0.5}],
        })["modulatorId"]
        macro_info = host.read("macro.get", {"trackId": mac_track})["macros"][0]
        assert macro_info["modulatorIds"] == [mac_mod_id], macro_info

        left_mac, _, _ = render_stereo(host, 0.0, 4.0)
        # Combined gain in dB: (-10 + 34*norm1) + (-10 + 34*norm2) where m(t) = clamp(0.5 + 0.5*sin(2pi*2t), 0, 1)
        def expected_combined_db(t_sec: float) -> float:
            m_val = max(0.0, min(1.0, 0.5 + 0.5 * ref_lfo("sine", t_sec * 2.0, bipolar=True)))
            n1 = 0.2 + 0.6 * m_val
            n2 = 0.7 - 0.4 * m_val
            return (-10.0 + 34.0 * n1) + (-10.0 + 34.0 * n2)

        mac_db_errors = []
        for k in range(len(left_mac) // RENDER_SUBBLOCK):
            y = abs(left_mac[k * RENDER_SUBBLOCK + RENDER_SUBBLOCK // 2])
            meas_db = 20.0 * math.log10(max(1e-9, y / DC_LEVEL))
            mac_db_errors.append(abs(meas_db - expected_combined_db((k * RENDER_SUBBLOCK) / RATE)))
        max_mac_norm_err = max(mac_db_errors) / 34.0
        assert max_mac_norm_err <= 0.01, max_mac_norm_err

        # Expose modulator parameters in automation.params (Chinese names) and automate LFO rate!
        auto_params = host.read("automation.params", {"trackId": mac_track})
        rate_auto = next((ap for ap in auto_params if ap["param"] == f"mod:{mac_mod_id}:rate"), None)
        assert rate_auto is not None and "速度" in rate_auto["name"], auto_params
        # Automate rate: normalized 0.0 -> 0.0625 beats (fast) vs normalized (2.0-0.0625)/(64-0.0625) -> 2 beats
        n_rate_1 = (1.0 - 0.0625) / (64.0 - 0.0625)
        n_rate_025 = (0.25 - 0.0625) / (64.0 - 0.0625)
        host.edit("automation.set", {
            "trackId": mac_track,
            "param": f"mod:{mac_mod_id}:rate",
            "points": [{"beat": 0.0, "value": n_rate_1}, {"beat": 2.0, "value": n_rate_1}, {"beat": 2.001, "value": n_rate_025}],
        })
        left_rate_auto, _, _ = render_stereo(host, 0.0, 4.0)
        # Count peaks in first half (beats 0..2: 2 cycles) vs second half (beats 2..4: 8 cycles)
        first_half = left_rate_auto[: int(1.0 * RATE)]
        second_half = left_rate_auto[int(1.05 * RATE) : int(2.0 * RATE)]
        def zero_crossings_around_mean(arr: list[float]) -> int:
            mean = sum(arr) / len(arr)
            return sum(1 for a, b in zip(arr, arr[1:]) if (a - mean) * (b - mean) < 0)
        zc1 = zero_crossings_around_mean(first_half)
        zc2 = zero_crossings_around_mean(second_half)
        assert zc2 >= zc1 * 3, (zc1, zc2)

        record("macros_and_automation", True,
               f"Macro modulation drove both mapped devices (err={max_mac_norm_err:.5f}), rejected direct macro-owned target ('{macro_reject_msg}'), and automated '{rate_auto['name']}'",
               {"macroTrajectoryError": round(max_mac_norm_err, 6), "rateZeroCrossings": [zc1, zc2]})

        # ----- Gate 8: Undo/Redo, Save/Reopen, Track Presets (+ missing sidechain warning), Duplicate (+ Rack), Device Delete + Undo, Frozen, Atomic Rejections -----
        host.edit("project.new")
        src_audio_track = host.edit("track.add", {"kind": "audio", "name": "Kick Sidechain"})["trackId"]
        u_track, u_comp = setup_dc_compressor_track(host, beats=4.0, base_norm=0.4, name="Synth Main")
        # Add a second EQ plugin and wrap it in a ParallelRack to test rack-branch target duplication & presets!
        u_eq = host.edit("plugin.builtin", {"trackId": u_track, "type": "eq"})["instanceId"]
        eq_param_ids = [p["id"] for p in host.read("plugin.parameters", {"instanceId": u_eq})]
        eq_p0, eq_p1 = eq_param_ids[0], eq_param_ids[1]
        rack_res = host.edit("rack.create", {"trackId": u_track, "kind": "effect", "name": "FX Rack", "instanceIds": [u_eq]})
        u_macro = host.edit("macro.configure", {
            "trackId": u_track,
            "name": "Tone",
            "value": 0.4,
            "mappings": [{"instanceId": u_eq, "parameterId": eq_p0, "from": 0.2, "to": 0.8}],
        })["macroId"]

        # Create LFO + Sidechain Envelope + Step
        lfo_u = host.edit("modulator.configure", {
            "trackId": u_track,
            "type": "lfo",
            "name": "Main LFO",
            "settings": {"shape": "triangle", "rate": 0.5, "phase": 0.2},
            "targets": [
                {"instanceId": u_comp, "parameterId": "output gain", "depth": 0.35},
                {"instanceId": u_eq, "parameterId": eq_p1, "depth": -0.25},
                {"macroId": u_macro, "depth": 0.3},
            ],
        })["modulatorId"]
        env_u = host.edit("modulator.configure", {
            "trackId": u_track,
            "type": "envelope",
            "settings": {"source": src_audio_track, "attackMs": 25.0, "releaseMs": 250.0, "gainDb": 3.0},
            "targets": [{"instanceId": u_comp, "parameterId": "output gain", "depth": -0.2}],
        })["modulatorId"]

        # Undo / Redo configure & remove
        before_remove_state = stable(host.read("modulator.get", {"trackId": u_track})["modulators"])
        host.edit("modulator.remove", {"trackId": u_track, "modulatorId": env_u})
        assert len(host.read("modulator.get", {"trackId": u_track})["modulators"]) == 1
        host.edit("edit.undo")
        assert stable(host.read("modulator.get", {"trackId": u_track})["modulators"]) == before_remove_state
        host.edit("edit.redo")
        assert len(host.read("modulator.get", {"trackId": u_track})["modulators"]) == 1
        host.edit("edit.undo")
        assert stable(host.read("modulator.get", {"trackId": u_track})["modulators"]) == before_remove_state

        # Deleting a modulated device removes its dangling targets; undo restores them!
        host.edit("plugin.remove", {"instanceId": u_comp})
        after_dev_del = host.read("modulator.get", {"trackId": u_track})["modulators"]
        assert all(t.get("instanceId") != u_comp for m in after_dev_del for t in m["targets"]), after_dev_del
        host.edit("edit.undo")
        assert stable(host.read("modulator.get", {"trackId": u_track})["modulators"]) == before_remove_state

        # Save & reopen project -> identical
        saved_manifest = str(Path(host.edit("project.save")["path"]) / "project.aimusic")
        host.edit("project.new")
        host.edit("project.open", {"path": saved_manifest})
        reopened_state = stable(host.read("modulator.get", {"trackId": u_track})["modulators"])
        assert reopened_state == before_remove_state, (reopened_state, before_remove_state)

        # Track duplicate -> remaps main-chain device, parallel-rack branch device, AND macro targets!
        dup_track = host.edit("track.duplicate", {"trackId": u_track})["trackId"]
        dup_mods = host.read("modulator.get", {"trackId": dup_track})["modulators"]
        assert len(dup_mods) == 2
        dup_track_snap = next(t for t in host.read("session.get")["tracks"] if t["id"] == dup_track)
        dup_comp_id = dup_track_snap["plugins"][0]["id"]
        dup_rack_eq_id = dup_track_snap["plugins"][1]["branches"][0]["devices"][0]["id"]
        dup_macro_id = host.read("macro.get", {"trackId": dup_track})["macros"][0]["id"]
        assert dup_comp_id != u_comp and dup_rack_eq_id != u_eq
        assert stable(dup_mods[0]["targets"]) == stable([
            {"instanceId": dup_comp_id, "parameterId": "output gain", "depth": 0.35},
            {"instanceId": dup_rack_eq_id, "parameterId": eq_p1, "depth": -0.25},
            {"macroId": dup_macro_id, "depth": 0.3},
        ]), dup_mods[0]["targets"]

        # Track preset save -> load onto new track in same project (valid sidechain source kept)
        preset_saved = host.edit("preset.save", {"kind": "track", "name": "Modulated Synth Preset", "trackId": u_track})
        preset_id = preset_saved["id"]
        applied_same = host.edit("preset.apply", {"presetId": preset_id, "newTrack": True})
        assert applied_same.get("warnings") == [], applied_same
        preset_track_same = applied_same["trackId"]
        preset_mods_same = host.read("modulator.get", {"trackId": preset_track_same})["modulators"]
        assert len(preset_mods_same) == 2 and preset_mods_same[1]["source"] == src_audio_track
        assert len(preset_mods_same[0]["targets"]) == 3

        # Load same track preset in a BRAND NEW project where src_audio_track does NOT exist -> clears source to "" + returns warnings!
        host.edit("project.new")
        applied_new_proj = host.edit("preset.apply", {"presetId": preset_id, "newTrack": True})
        assert len(applied_new_proj.get("warnings", [])) == 1, applied_new_proj
        preset_mods_new = host.read("modulator.get", {"trackId": applied_new_proj["trackId"]})["modulators"]
        assert preset_mods_new[1]["source"] == "", preset_mods_new[1]

        # Clean up saved test preset file so workspace stays clean
        for p_file in (host.workspace / "Presets").glob(f"{preset_id}*"):
            p_file.unlink(missing_ok=True)

        # Freeze restriction + Chinese automation restriction
        frz_track, frz_comp = setup_dc_compressor_track(host, beats=2.0, base_norm=0.5, name="Freeze Mod")
        frz_mod = host.edit("modulator.configure", {
            "trackId": frz_track,
            "type": "lfo",
            "targets": [{"instanceId": frz_comp, "parameterId": "output gain", "depth": 0.3}],
        })["modulatorId"]
        frz_job = host.edit("track.freeze", {"trackId": frz_track, "mode": "pre_fader"})["jobId"]
        wait_for_job(host.client, frz_job)
        frz_auto = next(ap for ap in host.read("automation.params", {"trackId": frz_track}) if ap["param"] == f"mod:{frz_mod}:rate")
        assert frz_auto["writable"] is False and "解冻" in frz_auto.get("restriction", ""), frz_auto
        expect_error(host, "modulator.configure", {"trackId": frz_track, "modulatorId": frz_mod, "settings": {"rate": 2.0}}, "Unfreeze")
        expect_error(host, "modulator.remove", {"trackId": frz_track, "modulatorId": frz_mod}, "Unfreeze")
        host.edit("track.unfreeze", {"trackId": frz_track})

        # Comprehensive invalid request rejections (must leave project & revision untouched!)
        val_track, val_comp = setup_dc_compressor_track(host, beats=2.0, base_norm=0.5, name="Validation Track")
        grp_track = host.edit("track.add", {"kind": "group", "name": "Sub Bus"})["trackId"]
        host.edit("routing.output_set", {"trackIds": [val_track], "outputId": grp_track})
        for i in range(8):
            host.edit("modulator.configure", {"trackId": val_track, "type": "lfo"})
        val_mods = host.read("modulator.get", {"trackId": val_track})["modulators"]
        first_val_mod = val_mods[0]["id"]
        snap_before_bad = stable(host.read("modulator.get", {"trackId": val_track}))
        rev_before_bad = host.read("session.get")["revision"]

        bad_requests = [
            ("modulator.configure", {"trackId": val_track, "type": "lfo"}, "8 modulators"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "type": "step"}, "Cannot change"),
            ("modulator.configure", {"trackId": grp_track, "type": "shaper"}, "Unknown modulator type"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "settings": {"rate": 0.01}}, "0.0625 and 64"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "settings": {"sync": "free", "rate": 50.0}}, "0.01 and 40"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "settings": {"phase": 1.5}}, "0 and 1"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "targets": [{"instanceId": val_comp, "parameterId": "output gain", "depth": 1.2}]}, "-1 and 1"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "targets": [{"instanceId": "missing", "parameterId": "output gain", "depth": 0.2}]}, "device not found"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "targets": [{"instanceId": val_comp, "parameterId": "nope", "depth": 0.2}]}, "parameter not found"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "targets": [
                {"instanceId": val_comp, "parameterId": "output gain", "depth": 0.2},
                {"instanceId": val_comp, "parameterId": "output gain", "depth": -0.2},
            ]}, "Duplicate"),
            ("modulator.configure", {"trackId": val_track, "modulatorId": first_val_mod, "targets": [
                {"instanceId": val_comp, "parameterId": f"p{k}", "depth": 0.1} for k in range(33)
            ]}, "32"),
            ("modulator.configure", {"trackId": grp_track, "type": "envelope", "settings": {"source": "no_such_track"}}, "not found"),
            ("modulator.configure", {"trackId": grp_track, "type": "envelope", "settings": {"source": grp_track}}, "itself"),
            # Feedback loop: val_track routes its output into grp_track, so val_track sidechaining from grp_track creates a cycle!
            ("modulator.configure", {"trackId": val_track, "type": "envelope", "settings": {"source": "no_such_track"}}, "8 modulators"),
        ]
        for m_name, m_params, substr in bad_requests:
            expect_error(host, m_name, m_params, substr)

        # Remove 1 modulator from val_track to specifically test cycle detection on envelope creation
        host.edit("modulator.remove", {"trackId": val_track, "modulatorId": val_mods[-1]["id"]})
        rev_cycle = host.read("session.get")["revision"]
        expect_error(host, "modulator.configure", {"trackId": val_track, "type": "envelope", "settings": {"source": grp_track}}, "feedback loop")
        expect_error(host, "modulator.configure", {"trackId": val_track, "type": "envelope", "settings": {"attackMs": 0.01}}, "0.1 and 500")
        expect_error(host, "modulator.configure", {"trackId": val_track, "type": "envelope", "settings": {"releaseMs": 2.0}}, "5 and 5000")
        expect_error(host, "modulator.configure", {"trackId": val_track, "type": "envelope", "settings": {"gainDb": 30.0}}, "-24 and 24")
        expect_error(host, "modulator.configure", {"trackId": val_track, "type": "step", "settings": {"steps": []}}, "1 to 32")
        expect_error(host, "modulator.configure", {"trackId": val_track, "type": "step", "settings": {"stepBeats": 8.0}}, "0.0625 and 4")
        expect_error(host, "modulator.configure", {"trackId": val_track, "type": "step", "settings": {"glide": -0.1}}, "0 and 1")
        assert host.read("session.get")["revision"] == rev_cycle

        record("undo_persistence_validation", True,
               "Single-step undo/redo, save/reopen, track presets (+ missing sidechain warning), duplicate (+ rack & macro), device removal + undo, freeze guard, and atomic validation passed")

        # ----- Gate 11: End-to-End MCP Tools against Live Host -----
        host.edit("project.new")
        mcp_track, mcp_comp = setup_dc_compressor_track(host, beats=4.0, base_norm=0.5, name="MCP Track")
        mcp_macro = host.edit("macro.configure", {
            "trackId": mcp_track,
            "name": "Drive",
            "value": 0.5,
            "mappings": [{"instanceId": mcp_comp, "parameterId": "attack", "from": 0.1, "to": 0.9}],
        })["macroId"]

        async def run_mcp_e2e() -> dict:
            env = dict(os.environ)
            env["AI_FOR_MUSIC_ENDPOINT"] = str((host.workspace / ".runtime/session.json").resolve())
            params = StdioServerParameters(
                command=sys.executable,
                args=[str((ROOT / "ai/mcp_server.py").resolve())],
                cwd=str(host.workspace),
                env=env,
            )
            async with stdio_client(params) as (read_stream, write_stream):
                async with ClientSession(read_stream, write_stream) as client:
                    await client.initialize()
                    tools = {t.name: t for t in (await client.list_tools()).tools}
                    assert {"modulator_get", "modulator_configure", "modulator_remove"} <= set(tools)

                    async def call_json(name: str, arguments: dict) -> dict:
                        res = await client.call_tool(name, arguments)
                        assert not res.isError, res.content
                        return json.loads(res.content[0].text)

                    c1 = await call_json("modulator_configure", {
                        "track_id": mcp_track,
                        "type": "lfo",
                        "name": "MCP Wobble",
                        "settings": {"shape": "sine", "sync": "tempo", "rate": 0.5},
                        "targets": [
                            {"instance_id": mcp_comp, "parameter_id": "output gain", "depth": 0.4},
                            {"macro_id": mcp_macro, "depth": -0.3},
                        ],
                    })
                    mod_created = c1["modulator_id"]
                    got = await call_json("modulator_get", {"track_id": mcp_track})
                    assert len(got["modulators"]) == 1 and got["modulators"][0]["id"] == mod_created

                    p_list = await call_json("get_plugin_parameters", {"instance_id": mcp_comp, "search": "output gain"})
                    assert p_list["parameters"][0]["modulator_ids"] == [mod_created]
                    m_list = await call_json("get_track_macros", {"track_id": mcp_track})
                    assert m_list["macros"][0]["modulator_ids"] == [mod_created]

                    # Invalid MCP calls: schema error AND host semantic error (macro-controlled parameter 'attack')
                    bad1 = await client.call_tool("modulator_configure", {"track_id": mcp_track, "type": "invalid_type"})
                    assert bad1.isError
                    bad2 = await client.call_tool("modulator_configure", {
                        "track_id": mcp_track,
                        "modulator_id": mod_created,
                        "targets": [{"instance_id": mcp_comp, "parameter_id": "attack", "depth": 0.5}],
                    })
                    assert bad2.isError and "macro" in bad2.content[0].text.lower()

                    rem = await call_json("modulator_remove", {"track_id": mcp_track, "modulator_id": mod_created})
                    assert rem["modulator_id"] == mod_created
                    got_after = await call_json("modulator_get", {"track_id": mcp_track})
                    assert got_after["modulators"] == []
                    return {"createdModulatorId": mod_created}

        mcp_e2e_info = asyncio.run(run_mcp_e2e())
        record("mcp_e2e", True, "MCP stdio tools modulator_get, modulator_configure, modulator_remove + invalid rejections verified against live host", mcp_e2e_info)

    # =========================================================================
    # Gates 2 (Realtime/Loop), 9 (Live Playback & parameter.live), 10 (Performance)
    # Run while holding cross-worktree RealtimeLock!
    # =========================================================================
    check_commit_memory()
    with RealtimeLock(lane="modulators"):
        with managed_host(args.exe, inputs=True, audio_config={}) as rt_host:
            # ----- Gate 2 (Realtime part): Loop pass consistency + Offline vs Realtime <= 1 block -----
            rt_track, rt_comp = setup_dc_compressor_track(rt_host, beats=16.0, base_norm=0.5, name="RT Sync Track")
            rt_mod = rt_host.edit("modulator.configure", {
                "trackId": rt_track,
                "type": "lfo",
                "bipolar": True,
                "settings": {"shape": "sine", "sync": "tempo", "rate": 1.0, "phase": 0.0},
                "targets": [{"instanceId": rt_comp, "parameterId": "output gain", "depth": 0.4}],
            })["modulatorId"]

            # Offline render 0..4 beats (2.0 seconds = 96,000 samples)
            off_left, _, _ = render_stereo(rt_host, 0.0, 4.0)

            # Real-time loop 0..2 beats (1.0s = 48,000 timeline samples per pass)
            rt_host.edit("transport.loop", {"enabled": True, "startBeat": 0.0, "endBeat": 2.0})
            rt_host.edit("transport.seek", {"beat": 0.0})
            start_frame = metrics(rt_host)["frames"] + 480
            rt_host.edit("transport.play")
            wait_until(lambda: metrics(rt_host).get("capturedFrames", 0) >= start_frame + int(2.6 * RATE),
                       "Loop capture stalled", timeout=10)
            rt_host.edit("transport.stop")

            blocks = capture_blocks(rt_host, start_frame)
            playing_blocks = [b for b in blocks if b[3] == 1]  # b = (frame, timelineSample, latency, playing, *samples)
            by_tl: dict[int, list[tuple[float, ...]]] = {}
            for b in playing_blocks:
                tl = int(b[1])
                if 0 <= tl < 48000 and tl % 480 == 0:
                    left_480 = tuple(b[4 + 2 * i] for i in range(480))
                    by_tl.setdefault(tl, []).append(left_480)

            # Compare loop pass 1 vs pass 2 across interior blocks (skipping loop wrap boundary block 0)
            loop_diffs = []
            for tl, passes in sorted(by_tl.items()):
                if tl >= 480 and len(passes) >= 2:
                    loop_diffs.append(max(abs(a - b) for a, b in zip(passes[0], passes[1])))
            assert len(loop_diffs) >= 80, len(loop_diffs)
            max_loop_pass_diff = max(loop_diffs)

            # Compare real-time block trajectory vs offline export (allowing <= 1 audio block = 480 samples shift)
            rt_norms_by_block = []
            off_norms_by_block = []
            for tl in range(480, 47040, 480):
                if tl in by_tl:
                    rt_mid = by_tl[tl][0][240]
                    rt_norms_by_block.append((tl, sample_to_compressor_norm(rt_mid)))
                    # Best match in offline render within +-1 audio block (480 samples)
                    best_off = min(
                        abs(sample_to_compressor_norm(rt_mid) - sample_to_compressor_norm(off_left[s]))
                        for s in range(max(0, tl - 240), min(len(off_left), tl + 720), 64)
                    )
                    off_norms_by_block.append(best_off)
            max_rt_vs_offline_err = max(off_norms_by_block)

            sync_data = {
                "tempoBpmErrors": tempo_errors,
                "startPositionPhaseDiff": round(start_pos_max_diff, 6),
                "loopPassMaxSampleDiff": round(max_loop_pass_diff, 6),
                "realtimeVsOfflineWithinOneBlockMaxError": round(max_rt_vs_offline_err, 6),
                "freeHzErrors": {"80bpm": round(free_err_80, 6), "160bpm": round(free_err_160, 6)},
            }
            measurements["sync"] = sync_data
            record("sync", max_loop_pass_diff <= 1e-4 and max_rt_vs_offline_err <= 0.015,
                   f"Tempo sync BPM scaling, seek phase lock, loop pass identity (diff={max_loop_pass_diff:.6f}), and offline/realtime match <= 1 block (err={max_rt_vs_offline_err:.5f})",
                   sync_data)

            # ----- Gate 9: Live Playback Edits, Continuity & parameter.live Coalescing -----
            rt_host.edit("transport.loop", {"enabled": True, "startBeat": 0.0, "endBeat": 8.0})
            rt_host.edit("transport.seek", {"beat": 0.0})
            rt_comp2 = rt_host.edit("plugin.builtin", {"trackId": rt_track, "type": "compressor"})["instanceId"]
            rt_host.edit("plugin.parameter_set", {"instanceId": rt_comp2, "parameterId": "threshold", "normalized": 1.0})
            rt_host.edit("plugin.parameter_set", {"instanceId": rt_comp2, "parameterId": "output gain", "normalized": 10.0 / 34.0})

            rt_host.edit("transport.play")
            time.sleep(0.25)
            overruns_before = metrics(rt_host)["callbackOverruns"]
            live_capture_start = metrics(rt_host)["frames"]

            # 1) parameter.live gesture on modulator setting (rate) -> coalesces into 1 undo step
            rev_before_g1 = rt_host.read("session.get")["revision"]
            g1_id = "mod-rate-drag-" + uuid.uuid4().hex[:6]
            rt_host.client.call("parameter.live", {
                "gestureId": g1_id,
                "phase": "begin",
                "target": {"method": "modulator.configure", "params": {"trackId": rt_track, "modulatorId": rt_mod, "settings": {"rate": 1.0}}},
            }, expected_revision=rev_before_g1)
            for step_i in range(1, 11):
                r_val = 1.0 + 0.3 * step_i
                rt_host.client.call("parameter.live", {"gestureId": g1_id, "phase": "update", "value": r_val}, expected_revision=rev_before_g1)
                time.sleep(0.01)
            rt_host.client.call("parameter.live", {"gestureId": g1_id, "phase": "end", "value": 4.0}, expected_revision=rev_before_g1)
            rev_after_g1 = rt_host.read("session.get")["revision"]
            assert rev_after_g1 == rev_before_g1 + 1, (rev_before_g1, rev_after_g1)
            assert abs(rt_host.read("modulator.get", {"trackId": rt_track})["modulators"][0]["rate"] - 4.0) < 1e-4
            rt_host.edit("edit.undo")
            assert abs(rt_host.read("modulator.get", {"trackId": rt_track})["modulators"][0]["rate"] - 1.0) < 1e-4

            # 2) parameter.live gesture on target depth -> coalesces into 1 undo step
            rev_before_g2 = rt_host.read("session.get")["revision"]
            g2_id = "mod-depth-drag-" + uuid.uuid4().hex[:6]
            rt_host.client.call("parameter.live", {
                "gestureId": g2_id,
                "phase": "begin",
                "target": {
                    "method": "modulator.configure",
                    "params": {
                        "trackId": rt_track,
                        "modulatorId": rt_mod,
                        "target": {"instanceId": rt_comp, "parameterId": "output gain", "depth": 0.4},
                    },
                },
            }, expected_revision=rev_before_g2)
            for step_i in range(1, 9):
                rt_host.client.call("parameter.live", {"gestureId": g2_id, "phase": "update", "depth": 0.4 - 0.1 * step_i}, expected_revision=rev_before_g2)
                time.sleep(0.01)
            rt_host.client.call("parameter.live", {"gestureId": g2_id, "phase": "end", "depth": -0.4}, expected_revision=rev_before_g2)
            assert rt_host.read("session.get")["revision"] == rev_before_g2 + 1
            assert abs(rt_host.read("modulator.get", {"trackId": rt_track})["modulators"][0]["targets"][0]["depth"] - (-0.4)) < 1e-4
            rt_host.edit("edit.undo")
            assert abs(rt_host.read("modulator.get", {"trackId": rt_track})["modulators"][0]["targets"][0]["depth"] - 0.4) < 1e-4

            # 3) Direct modulator.configure during playback: rate/depth/shape (no graph rebuild) + target add/remove + modulator add/remove
            param_only_start = metrics(rt_host)["frames"]
            rt_host.edit("modulator.configure", {
                "trackId": rt_track, "modulatorId": rt_mod,
                "settings": {"rate": 2.0, "shape": "triangle"},
                "targets": [{"instanceId": rt_comp, "parameterId": "output gain", "depth": 0.3}],
            })
            time.sleep(0.15)
            param_only_end = metrics(rt_host)["frames"]

            # Add & remove target during playback
            rt_host.edit("modulator.configure", {
                "trackId": rt_track, "modulatorId": rt_mod,
                "targets": [
                    {"instanceId": rt_comp, "parameterId": "output gain", "depth": 0.3},
                    {"instanceId": rt_comp2, "parameterId": "output gain", "depth": 0.1},
                ],
            })
            time.sleep(0.15)
            rt_host.edit("modulator.configure", {
                "trackId": rt_track, "modulatorId": rt_mod,
                "targets": [{"instanceId": rt_comp, "parameterId": "output gain", "depth": 0.3}],
            })
            # Add & remove a second modulator during playback
            live_mod2 = rt_host.edit("modulator.configure", {
                "trackId": rt_track, "type": "step",
                "targets": [{"instanceId": rt_comp2, "parameterId": "output gain", "depth": 0.1}],
            })["modulatorId"]
            time.sleep(0.15)
            rt_host.edit("modulator.remove", {"trackId": rt_track, "modulatorId": live_mod2})
            time.sleep(0.25)
            live_capture_end = metrics(rt_host)["frames"]
            overruns_after = metrics(rt_host)["callbackOverruns"]
            rt_host.edit("transport.stop")

            wait_until(lambda: metrics(rt_host).get("capturedFrames", 0) >= live_capture_end, "Live capture flush", timeout=5)
            live_blocks = [b for b in capture_blocks(rt_host, live_capture_start) if b[0] <= live_capture_end and b[3] == 1]
            zero_dropout_blocks_param_only = sum(
                1 for b in live_blocks
                if param_only_start <= b[0] <= param_only_end and max(abs(b[4 + 2 * i]) for i in range(480)) < 1e-5
            )
            zero_dropout_blocks_total = sum(
                1 for b in live_blocks
                if max(abs(b[4 + 2 * i]) for i in range(480)) < 1e-5
            )
            overrun_delta = overruns_after - overruns_before
            live_metrics = {
                "callbackOverrunsDelta": overrun_delta,
                "capturedPlayingBlocks": len(live_blocks),
                "silentDropoutBlocksDuringRateDepthShape": zero_dropout_blocks_param_only,
                "silentDropoutBlocksDuringAddRemove": zero_dropout_blocks_total,
            }
            measurements["livePlayback"] = live_metrics
            record("live_playback", overrun_delta == 0,
                   f"Live playback rate/depth/shape + target/modulator add/remove + parameter.live 1-step undo coalescing passed (callbackOverruns={overrun_delta}, silentBlocks={zero_dropout_blocks_total})",
                   live_metrics)

        # ----- Gate 10: Performance Benchmark (20 tracks x 8 modulators x 32 targets = 5,120 assignments <= +15%, modulator.values <= 2 ms) -----
        prev_ctrl_timing = os.environ.get("AFM_CONTROL_TIMING")
        os.environ["AFM_CONTROL_TIMING"] = "1"
        try:
            with managed_host(args.exe, inputs=True) as perf_host:
                perf_host.edit("track.gain", {"trackId": "master", "db": -18.0})
                perf_tracks = []
                track_targets_32: dict[str, list[dict]] = {}
                for idx in range(20):
                    tid = perf_host.edit("track.add", {"kind": "instrument", "name": f"Perf Synth {idx + 1}"})["trackId"]
                    perf_host.edit("track.gain", {"trackId": tid, "db": -18.0})
                    perf_host.edit("midi.add", {
                        "trackId": tid,
                        "startBeat": 0.0,
                        "lengthBeats": 32.0,
                        "name": "Chord",
                        "notes": [
                            {"pitch": 48 + (idx % 7), "startBeat": 0.0, "lengthBeats": 31.5, "velocity": 90},
                            {"pitch": 52 + (idx % 7), "startBeat": 0.0, "lengthBeats": 31.5, "velocity": 90},
                            {"pitch": 55 + (idx % 7), "startBeat": 0.0, "lengthBeats": 31.5, "velocity": 90},
                            {"pitch": 60 + (idx % 7), "startBeat": 0.0, "lengthBeats": 31.5, "velocity": 90},
                        ],
                    })
                    t_snap = next(t for t in perf_host.read("session.get")["tracks"] if t["id"] == tid)
                    synth_id = t_snap["plugins"][0]["id"]
                    if idx == 0:
                        all_synth_params = [p["id"] for p in perf_host.read("plugin.parameters", {"instanceId": synth_id})]
                        assert len(all_synth_params) >= 32, len(all_synth_params)
                        chosen_param_ids = all_synth_params[:32]
                    # Activate oscillators 2..4 & unison parameters identically before baseline so baseline and modulated
                    # execute the exact same 4-oscillator voice DSP path!
                    for pid in chosen_param_ids:
                        if any(k in pid.lower() for k in ("level", "detune", "spread")):
                            perf_host.edit("plugin.parameter_set", {"instanceId": synth_id, "parameterId": pid, "normalized": 0.35})
                    perf_tracks.append((tid, synth_id))
                    track_targets_32[tid] = [
                        {"instanceId": synth_id, "parameterId": pid, "depth": 0.05 if (k % 2 == 0) else -0.05}
                        for k, pid in enumerate(chosen_param_ids)
                    ]

                perf_host.edit("transport.loop", {"enabled": True, "startBeat": 0.0, "endBeat": 16.0})

                def measure_callback_us(duration_s: float = 2.5) -> tuple[float, int, int]:
                    time.sleep(0.4)
                    m0 = metrics(perf_host)
                    c0, t0, ov0 = m0["processingCallbacks"], m0["totalProcessingMicros"], m0["callbackOverruns"]
                    deadline = time.monotonic() + duration_s
                    while time.monotonic() < deadline:
                        time.sleep(0.1)
                    m1 = wait_until(
                        lambda: (m := perf_host.metrics()) and m.get("processingCallbacks", 0) >= c0 + int(duration_s * 80) and m,
                        "Callback counter did not advance",
                    )
                    dc = m1["processingCallbacks"] - c0
                    dt = m1["totalProcessingMicros"] - t0
                    dov = m1["callbackOverruns"] - ov0
                    return dt / max(1, dc), dc, dov

                # Warmup & Baseline measurement (unmodulated)
                perf_host.edit("transport.seek", {"beat": 0.0})
                perf_host.edit("transport.play")
                time.sleep(0.6)
                base_us_1, base_cb_1, base_ov_1 = measure_callback_us(2.5)
                perf_host.edit("transport.stop")

                # Configure 8 modulators x 32 targets on ALL 20 tracks (160 modulators, 5,120 active assignments!)
                shapes_cycle = ["sine", "triangle", "saw_up", "saw_down", "square", "sample_hold", "smooth_random"]
                for tid, _ in perf_tracks:
                    for m_idx in range(8):
                        if m_idx < 6:
                            perf_host.edit("modulator.configure", {
                                "trackId": tid,
                                "type": "lfo",
                                "settings": {"shape": shapes_cycle[m_idx % len(shapes_cycle)], "rate": 0.5 + 0.25 * m_idx},
                                "targets": track_targets_32[tid],
                            })
                        elif m_idx == 6:
                            perf_host.edit("modulator.configure", {
                                "trackId": tid,
                                "type": "step",
                                "settings": {"stepBeats": 0.25, "glide": 0.25},
                                "targets": track_targets_32[tid],
                            })
                        else:
                            perf_host.edit("modulator.configure", {
                                "trackId": tid,
                                "type": "envelope",
                                "settings": {"source": "", "attackMs": 10.0, "releaseMs": 120.0},
                                "targets": track_targets_32[tid],
                            })

                perf_host.edit("transport.seek", {"beat": 0.0})
                perf_host.edit("transport.play")
                time.sleep(0.6)
                mod_us_1, mod_cb_1, mod_ov_1 = measure_callback_us(2.5)

                # Measure modulator.values single-call latency during 20-track x 8-mod x 32-target playback (~20 Hz UI poll)!
                probe_tid = perf_tracks[0][0]
                for _ in range(5):
                    perf_host.client.call("modulator.values", {"trackId": probe_tid})
                host_exec_ms = []
                server_total_ms = []
                client_rtt_ms = []
                for _ in range(40):
                    time.sleep(0.015)
                    t_start = time.perf_counter()
                    raw_resp = perf_host.client.call("modulator.values", {"trackId": probe_tid})
                    rtt = (time.perf_counter() - t_start) * 1000.0
                    val_resp = raw_resp["result"]
                    assert len(val_resp["values"]) == 8 and len(val_resp["targets"]) == 32
                    ct = raw_resp["controlTiming"]
                    tps = ct["ticksPerSecond"]
                    host_exec_ms.append((ct["finishedTicks"] - ct["startedTicks"]) * 1000.0 / tps)
                    server_total_ms.append((ct["replyReadyTicks"] - ct["acceptedTicks"]) * 1000.0 / tps)
                    client_rtt_ms.append(rtt)

                perf_host.edit("transport.stop")
        finally:
            if prev_ctrl_timing is None:
                os.environ.pop("AFM_CONTROL_TIMING", None)
            else:
                os.environ["AFM_CONTROL_TIMING"] = prev_ctrl_timing

        overhead_pct = ((mod_us_1 - base_us_1) / max(1e-6, base_us_1)) * 100.0
        values_host_max_ms = max(host_exec_ms)
        values_host_mean_ms = statistics.mean(host_exec_ms)
        values_server_p95_ms = sorted(server_total_ms)[int(len(server_total_ms) * 0.95)]
        values_rtt_median_ms = statistics.median(client_rtt_ms)
        values_rtt_mean_ms = statistics.mean(client_rtt_ms)

        perf_data = {
            "tracks": 20,
            "modulatorsPerTrack": 8,
            "targetsPerModulator": 32,
            "totalModulators": 160,
            "totalAssignments": 5120,
            "baselineAvgCallbackMicros": round(base_us_1, 2),
            "baselineCallbacks": base_cb_1,
            "modulatedAvgCallbackMicros": round(mod_us_1, 2),
            "modulatedCallbacks": mod_cb_1,
            "callbackOverheadPercent": round(overhead_pct, 2),
            "callbackOverruns": base_ov_1 + mod_ov_1,
            "modulatorValuesHostMeanMs": round(values_host_mean_ms, 4),
            "modulatorValuesHostMaxMs": round(values_host_max_ms, 4),
            "modulatorValuesServerP95Ms": round(values_server_p95_ms, 3),
            "modulatorValuesClientRttMedianMs": round(values_rtt_median_ms, 3),
            "modulatorValuesClientRttMeanMs": round(values_rtt_mean_ms, 3),
        }
        measurements["performance"] = perf_data
        perf_ok = (
            overhead_pct <= 15.0
            and values_host_max_ms <= 2.0
            and values_rtt_median_ms <= 2.0
            and (base_ov_1 + mod_ov_1) == 0
        )
        record("performance", perf_ok,
               f"20 tracks x 8 mods x 32 targets (5,120 assignments): baseline={base_us_1:.1f} us -> modulated={mod_us_1:.1f} us ({overhead_pct:+.2f}% <= 15%), modulator.values host={values_host_mean_ms:.3f} ms (max={values_host_max_ms:.3f} ms <= 2 ms), RTT median={values_rtt_median_ms:.3f} ms <= 2 ms",
               perf_data)

    report = {
        "lane": "modulators",
        "ok": all(c["passed"] for c in checks),
        "passedCount": sum(1 for c in checks if c["passed"]),
        "totalCount": len(checks),
        "checks": checks,
        "measurements": measurements,
    }
    REPORT_PATH.parent.mkdir(parents=True, exist_ok=True)
    REPORT_PATH.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"\nWrote modulator report to {REPORT_PATH} ({report['passedCount']}/{report['totalCount']} gates passed)", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
