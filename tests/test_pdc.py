"""Sample-exact product PDC acceptance through the real hosted device and renderer.

All projects, captures and driver settings are private to .runtime. No hardware
device is opened. Each case retains its measurements even when another fails.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import struct
import time
import traceback
import wave

from integration import wait_for_job
from test_isolation_phase1 import parameter, scan
from test_stems import float_wav
from test_v3 import ROOT, native_host, wait_until

CRASH = ROOT / "build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3"
MULTI = ROOT / "build/AFMMultiOutTest_artefacts/Release/VST3/AFM Multi Out Test.vst3"
REPORT = ROOT / ".runtime/pdc-verification.json"
RATE = 48000
MARKERS = [24000, 36337, 60037, 84001]
BLOCK = struct.Struct("<qqii960f")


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


def effect(h, desc, samples=0, mode="in_process", **destination):
    instance = h.edit("plugin.load", {"pluginId": desc["id"], "isolationMode": mode, **destination})["instanceId"]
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


def dynamic_case(exe, mode="in_process"):
    # Dense, uniquely coded impulses reliably cover the asynchronous rebuild
    # window. Match their codes so a dropped impulse cannot shift later pairs.
    markers = [12000 + i * 127 for i in range(1400)]
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = setup(h)
        add_track(h, "Reference", 0, markers=markers, unique=True)
        track = add_track(h, "Changing", 1, markers=markers, unique=True)
        instance = effect(h, desc, mode=mode, trackId=track)
        first = metrics(h)["frames"] + 480
        h.edit("transport.seek", {"beat": 0})
        h.edit("transport.play")
        changes = []
        for after, choice, latency in [(48000, 1, 256), (108000, 0, 0)]:
            wait_until(lambda: metrics(h).get("frames", 0) >= first + after, "Playback stalled")
            requested = metrics(h)["frames"]
            parameter(h, instance, "Latency", choice)
            observed = wait_until(lambda: metrics(h) if metrics(h).get("graphLatencySamples") == latency else None,
                                  "Graph did not adopt new plugin latency")
            changes.append({"requestedCaptureFrame": requested, "reportedCaptureFrame": observed["frames"],
                            "newLatencySamples": latency})
        wait_until(lambda: metrics(h).get("capturedFrames", 0) >= first + 216000, "Playback stalled")
        h.edit("transport.stop")
        blocks = capture_blocks(h, first)
        for change in changes:
            adopted = next(b for b in blocks if b[0] >= change["requestedCaptureFrame"] and b[2] == change["newLatencySamples"])
            change["firstCapturedGraphLatencyFrame"] = adopted[0]
            change["notificationUpperBoundSamples"] = adopted[0] - change["requestedCaptureFrame"]
            change["notificationUpperBoundMs"] = (adopted[0] - change["requestedCaptureFrame"]) / 48
        events = [[], []]
        for b in blocks:
            for channel in range(2):
                for offset, value in enumerate(b[4 + channel::2]):
                    if abs(value) > 1e-5:
                        events[channel].append({"frame": b[0] + offset, "latency": b[2], "value": value})
        # Graph replacement changes the common device presentation latency.
        # Require all pulses outside a 200 ms observation window to coincide.
        settled = lambda e: all(not (c["requestedCaptureFrame"] - 480 <= e["frame"] < c["reportedCaptureFrame"] + 9600) for c in changes)
        by_code = [{round(e["value"] * 32768): e for e in channel} for channel in events]
        expected_codes = [4096 + i * 16 for i in range(len(markers))]
        common = [code for code in expected_codes if all(code in channel for channel in by_code)]
        stable_codes = [code for code in common if all(settled(channel[code]) for channel in by_code)]
        transition = measurement([by_code[0][code]["frame"] for code in common], [by_code[1][code]["frame"] for code in common])
        transition["missingMarkerCodes"] = [[code for code in expected_codes if code not in channel] for channel in by_code]
        transition["duplicatePulseCounts"] = [len(channel) - len(codes) for channel, codes in zip(events, by_code)]
        if any(transition["missingMarkerCodes"]) or any(transition["duplicatePulseCounts"]):
            transition["status"] = "misaligned"
        final_render = offline(h, end=8)
        parameter(h, instance, "Latency", 1)
        middle_render = offline(h, end=8)
        parameter(h, instance, "Latency", 0)
        return {"workspace": str(h.workspace), "changes": changes, "events": events,
                "extraRightPulseCount": max(0, len(events[1]) - len(markers)),
                "settledRealtime": measurement([by_code[0][code]["frame"] for code in stable_codes], [by_code[1][code]["frame"] for code in stable_codes]),
                "transientRealtime": transition,
                "offlineAfterChange": [measurement(markers, arrivals(c)) for c in final_render],
                "offlineAt256": [measurement(markers, arrivals(c)) for c in middle_render],
                "offlineStateEquality": equality(final_render, middle_render)}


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


def main():
    global REPORT
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", help="Comma-separated case names")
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
    cases["isolated_automation"] = lambda: automation_case(args.exe, "per_instance")
    cases['builtin_sampler_zero'] = lambda: sampler_case(args.exe)
    cases['builtin_drum_machine_zero'] = lambda: sampler_case(args.exe, True)
    cases.update({name: lambda kind=kind, values=values, bypassed=name.endswith('_bypass'): builtin_case(args.exe, kind, values, bypassed)
                  for name, (kind, values) in BUILTIN_PDC_CONFIGURATIONS.items()})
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
