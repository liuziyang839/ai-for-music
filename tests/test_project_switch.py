"""Replace live Edits with active gestures, isolated VST3 and VST2 together.

All projects, audio and diagnostics are private; only the hosted test device runs.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import time
import uuid

from test_v3 import ROOT, native_host, wait_until
from test_isolation_phase1 import scan, source_file, isolation
from test_vst2 import scan as scan_vst2, CASES
from test_fader_live import live as send_live, target

PROQ = Path(r"C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3")


def live(host, gesture, phase, destination=None, value=None):
    return send_live(host, gesture, phase, destination, value, revision=host.read()["revision"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--iterations", type=int, default=20)
    parser.add_argument("--crash-dump-dir", type=Path, default=ROOT / ".runtime/project-switch-dumps")
    options = parser.parse_args()
    assert options.iterations > 0
    report = {"ok": False, "executableSha256": hashlib.sha256(options.exe.read_bytes()).hexdigest(), "operations": []}
    report_file = ROOT / ".runtime/project-switch.json"
    with native_host(options.exe, inputs=True, crash_dump_dir=options.crash_dump_dir) as h:
        report["workspace"] = str(h.workspace)
        vst3 = scan(h, PROQ, "Pro-Q 3")
        vst2 = scan_vst2(h, CASES["ott"])[0]
        source = h.workspace / "signal.wav"
        source_file(source, seconds=12)
        h.edit("autosave.set", {"enabled": True, "intervalSeconds": 1})

        def populate():
            track = h.edit("track.add", {"name": "Switch stress", "kind": "audio"})["trackId"]
            h.edit("audio.import", {"trackId": track, "path": str(source), "startBeat": 0})
            instances = []
            # Exercise native VST3 teardown as in commands-v2, remote VST3, and
            # the default remote VST2 mode in the same Edit.
            for description, mode in ((vst3, "in_process"), (vst3, "per_instance"), (vst2, "per_instance")):
                instance = h.edit("plugin.load", {"trackId": track, "pluginId": description["id"], "isolationMode": mode})["instanceId"]
                wait_until(lambda: h.read("plugin.parameters", {"instanceId": instance}), "Parameters unavailable", timeout=30)
                if mode == "per_instance":
                    wait_until(lambda: isolation(h, instance)["status"] == "running", "Remote not running", timeout=30)
                instances.append(instance)
            h.edit("automation.set", {"trackId": track, "param": "volume", "points": [{"beat": 0, "value": .6}]})
            h.edit("transport.loop", {"enabled": True, "startBeat": 0, "endBeat": 16})
            return track, instances

        def active(track, instances):
            h.edit("transport.seek", {"beat": 0})
            h.edit("transport.play")
            wait_until(lambda: h.read()["positionBeats"] > .1, "Playback did not advance")
            # Leave a released Touch gesture in the undo history as well as
            # active parameter/owner references when the Edit is destroyed.
            ended = uuid.uuid4().hex
            live(h, ended, "begin", target(track))
            live(h, ended, "update", value=-12)
            live(h, ended, "end", value=-12)
            gestures = []
            destinations = [(target(track), -18), (target("master"), -6)]
            for instance in instances:
                param = next(p for p in h.read("plugin.parameters", {"instanceId": instance})
                             if p["name"].lower() not in ("wet", "dry", "wet level", "dry level"))
                destinations.append(({"method": "plugin.parameter_set", "params": {"instanceId": instance, "parameterId": param["id"]}}, .4))
            for destination, value in destinations:
                gesture = uuid.uuid4().hex
                live(h, gesture, "begin", destination)
                live(h, gesture, "update", value=value)
                gestures.append(gesture)
            assert h.read()["playing"]
            return gestures

        try:
            for iteration in range(options.iterations):
                track, instances = populate()
                copied = h.workspace / f"copy-{iteration:02}"
                for method, params in (("project.save_as", {"path": str(copied)}),
                                       ("project.open", {"path": str(copied / "project.aimusic")}),
                                       ("project.new", {})):
                    gestures = active(track, instances)
                    start = time.monotonic()
                    h.edit(method, params)
                    state = h.read()
                    h.read("session.sync")
                    assert bool(state["tracks"]) == (method != "project.new")
                    for gesture in gestures:
                        response = h.client.request("parameter.live", {"gestureId": gesture, "phase": "cancel"}, expected_revision=state["revision"])
                        assert not response["ok"] and "Gesture not found" in response["error"], response
                    record = {"iteration": iteration + 1, "method": method, "seconds": round(time.monotonic() - start, 3)}
                    report["operations"].append(record)
                    report_file.write_text(json.dumps(report, indent=2), encoding="utf-8")
                    print(record, flush=True)
            # Observe callbacks after the final replacement too. Do not insert
            # sleeps between replacements: the deferred-delete race needs rapid
            # successive opens while retired processors are still queued.
            time.sleep(.3)
            h.read()
            report["ok"] = True
        finally:
            report_file.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({"ok": report["ok"], "operations": len(report["operations"])}))


if __name__ == "__main__":
    main()
