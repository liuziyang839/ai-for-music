"""Live mix gestures through private headless hosts and the hosted output device.

Run from the repository root. All generated projects and captures stay in .runtime.
The before executable is optional, but a missing baseline makes comparison unverified.
"""
from __future__ import annotations

import argparse
import ctypes
from contextlib import nullcontext
from bisect import bisect_left, bisect_right
import hashlib
import json
import math
from pathlib import Path
import statistics
import struct
import time
import traceback
import uuid
import wave

from test_v3 import ROOT, native_host, wait_until
from test_isolation_phase1 import scan, source_file, parameter
from test_pdc import capture_blocks, metrics, CRASH, RATE
from test_sync_native import clean

REPORT = ROOT / ".runtime/fader-live.json"
PROQ = Path(r"C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3")
JUMP_LIMIT = .004  # Same continuous-sine limit as test_isolation_phase1.py.


def summary(values):
    ordered = sorted(values)
    return {"count": len(values), "median": statistics.median(values),
            "p95": ordered[min(len(ordered) - 1, math.floor(len(ordered) * .95))], "max": max(values)}


def failure_diagnostics(error):
    details = error.args
    return details[0] if len(details) == 1 and isinstance(details[0], tuple) else details


def live(h, gesture, phase, target=None, value=None, revision=None):
    params = {"gestureId": gesture, "phase": phase}
    if target is not None:
        params["target"] = target
    if value is not None:
        params["value"] = value
    response = h.client.call("parameter.live", params, expected_revision=revision)
    result = response["result"]
    for key in ("controlTiming", "clientTiming"):
        if key in response:
            result[key] = response[key]
    return result


def target(track, method="track.gain", **params):
    return {"method": method, "params": {"trackId": track, **params}}


def setup_signal(h):
    h.edit("track.gain", {"trackId": "master", "db": 0})
    ids = []
    for channel in range(2):
        track = h.edit("track.add", {"kind": "audio", "name": f"Signal {channel}"})["trackId"]
        path = h.workspace / f"signal-{channel}.wav"
        second = bytearray(RATE * 4)
        for i in range(RATE):
            struct.pack_into("<h", second, i * 4 + channel * 2, round(.05 * 32767 * math.sin(i * 2 * math.pi * 220 / RATE)))
        with wave.open(str(path), "wb") as writer:
            writer.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
            writer.writeframes(second * 40)
        h.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": 0})
        h.edit("track.gain", {"trackId": track, "db": 0})
        ids.append(track)
    h.edit("transport.play")
    time.sleep(.35)
    return ids[1]


def callback_clock_anchor(data, perf_counter_offset):
    assert data['audioClockFrequency'] > 0 and data['audioClockTicks'] > 0 and data['audioClockFrame'] >= 0, data
    return data['audioClockTicks'] / data['audioClockFrequency'] + perf_counter_offset, data['audioClockFrame']


def clock_anchor(h):
    data = metrics(h)
    if data.get('audioClockTicks', 0) > 0:
        # Calibrate Python's origin to the same Windows QPC used by JUCE. Take
        # the narrowest bracket; a delayed metrics-file publication then adds
        # no bias to the stored callback/sample pair.
        frequency, counter = ctypes.c_longlong(), ctypes.c_longlong()
        assert ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(frequency))
        assert frequency.value == data['audioClockFrequency'], data
        brackets = []
        for _ in range(12):
            before = time.perf_counter()
            assert ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(counter))
            after = time.perf_counter()
            brackets.append((after-before, (before+after)/2-counter.value/frequency.value))
        return callback_clock_anchor(data, min(brackets)[1])
    # Compatibility with archived, uninstrumented executables only.
    # Metrics publish each 100 ms. Detect the publication edge so its frame count
    # anchors wall time within one hosted block plus polling overhead.
    previous = metrics(h)["frames"]
    deadline = time.perf_counter() + 2
    while time.perf_counter() < deadline:
        now = time.perf_counter()
        frame = h.metrics().get("frames", previous)
        if frame != previous:
            return now, frame
        time.sleep(.001)
    raise AssertionError("Hosted frame clock did not advance")


def levels(h, first, last):
    wait_until(lambda: metrics(h).get("capturedFrames", 0) >= last + 480, "Output capture stalled")
    blocks = [b for b in capture_blocks(h, first) if b[0] < last]
    assert blocks and all(b[0] - a[0] == 480 for a, b in zip(blocks, blocks[1:])), "Dropped captured block"
    assert metrics(h)["captureOverflows"] == 0, "Capture queue overflow"
    output = []
    jumps = []
    previous = [None, None]
    for block in blocks:
        squares = [sum(v * v for v in block[4 + c::2]) for c in range(2)]
        ratio = math.sqrt(squares[1] / max(squares[0], 1e-20))
        output.append({"frame": block[0], "db": 20 * math.log10(max(ratio, 1e-10))})
        for channel in range(2):
            values = block[4 + channel::2]
            if previous[channel] is not None:
                jumps.append(abs(values[0] - previous[channel]))
            jumps.extend(abs(b - a) for a, b in zip(values, values[1:]))
            previous[channel] = values[-1]
    assert max(jumps) < JUMP_LIMIT, (max(jumps), JUMP_LIMIT)
    return output, max(jumps)


def output_follow_times(updates, blocks):
    # A coalesced request burst can make a smoothed gain cross a target between
    # adjacent 10 ms RMS observations. Use the captured reference/signal pair
    # at the same sample for this deadline check. RMS remains the independent
    # delay-fit/residual check below. Ignore reference zero crossings.
    frames, gains = [], []
    for block in blocks:
        for offset, (reference, signal) in enumerate(zip(block[4::2], block[5::2])):
            if abs(reference) > .001:
                frames.append(block[0]+offset)
                gains.append(20*math.log10(max(abs(signal/reference), 1e-10)))
    times, failures = [], []
    for update_index, update in enumerate(updates):
        first = bisect_left(frames, update['frameBefore']-480)
        last = bisect_right(frames, update['frameAfter']+1920)
        match = next((index for index in range(first, last) if abs(gains[index]-update['db']) < .3), None)
        if match is None:
            later = next((index for index in range(last, len(frames))
                          if abs(gains[index]-update['db']) < .3), None)
            observed = None if later is None else max(0, frames[later]-update['frameBefore'])/48
            failures.append({
                'updateIndex': update_index, 'update': update, 'thresholdMs': 40,
                'observedFollowMs': observed})
            times.append(observed)
        else:
            times.append(max(0, frames[match]-update['frameBefore'])/48)
    if failures:
        observed = [value for value in times if value is not None]
        raise AssertionError('Output did not follow update within 40 ms', {
            'failures': failures, 'updates': updates, 'perUpdateFollowMs': times,
            'perUpdateFollowSummaryMs': summary(observed) if observed else None,
            'unmatchedUpdates': sum(value is None for value in times)})
    return times


def undo_case(exe):
    with native_host(exe, inputs=True) as h:
        track = h.edit("track.add", {"kind": "audio", "name": "Before"})["trackId"]
        h.edit("track.gain", {"trackId": track, "db": 0})
        h.edit("track.rename", {"trackId": track, "name": "Checkpoint"})
        revision = h.read()["revision"]
        sync_base = h.read("session.sync")["state"]["syncRevision"]
        gesture = uuid.uuid4().hex
        live(h, gesture, "begin", target(track), revision=revision)
        times = []
        for i in range(120):
            reply = live(h, gesture, "update", value=-24 * (i + 1) / 120, revision=revision)
            times.append(reply["elapsedMicros"])
        assert h.read()["revision"] == revision, "Preview advanced project revision"
        preview_sync = h.read("session.sync", {"baseRevision": sync_base})
        assert preview_sync["kind"] == "unchanged" or (preview_sync["kind"] == "patch" and not preview_sync["state"]["tracks"]), preview_sync
        live(h, gesture, "end", value=-24, revision=revision)
        assert abs(h.track(track)["gainDb"] + 24) < .01
        synced = h.read("session.sync")["state"]
        full = h.read()
        assert clean(synced) == clean(full), "End state differs between session.sync and session.get"
        h.edit("edit.undo")
        assert abs(h.track(track)["gainDb"]) < .01
        assert h.track(track)["name"] == "Checkpoint"
        h.edit("edit.undo")
        assert h.track(track)["name"] == "Before", "Gesture created multiple undo steps"
        h.edit("edit.redo")
        h.edit("edit.redo")
        assert abs(h.track(track)["gainDb"] + 24) < .01
        return {"workspace": str(h.workspace), "updates": 120, "undoStepsAdded": 1,
                "previewTrackPatchesSuppressed": True, "endSyncMatchesSessionGet": True,
                "undoGainDb": 0, "redoGainDb": h.track(track)["gainDb"], "updateMicros": summary(times)}


def realtime_case(exe, *, host=None, configure=None, track_id=None, clock=None):
    with nullcontext(host) if host is not None else native_host(exe, inputs=True, audio_config={}) as h:
        track = track_id if track_id is not None else setup_signal(h)
        if track_id is not None:
            h.edit("transport.play")
            time.sleep(.35)
        if configure:
            configure(h, track)
        anchor_time, anchor_frame = clock if clock is not None else clock_anchor(h)
        frame_at = lambda stamp: anchor_frame + round((stamp - anchor_time) * RATE)
        first = frame_at(time.perf_counter()) if clock is not None else anchor_frame
        revision = h.read()["revision"]
        overruns_before = metrics(h).get("callbackOverruns")
        gesture = uuid.uuid4().hex
        live(h, gesture, "begin", target(track), revision=revision)
        updates = []
        start = time.perf_counter() + .05
        for i in range(120):
            due = start + i / 60
            time.sleep(max(0, due - time.perf_counter()))
            # Hold the turning point for four frames so native smoothing can
            # reach it before the target reverses. Continue sending at 60 Hz.
            value = -24 * max(0, min(i / 58, (119 - i) / 58, 1))
            before = time.perf_counter()
            reply = live(h, gesture, "update", value=value, revision=revision)
            after = time.perf_counter()
            updates.append({"db": value, "frameBefore": frame_at(before), "frameAfter": frame_at(after),
                            "elapsedMicros": reply["elapsedMicros"]})
            for key in ("controlTiming", "clientTiming"):
                if key in reply:
                    updates[-1][key] = reply[key]
        live(h, gesture, "end", value=0, revision=revision)
        time.sleep(.1)
        last = frame_at(time.perf_counter())
        trace, jump = levels(h, first, last)
        # Fit a single output delay using all 120 actual request timestamps.
        # Comparison at block midpoint accounts for the RMS observation window.
        def errors(delay):
            result = []
            for point in trace:
                observed_at = point["frame"] + 240 - delay
                preceding = [u for u in updates if u["frameAfter"] <= observed_at]
                desired = preceding[-1]["db"] if preceding else 0
                result.append(abs(point["db"] - desired))
            return result
        delay = min(range(0, 2401, 24), key=lambda d: statistics.mean(errors(d)))
        residual = errors(delay)
        follow_failure = None
        try:
            per_update = output_follow_times(updates, capture_blocks(h, first))
        except AssertionError as error:
            follow_failure = failure_diagnostics(error)[1]
            per_update = follow_failure['perUpdateFollowMs']
        before_metrics = metrics(h)
        total_overruns = before_metrics.get("callbackOverruns")
        overruns = total_overruns - overruns_before if total_overruns is not None and overruns_before is not None else None
        round_trips = [u['frameAfter'] - u['frameBefore'] for u in updates]
        slowest = max(range(len(updates)), key=round_trips.__getitem__)
        observed_follow = [value for value in per_update if value is not None]
        result = {"workspace": str(h.workspace), "updates": updates, "outputLevels": trace,
                "requestedHz": 60, "durationSeconds": 2, "followDelaySamples": delay,
                "followDelayMs": delay / 48, "clockUncertaintyMs": 10, "perUpdateFollowMs": per_update,
                "perUpdateObservation": "sample gain ratio", "followThresholdMs": 40,
                "perUpdateFollowSummaryMs": summary(observed_follow) if observed_follow else None,
                "outputFollowFailures": follow_failure,
                "meanLevelErrorDb": statistics.mean(residual), "maxLevelErrorDb": max(residual),
                "maxAdjacentSampleDelta": jump, "sampleJumpThreshold": JUMP_LIMIT,
                "droppedBlocks": 0, "captureOverflows": before_metrics["captureOverflows"],
                "callbackOverruns": overruns, "callbackOverrunsBeforeGesture": overruns_before,
                "callbackOverrunsLifetime": total_overruns, "updateMicros": summary([u["elapsedMicros"] for u in updates]),
                "requestRoundTripFrames": summary(round_trips),
                "requestRoundTripMs": summary([frames / 48 for frames in round_trips]),
                "roundTripThresholdFrames": 1600, "slowestUpdateIndex": slowest,
                "slowestUpdate": updates[slowest]}
        assert delay <= 1920, ("Follow delay exceeds one block plus smoothing", result)
        assert statistics.mean(residual) < .8 and max(residual) < 2, result
        assert overruns == 0, ("Audio callback overruns unavailable or nonzero", result, before_metrics)
        assert max(round_trips) < 1600, ("Command round trip exceeds 1600 frames", result)
        assert follow_failure is None, ("Output did not follow update within 40 ms", result)
        h.edit("transport.stop")
        return result


def realtime_gate(exe, source='fader', output=None):
    from test_fader_internal import measure_rounds
    output_failure = None
    try:
        result = output() if output is not None else realtime_case(exe)
    except Exception as error:
        output_failure = traceback.format_exc()
        details = failure_diagnostics(error)
        result = dict(next((v for v in details if isinstance(v, dict) and 'updates' in v), {}),
                      outputGateError=output_failure, outputGateDiagnostics=details)
    try:
        internal = measure_rounds(exe, source)
    except Exception as error:
        raise AssertionError('Internal gain latency gate failed', dict(result,
            internalGateError=traceback.format_exc(), internalGateDiagnostics=failure_diagnostics(error))) from error
    result.update(internalTiming=internal, internalLatencyMs=internal['internalLatencyMs'],
                  primaryMeasurement='host QPC ingress to first audio gain application',
                  endToEndRole='unchanged 40 ms output and 1600-frame round-trip checks')
    if output_failure:
        raise AssertionError('End-to-end realtime gate failed', result)
    return result


def automation_case(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = setup_signal(h)
        h.edit("transport.stop")
        h.edit("track.gain", {"trackId": track, "db": -12})
        normalized = next(p["value"] for p in h.read("automation.params", {"trackId": track}) if p["param"] == "volume")
        points = [{"beat": 0, "value": normalized}, {"beat": 80, "value": normalized}]
        h.edit("automation.set", {"trackId": track, "param": "volume", "points": points})
        original = h.track(track)["automation"]
        h.edit("transport.play")
        time.sleep(.3)
        revision = h.read()["revision"]
        gesture = uuid.uuid4().hex
        live(h, gesture, "begin", target(track), revision=revision)
        live(h, gesture, "update", value=-24, revision=revision)
        time.sleep(.2)
        touched_first = metrics(h)["frames"]
        time.sleep(.15)
        touched_last = metrics(h)["frames"]
        touched, jump = levels(h, touched_first, touched_last)
        assert all(abs(p["db"] + 24) < .1 for p in touched), touched
        anchor_time, anchor_frame = clock_anchor(h)
        release_started = time.perf_counter()
        live(h, gesture, "end", value=-24, revision=revision)
        release_frame = anchor_frame + round((release_started - anchor_time) * RATE)
        time.sleep(.2)
        released_first = metrics(h)["frames"]
        time.sleep(.15)
        released_last = metrics(h)["frames"]
        released, released_jump = levels(h, released_first, released_last)
        assert all(abs(p["db"] + 12) < .1 for p in released), released
        transition, transition_jump = levels(h, touched_first, released_last)
        restored_frame = next(p["frame"] for p in transition if p["frame"] >= release_frame and abs(p["db"] + 12) < .1)
        release_latency = (restored_frame - release_frame) / 48
        assert release_latency < 50, release_latency
        assert h.track(track)["automation"] == original, "Touch changed automation points"
        h.edit("transport.stop")
        # A one-point curve is a special Tracktion case that a normal setParameter
        # can rewrite, so exercise it separately while playing.
        h.edit("automation.set", {"trackId": track, "param": "volume", "points": points[:1]})
        single = h.track(track)["automation"]
        h.edit("transport.play")
        revision = h.read()["revision"]
        gesture = uuid.uuid4().hex
        live(h, gesture, "begin", target(track), revision=revision)
        live(h, gesture, "update", value=-24, revision=revision)
        live(h, gesture, "end", value=-24, revision=revision)
        assert h.track(track)["automation"] == single, "Touch changed one-point curve"
        h.edit("transport.stop")
        return {"workspace": str(h.workspace), "duringTouchDb": statistics.mean(p["db"] for p in touched),
                "afterReleaseDb": statistics.mean(p["db"] for p in released), "pointsUnchanged": True,
                "onePointCurveUnchanged": True, "releaseFollowMs": release_latency,
                "outputTransition": transition,
                "maxAdjacentSampleDelta": max(jump, released_jump, transition_jump)}


def targets_case(exe):
    with native_host(exe, inputs=True) as h:
        track = h.edit("track.add", {"kind": "audio", "name": "Targets"})["trackId"]
        returned = h.edit("track.add", {"kind": "return", "name": "Send target"})["trackId"]
        h.edit("routing.send_set", {"trackId": track, "returnId": returned, "db": -18})
        rack = h.edit("rack.create", {"trackId": track, "kind": "effect"})
        fixture = scan(h, CRASH, "AFM Crash Test")
        instance = h.edit("plugin.load", {"trackId": track, "pluginId": fixture["id"], "isolationMode": "in_process"})["instanceId"]
        gain = parameter(h, instance, "Gain")
        entries = [
            (target("master"), -12),
            (target(track, "track.pan"), .63),
            (target(track, "routing.send_set", returnId=returned), -30),
            ({"method": "rack.branch_set", "params": {**rack, "parameter": "gainDb"}}, -15),
            ({"method": "rack.branch_set", "params": {**rack, "parameter": "pan"}}, -.45),
            ({"method": "plugin.parameter_set", "params": {"instanceId": instance, "parameterId": gain["id"]}}, .73),
        ]
        for destination, value in entries:
            revision = h.read()["revision"]
            gesture = uuid.uuid4().hex
            live(h, gesture, "begin", destination, revision=revision)
            live(h, gesture, "update", value=value, revision=revision)
            live(h, gesture, "end", value=value, revision=revision)
        state = h.read()
        assert abs(state["master"]["gainDb"] + 12) < .01
        row = h.track(track)
        assert abs(row["pan"] - .63) < .001
        assert abs(row["sends"][0]["db"] + 30) < .01, row["sends"]
        branch = next(p for p in row["plugins"] if p["id"] == rack["rackId"])["branches"][0]
        assert abs(branch["gainDb"] + 15) < .01, branch
        assert abs(branch["pan"] + .45) < .001, branch
        assert abs(parameter(h, instance, "Gain")["normalized"] - .73) < .001
        revision = h.read()["revision"]
        gesture = uuid.uuid4().hex
        live(h, gesture, "begin", target(track, "track.pan"), revision=revision)
        live(h, gesture, "update", value=-1, revision=revision)
        live(h, gesture, "cancel", revision=revision)
        assert h.read()["revision"] == revision
        assert abs(h.track(track)["pan"] - .63) < .001
        return {"workspace": str(h.workspace), "targetCount": len(entries), "cancelRestoresValue": True}


def benchmark_host(exe, use_live):
    with native_host(exe, inputs=True, audio_config={}) as h:
        fixture = scan(h, CRASH, "AFM Crash Test")
        proq = scan(h, PROQ, "Pro-Q 3")
        ids = []
        for i in range(50):
            track = h.edit("track.add", {"kind": "audio", "name": f"Benchmark {i + 1}"})["trackId"]
            for desc in (fixture, proq):
                loaded = h.edit("plugin.load", {"trackId": track, "pluginId": desc["id"], "isolationMode": "in_process"})
                wait_until(lambda: h.read("plugin.parameters", {"instanceId": loaded["instanceId"]}), "Plugin not ready", timeout=30)
            ids.append(track)
        source = h.workspace / "benchmark-signal.wav"
        source_file(source, seconds=12)
        h.edit("audio.import", {"trackId": ids[0], "path": str(source), "startBeat": 0})
        h.edit("transport.play")
        time.sleep(.3)
        times, message_times = [], []
        overruns_before = metrics(h).get("callbackOverruns")
        revision = h.read()["revision"]
        gesture = uuid.uuid4().hex
        if use_live:
            live(h, gesture, "begin", target(ids[0]), revision=revision)
        for i in range(120):
            start = time.perf_counter()
            if use_live:
                reply = live(h, gesture, "update", value=-24 * (i % 60) / 59, revision=revision)
                message_times.append(reply["elapsedMicros"])
            else:
                response = h.client.call("track.gain", {"trackId": ids[0], "db": -24 * (i % 60) / 59}, expected_revision=revision)
                revision = response["revision"]
                if "elapsedMicros" in response:
                    message_times.append(response["elapsedMicros"])
            times.append((time.perf_counter() - start) * 1e6)
            time.sleep(max(0, 1 / 60 - (time.perf_counter() - start)))
        if use_live:
            live(h, gesture, "end", value=0, revision=revision)
        observed = metrics(h)
        h.edit("transport.stop")
        return {"workspace": str(h.workspace), "tracks": 50, "pluginsPerTrack": 2,
                "plugins": [fixture["name"], proq["name"]], "requestRoundTripMicros": summary(times),
                "messageThreadMicros": summary(message_times) if message_times else None,
                "callbackOverruns": observed["callbackOverruns"] - overruns_before if overruns_before is not None else None,
                "callbackOverrunsBeforeGesture": overruns_before,
                "callbackOverrunsLifetime": observed.get("callbackOverruns"),
                "maxProcessingMicros": observed.get("maxProcessingMicros")}


from realtime_lock import realtime_suite


@realtime_suite('realtime', 'automation', 'benchmark')
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--baseline-exe", type=Path, default=ROOT / ".runtime/fader-baseline.exe")
    parser.add_argument("--instrumented-baseline-exe", type=Path, default=ROOT / ".runtime/fader-instrumented-baseline.exe")
    parser.add_argument("--only", help="Comma-separated undo,realtime,realtime_output,automation,targets,benchmark")
    args = parser.parse_args()
    report = {"executableSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest(),
              "sampleRate": RATE, "blockSize": 480, "cases": {}, "passed": False,
              "limitations": ["Historical benchmark executables can omit native timing; their original request/global-refresh path is reported separately.",
                              "Internal gain latency uses one host QPC. Only coarse output frame mapping retains one-block (10 ms) observation uncertainty."]}
    def benchmark():
        after = benchmark_host(args.exe, True)
        assert after["callbackOverruns"] == 0, after
        result = {"after": after}
        if args.baseline_exe.exists():
            result["before"] = benchmark_host(args.baseline_exe, False)
            result["baselineSha256"] = hashlib.sha256(args.baseline_exe.read_bytes()).hexdigest()
            result["roundTripSpeedup"] = result["before"]["requestRoundTripMicros"]["median"] / after["requestRoundTripMicros"]["median"]
        else:
            result["before"] = {"verified": False, "reason": "Pre-change executable unavailable"}
        if args.instrumented_baseline_exe.exists():
            result["beforeInstrumented"] = benchmark_host(args.instrumented_baseline_exe, False)
            result["instrumentedBaseline"] = json.loads(args.instrumented_baseline_exe.with_suffix(".json").read_text(encoding="utf-8"))
        return result
    cases = {"undo": lambda: undo_case(args.exe), "realtime": lambda: realtime_gate(args.exe),
             "realtime_output": lambda: realtime_case(args.exe),
             "automation": lambda: automation_case(args.exe), "targets": lambda: targets_case(args.exe), "benchmark": benchmark}
    for name in args.only.split(",") if args.only else [key for key in cases if key != 'realtime_output']:
        print("START", name, flush=True)
        try:
            result = cases[name]()
            result["passed"] = True
        except Exception as error:
            result = {"passed": False, "error": traceback.format_exc(), "diagnostics": failure_diagnostics(error)}
        report["cases"][name] = result
        REPORT.parent.mkdir(exist_ok=True)
        REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print("DONE", name, result["passed"], flush=True)
    report["passed"] = all(case["passed"] for case in report["cases"].values())
    REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    if not report["passed"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()

