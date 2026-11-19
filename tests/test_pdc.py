"""Sample-exact product PDC acceptance through the real hosted device and renderer.

All projects, captures and driver settings are private to .runtime. No hardware
device is opened. Each case retains its measurements even when another fails.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import time
import traceback
import wave

from integration import wait_for_job
from test_isolation_phase1 import isolation, mode, parameter, scan
from test_stems import float_wav
from test_v3 import ROOT, native_host, wait_until
from realtime_lock import realtime_suite

CRASH = ROOT / "build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3"
MULTI = ROOT / "build/AFMMultiOutTest_artefacts/Release/VST3/AFM Multi Out Test.vst3"
REPORT = ROOT / ".runtime/pdc-verification.json"
RATE = 48000
MARKERS = [24000, 36337, 60037, 84001]
BLOCK = struct.Struct("<qqii960f")
DYNAMIC_CHANGES = [(48000, 1, 256), (108000, 0, 0)]
DYNAMIC_WINDOW = RATE // 5


def source(path, channel, markers=MARKERS, frames=96000, unique=False):
    frames = max(frames, max(markers) + 12000)
    data = bytearray(frames * 4)
    for index, frame in enumerate(markers):
        value = 4096 + index * 16 if unique else 4096 + (index % 16) * 1024
        struct.pack_into("<h", data, frame * 4 + channel * 2, value)
    with wave.open(str(path), "wb") as writer:
        writer.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        writer.writeframes(data)


def arrivals(samples, threshold=1e-5):
    return [i for i, value in enumerate(samples) if abs(value) > threshold]


def add_track(h, name, channel=None, kind="audio", markers=MARKERS, start=0, unique=False):
    track = h.edit("track.add", {"kind": kind, "name": name})["trackId"]
    h.edit("track.gain", {"trackId": track, "db": 0})
    if channel is not None:
        path = h.workspace / (name + ".wav")
        source(path, channel, markers, unique=unique)
        h.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": start})
    return track


def isolation_args(backend):
    if backend in ("in_process", "per_instance"):
        return {"isolationMode": backend}
    return {"isolationMode": "per_instance", "isolationGrouping": backend}


def set_backend(h, instance, backend):
    if backend in ("in_process", "per_instance"):
        return mode(h, instance, backend)
    h.edit("plugin.isolation.set", {"instanceId": instance, "mode": "per_instance", "grouping": backend})
    wait_until(lambda: isolation(h, instance)["status"] == "running"
               and isolation(h, instance)["grouping"] == backend, f"{backend} did not start", timeout=30)


def effect(h, desc, samples=0, mode="in_process", **destination):
    instance = h.edit("plugin.load", {"pluginId": desc["id"], **isolation_args(mode), **destination})["instanceId"]
    wait_until(lambda: parameter(h, instance, "Gain"), "Fixture did not load", timeout=30)
    parameter(h, instance, "Sample Latency", samples / 8192)
    return instance


def offline(h, start=0, end=4):
    result = wait_for_job(h.client, h.edit("render.start", {
        "startBeat": start, "endBeat": end, "format": "wav", "bitDepth": 32, "sampleRate": RATE,
    })["jobId"])
    assert result.get("ok") and not result.get("missingPlugins"), result
    rate, audio = float_wav(result["path"])
    assert rate == RATE
    return [audio[0::2], audio[1::2]]


def metrics(h):
    return wait_until(lambda: h.metrics() or None, "Hosted metrics unavailable")


def capture_blocks(h, first=0):
    raw = (h.workspace / ".runtime/test-output.blocks").read_bytes()
    return [b for b in BLOCK.iter_unpack(raw[:len(raw) // BLOCK.size * BLOCK.size]) if b[0] >= first]


def playback(h, seconds=2.15):
    # Let pending plugin layout/latency notifications settle before locating.
    h.edit("transport.seek", {"beat": 0})
    h.edit("transport.play")
    time.sleep(.2)
    h.edit("transport.stop")
    h.edit("transport.seek", {"beat": 0})
    first = metrics(h)["frames"] + 480
    h.edit("transport.play")
    wait_until(lambda: metrics(h).get("frames", 0) > first + round(seconds * RATE), "Hosted playback stalled", timeout=seconds + 8)
    h.edit("transport.stop")
    wait_until(lambda: metrics(h).get("capturedFrames", 0) > first + round(seconds * RATE), "Output capture stalled")
    assert metrics(h)["captureOverflows"] == 0, "Capture queue overflow"
    blocks = capture_blocks(h, first)
    events = [[], []]
    for b in blocks:
        for channel in range(2):
            for i, value in enumerate(b[4 + channel::2]):
                if abs(value) > 1e-5:
                    events[channel].append({"frame": b[0] + i, "timeline": b[1], "offset": i,
                                            "latency": b[2], "playing": b[3], "value": value})
    return events


def measurement(expected, actual):
    deviations = [a - e for a, e in zip(actual, expected)]
    return {"expectedArrivalSamples": expected, "measuredArrivalSamples": actual,
            "deviationSamples": deviations,
            "status": "aligned" if len(actual) == len(expected) and all(d == 0 for d in deviations) else "misaligned"}


def measure_pair(h, expected=MARKERS, end=4, expected_latency=None):
    rendered = offline(h, end=end)
    live = playback(h, end / 2 + .15)
    # Absolute arrival is expressed in capture frames. L is the independent
    # timeline reference and R is the path under test. Timeline annotations are
    # also retained so a shared shift cannot be mistaken for offline alignment.
    reference = [e["frame"] for e in live[0]]
    output_latency = metrics(h)["outputLatencySamples"]
    timelines = [[e["timeline"] + e["offset"] - e["latency"] - output_latency for e in channel] for channel in live]
    captured = [[0.0] * len(c) for c in rendered]
    for channel in range(2):
        for sample, event in zip(timelines[channel], live[channel]):
            if 0 <= sample < len(captured[channel]):
                captured[channel][sample] = event["value"]
    result = {"offline": [measurement(expected, arrivals(channel)) for channel in rendered],
            "realtime": measurement(reference, [e["frame"] for e in live[1]]),
            "realtimeTimeline": [measurement(expected, channel) for channel in timelines],
            "realtimeOfflineEquality": equality(rendered, captured),
            "realtimeEvents": live, "workspace": str(h.workspace)}
    if expected_latency is not None:
        observed = [e["latency"] for e in live[0]]
        result["graphLatency"] = measurement([expected_latency] * len(expected), observed)
    return result


def setup(h):
    h.edit("tempo.set", {"bpm": 120})
    h.edit("track.gain", {"trackId": "master", "db": 0})
    return scan(h, CRASH, "AFM Crash Test")


def insert_case(exe, samples=256, mode="in_process", master_latency=0):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        add_track(h, "Reference", 0)
        track = add_track(h, "Delayed", 1)
        instance = effect(h, desc, samples, mode, trackId=track)
        if master_latency:
            effect(h, desc, master_latency, mode, trackId="master")
        result = measure_pair(h, expected_latency=samples + master_latency)
        result["instanceId"] = instance
        return result


BUILTIN_PDC_CONFIGURATIONS = {
    'builtin_limiter_short': ('afm_limiter', {'lookahead': .5}),
    'builtin_limiter_long': ('afm_limiter', {'lookahead': 5}),
    'builtin_limiter_true_peak': ('afm_limiter', {'lookahead': 3, 'truePeak': 1}),
    'builtin_gate_zero': ('afm_gate', {'range': 0, 'lookahead': 0}),
    'builtin_gate_lookahead': ('afm_gate', {'range': 0, 'lookahead': 5}),
    'builtin_saturator_off': ('afm_saturator', {'mix': 0, 'autoGain': 0, 'oversampling': 0}),
    'builtin_saturator_2x': ('afm_saturator', {'mix': 0, 'autoGain': 0, 'oversampling': 1}),
    'builtin_saturator_4x': ('afm_saturator', {'mix': 0, 'autoGain': 0, 'oversampling': 2}),
    'builtin_limiter_bypass': ('afm_limiter', {'lookahead': 5}),
    'builtin_saturator_bypass': ('afm_saturator', {'mix': 0, 'autoGain': 0, 'oversampling': 2}),
    'builtin_eq_zero': ('afm_spectral_eq', {}),
    'builtin_lufs_zero': ('afm_lufs', {}),
    'builtin_spectrum_zero': ('afm_spectrum', {}),
}


def builtin_case(exe, kind, values, bypassed=False):
    with native_host(exe, inputs=True, audio_config={}) as h:
        h.edit('track.gain', {'trackId': 'master', 'db': 0})
        add_track(h, 'Reference', 0)
        track = add_track(h, 'Builtin delayed', 1)
        instance = h.edit('plugin.builtin', {'trackId': track, 'type': kind})['instanceId']
        parameters = {p['id']: p for p in h.read('plugin.parameters', {'instanceId': instance})}
        for name, value in values.items():
            p = parameters[name]
            normalized = (value - p['minimum']) / (p['maximum'] - p['minimum'])
            h.edit('plugin.parameter_set', {'instanceId': instance, 'parameterId': name, 'normalized': normalized})
        if bypassed:
            h.edit('plugin.enable', {'instanceId': instance, 'enabled': False})
        latency = h.read('plugin.telemetry', {'instanceId': instance})['latencySamples']
        result = measure_pair(h, expected_latency=latency)
        result.update(instanceId=instance, builtinType=kind, parameters=values, reportedLatencySamples=latency, bypassed=bypassed)
        return result


def sampler_case(exe, drums=False):
    from test_builtin_dynamics import set_parameter
    kind = 'afm_drum_machine' if drums else 'afm_sampler'
    with native_host(exe, inputs=True, audio_config={}) as h:
        h.edit('track.gain', {'trackId': 'master', 'db': 0})
        add_track(h, 'Sampler reference', 0)
        added = h.edit('plugin.builtin', {'newTrack': True, 'type': kind})
        track, instance = added['trackId'], added['instanceId']
        h.edit('track.gain', {'trackId': track, 'db': 0})
        path = h.workspace / 'sampler-markers.wav'
        source(path, 1)
        note = 36 if drums else 60
        h.edit('sampler.load', {'instanceId': instance, 'path': str(path), 'replaceAll': True,
                                'note': note, 'root': note, 'slot': 0, 'mode': 'one_shot'})
        set_parameter(h, instance, 'p1.decay', 0)
        set_parameter(h, instance, 'p1.sustain', 1)
        h.edit('midi.add', {'trackId': track, 'startBeat': 0, 'lengthBeats': 4, 'notes': [
            {'pitch': note, 'startBeat': 0, 'lengthBeats': 3.9, 'velocity': 127}]})
        result = measure_pair(h, expected_latency=0)
        assert metrics(h)['graphLatencySamples'] == 0
        result.update(builtinType=kind, reportedLatencySamples=0, defaultZeroLatency=True)
        return result


def equality(expected, actual):
    assert [len(c) for c in expected] == [len(c) for c in actual]
    count = sum(a != b for ca, cb in zip(expected, actual) for a, b in zip(ca, cb))
    return {"differentSamples": count,
            "maxDelta": max(abs(a - b) for ca, cb in zip(expected, actual) for a, b in zip(ca, cb)),
            "status": "aligned" if count == 0 else "misaligned"}


def serial_case(exe, bypass=False):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        add_track(h, "Reference", 0)
        track = add_track(h, "Serial", 1)
        first = effect(h, desc, 37, trackId=track)
        effect(h, desc, 1000, trackId=track)
        effect(h, desc, 4096, trackId=track)
        if bypass:
            h.edit("plugin.enable", {"instanceId": first, "enabled": False})
        result = measure_pair(h, expected_latency=5133)
        result["bypassed"] = bypass
        return result


def group_case(exe, mode="in_process"):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        left = add_track(h, "Left", 0)
        right = add_track(h, "Right", 1)
        a = add_track(h, "Group A", kind="group")
        b = add_track(h, "Group B", kind="group")
        outer = add_track(h, "Outer", kind="group")
        for tracks, target in [([left], a), ([right], b), ([b], outer)]:
            h.edit("routing.output_set", {"trackIds": tracks, "outputId": target})
        for track, delay in [(left, 37), (right, 64), (a, 256), (b, 1000), (outer, 256)]:
            effect(h, desc, delay, mode, trackId=track)
        return measure_pair(h, expected_latency=1320)


def send_case(exe, pre=False, mode="in_process"):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        add_track(h, "Reference", 1)
        dry = add_track(h, "Dry", 0)
        wet = add_track(h, "Return", kind="return")
        h.edit("routing.send_set", {"trackId": dry, "returnId": wet, "db": 0, "preFader": pre})
        h.edit("track.gain", {"trackId": dry, "db": -6})
        baseline = offline(h)
        effect(h, desc, 37, mode, trackId=dry)
        effect(h, desc, 1000, mode, trackId=wet)
        result = measure_pair(h, expected_latency=1037)
        result["zeroLatencyEquality"] = equality(baseline, offline(h))
        result["preFader"] = pre
        return result


def sidechain_case(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        main = add_track(h, "Main", 0)
        key = add_track(h, "Detector", 0)
        effect(h, desc, 1000, trackId=key)
        detector = effect(h, desc, 37, trackId=main)
        parameter(h, detector, "Sidechain Probe", 1)
        h.edit("routing.sidechain_set", {"instanceId": detector, "sourceTrackId": key})
        h.edit("track.mute", {"trackId": key, "enabled": True})
        return measure_pair(h, expected_latency=1037)


def parallel_case(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        add_track(h, "Reference", 1)
        track = add_track(h, "Parallel", 0)
        info = h.edit("rack.create", {"trackId": track, "kind": "effect"})
        rack, first = info["rackId"], info["branchId"]
        second = h.edit("rack.branch_add", {"rackId": rack, "name": "Second"})["branchId"]
        h.edit("rack.branch_set", {"rackId": rack, "branchId": second, "muted": False})
        baseline = offline(h)
        effect(h, desc, 37, rackId=rack, branchId=first)
        effect(h, desc, 1000, rackId=rack, branchId=second)
        result = measure_pair(h, expected_latency=1000)
        result["zeroLatencyEquality"] = equality(baseline, offline(h))
        return result


def midi_part(h, track, channel=1, markers=MARKERS):
    return h.edit("midi.add", {"trackId": track, "name": "Impulse notes", "startBeat": 0, "lengthBeats": 4,
        "midiChannel": channel, "notes": [{"pitch": 60, "startBeat": sample / 24000,
        "lengthBeats": .01, "velocity": 100} for sample in markers]})["clipId"]


def multiout_case(exe, multi=True):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        synth = scan(h, MULTI, "AFM Multi Out Test")
        loaded = h.edit("plugin.load", {"newTrack": True, "pluginId": synth["id"]})
        track, instance = loaded["trackId"], loaded["instanceId"]
        parameter(h, instance, "Impulse Mode", 1)
        parameter(h, instance, "Tone Level", .125)
        h.edit("track.gain", {"trackId": track, "db": 0})
        midi_part(h, track)
        if multi:
            buses = h.edit("routing.instrument_outputs_set", {"instanceId": instance, "busIndices": [1, 2]})["outputBuses"]
            for channel in (2, 3):
                midi_part(h, track, channel)
            targets = [track, buses[1]["trackId"], buses[2]["trackId"]]
            for target in targets:
                h.edit("track.gain", {"trackId": target, "db": 0})
            baseline = offline(h)
            for target, delay in zip(targets, (37, 256, 1000)):
                effect(h, desc, delay, trackId=target)
        else:
            add_track(h, "Audio reference", 0)
            baseline = offline(h)
            effect(h, desc, 1000, trackId=track)
        result = measure_pair(h, expected_latency=1000)
        result["zeroLatencyEquality"] = equality(baseline, offline(h))
        return result


def render_case(exe, mode="in_process"):
    expected = [s + 24000 for s in MARKERS]
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        reference = add_track(h, "Reference", 0, start=1)
        track = add_track(h, "Render source", 1, start=1)
        baseline = offline(h, end=6)
        effect(h, desc, 1000, mode, trackId=track)
        result = {"original": measure_pair(h, expected, end=6)}
        result["zeroLatencyEquality"] = equality(baseline, offline(h, end=6))
        stems = {}
        for stem_mode in ("tracks", "mix_stems"):
            job = wait_for_job(h.client, h.edit("render.stems", {"mode": stem_mode, "trackIds": [reference, track],
                "startBeat": 0, "endBeat": 6, "bitDepth": 32, "sampleRate": RATE, "includeMix": True})["jobId"])
            assert job.get("ok"), job
            files = []
            for entry in job["files"]:
                rate, samples = float_wav(entry["path"])
                assert rate == RATE
                channels = [samples[::2], samples[1::2]]
                target = entry.get("trackId")
                expected_channels = baseline if target not in (reference, track) else [
                    baseline[0] if target == reference else [0.0] * len(baseline[0]),
                    baseline[1] if target == track else [0.0] * len(baseline[1])]
                files.append({"trackId": target, "path": entry["path"],
                              "arrivals": [measurement(expected if any(c) else [], arrivals(c)) for c in channels],
                              "zeroLatencyEquality": equality(expected_channels, channels)})
            stems[stem_mode] = files
        result["stems"] = stems
        for method in ("track.bounce", "track.freeze"):
            h.edit("transport.stop")
            job = wait_for_job(h.client, h.edit(method, {"trackId": track})["jobId"])
            assert job.get("ok"), job
            _, samples = float_wav(job["path"])
            result[method] = {"assetArrival": measurement(MARKERS, arrivals(samples[1::2])),
                              "startSample": round(job["startSeconds"] * RATE),
                              "playback": measure_pair(h, expected, end=6),
                              "zeroLatencyEquality": equality(baseline, offline(h, end=6))}
            if method == "track.bounce":
                h.edit("track.delete", {"trackId": job["trackId"]})
                h.edit("track.mute", {"trackId": track, "enabled": False})
            else:
                h.edit("track.unfreeze", {"trackId": track})
        return result


def instrument_freeze_case(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        synth = scan(h, MULTI, "AFM Multi Out Test")
        loaded = h.edit("plugin.load", {"newTrack": True, "pluginId": synth["id"]})
        track, instance = loaded["trackId"], loaded["instanceId"]
        parameter(h, instance, "Impulse Mode", 1)
        h.edit("track.gain", {"trackId": track, "db": 0})
        midi_part(h, track)
        baseline = offline(h)
        effect(h, desc, 1000, trackId=track)
        result = {"beforeFreeze": measure_pair(h, expected_latency=1000)}
        for mode in ("instrument", "pre_fader"):
            h.edit("transport.stop")
            job = wait_for_job(h.client, h.edit("track.freeze", {"trackId": track, "mode": mode})["jobId"])
            assert job.get("ok"), job
            result[mode] = {"playback": measure_pair(h, expected_latency=1000 if mode == "instrument" else 0),
                            "zeroLatencyEquality": equality(baseline, offline(h))}
            h.edit("track.unfreeze", {"trackId": track})
        return result


def automation_case(exe, mode="in_process"):
    markers = [47000, *range(47960, 48161), 48256, 49000, 60037]
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        left = add_track(h, "Reference", 0, markers=markers)
        right = add_track(h, "Automated", 1, markers=markers)
        delayed = effect(h, desc, mode=mode, trackId=right)
        for track in (left, right):
            gain = effect(h, desc, mode=mode, trackId=track)
            param = parameter(h, gain, "Gain")
            h.edit("automation.set", {"trackId": track, "param": gain + ":" + param["id"], "points": [
                {"beat": 0, "value": .25}, {"beat": 1.999999, "value": .25},
                {"beat": 2, "value": .5}, {"beat": 4, "value": .5}]})
        baseline = offline(h)
        baseline_range = offline(h, start=37 / 24000)
        parameter(h, delayed, "Sample Latency", 1000 / 8192)
        result = measure_pair(h, markers)
        actual = offline(h)
        result["zeroLatencyEquality"] = equality(baseline, actual)
        result["nonzeroRangeEquality"] = equality(baseline_range, offline(h, start=37 / 24000))
        result["offlineMarkerLevels"] = [[c[s] for s in markers] for c in actual]
        result["referenceMarkerLevels"] = [[c[s] for s in markers] for c in baseline]
        live = result["realtimeEvents"]
        result["realtimeLevelEquality"] = equality([[e["value"] for e in live[0]]], [[e["value"] for e in live[1]]])
        def onset(values):
            return next(sample for index, (sample, value) in enumerate(zip(markers, values))
                        if value > (4096 + (index % 16) * 1024) / 32768 * .75)
        result["offlineAutomationOnset"] = measurement([48000, 48000], [onset([c[s] for s in markers]) for c in actual])
        result["realtimeAutomationOnset"] = measurement([48000, 48000], [onset([e["value"] for e in c]) for c in live])
        return result


def capture_dynamic_changes(h, instance):
    first = metrics(h)["frames"] + 480
    h.edit("transport.seek", {"beat": 0})
    h.edit("transport.play")
    changes = []
    for after, choice, latency in DYNAMIC_CHANGES:
        wait_until(lambda: metrics(h).get("frames", 0) >= first + after, "Playback stalled")
        requested = metrics(h)["frames"]
        parameter(h, instance, "Latency", choice)
        observed = wait_until(lambda: metrics(h) if metrics(h).get("graphLatencySamples") == latency else None,
                              "Graph did not adopt new plugin latency")
        changes.append({"requestedCaptureFrame": requested, "reportedCaptureFrame": observed["frames"],
                        "newLatencySamples": latency})
    wait_until(lambda: metrics(h).get("capturedFrames", 0) >= first + 216000, "Playback stalled")
    h.edit("transport.stop")
    blocks = [block for block in capture_blocks(h, first) if block[3]]
    assert metrics(h)["captureOverflows"] == 0, "Capture queue overflow"
    assert blocks and all(b[0] - a[0] == 480 for a, b in zip(blocks, blocks[1:])), "Capture frame gap"
    for change in changes:
        adopted = next(b for b in blocks if b[0] >= change["requestedCaptureFrame"] and b[2] == change["newLatencySamples"])
        change["firstCapturedGraphLatencyFrame"] = adopted[0]
        change["notificationUpperBoundSamples"] = adopted[0] - change["requestedCaptureFrame"]
        change["notificationUpperBoundMs"] = change["notificationUpperBoundSamples"] * 1000 / RATE
        change["windowStartFrame"] = change["requestedCaptureFrame"] - 480
        change["windowEndFrame"] = change["windowStartFrame"] + DYNAMIC_WINDOW
    return changes, blocks


def dynamic_case(exe, mode="in_process"):
    # Match dense, uniquely coded impulses so a lost or repeated pulse cannot
    # shift the rest of the pairs or hide a common jump in the source timeline.
    markers = [12000 + i * 127 for i in range(1400)]
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        add_track(h, "Reference", 0, markers=markers, unique=True)
        track = add_track(h, "Changing", 1, markers=markers, unique=True)
        instance = effect(h, desc, mode=mode, trackId=track)
        changes, blocks = capture_dynamic_changes(h, instance)
        events = [[], []]
        for b in blocks:
            for channel in range(2):
                for offset, value in enumerate(b[4 + channel::2]):
                    if abs(value) > 1e-5:
                        events[channel].append({"frame": b[0] + offset, "latency": b[2], "value": value,
                                                "sourceSample": b[1] + offset - b[2]})

        def settled(event):
            return all(not (c["windowStartFrame"] <= event["frame"] < c["windowEndFrame"]) for c in changes)

        by_code = [{round(e["value"] * 32768): e for e in channel} for channel in events]
        expected_codes = [4096 + i * 16 for i in range(len(markers))]
        source_sample = dict(zip(expected_codes, markers))
        common = [code for code in expected_codes if all(code in channel for channel in by_code)]
        stable_codes = [code for code in common if all(settled(channel[code]) for channel in by_code)]
        assert len(stable_codes) >= 1200, "Missing stable marker capture"
        transition = measurement([by_code[0][code]["frame"] for code in common], [by_code[1][code]["frame"] for code in common])
        transition["missingMarkerCodes"] = [[code for code in expected_codes if code not in channel] for channel in by_code]
        transition["duplicatePulseCounts"] = [len(channel) - len(codes) for channel, codes in zip(events, by_code)]
        transition["unexpectedMarkerCodes"] = [sorted(channel.keys() - source_sample.keys()) for channel in by_code]
        transition["maxAbsOffsetSamples"] = max(map(abs, transition["deviationSamples"]), default=0)
        transition["maxAllowedOffsetSamples"] = max(change[2] for change in DYNAMIC_CHANGES)
        for change in changes:
            change["maxAbsOffsetSamples"] = max(
                (abs(offset) for code, offset in zip(common, transition["deviationSamples"])
                 if any(change["windowStartFrame"] <= channel[code]["frame"] < change["windowEndFrame"]
                        for channel in by_code)), default=0)
        transition["markerOrderPreserved"] = [list(channel) == expected_codes for channel in by_code]
        transition["status"] = ("aligned" if not any(transition["missingMarkerCodes"])
                                and not any(transition["duplicatePulseCounts"])
                                and not any(transition["unexpectedMarkerCodes"])
                                and all(transition["markerOrderPreserved"])
                                and transition["maxAbsOffsetSamples"] <= transition["maxAllowedOffsetSamples"]
                                else "misaligned")
        final_render = offline(h, end=8)
        parameter(h, instance, "Latency", 1)
        middle_render = offline(h, end=8)
        parameter(h, instance, "Latency", 0)
        return {"workspace": str(h.workspace), "changes": changes, "events": events,
                "extraRightPulseCount": max(0, len(events[1]) - len(markers)),
                "settledRealtime": measurement([by_code[0][code]["frame"] for code in stable_codes], [by_code[1][code]["frame"] for code in stable_codes]),
                "settledSourceTimeline": [measurement([source_sample[code] for code in stable_codes],
                                                      [channel[code]["sourceSample"] for code in stable_codes])
                                          for channel in by_code],
                "transientRealtime": transition,
                "offlineAfterChange": [measurement(markers, arrivals(c)) for c in final_render],
                "offlineAt256": [measurement(markers, arrivals(c)) for c in middle_render],
                "offlineStateEquality": equality(final_render, middle_render)}


def dynamic_sweep_case(exe):
    # A continuous linear sweep exposes audible discontinuities that the
    # silence between single-sample markers can mask.
    frames = 216000
    pcm = [round(8192 * math.sin(math.tau * (110 * t + 395 * t * t / (frames / RATE))))
           for t in (i / RATE for i in range(frames))]
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        for channel, name in enumerate(("Sweep Reference", "Sweep Changing")):
            track = add_track(h, name)
            path = h.workspace / (name + ".wav")
            stereo = [0] * (2 * frames)
            stereo[channel::2] = pcm
            with wave.open(str(path), "wb") as writer:
                writer.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
                writer.writeframes(struct.pack(f"<{len(stereo)}h", *stereo))
            h.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": 0})
        instance = effect(h, desc, trackId=track)
        changes, blocks = capture_dynamic_changes(h, instance)

        def max_step(samples):
            return max(abs(b - a) for a, b in zip(samples, samples[1:]))

        for change in changes:
            window = [b for b in blocks if change["windowStartFrame"] - 480 <= b[0] < change["windowEndFrame"]]
            change["maxAdjacentSampleJump"] = [
                max_step([sample for b in window for sample in b[4 + c::2]]) for c in range(2)]
            start = window[0][1] - max(c[2] for c in DYNAMIC_CHANGES)
            end = window[-1][1] + 480
            change["sourceMaxAdjacentSampleJump"] = max_step(pcm[start:end]) / 32768

        stable = [b for b in blocks if 12000 <= b[1] < frames - 480 and
                  all(b[0] + 480 <= c["windowStartFrame"] or b[0] >= c["windowEndFrame"] for c in changes)]
        assert stable and len(stable) * 480 >= RATE, "Missing stable sweep capture"
        expected = [value / 32768 for b in stable for value in pcm[b[1] - b[2]:b[1] - b[2] + 480]]
        captured = [[sample for b in stable for sample in b[4 + c::2]] for c in range(2)]
        return {"workspace": str(h.workspace), "changes": changes,
                "settledWaveform": equality([expected, expected], captured)}


def recording_case(exe, plugin_latency=1000, input_latency=1000, output_latency=250):
    with native_host(exe, inputs=True, audio_config={"loopback": True,
                     "inputLatencySamples": input_latency, "outputLatencySamples": output_latency}) as h:
        desc = setup(h)
        source_track = add_track(h, "Loopback reference", 0)
        target = add_track(h, "Recording")
        effect(h, desc, plugin_latency, trackId=target)
        h.edit("track.pan", {"trackId": target, "pan": 1})
        inputs = wait_until(lambda: [i for i in h.read()["inputs"] if i["name"] == "Test sine"], "Input not available")
        h.edit("track.input", {"trackId": target, "inputId": inputs[0]["id"]})
        h.edit("track.arm", {"trackId": target, "enabled": True})
        # Trigger one graph build before recording so driver and plugin latencies
        # are known at record preparation. Monitoring is audible on R only.
        h.edit("transport.play")
        time.sleep(.25)
        h.edit("transport.stop")
        h.edit("transport.seek", {"beat": 0})
        first = metrics(h)["frames"] + 480
        h.edit("transport.record")
        wait_until(lambda: metrics(h).get("frames", 0) > first + 120000, "Recording stalled")
        h.edit("transport.stop")
        h.edit("track.arm", {"trackId": target, "enabled": False})
        wait_until(lambda: metrics(h)["capturedFrames"] >= first + 120000, "Recording capture stalled")
        monitored = [[], []]
        for b in capture_blocks(h, first):
            for channel in range(2):
                monitored[channel].extend(b[0] + offset for offset, value in enumerate(b[4 + channel::2]) if abs(value) > 1e-5)
        clip, = h.track(target)["clips"]
        # The software cable uses the preceding output block, adding a known
        # 480 samples beyond the driver's advertised round-trip latency.
        expected = [s + 480 for s in MARKERS]
        h.edit("track.mute", {"trackId": source_track, "enabled": True})
        h.edit("plugin.enable", {"instanceId": h.track(target)["plugins"][0]["id"], "enabled": False})
        rendered = offline(h, end=6)
        live = playback(h, 3.15)
        result = {"workspace": str(h.workspace), "driverInputLatencySamples": input_latency,
                  "driverOutputLatencySamples": output_latency, "pluginLatencySamples": plugin_latency,
                  "softwareCableSamples": 480, "clip": clip,
                  "inputMonitoring": measurement([s + 480 + input_latency + output_latency + plugin_latency for s in monitored[0]], monitored[1]),
                  "recordedOffline": measurement(expected, arrivals(rendered[1])),
                  "recordedRealtime": measurement(expected, [e["timeline"] + e["offset"] - e["latency"] - output_latency for e in live[1]])}
        return result


PHASE2_MARKERS = [24000, 36337, 60037, 82501]
PHASE2_END = 4
PRO_Q = Path(r"C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3")


def phase2_capture(h, frames=96000, inject=None, measure_from_playback=False):
    """Keep every hosted sample at its PDC-adjusted timeline address."""
    h.edit("transport.seek", {"beat": 0})
    h.edit("transport.play")
    time.sleep(.18)
    h.edit("transport.stop")
    h.edit("transport.seek", {"beat": 0})
    if measure_from_playback:
        # Metrics publish asynchronously. Require a fresh stopped interval so a
        # stale snapshot cannot make a warm-up block anchor the next capture.
        stopped = metrics(h)["frames"]
        wait_until(lambda: metrics(h)["capturedFrames"] >= stopped + RATE // 5,
                   "Stopped callback capture did not advance", timeout=30)
    first = metrics(h)["frames"]
    h.edit("transport.play")
    if inject:
        wait_until(lambda: h.read()["positionBeats"] > .25, "Playback did not reach the fault point")
        inject()
    # Loading a large graph can delay the start command while the device clock
    # keeps advancing. Measure a whole playback interval in that case.
    playing_start = first
    if measure_from_playback:
        playing_start = wait_until(
            lambda: next((block[0] for block in capture_blocks(h, first) if block[3]), None),
            "Hosted playback did not start", timeout=30)
    limit = playing_start + frames + 9600
    wait_until(lambda: metrics(h)["frames"] >= limit, "Hosted playback stalled", timeout=12)
    h.edit("transport.stop")
    wait_until(lambda: metrics(h)["capturedFrames"] >= limit, "Hosted capture stalled")
    info = metrics(h)
    assert info["captureOverflows"] == 0, info
    blocks = capture_blocks(h, first)
    audio = [[0.0] * frames for _ in range(2)]
    for block in blocks:
        if not block[3]:
            continue
        base = block[1] - block[2] - info["outputLatencySamples"]
        low, high = max(0, -base), min(480, frames - base)
        if low < high:
            for channel in range(2):
                audio[channel][base+low:base+high] = block[4+2*low+channel:4+2*high+channel:2]
    return audio, blocks, info


def phase2_project(h, feature, backend="in_process"):
    desc = setup(h)
    markers = PHASE2_MARKERS
    targets, arrivals_by_track, delay = [], {}, {}
    if feature == "sidechain":
        target = add_track(h, "Main", 1, markers=[m+389 for m in markers])
        key = add_track(h, "Detector", 0, markers=markers)
        source_instance = effect(h, desc, mode=backend, trackId=target)
        parameter(h, source_instance, "Sidechain Probe", 1)
        h.edit("routing.sidechain_set", {"instanceId": source_instance, "sourceTrackId": key})
        h.edit("track.mute", {"trackId": key, "enabled": True})
        targets = [target]
        arrivals_by_track[target] = markers
        delay = {effect(h, desc, trackId=key): 1000, source_instance: 37}
    elif feature == "multiout":
        identifier = scan(h, MULTI, "AFM Multi Out Test")["id"]
        loaded = h.edit("plugin.load", {"newTrack": True, "pluginId": identifier, **isolation_args(backend)})
        target, source_instance = loaded["trackId"], loaded["instanceId"]
        wait_until(lambda: isolation(h, source_instance).get("status") == "running", "Multi-output fixture loading")
        parameter(h, source_instance, "Impulse Mode", 1)
        parameter(h, source_instance, "Tone Level", .125)
        buses = h.edit("routing.instrument_outputs_set", {"instanceId": source_instance, "busIndices": [1, 2]})["outputBuses"]
        assert [(b["index"], b["channels"], b["enabled"]) for b in buses] == [(0, 2, True), (1, 2, True), (2, 1, True)], buses
        targets = [b["trackId"] for b in buses]
        for channel, bus in enumerate(targets, 1):
            notes = [m + 19 * (channel - 1) for m in markers]
            midi_part(h, target, channel, markers=notes)
            arrivals_by_track[bus] = notes
        delay = {effect(h, desc, trackId=bus): samples for bus, samples in zip(targets, (37, 256, 1000))}
    else:
        target = h.edit("track.add", {"kind": "instrument", "instrument": False, "name": "MIDI generator"})["trackId"]
        source_instance = effect(h, desc, mode=backend, trackId=target)
        decoder = effect(h, desc, trackId=target)
        parameter(h, source_instance, "MIDI Probe", 1/3)
        parameter(h, decoder, "MIDI Probe", 2/3)
        midi_part(h, target, markers=markers)
        targets = [target]
        arrivals_by_track[target] = markers
        delay = {effect(h, desc, trackId=target): 1000}
    onsets = sorted(s for values in arrivals_by_track.values() for s in values)
    add_track(h, "Arrival reference", 0, markers=onsets)
    for track in targets:
        h.edit("track.pan", {"trackId": track, "pan": 1})
        h.edit("track.gain", {"trackId": track, "db": 0})
    return source_instance, targets, arrivals_by_track, onsets, delay


def phase2_wave(path):
    rate, samples = float_wav(path)
    assert rate == RATE, rate
    return [samples[::2], samples[1::2]]


def phase2_renders(h, targets, onsets_by_track, reference):
    signals, checks = {}, {}
    for stem_mode in ("tracks", "mix_stems"):
        result = wait_for_job(h.client, h.edit("render.stems", {
            "mode": stem_mode, "trackIds": targets, "includeMix": True,
            "startBeat": 0, "endBeat": PHASE2_END, "sampleRate": RATE, "bitDepth": 32,
        })["jobId"])
        assert result.get("ok"), result
        by_track = {f["trackId"]: phase2_wave(f["path"]) for f in result["files"]}
        assert set(by_track) == {"master", *targets}, result
        checks[f"{stem_mode}_mix"] = equality(reference, by_track.pop("master"))
        for target, signal in by_track.items():
            onsets = set(onsets_by_track[target])
            expected = [[0.0] * len(reference[0]),
                        [value if i in onsets else 0.0 for i, value in enumerate(reference[1])]]
            checks[f"{stem_mode}_{target}"] = {
                "arrivals": measurement(onsets_by_track[target], arrivals(signal[1])),
                "waveform": equality(expected, signal),
            }
            signals[(stem_mode, target)] = signal
    for target in targets:
        result = wait_for_job(h.client, h.edit("track.bounce", {"trackId": target, "muteSource": False})["jobId"])
        assert result.get("ok"), result
        signal = phase2_wave(result["path"])
        checks[f"bounce_{target}"] = measurement(onsets_by_track[target], arrivals(signal[1]))
        signals[("bounce", target)] = signal
        h.edit("track.delete", {"trackId": result["trackId"]})
    result = wait_for_job(h.client, h.edit("track.freeze", {"trackId": targets[0]})["jobId"])
    assert result.get("ok"), result
    files = {f["trackId"]: f for f in result.get("files", [result])}
    assert set(files) == set(targets), result
    for target, file in files.items():
        signal = phase2_wave(file["path"])
        checks[f"freeze_{target}"] = measurement(onsets_by_track[target], arrivals(signal[1]))
        checks[f"bounce_freeze_{target}"] = equality(signals[("bounce", target)], signal)
        signals[("freeze", target)] = signal
    checks["frozenOffline"] = equality(reference, offline(h))
    checks["frozenRealtime"] = equality(reference, phase2_capture(h)[0])
    h.edit("track.unfreeze", {"trackId": targets[0]})
    checks["unfrozenOffline"] = equality(reference, offline(h))
    return signals, checks


def phase2_case(exe, feature, isolated_backend="per_instance"):
    with native_host(exe, inputs=True, audio_config={}) as h:
        source_instance, targets, by_track, onsets, delays = phase2_project(h, feature)
        baseline = offline(h)
        assert [arrivals(c) for c in baseline] == [onsets, onsets], [arrivals(c) for c in baseline]
        if feature == "midi_out":
            assert all(baseline[1][i] == baseline[1][onsets[0]] > 0 for i in onsets)
        for instance, samples in delays.items():
            parameter(h, instance, "Sample Latency", samples / 8192)
        results, native_assets = {"workspace": str(h.workspace)}, {}
        for backend in ("in_process", isolated_backend):
            set_backend(h, source_instance, backend)
            live, _, _ = phase2_capture(h)
            rendered = offline(h)
            assets, checks = phase2_renders(h, targets, by_track, baseline)
            state = isolation(h, source_instance)
            for input_signal in (live, rendered):
                assert len(input_signal[1]) == len(baseline[1])
            results[backend] = {
                "arrivals": [measurement(onsets, arrivals(c)) for c in live + rendered],
                "realtimeOffline": equality(rendered, live), "zeroLatencyReference": equality(baseline, rendered),
                "renderOutputs": checks, "isolation": {"acceptanceRequired": False, **state},
            }
            if backend == "in_process":
                native_assets = assets
            else:
                assert state["status"] == "running", state
                assert state["audioDiagnostics"]["midiOutputDropped"] == 0, state
                results["backendRenderEquality"] = {
                    f"{kind}_{target}": equality(native_assets[(kind, target)], asset)
                    for (kind, target), asset in assets.items()
                }
        return results


def phase2_faults(exe):
    results = {}
    for feature in ("sidechain", "multiout", "midi_out"):
        for label, fraction in (("access_violation", .5 if feature == "multiout" else .2),
                                ("infinite_loop", 1 if feature == "multiout" else .4)):
            with native_host(exe, inputs=True, audio_config={}) as h:
                instance, _, _, _, _ = phase2_project(h, feature, "per_instance")
                reference = offline(h)
                h.edit("project.save")
                initial = isolation(h, instance)
                parameter(h, instance, "Fault", fraction)
                fault_audio, _, _ = phase2_capture(h, inject=lambda: parameter(h, instance, "Trigger", 1))
                expected = "process_exited" if label == "access_violation" else "deadline_exceeded"
                fault = isolation(h, instance)
                assert h.process.poll() is None and fault["crashCount"] > initial["crashCount"], fault
                assert fault["lastFault"]["reason"] == expected, fault
                h.edit("plugin.isolation.reload", {"instanceId": instance})
                wait_until(lambda: isolation(h, instance)["status"] == "running", "Reload did not recover", timeout=30)
                recovered, _, _ = phase2_capture(h)
                results[f"{feature}_{label}"] = {
                    "unaffectedRealtime": equality([reference[0]], [fault_audio[0]]),
                    "recoveredRealtime": equality(reference, recovered),
                    "recoveredOffline": equality(reference, offline(h)),
                    "fault": {"acceptanceRequired": False, **fault}, "workspace": str(h.workspace),
                }
    return results


def phase2_commercial_sidechain(exe, isolated_backend="per_instance"):
    from test_routing import amplitude, sine
    with native_host(exe, inputs=True, audio_config={}) as h:
        h.edit("tempo.set", {"bpm": 120})
        h.edit("track.gain", {"trackId": "master", "db": 0})
        bass, key = add_track(h, "Bass"), add_track(h, "Key")
        for track, frequency, beat in ((bass, 220, 0), (key, 330, 2)):
            path = h.workspace / f"{frequency}.wav"
            sine(path, frequency)
            h.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": beat})
        h.edit("track.gain", {"trackId": key, "db": 12})
        h.edit("track.mute", {"trackId": key, "enabled": True})
        clean = offline(h, end=6)
        desc = scan(h, PRO_Q, "Pro-Q 3")
        instance = h.edit("plugin.load", {"trackId": bass, "pluginId": desc["id"]})["instanceId"]
        for name, value in {"Band 1 Used": 1, "Band 1 Frequency": .4, "Band 1 Dynamic Range": 0,
                            "Band 1 Threshold": .6, "Band 1 Q": .25, "Band 1 External Side Chain": 1}.items():
            parameter(h, instance, name, value)
        h.edit("routing.sidechain_set", {"instanceId": instance, "sourceTrackId": key})
        native = offline(h, end=6)
        assert amplitude(native[0], RATE, 220, 1.35, .2) < .4 * amplitude(clean[0], RATE, 220, 1.35, .2)
        native_rt, _, _ = phase2_capture(h, len(native[0]))
        set_backend(h, instance, isolated_backend)
        isolated = offline(h, end=6)
        isolated_rt, _, _ = phase2_capture(h, len(native[0]))
        return {"offlineBackendParity": equality(native, isolated), "realtimeBackendParity": equality(native_rt, isolated_rt),
                "plugin": desc["name"], "version": desc["version"], "workspace": str(h.workspace)}


def isolated_sidechain_repeat(exe):
    """Leave a nonzero wave-reader tail, stop in silence, and replay a clip boundary."""
    start_beat = 1
    start_frame = RATE // 2
    block_size = 480
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        main, key = add_track(h, "Main"), add_track(h, "Key")
        for track, level in ((main, 8192), (key, 16384)):
            path = h.workspace / f"level-{level}.wav"
            with wave.open(str(path), "wb") as writer:
                writer.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
                writer.writeframes(struct.pack("<hh", level, 0) * RATE)
            h.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": start_beat})
        instance = effect(h, desc, trackId=main)
        parameter(h, instance, "Sidechain Probe", 1)
        h.edit("routing.sidechain_set", {"instanceId": instance, "sourceTrackId": key})
        h.edit("track.mute", {"trackId": key, "enabled": True})

        def observe(first, predicate, message):
            return wait_until(lambda: next((block for block in capture_blocks(h, first)
                                           if predicate(block)), None), message)

        def play_clip_start():
            first = metrics(h)["frames"]
            h.edit("transport.seek", {"beat": start_beat})
            stopped = observe(first, lambda b: not b[3] and b[1] == start_frame,
                              "Stopped playhead did not reach the clip start")
            h.edit("transport.play")
            first = stopped[0] + block_size
            advanced = observe(first, lambda b: b[3] and b[1] == start_frame + block_size,
                               "Playback did not advance from the clip start")
            # Playback state is sampled after processing, so an earlier block
            # can already say playing while the timeline is still stopped.
            block = next(b for b in reversed(capture_blocks(h, first))
                         if b[0] < advanced[0] and b[3] and b[1] == start_frame)
            assert block[2] == 0 and block[-2:] == (.25, .5), (block[:4], block[-2:])
            return [block[4::2], block[5::2]], block[0]

        results, starts = {"workspace": str(h.workspace)}, {}
        for backend in ("in_process", "per_instance"):
            set_backend(h, instance, backend)
            starts[backend], first = play_clip_start()
            warm = observe(first, lambda b: b[3] and b[1] >= start_frame + block_size,
                           "Playback did not reach the sustained signal")
            assert warm[-2] == .25 and warm[-1] == .5, warm[-2:]

            # Move before both clips while playing. The stopped callback then
            # sees silence before the clips instead of draining their last sample.
            h.edit("transport.seek", {"beat": 0})
            silent = observe(warm[0] + block_size, lambda b: b[3] and b[1] < start_frame,
                             "Playing seek did not reach silence before the clips")
            assert not any(silent[4:]), silent[:4]
            h.edit("transport.stop")
            observe(silent[0] + block_size, lambda b: not b[3] and b[1] < start_frame,
                    "Transport did not stop before the clips")
            replay, first = play_clip_start()
            results[f"{backend}Repeat"] = equality(starts[backend], replay)
            warm = observe(first, lambda b: b[3] and b[1] >= start_frame + block_size,
                           "Replay did not reach the sustained signal")
            h.edit("transport.stop")
            observe(warm[0] + block_size, lambda b: not b[3] and b[1] > start_frame,
                    "Replay did not stop inside the clip")
        results["backendParity"] = equality(starts["in_process"], starts["per_instance"])
        assert metrics(h)["captureOverflows"] == 0
        return results


def phase2_midi_offsets(exe, isolated_backend="per_instance"):
    observed = {}
    with native_host(exe, inputs=True, capture_midi_output=True,
                     midi_script={"clock": "playing", "events": []}, audio_config={}) as h:
        desc = setup(h)
        track = h.edit("track.add", {"kind": "instrument", "instrument": False, "name": "Encoded MIDI"})["trackId"]
        instance = effect(h, desc, trackId=track)
        parameter(h, instance, "MIDI Probe", 1/3)
        midi_part(h, track, markers=PHASE2_MARKERS)
        (h.workspace / ".runtime/test-midi-output").write_text(track, encoding="utf8")
        wait_until(lambda: metrics(h).get("midiOutputTrack") == track, "MIDI output route not ready")
        for backend in ("in_process", isolated_backend):
            set_backend(h, instance, backend)
            _, capture, info = phase2_capture(h)
            events = []
            for event in info["midiOutput"]:
                if event["status"] not in (0x9f, 0x8f) or event["frame"] < capture[0][0]:
                    continue
                block = next(b for b in capture if b[0] <= event["frame"] < b[0] + 480)
                offset = event["frame"] - block[0]
                events.append((block[1] + offset, offset, event["status"], event["number"], event["value"]))
            # The device converts note-off timestamps from seconds to
            # samples. Use its in-process positions as the exact reference.
            assert len(events) == 2 * len(PHASE2_MARKERS), events
            assert [event[0] for event in events[::2]] == PHASE2_MARKERS, events
            for (_, offset, on, note, velocity), off in zip(events[::2], events[1::2]):
                assert on == 0x9f and offset == note + 128 * (velocity - 1), events
                assert off[2:] == (0x8f, note, 0), events
            observed[backend] = events
        assert observed["in_process"] == observed[isolated_backend], observed
        parameter(h, instance, "MIDI Probe", 1)
        phase2_capture(h)
        state = isolation(h, instance)
        drops = state["audioDiagnostics"]["midiOutputDropped"]
        assert state["status"] == "running" and drops == len(PHASE2_MARKERS), state
        h.edit("plugin.isolation.reload", {"instanceId": instance})
        reloaded = wait_until(lambda: isolation(h, instance)["generation"] > state["generation"], "MIDI generator did not reload")
        assert reloaded and isolation(h, instance)["audioDiagnostics"]["midiOutputDropped"] == drops
        return {"events": observed, "midiOutputDropped": drops, "workspace": str(h.workspace)}


def phase2_compatibility(exe, old):
    import shutil
    from test_isolation_real_plugins import read_edit

    def open_copy(host, project, name):
        scan(host, CRASH, "AFM Crash Test")
        target = host.workspace / name
        shutil.copytree(project.parent, target, ignore=shutil.ignore_patterns(".autosave", "Exports"))
        host.edit("project.open", {"path": str(target / project.name)})

    with native_host(old, inputs=True) as legacy:
        desc = setup(legacy)
        target = add_track(legacy, "Phase one", 1, markers=PHASE2_MARKERS)
        instance = effect(legacy, desc, mode="per_instance", trackId=target)
        legacy_audio = offline(legacy)
        legacy.edit("project.save")
        project = Path(legacy.read()["projectPath"])
        attrs = next(p.attrib for p in read_edit(project.parent / "session.tracktionedit").iter("PLUGIN") if p.get("id") == instance)
        assert attrs.get("AFM_ISOLATION_MODE") == "per_instance" and "AFM_ISOLATION_ROUTING_MODE" not in attrs
    with native_host(exe, inputs=True) as current:
        open_copy(current, project, "PhaseOne")
        wait_until(lambda: isolation(current, instance)["status"] == "running", "Phase 1 project failed")
        assert isolation(current, instance)["mode"] == "per_instance"
        old_project = equality(legacy_audio, offline(current))
        current.edit("project.new")
        instance, _, _, _, _ = phase2_project(current, "sidechain", "per_instance")
        reference = offline(current)
        current.edit("project.save")
        project = Path(current.read()["projectPath"])
        attrs = next(p.attrib for p in read_edit(project.parent / "session.tracktionedit").iter("PLUGIN") if p.get("id") == instance)
        assert attrs.get("AFM_ISOLATION_MODE") == "in_process" and attrs.get("AFM_ISOLATION_ROUTING_MODE") == "per_instance"
    with native_host(old, inputs=True) as legacy:
        open_copy(legacy, project, "PhaseTwo")
        wait_until(lambda: isolation(legacy, instance)["status"] == "running", "Older host failed to load phase 2 project")
        assert isolation(legacy, instance)["mode"] == "in_process"
        return {"phaseOneOnCurrent": old_project, "phaseTwoOnPhaseOne": equality(reference, offline(legacy)),
                "phaseOneSha256": hashlib.sha256(old.read_bytes()).hexdigest(), "workspace": str(legacy.workspace)}


def publish(data):
    temporary = REPORT.with_suffix(".tmp")
    temporary.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")
    temporary.replace(REPORT)


def statuses(value):
    if isinstance(value, dict):
        if value.get("acceptanceRequired") is False:
            return
        if "status" in value:
            yield value["status"]
        for child in value.values():
            yield from statuses(child)
    elif isinstance(value, list):
        for child in value:
            yield from statuses(child)


@realtime_suite()
def main():
    global REPORT
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", help="Comma-separated case names")
    parser.add_argument("--grouped", action="store_true", help="Add manufacturer, track and shared isolation coverage")
    parser.add_argument("--legacy-exe", type=Path, help="Phase 1 executable for project format compatibility")
    parser.add_argument("--report", type=Path, default=REPORT)
    args = parser.parse_args()
    REPORT = args.report
    cases = {**{f"insert_{delay}": lambda delay=delay: insert_case(args.exe, delay)
                for delay in (0, 1, 37, 64, 256, 1000, 4096)},
             "serial": lambda: serial_case(args.exe), "bypass": lambda: serial_case(args.exe, True),
             "master": lambda: insert_case(args.exe, 1000, master_latency=37),
             "groups": lambda: group_case(args.exe), "send_pre": lambda: send_case(args.exe, True),
             "send_post": lambda: send_case(args.exe), "sidechain": lambda: sidechain_case(args.exe),
             "parallel": lambda: parallel_case(args.exe), "multiout": lambda: multiout_case(args.exe),
             "midi": lambda: multiout_case(args.exe, False),
             "automation": lambda: automation_case(args.exe), "dynamic": lambda: dynamic_case(args.exe),
             "recording_zero": lambda: recording_case(args.exe, 0, 0, 0),
             "recording_driver": lambda: recording_case(args.exe, 0),
             "recording_plugin": lambda: recording_case(args.exe), "renders": lambda: render_case(args.exe),
             "instrument_freeze": lambda: instrument_freeze_case(args.exe),
             "isolated_insert": lambda: insert_case(args.exe, 256, "per_instance"),
             "isolated_groups": lambda: group_case(args.exe, "per_instance"),
             "isolated_send_pre": lambda: send_case(args.exe, True, "per_instance"),
             "isolated_send_post": lambda: send_case(args.exe, False, "per_instance"),
             "isolated_renders": lambda: render_case(args.exe, "per_instance"),
             "isolated_dynamic": lambda: dynamic_case(args.exe, "per_instance")}
    cases.update({f"isolated_{name}": lambda name=name: phase2_case(args.exe, name)
                  for name in ("sidechain", "multiout", "midi_out")})
    cases["isolated_midi_offsets"] = lambda: phase2_midi_offsets(args.exe)
    cases["isolated_sidechain_repeat"] = lambda: isolated_sidechain_repeat(args.exe)
    if args.legacy_exe:
        cases["isolation_format_compatibility"] = lambda: phase2_compatibility(args.exe, args.legacy_exe)
    cases["isolated_routing_faults"] = lambda: phase2_faults(args.exe)
    if PRO_Q.exists():
        cases["isolated_pro_q_sidechain"] = lambda: phase2_commercial_sidechain(args.exe)
    cases["isolated_automation"] = lambda: automation_case(args.exe, "per_instance")
    cases["dynamic_sweep"] = lambda: dynamic_sweep_case(args.exe)
    cases['builtin_sampler_zero'] = lambda: sampler_case(args.exe)
    cases['builtin_drum_machine_zero'] = lambda: sampler_case(args.exe, True)
    cases.update({name: lambda kind=kind, values=values, bypassed=name.endswith('_bypass'): builtin_case(args.exe, kind, values, bypassed)
                  for name, (kind, values) in BUILTIN_PDC_CONFIGURATIONS.items()})
    if args.grouped:
        for backend in ("manufacturer", "track", "shared"):
            cases.update({
                f"{backend}_insert": lambda b=backend: insert_case(args.exe, 256, b),
                f"{backend}_groups": lambda b=backend: group_case(args.exe, b),
                f"{backend}_send_pre": lambda b=backend: send_case(args.exe, True, b),
                f"{backend}_send_post": lambda b=backend: send_case(args.exe, False, b),
                f"{backend}_renders": lambda b=backend: render_case(args.exe, b),
                f"{backend}_automation": lambda b=backend: automation_case(args.exe, b),
                f"{backend}_midi_offsets": lambda b=backend: phase2_midi_offsets(args.exe, b),
                **{f"{backend}_{feature}": lambda f=feature, b=backend: phase2_case(args.exe, f, b)
                   for feature in ("sidechain", "multiout", "midi_out")},
            })
            if PRO_Q.exists():
                cases[f"{backend}_pro_q_sidechain"] = lambda b=backend: phase2_commercial_sidechain(args.exe, b)
    report = {"sampleRate": RATE, "hostedBlockSize": 480, "offlineBlockSize": 512, "toleranceSamples": 0,
              "executableSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest(),
              "testSha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
              "fixtureSha256": {str(path): hashlib.sha256(next(path.rglob("*.vst3")).read_bytes()).hexdigest()
                                for path in (CRASH, MULTI)},
              "cases": {}, "passed": False}
    selected = args.only.split(",") if args.only else list(cases)
    for name in selected:
        print("START", name, flush=True)
        try:
            result = cases[name]()
            result["status"] = "aligned" if all(s == "aligned" for s in statuses(result)) else "misaligned"
        except Exception:
            result = {"status": "error", "error": traceback.format_exc()}
        report["cases"][name] = result
        publish(report)
        print("DONE", name, result["status"], flush=True)
    report["passed"] = all(c["status"] == "aligned" for c in report["cases"].values())
    publish(report)
    if not report["passed"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
