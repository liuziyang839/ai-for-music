"""Measure the five isolation modes using the hosted device and private projects."""

import argparse
from collections import Counter
from contextlib import nullcontext
import hashlib
import json
import math
from pathlib import Path
import shutil
import statistics
import struct
import time
import traceback
import uuid
import wave
import xml.etree.ElementTree as ET

from realtime_lock import RealtimeLock
from test_isolation_phase1 import isolation, parameter, process_memory, scan
from test_isolation_real_plugins import read_edit
from test_modulators import check_commit_memory
from test_pdc import (
    CRASH, MULTI, PHASE2_MARKERS, RATE, ROOT, add_track, arrivals, equality,
    isolation_args, metrics, midi_part, offline, phase2_capture, set_backend,
)
from test_v3 import native_host, wait_until

CHAIN = ROOT / "build/AFMChainTest_artefacts/Release/VST3/AFM Chain Test.vst3"
FIXTURES = ((CHAIN, "AFM Chain Test"), (CRASH, "AFM Crash Test"), (MULTI, "AFM Multi Out Test"))
MODES = ("in_process", "per_instance", "manufacturer", "track", "shared")
TIMING = struct.Struct("<qd")
REPORT = ROOT / ".runtime/isolation-p2b.json"


class LowHeadroom(RuntimeError):
    pass


def memory_gate():
    available = check_commit_memory(0)
    if available < 8:
        raise LowHeadroom(f"Commit headroom fell to {available:.2f} GiB")
    return available


def load(h, desc, backend, **destination):
    result = h.edit("plugin.load", {"pluginId": desc["id"], **isolation_args(backend), **destination})
    wait_until(lambda: isolation(h, result["instanceId"])["status"] == "running",
               f"Fixture {desc['name']} did not become ready", timeout=45)
    return result


def groups(h):
    return h.read("plugin.isolation.status")["groups"]


def assert_same(expected, observed):
    result = equality(expected, observed)
    assert result["differentSamples"] == 0, result
    return result


def chain_gate(exe):
    check_commit_memory()
    with native_host(exe, inputs=True, audio_config={}, midi_script=[]) as h:
        desc = scan(h, CHAIN, "AFM Chain Test")
        track = add_track(h, "Four inserts", 1, markers=PHASE2_MARKERS)
        chain = [load(h, desc, "in_process", trackId=track)["instanceId"] for _ in range(4)]
        baseline = offline(h)
        assert arrivals(baseline[1]) == PHASE2_MARKERS
        evidence = {}
        for backend in ("per_instance", "track"):
            for instance in chain:
                set_backend(h, instance, backend)
            match = groups(h)
            expected_groups = 4 if backend == "per_instance" else 1
            assert len(match) == expected_groups, match
            assert sum(len(g["instances"]) for g in match) == 4
            h.edit("transport.play")
            time.sleep(.2)
            before = sum(g["roundTrips"] for g in groups(h))
            first = metrics(h)["frames"]
            wait_until(lambda: metrics(h)["frames"] >= first + RATE, "Callback did not advance")
            after = sum(g["roundTrips"] for g in groups(h))
            last = metrics(h)["frames"]
            h.edit("transport.stop")
            assert_same(baseline, offline(h))
            live, _, _ = phase2_capture(h)
            assert_same(baseline, live)
            evidence[backend] = dict(groups=expected_groups, roundTrips=after-before, callbacks=(last-first)//480,
                                     roundTripsPerBlock=(after-before)/((last-first)/480))
        assert 3.5 <= evidence["per_instance"]["roundTripsPerBlock"] <= 4.5, evidence
        assert .75 <= evidence["track"]["roundTripsPerBlock"] <= 1.25, evidence
        return dict(workspace=str(h.workspace), measurements=evidence, arrivalErrorSamples=0, differentSamples=0)


def group_fault(exe, label, fraction):
    check_commit_memory()
    with native_host(exe, inputs=True, audio_config={}, midi_script=[]) as h:
        crash = scan(h, CRASH, "AFM Crash Test")
        synth = scan(h, MULTI, "AFM Multi Out Test")
        effect_markers = list(range(4800, 86400, 480))
        linked = add_track(h, "Shared effect", 1, markers=effect_markers)
        effect = load(h, crash, "shared", trackId=linked)["instanceId"]
        parameter(h, effect, "Gain", .125)
        instrument = load(h, synth, "shared", newTrack=True)
        voice = instrument["instanceId"]
        parameter(h, voice, "Impulse Mode", 1)
        parameter(h, voice, "Tone Level", .25)
        h.edit("track.pan", {"trackId": instrument["trackId"], "pan": 1})
        h.edit("track.gain", {"trackId": instrument["trackId"], "db": 0})
        instrument_markers = [sample + 120 for sample in effect_markers]
        midi_part(h, instrument["trackId"], markers=instrument_markers)
        unaffected = add_track(h, "Other group", 0, markers=PHASE2_MARKERS)
        other = load(h, crash, "track", trackId=unaffected)["instanceId"]
        add_track(h, "Main process", 0, markers=instrument_markers)
        h.edit("project.save")
        baseline = offline(h)
        assert arrivals(baseline[1]) == sorted(effect_markers + instrument_markers)
        before = [isolation(h, member) for member in (effect, voice, other)]
        assert before[0]["pid"] == before[1]["pid"] != before[2]["pid"], before

        # Derive the expected effect passthrough from the same graph with an
        # explicit bypass, so the test includes downstream track pan and gain.
        h.edit("plugin.enable", {"instanceId": effect, "enabled": False})
        dry = offline(h)
        h.edit("plugin.enable", {"instanceId": effect, "enabled": True})
        parameter(h, effect, "Fault", fraction)
        faulted, _, _ = phase2_capture(h, inject=lambda: parameter(h, effect, "Trigger", 1))
        expected_reason = "process_exited" if label == "crash" else "deadline_exceeded"
        after = [isolation(h, member) for member in (effect, voice, other)]
        assert h.process.poll() is None
        assert all(s["lastFault"]["reason"] == expected_reason and s["crashCount"] > 0 for s in after[:2]), after
        assert after[2]["pid"] == before[2]["pid"] and after[2]["crashCount"] == 0
        assert_same([baseline[0]], [faulted[0]])
        fallback_pairs = [[a, b] for a, b in zip(effect_markers, instrument_markers)
                          if faulted[1][a] == dry[1][a] and faulted[1][b] == 0]
        assert fallback_pairs, dict(fault=label, captures=[
            (a, faulted[1][a], dry[1][a], b, faulted[1][b]) for a, b in zip(effect_markers, instrument_markers)])

        h.edit("plugin.isolation.reload", {"instanceId": effect})
        recovered = [isolation(h, member) for member in (effect, voice, other)]
        assert all(s["status"] == "running" for s in recovered)
        assert recovered[0]["pid"] == recovered[1]["pid"] != before[0]["pid"]
        assert recovered[2]["pid"] == before[2]["pid"]
        assert parameter(h, effect, "Gain")["normalized"] == .125
        assert parameter(h, voice, "Tone Level")["normalized"] == .25
        assert_same(baseline, offline(h))
        assert_same(baseline, phase2_capture(h)[0])
        return dict(workspace=str(h.workspace), fault=expected_reason, fallbackSamples=fallback_pairs,
                    pidsBefore=[s["pid"] for s in before], pidsAfter=[s["pid"] for s in recovered],
                    unaffectedDifferentSamples=0, restoredDifferentSamples=0)


def commercial(exe):
    directory = Path(r"C:/Program Files/Common Files/VST3")
    specs = [(directory / "FabFilter/FabFilter Pro-Q 3.vst3", "Pro-Q 3"),
             (directory / "Serum.vst3", "Serum")]
    missing = [str(path) for path, _ in specs if not path.exists()]
    if missing:
        return {"status": "unverified", "missingFiles": missing}
    check_commit_memory()
    with native_host(exe, inputs=True, audio_config={}, midi_script=[]) as h:
        tracks = [add_track(h, name) for _, name in specs]
        for (path, name), track in zip(specs, tracks):
            desc = scan(h, path, name)
            for _ in range(2):
                load(h, desc, "manufacturer", trackId=track)
        summary = groups(h)
        assert len(summary) == 2 and len({row["pid"] for row in summary}) == 2, summary
        assert all(row["pid"] > 0 and len(row["instances"]) == 2 for row in summary)
        return dict(workspace=str(h.workspace), groups=summary)


def project_compatibility(exe, phase1, phase2a):
    check_commit_memory()
    with native_host(exe, inputs=True, audio_config={}) as h:
        desc = scan(h, CRASH, "AFM Crash Test")
        track = add_track(h, "Saved grouping", 1, markers=PHASE2_MARKERS)
        settings = h.edit("plugins.settings_set", {"defaultIsolationGrouping": "track"})
        assert settings["defaultIsolationGrouping"] == "track"
        ids = [h.edit("plugin.load", {"pluginId": desc["id"], "trackId": track})["instanceId"] for _ in range(2)]
        parameter(h, ids[0], "Gain", .375)
        h.edit("project.save")
        baseline = offline(h)
        path = Path(h.read()["projectPath"])
        saved = read_edit(path.parent / "session.tracktionedit")
        slots = [p.attrib for p in saved.iter("PLUGIN") if p.get("id") in ids]
        assert len(slots) == 2 and all(p["AFM_ISOLATION_GROUPING"] == "track" for p in slots)
    result = {}
    older_projects = {}
    for label, binary in (("current", exe), ("phase1", phase1), ("phase2a", phase2a)):
        if binary is None or not binary.exists():
            result[label] = {"status": "unverified"}
            continue
        check_commit_memory()
        with native_host(binary, inputs=True, audio_config={}) as h:
            scan(h, CRASH, "AFM Crash Test")
            destination = h.workspace / "Saved"
            shutil.copytree(path.parent, destination, ignore=shutil.ignore_patterns(".autosave", ".runtime", "Exports"))
            h.edit("project.open", {"path": str(destination / path.name)})
            wait_until(lambda: all(isolation(h, item)["status"] == "running" for item in ids), f"{label} fixture did not load")
            rows = [isolation(h, item) for item in ids]
            pids = [row["pid"] for row in rows]
            if label == "current":
                assert pids[0] == pids[1] != h.process.pid and all(row["grouping"] == "track" for row in rows), rows
            elif label == "phase1":
                assert pids == [h.process.pid] * 2 and all(row["mode"] == "in_process" for row in rows), rows
            else:
                assert len(set(pids)) == 2 and h.process.pid not in pids and all(row["mode"] == "per_instance" for row in rows), rows
            result[label] = dict(status="passed", pids=pids, waveform=assert_same(baseline, offline(h)))
            if label != "current":
                h.edit("project.new")
                track = add_track(h, f"Original {label}", 1, markers=PHASE2_MARKERS)
                instance = load(h, scan(h, CRASH, "AFM Crash Test"), "per_instance", trackId=track)["instanceId"]
                parameter(h, instance, "Gain", .375)
                h.edit("project.save")
                older_projects[label] = (Path(h.read()["projectPath"]), instance, offline(h))
    imported = {}
    for label, (source, instance, samples) in older_projects.items():
        check_commit_memory()
        with native_host(exe, inputs=True, audio_config={}) as h:
            scan(h, CRASH, "AFM Crash Test")
            destination = h.workspace / "Original"
            shutil.copytree(source.parent, destination, ignore=shutil.ignore_patterns(".autosave", ".runtime", "Exports"))
            h.edit("project.open", {"path": str(destination / source.name)})
            state = isolation(h, instance)
            assert state["mode"] == "per_instance" and state["grouping"] == "instance"
            assert state["status"] == "running" and state["pid"] != h.process.pid
            imported[label] = dict(pid=state["pid"], waveform=assert_same(samples, offline(h)))
    return {"reopen": result, "imported": imported}


def template(exe, tracks):
    check_commit_memory()
    with native_host(exe, inputs=True, audio_config={}, midi_script=[]) as h:
        chain, crash, synth = [scan(h, path, name) for path, name in FIXTURES]
        signal = h.workspace / "Stress source.wav"
        with wave.open(str(signal), "wb") as writer:
            writer.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
            # The hosted device applies its playback-start ramp at sample 0.
            # A silent lead-in keeps this fixture independent of that ramp.
            writer.writeframes(bytes(480 * 4) + b"".join(
                struct.pack("<hh", (i % 17) - 8, (i % 19) - 9) for i in range(480, 2 * RATE)))
        ids = {}
        source_tracks = []
        for index in range(tracks - 2):
            memory_gate()
            if index % 20 == 0:
                voice = load(h, synth, "in_process", newTrack=True)
                source_tracks.append(voice["trackId"])
                ids[voice["instanceId"]] = voice["trackId"]
                parameter(h, voice["instanceId"], "Impulse Mode", 1)
                parameter(h, voice["instanceId"], "Tone Level", .015625)
                midi_part(h, voice["trackId"], 1, markers=PHASE2_MARKERS)
                if index == 0:
                    buses = h.edit("routing.instrument_outputs_set", {
                        "instanceId": voice["instanceId"], "busIndices": [1, 2],
                    })["outputBuses"]
                    assert len(buses) == 3, buses
                    for channel, bus in enumerate(buses[1:], 2):
                        midi_part(h, voice["trackId"], channel, markers=[s + channel for s in PHASE2_MARKERS])
                        output = bus["trackId"]
                        ids[load(h, chain, "in_process", trackId=output)["instanceId"]] = output
                continue
            track = add_track(h, f"Stress {index:03d}")
            h.edit("audio.import", {"trackId": track, "path": str(signal), "startBeat": 0})
            source_tracks.append(track)
            if index % 20 == 2:
                effect = load(h, crash, "in_process", trackId=track)["instanceId"]
                ids[effect] = track
                parameter(h, effect, "Sidechain Probe", 1)
                h.edit("routing.sidechain_set", {"instanceId": effect, "sourceTrackId": source_tracks[-2]})
            else:
                depth = {13: 3, 14: 2}.get(index % 25, 1)
                for _ in range(depth):
                    ids[load(h, chain, "in_process", trackId=track)["instanceId"]] = track
        h.edit("project.save")
        saved = h.read()
        assert len(saved["tracks"]) == tracks, [t["name"] for t in saved["tracks"]]
        return Path(saved["projectPath"]), ids


def open_template(h, project, ids, backend):
    destination = h.workspace / "Stress project"
    shutil.copytree(project.parent, destination, ignore=shutil.ignore_patterns(".autosave", ".runtime", "Exports"))
    edit = destination / "session.tracktionedit"
    tree = read_edit(edit)
    found = set()
    for plugin in tree.iter("PLUGIN"):
        if plugin.get("id") not in ids:
            continue
        found.add(plugin.get("id"))
        if backend != "in_process":
            plugin.set("AFM_ISOLATION_MODE", "in_process")
            plugin.set("AFM_ISOLATION_ROUTING_MODE", "per_instance")
            if backend != "per_instance":
                plugin.set("AFM_ISOLATION_GROUPING", backend)
            if backend == "track":
                plugin.set("AFM_ISOLATION_TRACK", ids[plugin.get("id")])
    assert found == set(ids), (len(found), len(ids))
    ET.ElementTree(tree).write(edit, encoding="utf-8", xml_declaration=True)
    memory_gate()
    started = time.perf_counter()
    # Project loading can outlast the TCP wait for synchronous commands. The
    # same request ID resolves the original operation without reopening it.
    params = {"path": str(destination / project.name)}
    revision = h.read()["revision"]
    request_id = uuid.uuid4().hex
    deadline = started + 300
    while True:
        reply = h.client.request("project.open", params, expected_revision=revision, request_id=request_id)
        if reply["ok"]:
            break
        if "Request timed out; retry with the same request ID" not in reply.get("error", "") or time.perf_counter() >= deadline:
            raise RuntimeError(reply)
        memory_gate()

    def ready():
        memory_gate()
        state = h.read()
        slots = [p for track in state["tracks"] for p in track["plugins"] if p["id"] in ids]
        failures = Counter(p["error"] for p in slots if p["error"])
        if failures:
            raise RuntimeError(f"{backend} plugin load errors: {dict(failures)}")
        if backend == "in_process":
            return len(slots) == len(ids) and all(p["ready"] for p in slots)
        members = [p for group in groups(h) for p in group["instances"]]
        return len(members) == len(ids) and all(p["status"] == "running" for p in members)

    wait_until(ready, f"{backend} project did not finish loading", timeout=90)
    return time.perf_counter() - started


def benchmark(exe, project, ids, backend):
    started_with = check_commit_memory()
    with native_host(exe, inputs=True, audio_config={"captureCallbackTiming": True}, midi_script=[]) as h:
        for path, name in FIXTURES:
            scan(h, path, name)
        load_seconds = open_template(h, project, ids, backend)
        headroom = memory_gate()
        before = groups(h)
        expected_members = 0 if backend == "in_process" else len(ids)
        assert sum(len(g["instances"]) for g in before) == expected_members, before
        assert all(row["status"] == "running" for g in before for row in g["instances"]), before
        host_memory = process_memory(h.process.pid)
        live, blocks, _ = phase2_capture(h, measure_from_playback=True)
        headroom = min(headroom, memory_gate())
        after = groups(h)
        timing = (h.workspace / ".runtime/test-output.timing").read_bytes()
        playing = {b[0] for b in blocks if b[3]}
        callback = sorted(us for frame, us in TIMING.iter_unpack(timing[:len(timing)//TIMING.size*TIMING.size])
                          if frame in playing)
        assert len(callback) >= 190, len(callback)
        before_by_id = {g["id"]: g for g in before}
        trips, elapsed = 0, 0.0
        for group in after:
            previous = before_by_id[group["id"]]
            if group["pid"] == previous["pid"]:
                trips += group["roundTrips"] - previous["roundTrips"]
                elapsed += (group["roundTrips"] * group["averageRoundTripUs"]
                            - previous["roundTrips"] * previous["averageRoundTripUs"])
        started = time.perf_counter()
        job = h.edit("render.start", {"startBeat": 0, "endBeat": 4, "format": "wav", "bitDepth": 32,
                                      "sampleRate": RATE})["jobId"]
        try:
            def completed():
                nonlocal headroom
                headroom = min(headroom, memory_gate())
                status = h.read("jobs.get", {"jobId": job})
                return None if status["running"] else status["result"]

            result = wait_until(completed, f"{backend} render did not finish", timeout=300)
        except (LowHeadroom, AssertionError):
            h.edit("jobs.cancel", {"jobId": job})
            raise
        assert result.get("ok") and not result.get("missingPlugins"), result
        render_seconds = time.perf_counter() - started
        from test_pdc import phase2_wave
        rendered = phase2_wave(result["path"])
        headroom = min(headroom, memory_gate())
        row = dict(workspace=str(h.workspace), instances=len(ids), groups=len(before),
                   workingSetMiB=(host_memory["workingSet"] + sum(g["workingSetBytes"] for g in before))/2**20,
                   commitMiB=(host_memory["privateBytes"] + sum(g["commitBytes"] for g in before))/2**20,
                   callbackCount=len(callback), meanCallbackUs=statistics.mean(callback),
                   p99CallbackUs=callback[math.ceil(.99*len(callback))-1],
                   callbackOverruns=sum(us > 10000 for us in callback), roundTrips=trips,
                   averageRoundTripUs=elapsed/trips if trips else None,
                   maxRoundTripUs=max((g["maxRoundTripUs"] for g in after), default=None),
                   groupTimeouts=sum(g["timeouts"] for g in after),
                   processChanges=sum(g["pid"] != before_by_id[g["id"]]["pid"] for g in after),
                   projectLoadSeconds=load_seconds, offlineSeconds=render_seconds,
                   realtimeOffline=equality(rendered, live), startHeadroomGiB=started_with, minimumObservedHeadroomGiB=headroom)
        return row, rendered


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--tracks", type=int, choices=(50, 100), default=100)
    parser.add_argument("--modes", nargs="+", choices=MODES, default=MODES)
    parser.add_argument("--only", nargs="+", choices=("chain", "crash", "timeout", "commercial", "compatibility", "stress"),
                        default=("chain", "crash", "timeout", "commercial", "stress"))
    parser.add_argument("--phase1-exe", type=Path)
    parser.add_argument("--phase2a-exe", type=Path)
    parser.add_argument("--report", type=Path, default=REPORT)
    args = parser.parse_args()
    report = dict(executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(), cases={})

    def publish(name, value):
        report["cases"][name] = value
        args.report.write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(name, value["status"], flush=True)

    def run(name, case):
        try:
            result = case()
            publish(name, {"status": "passed", **result})
        except Exception:
            publish(name, dict(status="failed", error=traceback.format_exc()))

    timed = {"chain", "crash", "timeout", "stress"}.intersection(args.only)
    with RealtimeLock(lane="isolation-p2b") if timed else nullcontext():
        for name, fn in (("chain", lambda: chain_gate(args.exe)), ("crash", lambda: group_fault(args.exe, "crash", .2)),
                         ("timeout", lambda: group_fault(args.exe, "timeout", .4)), ("commercial", lambda: commercial(args.exe)),
                         ("compatibility", lambda: project_compatibility(args.exe, args.phase1_exe, args.phase2a_exe))):
            if name in args.only:
                run(name, fn)
        if "stress" in args.only:
            projects, references = {}, {}
            for backend in dict.fromkeys(("in_process", *args.modes)):
                print("START stress", backend, flush=True)

                def measure(backend=backend):
                    fallback = None
                    for count in dict.fromkeys((args.tracks, 50)):
                        try:
                            if count not in projects:
                                projects[count] = template(args.exe, count)
                            row, rendered = benchmark(args.exe, *projects[count], backend)
                            reference = references.setdefault(count, rendered) if backend == "in_process" else references.get(count)
                            if reference is None:
                                _, reference = benchmark(args.exe, *projects[count], "in_process")
                                references[count] = reference
                            row.update(tracks=count, memoryFallback=fallback, nativeOffline=equality(reference, rendered))
                            if row["realtimeOffline"]["differentSamples"] or row["nativeOffline"]["differentSamples"]:
                                row["status"] = "failed"
                            return row
                        except LowHeadroom as exc:
                            if count == 50:
                                raise
                            fallback = str(exc)
                            print(f"{backend}: {fallback}; retrying with 50 tracks", flush=True)
                    raise AssertionError("No stress result")
                run(backend, measure)
    if any(entry["status"] == "failed" for entry in report["cases"].values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
