"""Sample editor acceptance against the native, hardware-isolated host."""
from __future__ import annotations

import argparse
import base64
from contextlib import contextmanager, nullcontext
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import time
import traceback
import wave
import xml.etree.ElementTree as ET
import zipfile

import numpy as np

from integration import wait_for_job
from realtime_lock import RealtimeLock
from test_export_formats import reference_lufs
from test_isolation_phase1 import isolation, scan
from test_pdc import capture_blocks, offline
from test_v3 import ROOT, assert_hardware_midi_isolated, native_host, wait_until


RATE = 48000
REPORT = ROOT / ".runtime/sample-editor-tests.json"
PLUGIN = ROOT / "build/AFMSampleEditorTest_artefacts/Release/VST3/AFM Sample Editor Test.vst3"
ATOL = 1e-6


def wait_for_memory():
    if os.name != "nt":
        return

    class PerformanceInfo(ctypes.Structure):
        _fields_ = [
            ("cb", ctypes.c_ulong),
            *[(name, ctypes.c_size_t) for name in (
                "commit_total", "commit_limit", "commit_peak", "physical_total",
                "physical_available", "system_cache", "kernel_total", "kernel_paged",
                "kernel_nonpaged", "page_size")],
            ("handles", ctypes.c_ulong), ("processes", ctypes.c_ulong), ("threads", ctypes.c_ulong),
        ]

    deadline = time.monotonic() + 1800
    while True:
        info = PerformanceInfo()
        assert ctypes.windll.psapi.GetPerformanceInfo(ctypes.byref(info), ctypes.sizeof(info))
        available = (info.commit_limit - info.commit_total) * info.page_size
        if available >= 8 * 1024**3:
            return
        assert time.monotonic() < deadline, f"Commit headroom still below 8 GiB after 30 minutes ({available} bytes)"
        print(f"WAIT commit headroom {available / 1024**3:.2f} GiB", flush=True)
        time.sleep(60)


@contextmanager
def hosted(exe, *, capture=False):
    wait_for_memory()
    with native_host(exe, inputs=True, audio_config={} if capture else None) as h:
        devices = h.read("audio.devices")
        assert_hardware_midi_isolated(devices)
        assert devices["current"]["type"] == "Hosted Device" and devices["current"]["isVirtual"], devices
        yield h
    root = (ROOT / ".runtime").resolve()
    workspace = h.workspace.resolve()
    assert workspace.parent == root and workspace.name.startswith("v3-inputs-")
    shutil.rmtree(workspace)


def read_wav(path):
    data = Path(path).read_bytes()
    assert data[:4] == b"RIFF" and data[8:12] == b"WAVE"
    at, rate, channels, encoding, pcm = 12, None, None, None, None
    while at + 8 <= len(data):
        chunk, length = struct.unpack_from("<4sI", data, at)
        if chunk == b"fmt ":
            tag, channels, rate, _, _, bits = struct.unpack_from("<HHIIHH", data, at + 8)
            encoding = struct.unpack_from("<H", data, at + 32)[0] if tag == 0xfffe else tag
        if chunk == b"data":
            pcm = memoryview(data)[at + 8: at + 8 + length]
        at += 8 + length + length % 2
    assert rate and channels and pcm is not None, path
    if encoding == 3 and bits == 32:
        audio = np.frombuffer(pcm, dtype="<f4")
    else:
        assert encoding == 1 and bits == 16, (encoding, bits, path)
        audio = np.frombuffer(pcm, dtype="<i2").astype(np.float64) / 32768
    return rate, audio.reshape(-1, channels)


def wave_fixture(frames=96000, peak=.28, dc=.03):
    t = np.arange(frames) / RATE
    return np.column_stack((dc + peak * np.sin(t * math.tau * 440), -dc + peak * .65 * np.sin(t * math.tau * 329)))


def add_audio(h, name, audio, *, beat=0, rate=RATE):
    file = h.workspace / (name + ".wav")
    pcm = np.round(audio * 32768).astype("<i2")
    with wave.open(str(file), "wb") as writer:
        writer.setparams((audio.shape[1], 2, rate, 0, "NONE", "not compressed"))
        writer.writeframes(pcm.tobytes())
    track = h.edit("track.add", {"name": name, "kind": "audio"})["trackId"]
    clip = h.edit("audio.import", {"trackId": track, "path": str(file), "startBeat": beat})["clipId"]
    return track, clip, pcm.astype(np.float64) / 32768, file


def get(h, clip):
    return h.read("sample.get", {"clipId": clip})


def result(h, value):
    return wait_for_job(h.client, value["jobId"], timeout=40) if "jobId" in value else value


def apply(h, clip, op, start, end, params=None, **extra):
    return result(h, h.edit("sample.edit", {"clipId": clip, "op": op, "start": start, "end": end,
                                           "params": params or {}, **extra}))


def change(h, clip, method, **params):
    return result(h, h.edit("sample." + method, {"clipId": clip, **params}))


def clip_row(h, track, clip):
    return next(row for row in h.track(track)["clips"] if row["id"] == clip)


def checksum(file):
    with Path(file).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def assert_samples(h, clip, expected):
    state = get(h, clip)
    rate, actual = read_wav(state["renderPath"])
    assert rate == RATE and state["renderLength"] == len(expected), state
    np.testing.assert_allclose(actual, expected, rtol=0, atol=ATOL)
    return float(np.max(np.abs(actual - expected)))


def operations(exe):
    with hosted(exe) as h:
        _, clip, original, imported = add_audio(h, "original", wave_fixture())
        _, paste, clipboard, _ = add_audio(h, "clipboard", wave_fixture(24000, .18, -.1))
        a, b = 12000, 48000
        window = original[a:b]
        fade = np.linspace(0, 1, b - a)[:, None]
        cases = [
            ("gain", {"db": -7.5}, window * 10**(-7.5 / 20)),
            ("normalize", {"targetDb": -4}, window * (10**(-4 / 20) / np.abs(window).max())),
            ("fade_in", {"curve": "linear"}, window * fade),
            ("fade_out", {"curve": "equal_power"}, window * np.sin((1 - fade) * np.pi / 2)),
            ("fade_in", {"curve": "exponential"}, window * (1 - np.cos(fade * np.pi / 2))),
            ("fade_out", {"curve": "smooth"}, window * (fade * (1 - np.cos((1 - fade) * np.pi / 2))
                                                        + (1 - fade) * np.sin((1 - fade) * np.pi / 2))),
            ("silence", {}, np.zeros_like(window)),
            ("invert", {}, -window),
            ("reverse", {}, window[::-1]),
            ("dc_remove", {}, window - window.mean(axis=0)),
            ("delete", {}, window[:0]),
        ]
        original_path = get(h, clip)["sourcePath"]
        source_hash, external_hash = checksum(original_path), checksum(imported)
        errors = {}
        for op, params, reference in cases:
            apply(h, clip, op, a, b, params)
            errors[op + "/" + params.get("curve", "")] = assert_samples(h, clip, np.concatenate((original[:a], reference, original[b:])))
            change(h, clip, "clear")
            assert checksum(original_path) == source_hash
        apply(h, clip, "crop", a, b)
        errors["crop"] = assert_samples(h, clip, window)
        change(h, clip, "clear")
        apply(h, clip, "insert_silence", a, a, {"samples": 137})
        errors["insert_silence"] = assert_samples(h, clip, np.concatenate((original[:a], np.zeros((137, 2)), original[a:])))
        change(h, clip, "clear")
        for mode, tail in (("insert", a), ("overwrite", a + 2000)):
            apply(h, clip, "paste", a, a, {"sourceClipId": paste, "sourceStart": 1, "sourceEnd": 2001, "mode": mode})
            errors["paste/" + mode] = assert_samples(h, clip, np.concatenate((original[:a], clipboard[1:2001], original[tail:])))
            assert get(h, clip)["sampleEdits"][0]["pasteSourcePath"] == get(h, paste)["sourcePath"]
            change(h, clip, "clear")
        apply(h, clip, "paste", 95000, 95000, {"sourceClipId": clip, "sourceStart": 0, "sourceEnd": 2000, "mode": "overwrite"})
        errors["paste/extend"] = assert_samples(h, clip, np.concatenate((original[:95000], original[:2000])))
        change(h, clip, "clear")
        apply(h, clip, "delete", a, b)
        apply(h, clip, "gain", b, b + 4000, {"db": -6})
        shifted = np.concatenate((original[:a], original[b:b + 4000] * 10**(-6/20), original[b + 4000:]))
        errors["original coordinates after deletion"] = assert_samples(h, clip, shifted)
        assert checksum(original_path) == source_hash and checksum(imported) == external_hash
        return errors


def stretch(exe):
    with hosted(exe) as h:
        t = np.arange(3 * RATE) / RATE
        _, clip, original, _ = add_audio(h, "tone", .28 * np.sin(t[:, None] * math.tau * 440))
        first, last = RATE // 2, RATE * 5 // 2
        evidence = {}
        for op, params, factor, frequency in (
            ("pitch_shift", {"semitones": 7, "cents": 18}, 1, 440 * 2**(7.18 / 12)),
            ("time_stretch", {"ratio": 1.5}, 1.5, 440),
        ):
            output = apply(h, clip, op, first, last, params)
            end = first + round((last - first) * factor)
            _, audio = read_wav(output["renderPath"])
            np.testing.assert_array_equal(audio[:first], original[:first])
            np.testing.assert_array_equal(audio[end:], original[last:])
            assert len(audio) == len(original) + end - last
            section = audio[first + RATE // 4:end - RATE // 4, 0]
            # Align the analytic sine to the stretcher's phase. Check frequency,
            # residual and amplitude independently over the steady-state center.
            sample_time = np.arange(len(section)) / RATE
            basis = np.column_stack((np.sin(math.tau * frequency * sample_time), np.cos(math.tau * frequency * sample_time)))
            coefficients = np.linalg.lstsq(basis, section, rcond=None)[0]
            residual = np.sqrt(np.mean((section - basis @ coefficients)**2))
            amplitude = np.linalg.norm(coefficients)
            assert .18 < amplitude < .36 and residual < .075, (op, amplitude, residual)
            spectrum = np.abs(np.fft.rfft(section * np.hanning(len(section)), n=RATE * 4))
            measured_hz = np.argmax(spectrum) / 4
            assert abs(measured_hz - frequency) <= 2, (op, frequency, measured_hz)
            evidence[op] = {"expectedHz": frequency, "measuredHz": measured_hz, "sineResidualRms": float(residual),
                            "amplitude": float(amplitude), "outputFrames": len(audio)}
            change(h, clip, "clear")
        return evidence


def render_coordinates(exe):
    with hosted(exe) as h:
        _, clip, audio, _ = add_audio(h, "render coordinates", wave_fixture())
        apply(h, clip, "delete", 8000, 16000)
        apply(h, clip, "insert_silence", 24000, 24000, {"samples": 3000})
        stretched = apply(h, clip, "time_stretch", 32000, 48000, {"ratio": 2})
        _, rendered = read_wav(stretched["renderPath"])
        assert len(rendered) == len(audio) + 11000
        revision = h.read()["revision"]
        args = {"clipId": clip, "op": "gain", "space": "render", "params": {"db": -6}}
        rejected = [(17000, 17500), (16000, 16500), (18500, 19000), (27001, 29000)]
        for method in ("sample.edit", "sample.preview"):
            for start, end in rejected:
                reply = h.client.request(method, {**args, "start": start, "end": end}, expected_revision=revision)
                assert reply["ok"] is False and reply["errorCode"] == "range_unmappable", reply
        preview = result(h, h.read("sample.preview", {**args, "start": 28000, "end": 40000}))
        assert preview["playing"] and preview["frames"] == 60000, preview
        h.read("sample.preview_stop")
        assert h.read()["revision"] == revision and get(h, clip)["sampleEdits"] == stretched["sampleEdits"]

        expected = rendered.copy()
        maximum_error = 0
        for start, end, original_start, original_end in (
            (8000, 97000, 16000, 86000),  # Starts at the delete seam and spans both splices.
            (28000, 40000, 32500, 38500),  # Both ends are within the stretched region.
            (7800, 8000, 7800, 8000),  # Ends at the near side of the deletion.
            (15900, 16000, 23900, 24000),  # Ends at the left edge of inserted audio.
            (19000, 19100, 24000, 24100),  # Starts at the right edge.
            (100000, 107000, 89000, 96000),  # Render bounds can exceed the original length.
        ):
            updated = apply(h, clip, "gain", start, end, {"db": -6}, space="render")
            stored = updated["sampleEdits"][-1]
            assert (stored["start"], stored["end"]) == (original_start, original_end), stored
            expected[start:end] *= np.float32(10**(-6 / 20))
            maximum_error = max(maximum_error, assert_samples(h, clip, expected))
        inserted = apply(h, clip, "insert_silence", 8000, 8000, {"samples": 120}, space="render")
        stored = inserted["sampleEdits"][-1]
        assert (stored["start"], stored["end"]) == (16000, 16000), stored
        maximum_error = max(maximum_error, assert_samples(
            h, clip, np.concatenate((expected[:8000], np.zeros((120, 2)), expected[8000:]))))
        return {"renderFrames": len(rendered), "rejectedRangesPerCommand": rejected, "maxGainError": maximum_error}


def lufs_normalize(exe):
    with hosted(exe) as h:
        body = wave_fixture(2 * RATE, peak=.04, dc=0)
        body[:RATE // 2] *= 10
        body[3 * RATE // 2:] *= 18
        _, clip, original, _ = add_audio(h, "lufs selection", body)
        a, b = RATE // 2, 3 * RATE // 2
        selection = {"clipId": clip, "start": a, "end": b}
        dry = h.read("sample.measure", selection)
        independent = reference_lufs(original[a:b])
        assert abs(independent - dry["integratedLufs"]) < .1, (independent, dry)
        uncapped = apply(h, clip, "normalize", a, b, {"mode": "lufs", "targetLufs": -18})
        step = uncapped["sampleEdits"][0]
        desired = -18 - dry["integratedLufs"]
        assert abs(step["result"]["appliedGainDb"] - desired) < 1e-5 and not step["result"]["truePeakLimited"], step
        expected = original.copy()
        expected[a:b] *= 10**(desired / 20)
        assert_samples(h, clip, expected)
        assert abs(reference_lufs(read_wav(uncapped["renderPath"])[1][a:b]) + 18) < .1
        capped = change(h, clip, "update", id=step["id"], params={"truePeakDb": -20})
        limited = capped["sampleEdits"][0]["result"]
        assert limited["truePeakLimited"] and limited["kind"] == "lufs"
        effective = -20 - dry["truePeakDb"]
        assert abs(limited["appliedGainDb"] - effective) < 1e-5, limited
        expected[a:b] = original[a:b] * 10**(effective / 20)
        assert_samples(h, clip, expected)
        after = h.read("sample.measure", selection)
        assert abs(after["truePeakDb"] + 20) < .001 and after["truePeakDb"] <= -20, after
        restored = change(h, clip, "update", id=step["id"], params={"truePeakDb": None})
        assert restored["renderPath"] == uncapped["renderPath"] and restored["sampleEdits"][0]["result"] == step["result"]
        peak = change(h, clip, "update", id=step["id"], params={"mode": "peak", "targetDb": -12})
        assert peak["sampleEdits"][0]["params"] == {"targetDb": -12}
        before = h.read()["revision"]
        failed = h.client.request("sample.edit", {**selection, "end": a + 100, "op": "normalize",
                                  "params": {"mode": "lufs", "targetLufs": -14}}, expected_revision=before)
        assert not failed["ok"] and "loudness gate" in failed["error"] and h.read()["revision"] == before
        return {"independentLufs": independent, "measured": dry, "uncapped": step["result"],
                "capped": limited, "outputTruePeakDb": after["truePeakDb"]}


def builtin_state(properties):
    return base64.b64encode(json.dumps(properties).encode("utf8")).decode("ascii")


def builtin_plugins(exe):
    with hosted(exe) as h:
        t = np.arange(2 * RATE) / RATE
        audio = .06 * (np.sin(2 * np.pi * 1000 * t) + np.sin(2 * np.pi * 8000 * t))
        _, clip, original, _ = add_audio(h, "builtin selection", np.column_stack((audio, audio)))
        rev = h.read()["revision"]
        targets = h.read("sample.plugin_targets")
        assert {"gain", "eq"} <= {row["builtin"] for row in targets["builtins"]}
        assert h.read()["revision"] == rev
        a, b = RATE // 2, 3 * RATE // 2
        level = apply(h, clip, "plugin", a, b, {"builtin": "gain", "state": builtin_state({"gainDb": -6})})
        expected = original.copy()
        expected[a:b] *= 10**(-6/20)
        error = assert_samples(h, clip, expected)
        assert level["sampleEdits"][0]["result"]["isolation"] == "worker"
        change(h, clip, "clear")
        eq_state = builtin_state({"parameters": {"Mid freq 1": (1000 - 20) / (20000 - 20),
                                  "Mid gain 1": (12 + 20) / 40, "Mid Q 1": (1.4 - .1) / (4 - .1)}})
        shaped = apply(h, clip, "plugin", a, b, {"builtin": "eq", "state": eq_state})
        _, output = read_wav(shaped["renderPath"])
        np.testing.assert_array_equal(output[:a], original[:a])
        np.testing.assert_array_equal(output[b:], original[b:])
        start, end = a + RATE // 4, b - RATE // 4
        dry = np.abs(np.fft.rfft(original[start:end, 0]))
        wet = np.abs(np.fft.rfft(output[start:end, 0]))
        centre, high = 20 * np.log10(wet[[500, 4000]] / dry[[500, 4000]])
        assert abs(centre - 12) < .2 and abs(high) < .55, (centre, high)
        return {"gainMaxSampleError": error, "eq1000HzDb": float(centre), "eq8000HzDb": float(high)}


def fixture_state(gain=.5, fault=0, valid=True):
    # Wrap the fixture's component state in the host's native VST3 state format.
    component = struct.pack("<8sfi", b"AFMSFX01", gain, fault)
    alphabet = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
    bits = int.from_bytes(component, "little")
    juce64 = str(len(component)) + "." + "".join(alphabet[(bits >> i) & 63] for i in range(0, 8 * len(component), 6))
    xml = (f"<VST3PluginState><IComponent>{juce64}</IComponent></VST3PluginState>" if valid else "<InvalidState/>").encode("ascii")
    return base64.b64encode(struct.pack("<II", 0x21324356, len(xml)) + xml + b"\0").decode("ascii")


def external_plugin(h):
    assert PLUGIN.exists(), f"Build the AFMSampleEditorTest_VST3 fixture first: {PLUGIN}"
    description = scan(h, PLUGIN, "AFM Sample Editor Test")
    h.edit("plugins.settings_set", {"defaultIsolationGrouping": "instance"})
    available = next(row for row in h.read("sample.plugin_targets")["plugins"] if row["pluginId"] == description["id"])
    assert available["format"] == "VST3" and available["isolation"] == "worker"
    return description["id"]


def echo_reference(original, a, b, tail, *, gain=.5, wet_gain=1, dry_gain=0):
    expected = np.pad(original, ((0, tail if b == len(original) else 0), (0, 0)))
    count = b - a
    wet = np.zeros((count + 64, original.shape[1]))
    wet[:count] = original[a:b] * (gain * wet_gain + dry_gain)
    wet[64:64 + count] += original[a:b] * (.25 * wet_gain)
    expected[a:b] = wet[:count]
    available = min(64, tail)
    expected[b:b + available] += wet[count:count + available]
    return expected


def device_eq(exe):
    with hosted(exe, capture=True) as h:
        earlier = h.edit("track.add", {"name": "Other effects", "kind": "audio"})["trackId"]
        delay = h.edit("plugin.builtin", {"trackId": earlier, "type": "delay"})["instanceId"]
        h.edit("plugin.enable", {"instanceId": delay, "enabled": False})
        h.edit("plugin.builtin", {"trackId": earlier, "type": "4osc"})
        h.edit("plugin.builtin", {"trackId": earlier, "type": "afm_spectrum"})
        t = np.arange(2 * RATE) / RATE
        tone = .06 * (np.sin(math.tau * 1000 * t) + np.sin(math.tau * 8000 * t))
        track, clip, original, _ = add_audio(h, "Live EQ source", np.column_stack((tone, tone)))
        eq = h.edit("plugin.builtin", {"trackId": track, "type": "eq"})["instanceId"]
        params = {"Mid freq 1": (1000 - 20) / (20000 - 20), "Mid gain 1": .8, "Mid Q 1": (1.4 - .1) / (4 - .1)}
        for parameter, value in params.items():
            h.edit("plugin.parameter_set", {"instanceId": eq, "parameterId": parameter, "normalized": value})
        h.edit("plugin.state_set", {"instanceId": eq, "properties": {"phaseInvert": True}})
        before = h.read()
        sources = h.read("sample.device_sources", {"clipId": clip})
        assert [(row["trackId"], row["pluginId"], row["kind"], row["bypassed"]) for row in sources] == [
            (track, eq, "builtin", False), (earlier, delay, "builtin", True)], sources
        assert sources[0]["trackName"] == "Live EQ source" and sources[1]["trackName"] == "Other effects"
        assert h.read()["revision"] == before["revision"]

        def live_peaks():
            frame = wait_until(lambda: h.metrics().get("frames"), "Hosted output clock stalled")
            h.edit("transport.seek", {"beat": 0})
            h.edit("transport.play")
            wait_until(lambda: h.metrics().get("capturedFrames", 0) > frame + 60000, "Live EQ output capture stalled")
            h.edit("transport.stop")
            blocks = [block for block in capture_blocks(h, frame) if block[3] and 8000 <= block[1] < 46000]
            assert len(blocks) >= 50 and all(b[0] - a[0] == 480 for a, b in zip(blocks, blocks[1:]))
            signal = np.array([block[4::2] for block in blocks]).ravel()[:RATE // 2]
            return np.abs(np.fft.rfft(signal))[[500, 4000]]

        live_eq = live_peaks()
        h.edit("plugin.enable", {"instanceId": eq, "enabled": False})
        live_dry = live_peaks()
        assert h.read("sample.device_sources", {"clipId": clip})[0]["bypassed"]

        a, b = RATE // 4, 3 * RATE // 2
        source = {"fromDevice": {"trackId": track, "pluginId": eq}}
        wrong_track = {"clipId": clip, "op": "plugin", "start": a, "end": b,
                       "params": {"fromDevice": {"trackId": earlier, "pluginId": eq}}}
        rev = h.read()["revision"]
        rejected = h.client.request("sample.edit", wrong_track, expected_revision=rev)
        assert rejected["ok"] is False and h.read()["revision"] == rev
        conflicting = {**wrong_track, "params": {**source, "builtin": "eq", "state": ""}}
        rejected = h.client.request("sample.edit", conflicting, expected_revision=rev)
        assert rejected["ok"] is False and h.read()["revision"] == rev
        applied = apply(h, clip, "plugin", a, b, source)
        saved = applied["sampleEdits"][0]
        assert saved["deviceName"] == sources[0]["name"] and saved["params"]["builtin"] == "eq"
        assert "fromDevice" not in saved["params"]
        snapshot = json.loads(base64.b64decode(saved["params"]["state"]))
        assert snapshot["properties"]["phaseInvert"] is True
        for parameter, value in params.items():
            assert abs(snapshot["parameters"][parameter] - value) < ATOL, snapshot
        _, rendered = read_wav(applied["renderPath"])
        np.testing.assert_array_equal(rendered[:a], original[:a])
        np.testing.assert_array_equal(rendered[b:], original[b:])
        center = rendered[a + RATE // 4:a + 3 * RATE // 4, 0]
        dry = np.abs(np.fft.rfft(original[a + RATE // 4:a + 3 * RATE // 4, 0]))[[500, 4000]]
        offline_peaks = np.abs(np.fft.rfft(center))[[500, 4000]]
        difference = 20 * np.log10((offline_peaks / dry) / (live_eq / live_dry))
        np.testing.assert_allclose(difference, 0, atol=.1, rtol=0)
        assert 20 * np.log10(offline_peaks[0] / offline_peaks[1]) > 11

        h.edit("plugin.parameter_set", {"instanceId": eq, "parameterId": "Mid gain 1", "normalized": .25})
        h.edit("plugin.remove", {"instanceId": eq})
        assert all(row["pluginId"] != eq for row in h.read("sample.device_sources", {"clipId": clip}))
        change(h, clip, "update", id=saved["id"], enabled=False)
        change(h, clip, "update", id=saved["id"], enabled=True)
        assert_samples(h, clip, rendered)
        assert get(h, clip)["sampleEdits"][0] == saved
        return {"liveComparisonDb": difference.tolist(), "deviceName": saved["deviceName"]}


def device_external(exe):
    with hosted(exe) as h:
        _, clip, audio, _ = add_audio(h, "Device VST3 destination", wave_fixture())
        track = h.edit("track.add", {"name": "Device VST3 source", "kind": "audio"})["trackId"]
        plugin_id = external_plugin(h)
        a, b = 12000, 60000
        output = {}
        for mode, gain in (("in_process", .4), ("per_instance", 1.1)):
            instance = h.edit("plugin.load", {"trackId": track, "pluginId": plugin_id, "isolationMode": mode})["instanceId"]
            wait_until(lambda: isolation(h, instance)["status"] == "running", "VST3 source instance is not ready")
            assert isolation(h, instance)["mode"] == mode
            sources = h.read("sample.device_sources", {"clipId": clip})
            assert [(item["pluginId"], item["kind"]) for item in sources] == [(instance, "vst3")], sources
            gain_id = next(row["id"] for row in h.read("plugin.parameters", {"instanceId": instance}) if row["name"] == "Gain")
            params = {"fromDevice": {"trackId": track, "pluginId": instance}}
            rev = h.read()["revision"]
            preview = result(h, h.read("sample.preview", {"clipId": clip, "op": "plugin", "start": a, "end": b, "params": params}))
            assert preview["playing"] and preview["result"]["latencyFrames"] == 37
            h.read("sample.preview_stop")
            assert h.read()["revision"] == rev and not get(h, clip)["sampleEdits"]
            wet, dry = (1, 0) if mode == "in_process" else (.75, .25)
            if dry:
                for parameter, value in (("wet level", wet), ("dry level", dry)):
                    h.edit("plugin.parameter_set", {"instanceId": instance, "parameterId": parameter, "normalized": value})
            h.edit("plugin.parameter_set", {"instanceId": instance, "parameterId": gain_id, "normalized": gain / 2})
            applied = apply(h, clip, "plugin", a, b, params)
            step = applied["sampleEdits"][0]
            snapshot = step["params"]
            assert step["deviceName"] == sources[0]["name"] and snapshot["pluginId"] == plugin_id and "fromDevice" not in snapshot
            raw_state = base64.b64decode(snapshot["state"])
            assert raw_state.startswith(struct.pack("<I", 0x21324356))
            if dry:
                # Check the isolated component chunk itself, independently of
                # the host values used to replay pending parameter edits.
                xml_length = struct.unpack_from("<I", raw_state, 4)[0]
                chunk = ET.fromstring(raw_state[8:8 + xml_length]).findtext("IComponent")
                size, encoded = chunk.split(".", 1)
                alphabet = ".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"
                bits = sum(alphabet.index(ch) << (6 * i) for i, ch in enumerate(encoded))
                component = bits.to_bytes(int(size), "little")
                offset = component.index(b"AFMSFX01")
                assert component[offset:offset + 16] == struct.pack("<8sfi", b"AFMSFX01", gain, 0), component
                assert snapshot["deviceMix"] == {"dry": dry, "wet": wet}
            expected = echo_reference(audio, a, b, 64, gain=gain, wet_gain=wet, dry_gain=dry)
            error = assert_samples(h, clip, expected)
            h.edit("plugin.parameter_set", {"instanceId": instance, "parameterId": gain_id, "normalized": .125})
            h.edit("plugin.remove", {"instanceId": instance})
            project = Path(h.read()["projectPath"])
            render = Path(applied["renderPath"])
            h.edit("project.save")
            h.edit("project.new")
            render.unlink()
            render.with_suffix(".json").unlink()
            h.edit("project.open", {"path": str(project)})
            assert get(h, clip)["sampleEdits"][0] == step
            assert_samples(h, clip, expected)
            output[mode] = {"maxSampleError": error, "stateBytes": len(raw_state)}
            change(h, clip, "clear")
        return output


def external_plugins(exe):
    with hosted(exe, capture=True) as h:
        track, clip, audio, _ = add_audio(h, "VST3 selection", wave_fixture())
        plugin_id = external_plugin(h)
        isolation_track = h.edit("track.add", {"name": "Live isolation check", "kind": "audio"})["trackId"]
        instance = h.edit("plugin.load", {"trackId": isolation_track, "pluginId": plugin_id})["instanceId"]
        wait_until(lambda: isolation(h, instance)["status"] == "running", "The live isolated instance did not initialize")
        assert isolation(h, instance)["mode"] == "per_instance"
        params = {"pluginId": plugin_id, "state": fixture_state()}
        a, b = 12000, 60000
        before = h.read()
        preview = result(h, h.read("sample.preview", {"clipId": clip, "op": "plugin", "start": a, "end": b, "params": params}))
        assert preview["playing"] and preview["result"]["tailFrames"] == 64 and preview["result"]["latencyFrames"] == 37
        start = wait_until(lambda: h.metrics().get("frames"), "No hosted output clock")
        wait_until(lambda: h.metrics().get("capturedFrames", 0) >= start + RATE // 8, "VST3 preview output stalled")
        assert any(max(map(abs, block[4:])) > .04 for block in capture_blocks(h, start)), "VST3 preview was silent"
        h.read("sample.preview_stop")
        current = h.read()
        assert (current["revision"], current["undo"]) == (before["revision"], before["undo"])
        interior = apply(h, clip, "plugin", a, b, params)
        metrics = interior["sampleEdits"][0]["result"]
        assert metrics["tailFrames"] == 64 and metrics["latencyFrames"] == 37 and metrics["isolation"] == "worker"
        error = assert_samples(h, clip, echo_reference(audio, a, b, 64))
        original_hash = checksum(interior["sourcePath"])
        change(h, clip, "clear")
        end = apply(h, clip, "plugin", a, len(audio), {**params, "tailSeconds": .003})
        assert end["renderLength"] == len(audio) + 144
        assert abs(clip_row(h, track, clip)["lengthSeconds"] - (len(audio) + 144) / RATE) < 1e-8
        assert_samples(h, clip, echo_reference(audio, a, len(audio), 144))
        h.edit("edit.undo")
        assert_samples(h, clip, audio)
        h.edit("edit.redo")
        assert_samples(h, clip, echo_reference(audio, a, len(audio), 144))
        project = Path(h.read()["projectPath"])
        render = Path(end["renderPath"])
        h.edit("project.save")
        h.edit("project.new")
        render.unlink()
        render.with_suffix(".json").unlink()
        h.edit("project.open", {"path": str(project)})
        restored = get(h, clip)
        assert restored["sampleEdits"] == end["sampleEdits"] and render.with_suffix(".json").is_file()
        assert_samples(h, clip, echo_reference(audio, a, len(audio), 144))
        assert checksum(restored["sourcePath"]) == original_hash
        return {"interiorMaxSampleError": error, "reportedTailFrames": 64, "overrideTailFrames": 144,
                "latencyFrames": 37, "liveDefaultIsolation": "per_instance"}


def plugin_failures(exe):
    with hosted(exe) as h:
        _, clip, audio, _ = add_audio(h, "plugin failure selection", wave_fixture())
        plugin_id = external_plugin(h)
        previous = apply(h, clip, "gain", 0, len(audio), {"db": -6})
        revision = h.read()["revision"]
        undo = h.read()["undo"]
        failed = {}
        for name, state, message in (
            ("invalid_state", fixture_state(valid=False), "rejected"),
            ("processing_error", fixture_state(fault=1), "non-finite"),
            ("crash", fixture_state(fault=2), "crashed"),
            ("timeout", fixture_state(fault=3), "timed out"),
        ):
            queued = h.edit("sample.edit", {"clipId": clip, "op": "plugin", "start": 12000, "end": 48000,
                                             "params": {"pluginId": plugin_id, "state": state}})
            assert "jobId" in queued, queued
            try:
                result(h, queued)
            except AssertionError as error:
                assert message in str(error), (name, str(error))
                failed[name] = get(h, clip)["renderError"]
            else:
                raise AssertionError(f"{name} published a sample edit")
            now = get(h, clip)
            assert now["renderPath"] == previous["renderPath"] and now["sampleEdits"] == previous["sampleEdits"]
            assert h.read()["revision"] == revision and h.read()["undo"] == undo
            assert_samples(h, clip, audio * 10**(-6 / 20))
        return failed


def mapping(exe):
    with hosted(exe) as h:
        track, clip, _, _ = add_audio(h, "timing", wave_fixture(), beat=2)
        key = {"clipId": clip}
        h.edit("clip.resize", {**key, "startBeat": 2.25, "lengthBeats": 3.5})
        h.edit("warp.enable", {**key, "sourceBpm": 120})
        anchors = [{"sourceSeconds": frame / RATE, "targetBeat": frame / 24000} for frame in (0, 12000, 24000, 48000, 72000, 96000)]
        h.edit("warp.set", {**key, "anchors": anchors})
        h.edit("clip.audio_set", {**key, "fadeInMs": 400, "fadeOutMs": 700})
        points = [{"beatInClip": beat, "gainDb": db} for beat, db in ((0, -3), (.5, -6), (1, -9), (2, -12), (3.5, -2))]
        h.edit("clip.gain_envelope_set", {**key, "points": points})
        before = clip_row(h, track, clip)
        original_warp = h.read("warp.get", key)

        def check_timing(first, length, gain, incoming, outgoing):
            row = clip_row(h, track, clip)
            warp = h.read("warp.get", key)
            assert abs(warp["sourceStart"] * RATE - first) < ATOL, warp
            assert abs(row["lengthBeats"] - length) < ATOL, row
            np.testing.assert_allclose([p["beatInClip"] for p in row["gainEnvelope"]], gain, atol=ATOL, rtol=0)
            np.testing.assert_allclose([row["fadeInMs"], row["fadeOutMs"]], [incoming, outgoing], atol=.01, rtol=0)
            return [[a["sourceSeconds"] * RATE, a["targetBeat"]] for a in warp["anchors"]]

        deleted = apply(h, clip, "delete", 18000, 42000)
        got = check_timing(6000, 2.5, [0, .5, 1, 2.5], 250, 700)
        np.testing.assert_allclose(got, [[0, 0], [12000, .5], [18000, .75], [24000, 1], [48000, 2], [72000, 3]], rtol=0, atol=ATOL)
        disabled = change(h, clip, "update", id=deleted["sampleEdits"][0]["id"], enabled=False)
        assert disabled["renderPath"] == disabled["sourcePath"]
        assert h.read("warp.get", key)["anchors"] == original_warp["anchors"]
        assert clip_row(h, track, clip)["gainEnvelope"] == before["gainEnvelope"]
        change(h, clip, "clear")
        apply(h, clip, "insert_silence", 12000, 12000, {"samples": 2400})
        inserted = check_timing(6000, 3.6, [0, .6, 1.1, 2.1, 3.6], 450, 700)
        assert [14400, .6] in [[round(frame), round(beat, 6)] for frame, beat in inserted]
        change(h, clip, "clear")
        apply(h, clip, "crop", 2400, 92400)
        cropped = check_timing(3600, 3.5, [0, .5, 1, 2, 3.5], 400, 700)
        np.testing.assert_allclose(cropped[0], [0, 0], atol=ATOL)
        np.testing.assert_allclose(cropped[-1], [90000, 3.75], atol=ATOL)
        return {"deleteWarp": got, "insertWarp": inserted, "cropWarp": cropped}


def history_and_scope(exe):
    with hosted(exe) as h:
        t, clip, original, imported = add_audio(h, "history", wave_fixture())
        initial = get(h, clip)
        h.edit("track.gain", {"trackId": t, "db": 0})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        baseline = np.asarray(offline(h, end=4))
        check_hash = checksum(initial["sourcePath"])
        outer_hash = checksum(imported)
        both = h.edit("clip.duplicate", {"clipId": clip, "startBeat": 8})["clipId"]
        first = apply(h, clip, "invert", 0, 96000)
        assert get(h, both)["renderPath"] == initial["sourcePath"]
        assert_samples(h, clip, -original)
        changed = apply(h, clip, "gain", 0, 96000, {"db": -6}, scope="all")
        assert set(changed["updatedClipIds"]) == {clip, both}
        assert_samples(h, clip, -original * 10**(-6/20))
        assert_samples(h, both, original * 10**(-6/20))
        copy = apply(h, both, "invert", 0, 96000)
        assert copy["renderPath"] != first["renderPath"]
        h.edit("edit.undo")
        h.edit("edit.undo")
        assert get(h, both)["sampleEdits"] == []
        assert get(h, clip)["renderPath"] == first["renderPath"]
        cached_time = Path(first["renderPath"]).stat().st_mtime_ns
        second = apply(h, both, "invert", 0, 96000)
        assert second["renderPath"] == first["renderPath"] and Path(second["renderPath"]).stat().st_mtime_ns == cached_time
        h.edit("edit.undo")
        step_id = first["sampleEdits"][0]["id"]
        change(h, clip, "update", id=step_id, enabled=False)
        assert_samples(h, clip, original)
        change(h, clip, "remove", id=step_id)
        assert get(h, clip)["sampleEdits"] == []
        h.edit("edit.undo")
        h.edit("edit.undo")
        assert_samples(h, clip, -original)
        h.edit("edit.undo")
        h.edit("edit.undo")
        assert get(h, clip) == initial
        np.testing.assert_array_equal(offline(h, end=4), baseline)
        assert checksum(initial["sourcePath"]) == check_hash and checksum(imported) == outer_hash
        return {"sourceSHA256": check_hash, "offlineFramesEqual": baseline.shape[-1]}


def read_and_listen(exe):
    with hosted(exe, capture=True) as h:
        track, clip, actual, _ = add_audio(h, "queries", wave_fixture())
        key = {"clipId": clip}
        before = h.read()
        a, b = 24000, 72000
        measure = h.read("sample.measure", {**key, "start": a, "end": b})
        window = actual[a:b]
        np.testing.assert_allclose(measure["dcOffset"], window.mean(axis=0), rtol=0, atol=ATOL)
        np.testing.assert_allclose([measure["peak"], measure["rms"]], [np.abs(window).max(), np.sqrt((window**2).mean())], rtol=0, atol=ATOL)
        assert measure["truePeakDb"] >= measure["peakDb"] - .15 and -40 < measure["integratedLufs"] < -5, measure
        point = 310
        mix = actual.sum(axis=1)
        crossing = np.flatnonzero(((mix[:-1] <= 0) & (mix[1:] >= 0)) | ((mix[:-1] >= 0) & (mix[1:] <= 0))) + 1
        for direction, expected in (("backward", max(crossing[crossing <= point])), ("forward", min(crossing[crossing >= point])),
                                    ("nearest", min(crossing, key=lambda c: (abs(c - point), c)))):
            assert h.read("sample.zero_crossing", {**key, "sample": point, "direction": direction}) == {"found": True, "sample": expected}
        exact = h.read("sample.peaks", {**key, "startSample": 7, "endSample": 23, "width": 16})
        assert exact["mode"] == "samples" and exact["valueChannels"] == 2
        np.testing.assert_array_equal(np.asarray(exact["values"]).reshape(-1, 2), actual[7:23])
        request = {**key, "startSample": 100, "endSample": 333, "width": 17, "channel": 1}
        peaks = h.read("sample.peaks", request)
        bins = np.arange(18) * (333 - 100) // 17 + 100
        np.testing.assert_array_equal(np.array(peaks["values"]).reshape(-1, 2),
                                      [(np.min(actual[x:y, 1]), np.max(actual[x:y, 1])) for x, y in zip(bins, bins[1:])])
        preview = result(h, h.read("sample.preview", {**key, "op": "invert", "start": a, "end": b, "params": {}}))
        assert preview["playing"] and preview["frames"] == 96000
        start = h.metrics()["frames"]
        wait_until(lambda: h.metrics().get("capturedFrames", 0) >= start + 9600, "Preview output was not captured")
        assert any(max(map(abs, block[4:])) > .05 for block in capture_blocks(h, start)), "Preview was silent"
        h.read("sample.preview_stop")
        played = h.read("sample.audition", {**key, "start": 1000, "end": 1480, "loop": True})
        assert played["playing"] and played["loop"] and played["frames"] == 480
        start = h.metrics()["frames"] + 4800
        wait_until(lambda: h.metrics().get("capturedFrames", 0) >= start + 4800, "Loop output was not captured")
        assert any(max(map(abs, block[4:])) > .05 for block in capture_blocks(h, start)), "Loop stopped after its first pass"
        h.read("sample.preview_stop")
        after = h.read()
        assert (after["revision"], after["undo"], after["redo"]) == (before["revision"], before["undo"], before["redo"])
        selection = change(h, clip, "to_clip", start=a, end=b)
        assert selection["trackId"] == track
        assert math.isclose(clip_row(h, track, selection["clipId"])["startBeat"], 1)
        assert_samples(h, selection["clipId"], window)
        h.edit("edit.undo")
        assert len(h.track(track)["clips"]) == 1
        return measure


def selection_export(exe):
    with hosted(exe) as h:
        _, clip, original, _ = add_audio(h, "selection export", wave_fixture())
        key = {"clipId": clip}
        a, b = 24000, 72000
        apply(h, clip, "invert", a, b)
        window = -original[a:b]
        exact = h.read("sample.peaks", {**key, "startSample": a, "endSample": a + 8, "width": 8})
        np.testing.assert_array_equal(np.asarray(exact["values"]).reshape(-1, 2), window[:8])
        exported = h.workspace / "selection.wav"
        revision = h.read()["revision"]
        export = h.read("sample.export", {**key, "start": a, "end": b, "path": str(exported), "format": "wav", "bitDepth": 32})
        assert export["frames"] == len(window) and h.read()["revision"] == revision
        np.testing.assert_array_equal(read_wav(exported)[1], window)
        first_hash = checksum(exported)
        second = h.read("sample.export", {**key, "start": a, "end": b, "path": str(exported), "format": "wav", "bitDepth": 32})
        assert Path(second["path"]) == exported.with_name("selection (2).wav") and checksum(exported) == first_hash
        relative = "Exports/Nested/selection.wav"
        project = Path(h.read()["projectPath"]).parent
        relative_names = []
        for suffix, start in (("", a), (" (2)", a + 200), (" (3)", a + 400)):
            relative_export = h.read("sample.export", {**key, "start": start, "end": b, "path": relative,
                                                       "format": "wav", "bitDepth": 32})
            path = Path(relative_export["path"])
            assert path == project / f"Exports/Nested/selection{suffix}.wav", relative_export
            np.testing.assert_array_equal(read_wav(path)[1], window[start - a:])
            relative_names.append(path.name)
        original_relative = project / relative
        np.testing.assert_array_equal(read_wav(original_relative)[1], window)
        escape = h.client.request("sample.export", {**key, "start": a, "end": b, "path": "../escaped.wav", "format": "wav"})
        assert escape["ok"] is False and not (project.parent / "escaped.wav").exists(), escape
        for format_name in ("aiff", "flac", "ogg", "mp3"):
            path = h.workspace / ("selection." + format_name)
            converted = h.read("sample.export", {**key, "start": a, "end": b, "path": str(path), "format": format_name})
            assert converted["frames"] == len(window) and path.stat().st_size > 100, converted
        resampled = h.workspace / "selection-96k.wav"
        h.read("sample.export", {**key, "start": a, "end": b, "path": str(resampled),
                                 "format": "wav", "bitDepth": 32, "sampleRate": 96000})
        rate, audio = read_wav(resampled)
        assert rate == 96000 and len(audio) == len(window) * 2
        # Exact integer source positions survive rate conversion, including the
        # first frame. This catches uncompensated interpolator latency.
        np.testing.assert_allclose(audio[::2], window, rtol=0, atol=ATOL)
        assert h.read()["revision"] == revision
        return {"formats": ["wav", "aiff", "flac", "ogg", "mp3"], "wavFrames": len(window),
                "resampledFrames": len(audio), "relativeExports": relative_names}


def persistence(exe):
    with hosted(exe) as h:
        track, clip, audio, original = add_audio(h, "persist", wave_fixture())
        other_track, paste, clipboard, external_paste = add_audio(h, "external-paste", wave_fixture(48000, .12))
        # Relink both originals outside the project to exercise actual Collect.
        for track_id, clip_id, path in ((track, clip, original), (other_track, paste, external_paste)):
            h.edit("project.relink", {"from": clip_row(h, track_id, clip_id)["file"], "to": str(path)})
        apply(h, clip, "delete", 12000, 20000)
        apply(h, clip, "paste", 36000, 36000, {"sourceClipId": paste, "sourceStart": 1000, "sourceEnd": 6000})
        h.edit("clip.delete", {"clipIds": [paste]})
        expected = np.concatenate((audio[:12000], audio[20000:36000], clipboard[1000:6000], audio[36000:]))
        assert_samples(h, clip, expected)
        h.edit("project.collect")
        saved = get(h, clip)
        project = Path(h.read()["projectPath"])
        path = Path(saved["renderPath"])
        assert path.is_relative_to(project.parent)
        assert Path(saved["sourcePath"]).is_relative_to(project.parent)
        assert Path(saved["sampleEdits"][1]["pasteSourcePath"]).is_relative_to(project.parent)
        h.edit("project.save")
        h.edit("project.new")
        h.edit("project.open", {"path": str(project)})
        assert get(h, clip) == saved
        assert_samples(h, clip, expected)
        h.edit("project.new")
        path.unlink()
        h.edit("project.open", {"path": str(project)})
        assert path.is_file() and get(h, clip) == saved
        assert_samples(h, clip, expected)
        archive = h.workspace / "sample-project.zip"
        h.edit("project.archive_export", {"path": str(archive), "includeMedia": True})
        with zipfile.ZipFile(archive) as bundle:
            entries = set(bundle.namelist())
            assert {p.relative_to(project.parent).as_posix() for p in (path, Path(saved["sourcePath"]),
                    Path(saved["sampleEdits"][1]["pasteSourcePath"]))} <= entries
        destination = h.workspace / "Restored"
        h.edit("project.archive_import", {"zip": str(archive), "location": str(destination)})
        h.edit("project.open", {"path": str(destination / "project.aimusic")})
        restored = get(h, clip)
        assert Path(restored["renderPath"]).is_relative_to(destination)
        assert_samples(h, clip, expected)
        h.edit("project.new")
        Path(restored["renderPath"]).unlink()
        h.edit("project.open", {"path": str(destination / "project.aimusic")})
        assert_samples(h, clip, expected)
        return {"cacheName": path.name, "archiveMedia": sorted(name for name in entries if name.lower().endswith(".wav"))}


def render_paste(exe):
    with hosted(exe) as h:
        _, clip, original, _ = add_audio(h, "render paste destination", wave_fixture())
        _, source, _, _ = add_audio(h, "render paste clipboard", wave_fixture(48000, .14))
        apply(h, source, "delete", 4000, 8000)
        apply(h, source, "insert_silence", 10000, 10000, {"samples": 1000})
        modified = apply(h, source, "gain", 8000, 16000, {"db": 5})
        _, rendered = read_wav(modified["renderPath"])
        start, end, at = 3000, 13000, 22000
        frozen_pcm = rendered[start:end]
        params = {"sourceClipId": source, "sourceStart": start, "sourceEnd": end, "sourceSpace": "render"}
        applied = apply(h, clip, "paste", at, at, params)
        saved = applied["sampleEdits"][-1]
        frozen = Path(saved["pasteSourcePath"])
        project = Path(h.read()["projectPath"])
        assert frozen.parent == project.parent / "media/sample-paste"
        assert len(frozen.stem) == 64 and int(frozen.stem, 16)
        assert saved["params"] == {"sourceSpace": "render", "sourceStart": 0, "sourceEnd": len(frozen_pcm), "mode": "insert"}
        np.testing.assert_array_equal(read_wav(frozen)[1], frozen_pcm)
        assert_samples(h, clip, np.concatenate((original[:at], frozen_pcm, original[at:])))
        duplicate = apply(h, clip, "paste", at + 12000, at + 12000, params)
        assert duplicate["sampleEdits"][-1]["pasteSourcePath"] == str(frozen)
        change(h, clip, "remove", id=duplicate["sampleEdits"][-1]["id"])

        change(h, source, "clear")
        h.edit("clip.delete", {"clipIds": [source]})
        Path(modified["renderPath"]).unlink()
        changed = change(h, clip, "update", id=saved["id"], params={"mode": "overwrite"})
        assert changed["sampleEdits"][-1]["pasteSourcePath"] == str(frozen)
        expected = original.copy()
        expected[at:at + len(frozen_pcm)] = frozen_pcm
        assert_samples(h, clip, expected)
        h.edit("project.collect")
        assert Path(get(h, clip)["sampleEdits"][-1]["pasteSourcePath"]) == frozen
        h.edit("project.save")
        archive = h.workspace / "render-paste-project.zip"
        h.edit("project.archive_export", {"path": str(archive), "includeMedia": True})
        member = frozen.relative_to(project.parent).as_posix()
        with zipfile.ZipFile(archive) as bundle:
            assert bundle.read(member) == frozen.read_bytes()
        destination = h.workspace / "RenderPasteRestored"
        h.edit("project.archive_import", {"zip": str(archive), "location": str(destination)})
        restored_project = destination / "project.aimusic"
        h.edit("project.open", {"path": str(restored_project)})
        restored = get(h, clip)
        assert Path(restored["sampleEdits"][-1]["pasteSourcePath"]) == destination / member
        h.edit("project.new")
        Path(restored["renderPath"]).unlink()
        h.edit("project.open", {"path": str(restored_project)})
        assert_samples(h, clip, expected)
        return {"frozenMedia": member, "sourceFrames": [start, end], "pasteFrames": len(frozen_pcm)}


def failed_render(exe):
    with hosted(exe) as h:
        _, clip, original, _ = add_audio(h, "render failure", wave_fixture(5 * RATE))
        current = get(h, clip)
        project = Path(h.read()["projectPath"]).parent
        revision = h.read()["revision"]
        blocked = project / "media" / "edits"
        blocked.parent.mkdir()
        blocked.write_bytes(b"fixture blocks the render directory")
        queued = h.edit("sample.edit", {"clipId": clip, "op": "gain", "start": 0, "end": 5 * RATE, "params": {"db": -6}})
        def finished():
            value = h.read("jobs.get", {"jobId": queued["jobId"]})
            return None if value["running"] else value

        job = wait_until(finished, "Sample render did not report its failure")
        failed = get(h, clip)
        assert not job["result"]["ok"] and failed["renderStatus"] == "error"
        assert failed["renderPath"] == current["renderPath"] and failed["sampleEdits"] == []
        assert h.read()["revision"] == revision
        blocked.unlink()
        applied = apply(h, clip, "gain", 0, 5 * RATE, {"db": -6})
        assert h.read()["revision"] == revision + 1 and get(h, clip)["renderStatus"] == "ready"
        assert_samples(h, clip, original * 10**(-6/20))
        change(h, clip, "update", id=applied["sampleEdits"][0]["id"], params={"db": -12})
        assert_samples(h, clip, original * 10**(-12/20))
        h.edit("edit.undo")
        assert_samples(h, clip, original * 10**(-6/20))
        return {"failedWithoutRevision": True, "reportedError": failed["renderError"]}


def performance(exe):
    with hosted(exe) as h:
        _, clip, _, _ = add_audio(h, "one-minute stereo", wave_fixture(RATE * 60))
        req = {"clipId": clip, "startSample": 0, "endSample": RATE * 60, "width": 2000}
        start = time.perf_counter()
        first = h.read("sample.peaks", req)
        cold = 1000 * (time.perf_counter() - start)
        warm = []
        for _ in range(5):
            start = time.perf_counter()
            repeated = h.read("sample.peaks", req)
            warm.append(1000 * (time.perf_counter() - start))
            assert repeated == first
        evidence = {"coldMs": cold, "hotMs": warm, "width": first["width"]}
        assert first["width"] == 2000 and len(first["values"]) == 4000 and cold < 150 and max(warm) < 30, evidence
        return evidence


def realtime(exe):
    with hosted(exe, capture=True) as h:
        t = np.arange(7 * RATE) / RATE
        signal = .72 + .025 * np.sin(t * math.tau * 260)
        track, clip, _, _ = add_audio(h, "switch", np.column_stack((signal, signal)))
        h.edit("track.gain", {"trackId": track, "db": 0})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        h.edit("transport.play")
        first = wait_until(lambda: h.metrics().get("frames"), "Hosted output clock stalled") + RATE // 4
        wait_until(lambda: h.metrics().get("capturedFrames", 0) >= first + RATE // 4, "Original playback stalled")
        old = get(h, clip)
        revision = h.read()["revision"]
        queued = h.edit("sample.edit", {"clipId": clip, "op": "invert", "start": 0, "end": len(signal), "params": {}})
        assert queued["renderStatus"] == "rendering" and queued["jobId"]
        pending = get(h, clip)
        if pending["renderStatus"] == "rendering":
            assert pending["renderPath"] == old["renderPath"] and pending["sampleEdits"] == []
        published = result(h, queued)
        assert published["renderPath"] != old["sourcePath"] and h.read()["revision"] == revision + 1
        final = wait_until(lambda: h.metrics().get("frames"), "Hosted output clock stalled") + RATE // 2
        wait_until(lambda: h.metrics().get("capturedFrames", 0) >= final, "Rendered playback stalled")
        blocks = [block for block in capture_blocks(h, first) if block[0] < final]
        assert all(b[3] for b in blocks) and all(b[0] - a[0] == 480 for a, b in zip(blocks, blocks[1:])), "Output transport stalled or dropped blocks"
        assert wait_until(lambda: h.metrics() or None, "Hosted capture metrics unavailable")["captureOverflows"] == 0
        audio = np.concatenate([np.asarray(block[4:]).reshape(-1, 2) for block in blocks])
        limit = 10**(-.1 / 20)
        jumps = np.abs(np.diff(audio, axis=0))
        frame, channel = np.unravel_index(jumps.argmax(), jumps.shape)
        evidence = {"maxSample": float(audio.max()), "minSample": float(audio.min()),
                    "peakAbs": float(np.abs(audio).max()), "maxJump": float(jumps[frame, channel]),
                    "jumpP95": float(np.percentile(jumps, 95)), "maxJumpFrame": int(blocks[0][0] + frame + 1),
                    "maxJumpSamples": audio[frame:frame + 2, channel].tolist(),
                    "limit": limit, "observedOldRenderPending": pending["renderStatus"] == "rendering"}
        assert np.isfinite(audio).all() and evidence["maxSample"] > .6 and evidence["minSample"] < -.6, evidence
        assert evidence["maxJump"] <= limit and evidence["peakAbs"] <= limit, evidence
        h.edit("transport.stop")
        return evidence


CASES = {case.__name__: case for case in (operations, stretch, render_coordinates, render_paste, lufs_normalize,
         builtin_plugins, device_eq, device_external, mapping, history_and_scope, selection_export, persistence, failed_render, read_and_listen,
         external_plugins, plugin_failures, performance, realtime)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", help="Comma-separated cases")
    parser.add_argument("--report", type=Path, default=REPORT)
    args = parser.parse_args()
    selected = args.only.split(",") if args.only else list(CASES)
    if set(selected) - CASES.keys():
        parser.error("Unknown case; use " + ", ".join(CASES))
    evidence = {}
    for name in selected:
        sensitive = {"read_and_listen", "device_eq", "device_external", "external_plugins", "plugin_failures", "performance", "realtime"}
        acquired = RealtimeLock(lane="sample-editor") if name in sensitive else nullcontext()
        try:
            with acquired:
                data = CASES[name](args.exe)
            evidence[name] = {"status": "passed", "measurements": data}
            print("PASS", name, json.dumps(data), flush=True)
        except Exception:
            details = traceback.format_exc()
            evidence[name] = {"status": "failed", "error": details}
            print("FAIL", name, details, flush=True)
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(evidence, ensure_ascii=False, indent=2), encoding="utf8")
    passed = sum(value["status"] == "passed" for value in evidence.values())
    print(f"{passed}/{len(evidence)} sample editor cases passed", flush=True)
    return int(passed != len(evidence))


if __name__ == "__main__":
    raise SystemExit(main())
