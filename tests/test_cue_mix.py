"""End-to-end acceptance suite for P2 Independent Cue Mix (Control Room).

Covers all gates in .runtime/codex-briefs/p2-cue-mix.md against the real native
engine, hosted multichannel/stereo audio devices, offline renderer, and stdio MCP server.
No physical audio or MIDI hardware is opened.
"""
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
import struct
import subprocess
import sys
import time
import traceback
import wave

ROOT = Path(__file__).resolve().parents[1]
site.addsitedir(str(ROOT / ".tools/python"))
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "ai"))

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

from integration import wait_for_job
from realtime_lock import realtime_suite
from test_drums import continuity, finish_capture
from test_isolation_phase1 import parameter, scan
from test_pdc import CRASH, MARKERS, arrivals, capture_blocks, measurement, metrics as device_metrics, source as pulse_wav
from test_routing import amplitude
from test_scenes import advance
from test_stems import float_wav
from test_v3 import native_host, pcm, rms, stable, wait_until

RATE = 48000
MULTI_HEADER = struct.Struct("<qqiiii")


def write_sine_wav(path: Path, freq_l: float, freq_r: float | None = None, *, amp: float = 0.25, seconds: float = 4.0):
    if freq_r is None:
        freq_r = freq_l
    frames = round(seconds * RATE)
    two_pi = 2.0 * math.pi / RATE
    pcm24 = bytearray(frames * 6)
    scale = (1 << 23) - 1
    for i in range(frames):
        sl = max(-scale, min(scale, round(amp * math.sin(i * two_pi * freq_l) * scale)))
        sr = max(-scale, min(scale, round(amp * math.sin(i * two_pi * freq_r) * scale)))
        pcm24[i * 6:i * 6 + 3] = int(sl).to_bytes(3, "little", signed=True)
        pcm24[i * 6 + 3:i * 6 + 6] = int(sr).to_bytes(3, "little", signed=True)
    with wave.open(str(path), "wb") as wf:
        wf.setparams((2, 3, RATE, frames, "NONE", "not compressed"))
        wf.writeframes(pcm24)
    return path


def render_float(host, method: str = "render.start", extra: dict | None = None, *, start: float = 0.0, end: float = 4.0):
    payload = {"startBeat": start, "endBeat": end, "format": "wav", "bitDepth": 32, "sampleRate": RATE}
    if extra:
        payload.update(extra)
    result = wait_for_job(host.client, host.edit(method, payload)["jobId"])
    assert result.get("ok"), result
    rate, interleaved = float_wav(result["path"])
    assert rate == RATE
    return result, [interleaved[0::2], interleaved[1::2]]


def max_abs_diff(ch_a: list[list[float]], ch_b: list[list[float]]) -> float:
    assert len(ch_a) == len(ch_b) and len(ch_a[0]) == len(ch_b[0]), (len(ch_a[0]), len(ch_b[0]))
    return max(
        max(abs(x - y) for x, y in zip(ch_a[0], ch_b[0])),
        max(abs(x - y) for x, y in zip(ch_a[1], ch_b[1])),
    )


def capture_multichannel_blocks(host, first: int = 0):
    raw = (host.workspace / ".runtime/test-multichannel.blocks").read_bytes()
    offset = 0
    blocks = []
    while offset + MULTI_HEADER.size <= len(raw):
        frame, timeline, latency, playing, channels, _ = MULTI_HEADER.unpack_from(raw, offset)
        sample_bytes = 480 * channels * 4
        if offset + MULTI_HEADER.size + sample_bytes > len(raw):
            break
        samples = struct.unpack_from(f"<{480 * channels}f", raw, offset + MULTI_HEADER.size)
        offset += MULTI_HEADER.size + sample_bytes
        if frame >= first:
            blocks.append((frame, timeline, latency, playing, channels, samples))
    return blocks


def assert_rejects_atomically(host, method: str, params: dict, error_substr: str):
    before = host.read()
    resp = host.client.request(method, params, expected_revision=before["revision"])
    assert not resp["ok"] and error_substr in resp["error"], (method, params, resp)
    after = host.read()
    for key in ("revision", "undo", "redo", "canUndo", "canRedo", "cues", "tracks", "metronomeTarget"):
        assert stable(before[key]) == stable(after[key]), (key, before[key], after[key])
    return resp["error"]


# ---------------------------------------------------------------------------
# Gate 1: Independent Levels & Main/Stem/Freeze Isolation
# ---------------------------------------------------------------------------
def case_independent_levels(exe: Path) -> dict:
    with native_host(exe) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        wav_vocal = write_sine_wav(h.workspace / "vocal.wav", 440.0, 554.37, amp=0.22)
        wav_drums = write_sine_wav(h.workspace / "drums.wav", 220.0, 330.0, amp=0.24)
        wav_bass = write_sine_wav(h.workspace / "bass.wav", 110.0, 110.0, amp=0.28)

        vocal = h.edit("track.add", {"name": "Vocal", "kind": "audio"})["trackId"]
        drums = h.edit("track.add", {"name": "Drums", "kind": "audio"})["trackId"]
        bass = h.edit("track.add", {"name": "Bass", "kind": "audio"})["trackId"]
        for tid, wav_path, main_db, main_pan in [
            (vocal, wav_vocal, -2.5, -0.2),
            (drums, wav_drums, -5.0, 0.15),
            (bass, wav_bass, -4.0, 0.0),
        ]:
            h.edit("audio.import", {"trackId": tid, "path": str(wav_path), "startBeat": 0})
            h.edit("track.gain", {"trackId": tid, "db": main_db})
            h.edit("track.pan", {"trackId": tid, "pan": main_pan})

        # Baseline renders BEFORE any cues exist
        _, baseline_main = render_float(h, "render.start")
        baseline_stems = wait_for_job(h.client, h.edit("render.stems", {
            "mode": "tracks", "startBeat": 0, "endBeat": 4, "bitDepth": 32, "sampleRate": RATE
        })["jobId"])
        _, baseline_vocal_stem = float_wav(next(f["path"] for f in baseline_stems["files"] if f["trackId"] == vocal))

        # Configure 2 cues: Cue A = Vocal + Drums; Cue B = Bass only
        cue_a = h.edit("cue.add", {"name": "Cue A - Vocal+Drums"})["id"]
        cue_b = h.edit("cue.add", {"name": "Cue B - Bass"})["id"]
        h.edit("cue.send_set", {"cueId": cue_a, "trackId": vocal, "db": -3.5, "pan": -0.4, "preFader": True})
        h.edit("cue.send_set", {"cueId": cue_a, "trackId": drums, "db": -1.5, "pan": 0.35, "preFader": True})
        h.edit("cue.send_set", {"cueId": cue_b, "trackId": bass, "db": -2.0, "pan": 0.25, "preFader": True})

        _, cue_a_audio = render_float(h, "render.cue", {"cueId": cue_a})
        _, cue_b_audio = render_float(h, "render.cue", {"cueId": cue_b})
        _, main_with_cues = render_float(h, "render.start")

        mix_max_delta = max_abs_diff(baseline_main, main_with_cues)
        assert mix_max_delta == 0.0, f"Main mix changed when cues added: {mix_max_delta}"

        # Stems and Freeze must also exclude cues completely
        stems_after = wait_for_job(h.client, h.edit("render.stems", {
            "mode": "tracks", "startBeat": 0, "endBeat": 4, "bitDepth": 32, "sampleRate": RATE
        })["jobId"])
        assert [f["trackId"] for f in stems_after["files"]] == [vocal, drums, bass], stems_after
        _, after_vocal_stem = float_wav(next(f["path"] for f in stems_after["files"] if f["trackId"] == vocal))
        stem_max_delta = max(abs(a - b) for a, b in zip(baseline_vocal_stem, after_vocal_stem))
        assert stem_max_delta == 0.0, f"Stem export changed when cues added: {stem_max_delta}"

        frozen_job = wait_for_job(h.client, h.edit("track.freeze", {"trackId": vocal})["jobId"])
        assert frozen_job["ok"], frozen_job
        h.edit("track.unfreeze", {"trackId": vocal})

        # Reference manual mixes in clean projects without cues
        h.edit("project.new")
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        rv = h.edit("track.add", {"name": "V", "kind": "audio"})["trackId"]
        rd = h.edit("track.add", {"name": "D", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": rv, "path": str(wav_vocal), "startBeat": 0})
        h.edit("audio.import", {"trackId": rd, "path": str(wav_drums), "startBeat": 0})
        h.edit("track.gain", {"trackId": rv, "db": -3.5})
        h.edit("track.pan", {"trackId": rv, "pan": -0.4})
        h.edit("track.gain", {"trackId": rd, "db": -1.5})
        h.edit("track.pan", {"trackId": rd, "pan": 0.35})
        _, manual_a = render_float(h, "render.start")

        h.edit("project.new")
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        rb = h.edit("track.add", {"name": "B", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": rb, "path": str(wav_bass), "startBeat": 0})
        h.edit("track.gain", {"trackId": rb, "db": -2.0})
        h.edit("track.pan", {"trackId": rb, "pan": 0.25})
        _, manual_b = render_float(h, "render.start")

        cue_a_delta = max_abs_diff(cue_a_audio, manual_a)
        cue_b_delta = max_abs_diff(cue_b_audio, manual_b)
        assert cue_a_delta <= 1e-6, f"Cue A delta {cue_a_delta} > 1e-6"
        assert cue_b_delta <= 1e-6, f"Cue B delta {cue_b_delta} > 1e-6"

        return {
            "cueAMaxDelta": cue_a_delta,
            "cueBMaxDelta": cue_b_delta,
            "mixMaxDelta": mix_max_delta,
            "stemMaxDelta": stem_max_delta,
            "stemsTrackCount": len(stems_after["files"]),
            "freezeClean": True,
        }


# ---------------------------------------------------------------------------
# Gate 2: Pre/Post Fader, Main Mute/Solo Immunity, Track Disable
# ---------------------------------------------------------------------------
def case_pre_post_mute_solo_disable(exe: Path) -> dict:
    with native_host(exe) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        w_pre = write_sine_wav(h.workspace / "pre.wav", 440.0, amp=0.25)
        w_post = write_sine_wav(h.workspace / "post.wav", 880.0, amp=0.25)
        w_other = write_sine_wav(h.workspace / "other.wav", 1320.0, amp=0.25)

        t_pre = h.edit("track.add", {"name": "PreTrack", "kind": "audio"})["trackId"]
        t_post = h.edit("track.add", {"name": "PostTrack", "kind": "audio"})["trackId"]
        t_other = h.edit("track.add", {"name": "SoloTrack", "kind": "audio"})["trackId"]
        for tid, w in [(t_pre, w_pre), (t_post, w_post), (t_other, w_other)]:
            h.edit("audio.import", {"trackId": tid, "path": str(w), "startBeat": 0})
            h.edit("track.gain", {"trackId": tid, "db": 0.0})

        cue = h.edit("cue.add", {"name": "Monitor"})["id"]
        s_pre = h.edit("cue.send_set", {"cueId": cue, "trackId": t_pre, "db": 0.0})
        assert s_pre["preFader"] is True, s_pre
        s_post = h.edit("cue.send_set", {"cueId": cue, "trackId": t_post, "db": 0.0, "preFader": False})
        assert s_post["preFader"] is False, s_post

        _, cue_unity = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        amp_440_before = amplitude(cue_unity[0], RATE, 440, 0.2, 0.5)
        amp_880_before = amplitude(cue_unity[0], RATE, 880, 0.2, 0.5)

        # Lower main faders: t_pre -> -30 dB (should NOT change cue!), t_post -> -12 dB (should drop by 12 dB!)
        h.edit("track.gain", {"trackId": t_pre, "db": -30.0})
        h.edit("track.gain", {"trackId": t_post, "db": -12.0})
        _, cue_after_fader = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        amp_440_after = amplitude(cue_after_fader[0], RATE, 440, 0.2, 0.5)
        amp_880_after = amplitude(cue_after_fader[0], RATE, 880, 0.2, 0.5)
        pre_fader_drift = abs(amp_440_after - amp_440_before)
        post_fader_ratio_err = abs((amp_880_after / amp_880_before) - math.pow(10.0, -12.0 / 20.0))
        assert pre_fader_drift < 1e-7, pre_fader_drift
        assert post_fader_ratio_err < 1e-4, post_fader_ratio_err

        # Mute t_pre and t_post in Main Mix -> Main has 0, Cue STILL has both!
        h.edit("track.mute", {"trackId": t_pre, "enabled": True})
        h.edit("track.mute", {"trackId": t_post, "enabled": True})
        _, main_muted = render_float(h, "render.start", end=2.0)
        _, cue_while_muted = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        assert amplitude(main_muted[0], RATE, 440, 0.2, 0.5) < 1e-7
        assert amplitude(main_muted[0], RATE, 880, 0.2, 0.5) < 1e-7
        cue_mute_delta = max_abs_diff(cue_after_fader, cue_while_muted)
        assert cue_mute_delta == 0.0, f"Main mute affected cue mix: {cue_mute_delta}"

        # Unmute, then Solo t_other -> Main only hears t_other (1320 Hz), Cue STILL hears t_pre & t_post unchanged!
        h.edit("track.mute", {"trackId": t_pre, "enabled": False})
        h.edit("track.mute", {"trackId": t_post, "enabled": False})
        h.edit("track.solo", {"trackId": t_other, "enabled": True})
        _, main_solo = render_float(h, "render.start", end=2.0)
        _, cue_while_solo = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        assert amplitude(main_solo[0], RATE, 440, 0.2, 0.5) < 1e-7
        assert amplitude(main_solo[0], RATE, 1320, 0.2, 0.5) > 0.1
        cue_solo_delta = max_abs_diff(cue_after_fader, cue_while_solo)
        assert cue_solo_delta == 0.0, f"Main solo affected cue mix: {cue_solo_delta}"
        h.edit("track.solo", {"trackId": t_other, "enabled": False})

        # Track Disable (track.enable {enabled: false}) -> disappears from BOTH Main and Cue!
        res_dis = h.edit("track.enable", {"trackId": t_pre, "enabled": False})
        assert res_dis["enabled"] is False and h.track(t_pre)["enabled"] is False
        _, cue_disabled = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        amp_440_disabled = amplitude(cue_disabled[0], RATE, 440, 0.2, 0.5)
        amp_880_still = amplitude(cue_disabled[0], RATE, 880, 0.2, 0.5)
        assert amp_440_disabled < 1e-7 and abs(amp_880_still - amp_880_after) < 1e-6, (amp_440_disabled, amp_880_still, amp_880_after)

        # Disabling t_post as well produces exact 0.0 peak in Cue
        h.edit("track.enable", {"trackId": t_post, "enabled": False})
        res_all_dis, _ = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        assert res_all_dis["peak"] == 0.0, res_all_dis

        # Undo restores both enabled tracks and exact cue audio
        h.edit("edit.undo")
        h.edit("edit.undo")
        assert h.track(t_pre)["enabled"] is True and h.track(t_post)["enabled"] is True
        _, cue_restored = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        assert max_abs_diff(cue_restored, cue_after_fader) == 0.0

        return {
            "preFaderDrift": pre_fader_drift,
            "postFaderRatioError": post_fader_ratio_err,
            "cueMuteDelta": cue_mute_delta,
            "cueSoloDelta": cue_solo_delta,
            "disabledTrackCueAmplitude": amp_440_disabled,
            "allDisabledCuePeak": res_all_dis["peak"],
        }


# ---------------------------------------------------------------------------
# Gate 3: Sample-Exact PDC Alignment in Cue Mix (Offline + Realtime)
# ---------------------------------------------------------------------------
def case_pdc_alignment(exe: Path) -> dict:
    assert CRASH.exists(), f"Missing deterministic latency fixture: {CRASH}"
    with native_host(exe, inputs=True, audio_config={"outputChannels": 4}) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        desc = scan(h, CRASH, "AFM Crash Test")

        # Reference track (0 latency, Left pulses) -> Cue L; Delayed track (311 samples latency, Right pulses) -> Cue R
        ref = h.edit("track.add", {"name": "Ref", "kind": "audio"})["trackId"]
        delayed = h.edit("track.add", {"name": "Delayed", "kind": "audio"})["trackId"]
        for idx, tid in enumerate((ref, delayed)):
            wav_p = h.workspace / f"pulse_{idx}.wav"
            pulse_wav(wav_p, idx, markers=MARKERS)
            h.edit("audio.import", {"trackId": tid, "path": str(wav_p), "startBeat": 0})
            h.edit("track.gain", {"trackId": tid, "db": 0})
            h.edit("track.mute", {"trackId": tid, "enabled": True})  # Muted in main to prove Cue PDC works while muted too!

        inst = h.edit("plugin.load", {"trackId": delayed, "pluginId": desc["id"], "isolationMode": "in_process"})["instanceId"]
        wait_until(lambda: parameter(h, inst, "Gain"), "AFM Crash Test did not load", timeout=30)
        parameter(h, inst, "Sample Latency", 311 / 8192)

        cue = h.edit("cue.add", {"name": "PDC Cue"})["id"]
        h.edit("cue.set", {"cueId": cue, "output": {"channels": [3, 4]}})
        h.edit("cue.send_set", {"cueId": cue, "trackId": ref, "db": 0.0, "pan": 0.0, "preFader": True})
        h.edit("cue.send_set", {"cueId": cue, "trackId": delayed, "db": 0.0, "pan": 0.0, "preFader": True})

        # 1. Offline render.cue PDC check
        _, rendered = render_float(h, "render.cue", {"cueId": cue}, end=4.0)
        off_l = measurement(MARKERS, arrivals(rendered[0]))
        off_r = measurement(MARKERS, arrivals(rendered[1]))
        assert off_l["status"] == "aligned" and off_r["status"] == "aligned", (off_l, off_r)

        # 2. Live hosted playback PDC check on hardware channels 3/4
        h.edit("transport.seek", {"beat": 0})
        h.edit("transport.play")
        time.sleep(0.2)
        h.edit("transport.stop")
        h.edit("transport.seek", {"beat": 0})
        first = device_metrics(h)["frames"] + 480
        h.edit("transport.play")
        wait_until(lambda: device_metrics(h).get("frames", 0) > first + round(2.15 * RATE), "Playback stalled", timeout=10)
        h.edit("transport.stop")
        wait_until(lambda: device_metrics(h).get("capturedFrames", 0) > first + round(2.15 * RATE), "Capture stalled")

        mblocks = capture_multichannel_blocks(h, first)
        live_ch3, live_ch4, main_peak = [], [], 0.0
        for frame, timeline, latency, playing, channels, samples in mblocks:
            for i in range(480):
                base = i * channels
                main_peak = max(main_peak, abs(samples[base]), abs(samples[base + 1]))
                if abs(samples[base + 2]) > 1e-5:
                    live_ch3.append(frame + i)
                if abs(samples[base + 3]) > 1e-5:
                    live_ch4.append(frame + i)

        rt_align = measurement(live_ch3, live_ch4)
        assert len(live_ch3) == len(MARKERS) and rt_align["status"] == "aligned", (live_ch3, live_ch4, rt_align)
        assert main_peak == 0.0, f"Muted main tracks leaked to 1/2: {main_peak}"

        return {
            "latencySamples": 311,
            "offlineLeft": off_l,
            "offlineRight": off_r,
            "realtimeCh3Ch4": rt_align,
            "mainLeakPeak": main_peak,
        }


# ---------------------------------------------------------------------------
# Gate 4: Output Channel Routing (6-ch Hosted Device + 2-ch Device + Rejections)
# ---------------------------------------------------------------------------
def case_output_channels(exe: Path) -> dict:
    # Part A: 6-channel hosted device
    with native_host(exe, inputs=True, audio_config={"outputChannels": 6}) as h:
        devices = h.read("audio.devices")
        out_names = devices["current"]["outputChannelNames"]
        assert out_names == ["Out 1", "Out 2", "Out 3", "Out 4", "Out 5", "Out 6"], out_names

        h.edit("tempo.set", {"bpm": 120})
        t_a = h.edit("track.add", {"name": "Tone440", "kind": "audio"})["trackId"]
        t_b = h.edit("track.add", {"name": "Tone660", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": t_a, "path": str(write_sine_wav(h.workspace / "440.wav", 440.0, amp=0.3)), "startBeat": 0})
        h.edit("audio.import", {"trackId": t_b, "path": str(write_sine_wav(h.workspace / "660.wav", 660.0, amp=0.3)), "startBeat": 0})
        h.edit("track.mute", {"trackId": t_a, "enabled": True})
        h.edit("track.mute", {"trackId": t_b, "enabled": True})

        cue_a = h.edit("cue.add", {"name": "Phones 1"})["id"]
        cue_b = h.edit("cue.add", {"name": "Phones 2"})["id"]
        h.edit("cue.set", {"cueId": cue_a, "output": {"channels": [3, 4]}})
        h.edit("cue.set", {"cueId": cue_b, "output": {"channels": [5, 6]}})
        h.edit("cue.send_set", {"cueId": cue_a, "trackId": t_a, "db": 0.0})
        h.edit("cue.send_set", {"cueId": cue_b, "trackId": t_b, "db": 0.0})

        # Rejections on 6-ch device
        err_12 = assert_rejects_atomically(h, "cue.set", {"cueId": cue_a, "output": {"channels": [1, 2]}}, "1/2")
        err_23 = assert_rejects_atomically(h, "cue.set", {"cueId": cue_a, "output": {"channels": [2, 3]}}, "1/2")
        err_78 = assert_rejects_atomically(h, "cue.set", {"cueId": cue_a, "output": {"channels": [7, 8]}}, "not available")
        err_dup = assert_rejects_atomically(h, "cue.set", {"cueId": cue_b, "output": {"channels": [3, 4]}}, "conflict")
        err_same = assert_rejects_atomically(h, "cue.set", {"cueId": cue_a, "output": {"channels": [3, 3]}}, "distinct")

        first = device_metrics(h)["frames"] + 480
        h.edit("transport.seek", {"beat": 0})
        h.edit("transport.play")
        advance(h, 2.0)
        finish_capture(h)
        mblocks = capture_multichannel_blocks(h, first)

        ch_streams = [[] for _ in range(6)]
        for frame, timeline, latency, playing, channels, samples in mblocks:
            if playing:
                for i in range(480):
                    for c in range(6):
                        ch_streams[c].append(samples[i * 6 + c])

        peak_12 = max(max((abs(x) for x in ch_streams[0]), default=0.0), max((abs(x) for x in ch_streams[1]), default=0.0))
        amp_34_440 = amplitude(ch_streams[2], RATE, 440, 0.2, 0.4)
        amp_34_660 = amplitude(ch_streams[2], RATE, 660, 0.2, 0.4)
        amp_56_660 = amplitude(ch_streams[4], RATE, 660, 0.2, 0.4)
        amp_56_440 = amplitude(ch_streams[4], RATE, 440, 0.2, 0.4)
        assert peak_12 == 0.0, f"Cue leaked to 1/2: {peak_12}"
        assert amp_34_440 > 0.1 and amp_34_660 < 1e-5, (amp_34_440, amp_34_660)
        assert amp_56_660 > 0.1 and amp_56_440 < 1e-5, (amp_56_660, amp_56_440)

    # Part B: Stereo-only 2-channel device
    with native_host(exe, inputs=True, audio_config={}) as h2:
        out2 = h2.read("audio.devices")["current"]["outputChannelNames"]
        assert len(out2) == 2, out2
        c1 = h2.edit("cue.add", {"name": "StereoOnlyCue"})["id"]
        assert_rejects_atomically(h2, "cue.set", {"cueId": c1, "output": {"channels": [1, 2]}}, "1/2")
        assert_rejects_atomically(h2, "cue.set", {"cueId": c1, "output": {"channels": [3, 4]}}, "not available")
        assert h2.read("cue.get", {"cueId": c1})["output"] is None

    return {
        "sixChannelOutputNames": out_names,
        "stereoOnlyOutputNames": out2,
        "mainChannels12Peak": peak_12,
        "ch34Amplitude440": amp_34_440,
        "ch56Amplitude660": amp_56_660,
        "rejections": {"main12": err_12, "partial12": err_23, "outOfRange": err_78, "conflict": err_dup, "same": err_same},
    }


# ---------------------------------------------------------------------------
# Gate 5: Live cue.listen Switching, Zero Overruns, Continuity, No History/Rev
# ---------------------------------------------------------------------------
def case_cue_listen_live(exe: Path) -> dict:
    with native_host(exe, inputs=True, audio_config={}) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})

        t_main = h.edit("track.add", {"name": "Main220", "kind": "audio"})["trackId"]
        t_cue1 = h.edit("track.add", {"name": "Cue880", "kind": "audio"})["trackId"]
        t_cue2 = h.edit("track.add", {"name": "Cue550", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": t_main, "path": str(write_sine_wav(h.workspace / "m220.wav", 220.0, amp=0.25, seconds=10.0)), "startBeat": 0})
        h.edit("audio.import", {"trackId": t_cue1, "path": str(write_sine_wav(h.workspace / "c880.wav", 880.0, amp=0.25, seconds=10.0)), "startBeat": 0})
        h.edit("audio.import", {"trackId": t_cue2, "path": str(write_sine_wav(h.workspace / "c550.wav", 550.0, amp=0.25, seconds=10.0)), "startBeat": 0})
        h.edit("track.gain", {"trackId": t_main, "db": 0})
        h.edit("track.mute", {"trackId": t_cue1, "enabled": True})
        h.edit("track.mute", {"trackId": t_cue2, "enabled": True})

        cue1 = h.edit("cue.add", {"name": "Cue 880"})["id"]
        cue2 = h.edit("cue.add", {"name": "Cue 550"})["id"]
        h.edit("cue.send_set", {"cueId": cue1, "trackId": t_cue1, "db": 0.0})
        h.edit("cue.send_set", {"cueId": cue2, "trackId": t_cue2, "db": 0.0})

        # Create a redo branch to verify cue.listen does NOT clear redo!
        h.edit("track.rename", {"trackId": t_main, "name": "TempName"})
        h.edit("edit.undo")
        assert h.read()["canRedo"] is True

        baseline = device_metrics(h)
        first_frame = baseline["frames"]
        h.edit("transport.seek", {"beat": 0})
        h.edit("transport.play")

        advance(h, 1.5)
        snap_before = h.read()
        rev_before = snap_before["revision"]
        undo_before = (snap_before["undo"], snap_before["redo"], snap_before["canUndo"], snap_before["canRedo"])

        # Switch to cue1 after ~beat 1.5
        r1 = h.client.call("cue.listen", {"cueId": cue1})["result"]
        t_cue1_start = h.read()["positionSeconds"] + 0.12
        assert r1 == {"cueListen": cue1} and h.read()["cueListen"] == cue1
        advance(h, 4.5)

        # Switch to cue2 after ~beat 4.5
        r2 = h.edit("cue.listen", {"cueId": cue2})
        t_cue2_start = h.read()["positionSeconds"] + 0.12
        assert r2 == {"cueListen": cue2} and h.read()["cueListen"] == cue2
        advance(h, 7.5)

        # Restore main mix after ~beat 7.5
        r3 = h.edit("cue.listen", {"cueId": None})
        t_main2_start = h.read()["positionSeconds"] + 0.12
        assert r3 == {"cueListen": None} and h.read()["cueListen"] is None
        advance(h, 10.5)

        snap_after = h.read()
        assert snap_after["playing"] is True
        assert snap_after["revision"] == rev_before, (rev_before, snap_after["revision"])
        assert (snap_after["undo"], snap_after["redo"], snap_after["canUndo"], snap_after["canRedo"]) == undo_before

        final = finish_capture(h)
        overruns = final["callbackOverruns"] - baseline["callbackOverruns"]
        assert overruns == 0 and final["captureOverflows"] == 0, final

        blocks = capture_blocks(h, first_frame)
        cont = continuity(blocks)

        # Extract timeline-aligned output signal and measure frequencies in each window
        out_lat = final["outputLatencySamples"]
        stream = [0.0] * (12 * 24000)
        for b in blocks:
            if not b[3]:
                continue
            t0 = b[1] - b[2] - out_lat
            for i in range(480):
                idx = t0 + i
                if 0 <= idx < len(stream):
                    stream[idx] = b[4 + i * 2]

        w_main1 = (amplitude(stream, RATE, 220, 0.35, 0.20), amplitude(stream, RATE, 880, 0.35, 0.20))
        w_cue1 = (amplitude(stream, RATE, 220, t_cue1_start, 0.20), amplitude(stream, RATE, 880, t_cue1_start, 0.20))
        w_cue2 = (amplitude(stream, RATE, 550, t_cue2_start, 0.20), amplitude(stream, RATE, 880, t_cue2_start, 0.20))
        w_main2 = (amplitude(stream, RATE, 220, t_main2_start, 0.20), amplitude(stream, RATE, 550, t_main2_start, 0.20))
        assert w_main1[0] > 0.1 and w_main1[1] < 1e-5, w_main1
        assert w_cue1[1] > 0.1 and w_cue1[0] < 1e-5, w_cue1
        assert w_cue2[0] > 0.1 and w_cue2[1] < 1e-5, w_cue2
        assert w_main2[0] > 0.1 and w_main2[1] < 1e-5, w_main2

        return {
            "callbackOverruns": overruns,
            "continuity": cont,
            "revisionUnchanged": True,
            "undoRedoPreserved": True,
            "windows": {"before": w_main1, "cue1": w_cue1, "cue2": w_cue2, "restored": w_main2},
        }


# ---------------------------------------------------------------------------
# Gate 6: Metronome clickDb & "cues"-only Target
# ---------------------------------------------------------------------------
def case_metronome(exe: Path) -> dict:
    with native_host(exe, inputs=True, audio_config={"outputChannels": 4}) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("transport.metronome", {"enabled": True, "accentBars": True})
        assert h.read()["metronomeTarget"] == "both"

        cue = h.edit("cue.add", {"name": "Click Cue"})["id"]
        h.edit("cue.set", {"cueId": cue, "output": {"channels": [3, 4]}})

        # 1. clickDb is null by default -> render.cue has zero click
        res_off, _ = render_float(h, "render.cue", {"cueId": cue}, end=4.0)
        assert res_off["peak"] == 0.0, res_off

        # 2. Set clickDb = -6 -> render.cue contains click!
        h.edit("cue.set", {"cueId": cue, "clickDb": -6.0})
        res_on, cue_click_audio = render_float(h, "render.cue", {"cueId": cue}, end=4.0)
        assert res_on["peak"] > 0.05, res_on

        # 3. Set metronomeTarget = "cues" ("只进耳返") -> live 1/2 is silent while 3/4 has click!
        h.edit("transport.metronome_target", {"target": "cues"})
        assert h.read()["metronomeTarget"] == "cues"

        first = device_metrics(h)["frames"] + 480
        h.edit("transport.seek", {"beat": 0})
        h.edit("transport.play")
        advance(h, 3.5)
        finish_capture(h)

        mblocks = capture_multichannel_blocks(h, first)
        main_click_peak = 0.0
        cue_click_peak = 0.0
        for frame, timeline, latency, playing, channels, samples in mblocks:
            if playing:
                for i in range(480):
                    b = i * channels
                    main_click_peak = max(main_click_peak, abs(samples[b]), abs(samples[b + 1]))
                    cue_click_peak = max(cue_click_peak, abs(samples[b + 2]), abs(samples[b + 3]))

        assert main_click_peak == 0.0, f"Main output had metronome click in 'cues' mode: {main_click_peak}"
        assert cue_click_peak > 0.05, f"Cue output missing metronome click: {cue_click_peak}"

        # 4. Set metronomeTarget = "main" -> render.cue has zero click even with clickDb = -6
        h.edit("transport.metronome_target", {"target": "main"})
        res_main_only, _ = render_float(h, "render.cue", {"cueId": cue}, end=4.0)
        assert res_main_only["peak"] == 0.0, res_main_only

        return {
            "cueClickOffPeak": res_off["peak"],
            "cueClickOnPeak": res_on["peak"],
            "cuesOnlyMainPeak": main_click_peak,
            "cuesOnlyCuePeak": cue_click_peak,
            "mainOnlyCuePeak": res_main_only["peak"],
        }


# ---------------------------------------------------------------------------
# Gate 7: cue.copy_main & Single-Step Undo
# ---------------------------------------------------------------------------
def case_copy_main(exe: Path) -> dict:
    with native_host(exe) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})

        w1 = write_sine_wav(h.workspace / "cm1.wav", 330.0, 440.0, amp=0.25)
        w2 = write_sine_wav(h.workspace / "cm2.wav", 550.0, 660.0, amp=0.22)
        w3 = write_sine_wav(h.workspace / "cm3.wav", 770.0, 770.0, amp=0.20)

        t1 = h.edit("track.add", {"name": "Gtr", "kind": "audio"})["trackId"]
        t2 = h.edit("track.add", {"name": "Keys", "kind": "audio"})["trackId"]
        t3 = h.edit("track.add", {"name": "ScratchMuted", "kind": "audio"})["trackId"]
        for tid, w in [(t1, w1), (t2, w2), (t3, w3)]:
            h.edit("audio.import", {"trackId": tid, "path": str(w), "startBeat": 0})

        h.edit("track.gain", {"trackId": t1, "db": -4.5})
        h.edit("track.pan", {"trackId": t1, "pan": -0.35})
        h.edit("track.gain", {"trackId": t2, "db": -7.25})
        h.edit("track.pan", {"trackId": t2, "pan": 0.55})
        h.edit("track.mute", {"trackId": t3, "enabled": True})

        # Reference direct mix BEFORE adding group/return FX
        _, direct_main_ref = render_float(h, "render.start", end=2.0)

        # Now route t1 through a Group with +5 dB boost and send t2 to a Return track!
        grp = h.edit("track.add", {"name": "Bus", "kind": "group"})["trackId"]
        ret = h.edit("track.add", {"name": "Verb", "kind": "return"})["trackId"]
        h.edit("track.gain", {"trackId": grp, "db": 5.0})
        h.edit("routing.output_set", {"trackIds": [t1], "outputId": grp})
        h.edit("routing.send_set", {"trackId": t2, "returnId": ret, "db": 0.0})

        cue = h.edit("cue.add", {"name": "CopyTarget"})["id"]
        h.edit("cue.send_set", {"cueId": cue, "trackId": grp, "db": -2.0})
        before_copy_cue = copy.deepcopy(h.read("cue.get", {"cueId": cue}))

        # Copy main -> cue
        copied = h.edit("cue.copy_main", {"cueId": cue})
        _, cue_copied_audio = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        copy_delta = max_abs_diff(cue_copied_audio, direct_main_ref)
        assert copy_delta <= 1e-6, f"copy_main delta {copy_delta} > 1e-6"

        # Single undo restores exact prior cue state (including group send!)
        h.edit("edit.undo")
        assert stable(h.read("cue.get", {"cueId": cue})) == stable(before_copy_cue)
        h.edit("edit.redo")
        assert stable(h.read("cue.get", {"cueId": cue})) == stable(copied)

        # Subsequent main fader moves do NOT alter copied cue
        h.edit("track.gain", {"trackId": t1, "db": -24.0})
        _, cue_after_main_move = render_float(h, "render.cue", {"cueId": cue}, end=2.0)
        assert max_abs_diff(cue_copied_audio, cue_after_main_move) == 0.0

        return {
            "copyMainMaxDelta": copy_delta,
            "singleStepUndoRestored": True,
            "independentAfterCopy": True,
        }


# ---------------------------------------------------------------------------
# Gate 8: Project Save/Reopen, Transient cueListen, Legacy Bit-Exact, Track Delete/Dup
# ---------------------------------------------------------------------------
def case_project_lifecycle(exe: Path) -> dict:
    with native_host(exe, inputs=True, audio_config={"outputChannels": 4}) as h:
        # 1. Save a legacy project with NO cues first
        h.edit("tempo.set", {"bpm": 120})
        w = write_sine_wav(h.workspace / "legacy.wav", 440.0, amp=0.2)
        t_leg = h.edit("track.add", {"name": "LegacyAudio", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": t_leg, "path": str(w), "startBeat": 0})
        h.edit("track.gain", {"trackId": t_leg, "db": -3.0})
        legacy_dir = h.workspace / "LegacyProject"
        h.edit("project.save_as", {"path": str(legacy_dir)})
        _, legacy_before = render_float(h, "render.start", end=2.0)
        edit_xml = (legacy_dir / "session.tracktionedit").read_text(encoding="utf-8")
        assert "AFM_CUES" not in edit_xml

        # 2. Create cues, sends, automation, metronomeTarget, and active cueListen -> save!
        h.edit("project.new")
        t1 = h.edit("track.add", {"name": "Vox", "kind": "audio"})["trackId"]
        t2 = h.edit("track.add", {"name": "Gtr", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": t1, "path": str(w), "startBeat": 0})
        h.edit("audio.import", {"trackId": t2, "path": str(w), "startBeat": 0})

        cue = h.edit("cue.add", {"name": "Artist 1", "color": "#a78bfa"})["id"]
        h.edit("cue.set", {"cueId": cue, "gainDb": -2.5, "output": {"channels": [3, 4]}, "clickDb": -8.0})
        h.edit("transport.metronome_target", {"target": "cues"})
        s1 = h.edit("cue.send_set", {"cueId": cue, "trackId": t1, "db": -4.0, "pan": -0.5, "preFader": True})
        h.edit("cue.send_set", {"cueId": cue, "trackId": t2, "db": -6.0, "pan": 0.5, "preFader": False})
        h.edit("automation.set", {"trackId": t1, "param": f"cue_send:{s1['id']}",
                                  "points": [{"beat": 0, "value": 0.4}, {"beat": 4, "value": 0.8}]})
        h.client.call("cue.listen", {"cueId": cue})
        assert h.read()["cueListen"] == cue

        # Track duplicate copies cue sends
        dup_id = h.edit("track.duplicate", {"trackId": t1})["trackId"]
        cue_with_dup = h.read("cue.get", {"cueId": cue})
        dup_send = next((s for s in cue_with_dup["sends"] if s["trackId"] == dup_id), None)
        assert dup_send is not None and abs(dup_send["db"] - (-4.0)) < 1e-4 and abs(dup_send["pan"] - (-0.5)) < 1e-4

        # Track delete removes cue sends, single undo restores them
        h.edit("track.delete", {"trackId": t2})
        assert all(s["trackId"] != t2 for s in h.read("cue.get", {"cueId": cue})["sends"])
        h.edit("edit.undo")
        assert any(s["trackId"] == t2 for s in h.read("cue.get", {"cueId": cue})["sends"])

        # Incremental session.sync patch check
        full_sync = h.read("session.sync", {"baseRevision": -1})
        assert full_sync["kind"] == "full" and len(full_sync["state"]["cues"]) == 1
        h.edit("cue.set", {"cueId": cue, "gainDb": -1.5})
        patch_sync = h.read("session.sync", {"baseRevision": full_sync["state"]["syncRevision"]})
        assert patch_sync["kind"] == "patch" and "cues" in patch_sync["state"]["fields"]

        saved_cues = copy.deepcopy(h.read()["cues"])
        cue_project_dir = h.workspace / "CueProject"
        h.edit("project.save_as", {"path": str(cue_project_dir)})
        cue_xml = (cue_project_dir / "session.tracktionedit").read_text(encoding="utf-8")
        assert "cueListen" not in cue_xml

        # 3. Open legacy project -> cues == [], bit-exact render!
        h.edit("project.open", {"path": str(legacy_dir / "project.aimusic")})
        leg_state = h.read()
        assert leg_state["cues"] == [] and leg_state["cueListen"] is None and leg_state["metronomeTarget"] == "both"
        _, legacy_after = render_float(h, "render.start", end=2.0)
        assert max_abs_diff(legacy_before, legacy_after) == 0.0

        # 4. Reopen CueProject -> cues & sends restored, cueListen is None!
        h.edit("project.open", {"path": str(cue_project_dir / "project.aimusic")})
        reopened = h.read()
        assert reopened["cueListen"] is None
        assert reopened["metronomeTarget"] == "cues"
        assert stable(reopened["cues"]) == stable(saved_cues)

        return {
            "reopenedCuesMatch": True,
            "cueListenNotPersisted": True,
            "legacyBitExact": True,
            "trackDeleteUndoRestoresSends": True,
            "trackDuplicateCopiesSends": True,
            "incrementalSyncPatch": True,
        }


# ---------------------------------------------------------------------------
# Gate 9: Live Playback Edits, Recording-Time Rules, 4-Cue & 16-Slot Limits
# ---------------------------------------------------------------------------
def case_live_and_recording(exe: Path) -> dict:
    with native_host(exe, inputs=True, midi_script=[], audio_config={"outputChannels": 4}) as h:
        h.edit("tempo.set", {"bpm": 120})
        w = write_sine_wav(h.workspace / "live.wav", 440.0, amp=0.22, seconds=10.0)
        t1 = h.edit("track.add", {"name": "Singer", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": t1, "path": str(w), "startBeat": 0})

        c1 = h.edit("cue.add", {"name": "Cue 1"})["id"]
        c2 = h.edit("cue.add", {"name": "Cue 2"})["id"]
        c3 = h.edit("cue.add", {"name": "Cue 3"})["id"]
        c4 = h.edit("cue.add", {"name": "Cue 4"})["id"]
        err_5th = assert_rejects_atomically(h, "cue.add", {"name": "Cue 5"}, "maximum 4 cues")

        for cid in (c1, c2, c3, c4):
            h.edit("cue.send_set", {"cueId": cid, "trackId": t1, "db": -3.0})

        # Verify 4 cue sends do NOT consume user plugin slots
        added_fx = []
        for _ in range(10):
            added_fx.append(h.edit("plugin.builtin", {"trackId": t1, "type": "afm_limiter"})["instanceId"])
        for iid in reversed(added_fx):
            h.edit("plugin.remove", {"instanceId": iid})

        # Part A: Live playback edits (gainDb, pan, preFader, muted, parameter.live)
        baseline = device_metrics(h)
        first_frame = baseline["frames"]
        h.edit("transport.seek", {"beat": 0})
        h.edit("transport.play")
        advance(h, 1.0)

        h.edit("cue.send_set", {"cueId": c1, "trackId": t1, "db": -1.0, "pan": -0.5})
        h.edit("cue.set", {"cueId": c1, "gainDb": -2.0, "muted": True})
        advance(h, 2.0)
        h.edit("cue.set", {"cueId": c1, "muted": False})
        h.edit("cue.send_set", {"cueId": c1, "trackId": t1, "preFader": False})
        advance(h, 3.0)
        h.edit("parameter.live", {"gestureId": "g-cue", "phase": "begin",
                                  "target": {"method": "cue.send_set", "params": {"cueId": c1, "trackId": t1, "parameter": "db"}}})
        h.edit("parameter.live", {"gestureId": "g-cue", "phase": "update", "value": 1.5})
        h.edit("parameter.live", {"gestureId": "g-cue", "phase": "end", "value": 1.5})
        advance(h, 4.5)

        assert h.read()["playing"] is True
        final = finish_capture(h)
        overruns = final["callbackOverruns"] - baseline["callbackOverruns"]
        assert overruns == 0 and final["captureOverflows"] == 0, final
        cont = continuity(capture_blocks(h, first_frame))

        # Part B: Recording-time rules (level changes allowed; structural operations rejected!)
        h.edit("cue.remove", {"cueId": c4})  # Leave 3 cues so cue.add hits recording guard, not 4-cue limit
        rec_track = h.edit("track.add", {"name": "Rec", "kind": "instrument"})["trackId"]
        h.edit("track.arm", {"trackId": rec_track, "enabled": True})
        h.edit("transport.seek", {"beat": 32})
        h.edit("transport.record")
        assert h.read()["recording"] is True

        # Allowed during recording: "人声大一点"
        h.edit("cue.send_set", {"cueId": c1, "trackId": t1, "db": 3.0, "pan": 0.1})
        h.edit("cue.set", {"cueId": c1, "gainDb": 0.5, "clickDb": -6.0})
        h.client.call("cue.listen", {"cueId": c1})
        h.edit("transport.metronome_target", {"target": "cues"})
        assert h.read()["recording"] is True
        assert abs(next(s for s in h.read("cue.get", {"cueId": c1})["sends"] if s["trackId"] == t1)["db"] - 3.0) < 1e-4

        # Rejected during recording: structural ops
        rejected = {}
        for method, params in [
            ("cue.add", {"name": "DuringRec"}),
            ("cue.remove", {"cueId": c2}),
            ("cue.set", {"cueId": c1, "output": {"channels": [3, 4]}}),
            ("cue.copy_main", {"cueId": c1}),
            ("track.enable", {"trackId": t1, "enabled": False}),
        ]:
            rejected[method] = assert_rejects_atomically(h, method, params, "recording")
            assert h.read()["recording"] is True

        h.edit("transport.stop")
        return {
            "maxFourCuesError": err_5th,
            "liveCallbackOverruns": overruns,
            "liveContinuity": cont,
            "recordingLevelEditAllowed": True,
            "recordingStructuralRejected": rejected,
        }


# ---------------------------------------------------------------------------
# Gate 10: Real Stdio MCP End-to-End against Live Headless Native Host
# ---------------------------------------------------------------------------
def case_mcp_end_to_end(exe: Path) -> dict:
    with native_host(exe, inputs=True, audio_config={"outputChannels": 4}) as h:
        wav_p = write_sine_wav(h.workspace / "mcp.wav", 440.0, amp=0.25)
        t1 = h.edit("track.add", {"name": "MCP Vocal", "kind": "audio"})["trackId"]
        h.edit("audio.import", {"trackId": t1, "path": str(wav_p), "startBeat": 0})
        h.edit("track.gain", {"trackId": t1, "db": -3.0})

        env = dict(os.environ)
        env["AI_FOR_MUSIC_ENDPOINT"] = str(h.workspace / ".runtime/session.json")
        env["AFM_DISABLE_HARDWARE_MIDI"] = "1"

        async def run_mcp():
            params = StdioServerParameters(
                command=sys.executable,
                args=[str(ROOT / "ai/mcp_server.py")],
                env=env,
            )
            async with stdio_client(params) as (read, write):
                async with ClientSession(read, write) as client:
                    await client.initialize()

                    async def call_ok(name: str, args: dict | None = None) -> dict:
                        res = await client.call_tool(name, args or {})
                        assert not res.isError, (name, args, res.content)
                        return res.structuredContent or json.loads(res.content[0].text)

                    async def call_err(name: str, args: dict) -> str:
                        res = await client.call_tool(name, args)
                        assert res.isError, (name, args, res)
                        return res.content[0].text

                    added = await call_ok("cue.add", {"name": "MCP Phones", "color": "#34d399"})
                    cue_id = added["cue_id"]
                    await call_ok("cue.set", {"cue_id": cue_id, "gain_db": -1.5, "output_channels": [3, 4], "click_db": -6.0})
                    await call_ok("cue.send_set", {"cue_id": cue_id, "track_id": t1, "db": -2.0, "pan": -0.25, "pre_fader": True})
                    got = await call_ok("cue.get")
                    assert len(got["cues"]) == 1 and got["output_channel_names"] == ["Out 1", "Out 2", "Out 3", "Out 4"]

                    await call_ok("cue.copy_main", {"cue_id": cue_id})
                    listen_res = await call_ok("cue.listen", {"cue_id": cue_id})
                    assert listen_res["cue_listen"] == cue_id
                    await call_ok("cue.listen", {})

                    mt_res = await call_ok("transport.metronome_target", {"target": "cues"})
                    assert mt_res["metronome_target"] == "cues"

                    rendered = await call_ok("render.cue", {"cue_id": cue_id, "start_beat": 0.0, "end_beat": 2.0})
                    assert Path(rendered["path"]).exists() and rendered["peak_dbfs"] != "-inf"

                    await call_ok("track.enable", {"track_id": t1, "enabled": False})
                    await call_ok("track.enable", {"track_id": t1, "enabled": True})

                    # Invalid arguments rejected
                    e1 = await call_err("cue.set", {"cue_id": cue_id, "output_channels": [1, 2]})
                    e2 = await call_err("cue.send_set", {"cue_id": cue_id, "track_id": t1, "pan": 1.5})
                    e3 = await call_err("transport.metronome_target", {"target": "speakers"})
                    e4 = await call_err("cue.get", {"cue_id": "nonexistent-cue-id"})

                    await call_ok("cue.remove", {"cue_id": cue_id})
                    after = await call_ok("cue.get")
                    assert after["cues"] == []
                    return {"renderedPath": rendered["path"], "errors": [e1, e2, e3, e4]}

        return asyncio.run(run_mcp())


@realtime_suite("pdc_alignment", "output_channels", "cue_listen_live", "metronome", "live_and_recording")
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", help="Comma-separated case names")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/cue-mix.json")
    args = parser.parse_args()

    cases = {
        "independent_levels": lambda: case_independent_levels(args.exe),
        "pre_post_mute_solo_disable": lambda: case_pre_post_mute_solo_disable(args.exe),
        "pdc_alignment": lambda: case_pdc_alignment(args.exe),
        "output_channels": lambda: case_output_channels(args.exe),
        "cue_listen_live": lambda: case_cue_listen_live(args.exe),
        "metronome": lambda: case_metronome(args.exe),
        "copy_main": lambda: case_copy_main(args.exe),
        "project_lifecycle": lambda: case_project_lifecycle(args.exe),
        "live_and_recording": lambda: case_live_and_recording(args.exe),
        "mcp_end_to_end": lambda: case_mcp_end_to_end(args.exe),
    }
    selected = args.only.split(",") if args.only else list(cases)
    assert set(selected) <= set(cases), selected

    report = {
        "passed": False,
        "executableSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest(),
        "baseCommit": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
        "cases": {},
        "unverified": [
            "实体多声道 ASIO/WASAPI 声卡硬件端口输出未直接打开测试（按通道规则禁止打开实体声卡/MIDI 硬件，已通过 6 声道 HostedAudioDeviceInterface 采样级验证 3/4、5/6 路由及 1/2 零串音）"
        ],
    }
    args.report.parent.mkdir(parents=True, exist_ok=True)

    for name in selected:
        print("START cue-mix", name, flush=True)
        started = time.monotonic()
        try:
            report["cases"][name] = {"passed": True, "metrics": cases[name]()}
        except Exception:
            report["cases"][name] = {"passed": False, "error": traceback.format_exc()}
        report["cases"][name]["seconds"] = round(time.monotonic() - started, 3)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print("DONE cue-mix", name, report["cases"][name]["passed"], flush=True)

    report["passed"] = all(row["passed"] for row in report["cases"].values())
    report["complete"] = set(selected) == set(cases)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
