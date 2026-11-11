"""Measure external detector routing in rendered audio, including an optional real VST3."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

from integration import wait_for_job
from test_routing import amplitude, sine
from test_v3 import ROOT, native_host, pcm, stable


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--plugin", type=Path, help="Optional FabFilter Pro-Q 3 VST3")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(value, description):
        if not value:
            raise AssertionError(description)
        checks.append(description)

    with native_host(args.exe) as host:
        def add(name, kind="audio"):
            return host.edit("track.add", {"name": name, "kind": kind})["trackId"]

        def set_gain(track, db):
            host.edit("track.gain", {"trackId": track, "db": db})

        def toggle(method, track, enabled):
            host.edit(method, {"trackId": track, "enabled": enabled})

        def sidechain(effect, source):
            return host.edit("routing.sidechain_set", {"instanceId": effect, "sourceTrackId": source})["sourceTrackId"]

        def configure(effect, parameters):
            by_name = {p["name"]: p["id"] for p in host.read("plugin.parameters", {"instanceId": effect})}
            for name, value in parameters.items():
                host.edit("plugin.parameter_set", {"instanceId": effect, "parameterId": by_name[name], "normalized": value})

        def compressor(track):
            effect = host.edit("plugin.builtin", {"trackId": track, "type": "compressor"})["instanceId"]
            configure(effect, {"Threshold": 0.05, "Ratio": 0, "Attack": 0.01, "Release": 0.1})
            return effect

        def snapshot(effect):
            s = host.read()
            return next(p for t in [s["master"], *s["tracks"]] for p in t["plugins"] if p["id"] == effect)

        def reject(method, params, reason):
            before = host.read()
            response = host.client.request(method, params, expected_revision=before["revision"])
            after = host.read()
            check(not response["ok"] and reason in response["error"], f"{method} rejects {reason}")
            check(all(stable(before[k]) == stable(after[k]) for k in ("revision", "tracks", "master", "undo", "redo")),
                  "rejection leaves project state and history intact")

        def tones(audio):
            rate, samples = audio
            return [amplitude(samples[0], rate, freq, time, 0.2) for time in (0.25, 1.35) for freq in (220, 330)]

        def render():
            return tones(host.render(6)[1])

        bass, key = add("Bass"), add("Kick")
        for track, freq, beat in ((bass, 220, 0), (key, 330, 2)):
            wav = host.workspace / f"{freq}.wav"
            sine(wav, freq)
            host.edit("audio.import", {"trackId": track, "path": str(wav), "startBeat": beat})
        set_gain("master", 0)
        set_gain(bass, 0)
        set_gain(key, 12)
        toggle("track.mute", key, True)
        clean = render()
        check(clean[0] > 0.09 and abs(clean[2] - clean[0]) < 1e-5, "the unprocessed target is a steady tone")

        effect = compressor(bass)
        check(snapshot(effect)["sidechainChannels"] == 1, "the built-in compressor advertises a mono detector")
        check(sidechain(effect, key) == key and snapshot(effect)["sidechainSourceId"] == key, "the effect selects a stable source track ID")
        check(host.read("plugin.state", {"instanceId": effect})["properties"]["sidechainTrigger"], "routing activates the built-in detector")
        ducked = render()
        check(abs(ducked[0] - clean[0]) < 1e-5 and ducked[2] < clean[2] * 0.35 and ducked[3] < 1e-5,
              "a muted source ducks the bass only during the key without leaking to output")
        measurements["builtin_reduction_db"] = 20 * math.log10(ducked[2] / clean[2])
        toggle("track.mute", key, False)
        toggle("track.solo", bass, True)
        solo = render()
        check(abs(solo[2] - ducked[2]) < 1e-5 and solo[3] < 1e-5, "soloing the target keeps its detector")
        toggle("track.solo", bass, False)
        toggle("track.mute", key, True)
        set_gain(key, -40)
        check(abs(render()[2] - clean[2]) < 1e-5, "the detector follows the source fader")
        set_gain(key, 12)

        reject("routing.sidechain_set", {"instanceId": effect, "sourceTrackId": bass}, "feedback loop")
        reject("routing.sidechain_set", {"instanceId": effect}, "sourceTrackId is required")
        eq = host.edit("plugin.builtin", {"trackId": bass, "type": "eq"})["instanceId"]
        reject("routing.sidechain_set", {"instanceId": eq, "sourceTrackId": key}, "supported sidechain input")
        group, wet = add("Drum group", "group"), add("Shared return", "return")
        toggle("track.mute", key, False)
        host.edit("routing.output_set", {"trackIds": [key], "outputId": group})
        sidechain(effect, group)
        check(render()[2] < clean[2] * 0.35, "a routed group can trigger an insert")
        reject("routing.output_set", {"trackIds": [bass], "outputId": group}, "feedback loop")
        group_effect = compressor(group)
        reject("routing.sidechain_set", {"instanceId": group_effect, "sourceTrackId": bass}, "feedback loop")
        host.edit("plugin.remove", {"instanceId": group_effect})
        host.edit("routing.send_set", {"trackId": key, "returnId": wet, "db": 0})
        sidechain(effect, wet)
        check(render()[2] < clean[2] * 0.35, "a return receiving sends can trigger an insert")
        reject("routing.send_set", {"trackId": bass, "returnId": wet}, "feedback loop")
        sidechain(effect, key)
        duplicate = host.edit("track.duplicate", {"trackId": bass})["trackId"]
        check(any(p["sidechainSourceId"] == key for p in host.track(duplicate)["plugins"]),
              "a duplicated channel retains its external detector source")
        host.edit("edit.undo")
        host.edit("track.move", {"trackId": key, "index": 0})
        check(snapshot(effect)["sidechainSourceId"] == key, "track reordering keeps the detector source")
        host.edit("track.delete", {"trackId": key})
        check(snapshot(effect)["sidechainSourceId"] is None, "deleting the source disconnects the detector")
        check(not host.read("plugin.state", {"instanceId": effect})["properties"]["sidechainTrigger"], "disconnect restores the internal detector")
        host.edit("edit.undo")
        check(snapshot(effect)["sidechainSourceId"] == key, "one undo restores the source and its connection")
        check(render()[2] < clean[2] * 0.35, "the restored detector has the same effect on audio")
        host.edit("edit.redo")
        check(snapshot(effect)["sidechainSourceId"] is None, "redo clears the dangling source again")
        host.edit("edit.undo")

        host.edit("plugin.remove", {"instanceId": effect})
        toggle("track.mute", key, True)
        master = compressor("master")
        sidechain(master, key)
        check(snapshot(master)["sidechainSourceId"] == key and abs(render()[2] - ducked[2]) < 1e-5,
              "the master insert can use a track detector without adding it to the mix")
        host.edit("plugin.remove", {"instanceId": master})
        effect = compressor(bass)
        if args.plugin:
            host.edit("plugin.remove", {"instanceId": effect})
            job = host.edit("plugins.scan", {"path": str(args.plugin.resolve())})["jobId"]
            check(wait_for_job(host.client, job)["ok"], "the installed external effect scans")
            desc = next(p for p in host.read("plugins.list") if Path(p["path"]).resolve() == args.plugin.resolve())
            check(desc["manufacturer"] == "FabFilter" and desc["name"] in ("Pro-Q 3", "FabFilter Pro-Q 3"),
                  "the external fixture uses FabFilter Pro-Q 3")
            effect = host.edit("plugin.load", {"trackId": bass, "pluginId": desc["id"]})["instanceId"]
            check(snapshot(effect)["sidechainChannels"] == 2, "the VST3 exposes its stereo detector bus")
            configure(effect, {"Band 1 Used": 1, "Band 1 Frequency": 0.4, "Band 1 Dynamic Range": 0,
                               "Band 1 Threshold": 0.6, "Band 1 Q": 0.25, "Band 1 External Side Chain": 1})
        sidechain(effect, key)
        rendered = render()
        reduction = 20 * math.log10(rendered[2] / clean[2])
        check(reduction < -8 and rendered[3] < 1e-5 and abs(rendered[0] - clean[0]) < 0.001,
              "the connected effect ducks only when the detector signal is present")
        measurements["stem_effect_reduction_db"] = reduction
        path = Path(host.edit("project.save")["path"]) / "project.aimusic"
        host.edit("project.open", {"path": str(path)})
        check(snapshot(effect)["sidechainSourceId"] == key and abs(render()[2] - rendered[2]) < 1e-4,
              "saving and reopening preserves the route and measured effect")

        # The source remains unselected and audible in the full mix. The target
        # files must retain the detector without mixing the source into the WAV.
        toggle("track.mute", key, False)
        for mode in ("mix_stems", "tracks"):
            job = host.edit("render.stems", {"mode": mode, "trackIds": [bass], "startBeat": 0, "endBeat": 6,
                                            "bitDepth": 24, "includeMix": True})["jobId"]
            result = wait_for_job(host.client, job)
            assert result["ok"], result
            mix, stem = [tones(pcm(entry["path"])) for entry in result["files"]]
            check(mix[3] > 0.1 and stem[3] < 1e-5 and abs(stem[2] - rendered[2]) < 1e-4,
                  f"{mode} preserves the detector for the isolated target with no key signal mixed in")

    report = {"ok": True, "checksPassed": len(checks), "checks": checks, "measurements": measurements,
              "plugin": {"name": desc["name"], "version": desc["version"]} if args.plugin else None}
    (ROOT / ".runtime/sidechain-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
