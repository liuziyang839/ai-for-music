"""Check real parallel routing, persistent branch mixing and reusable rack presets."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

from integration import wait_for_job
from test_midi_punch import clip_on
from test_routing import sine
from test_track_macros import mapping, params
from test_v3 import ROOT, native_host, rms, stable, wait_until


def rack(host, track):
    return next(p for p in host.track(track)["plugins"] if "branches" in p)


def create(host, track, kind, *devices):
    return host.edit("rack.create", {"trackId": track, "kind": kind, **({"instanceIds": list(devices)} if devices else {})})


def mix(host, rack_id, branch_id, **settings):
    return host.edit("rack.branch_set", {"rackId": rack_id, "branchId": branch_id, **settings})


def level(host, start=.3, end=.8):
    _, (rate, channels) = host.render(4)
    return tuple(rms(c[round(start * rate):round(end * rate)]) for c in channels)


def close(a, b, tolerance=.001):
    return all(abs(x - y) < tolerance for x, y in zip(a, b))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--instrument", type=Path, help="Installed Serum VST3")
    parser.add_argument("--effect", type=Path, help="Installed FabFilter Pro-Q 3 VST3")
    args = parser.parse_args()
    checks, measures = [], {}

    def check(condition, label, details=None):
        if not condition:
            raise AssertionError((label, details) if details is not None else label)
        checks.append(label)

    def reject(host, method, payload, message):
        before = host.read()
        result = host.client.request(method, payload, expected_revision=before["revision"])
        after = host.read()
        check(not result["ok"] and message in result["error"]
              and all(stable(before[k]) == stable(after[k]) for k in ("tracks", "revision", "undo", "redo")),
              f"{method} rejects {message} without modifying the edit", result)

    with native_host(args.exe) as h:
        t = h.edit("track.add", {"kind": "audio", "name": "Parallel drum bus"})["trackId"]
        h.edit("tempo.set", {"bpm": 120})
        for ident in (t, "master"):
            h.edit("track.gain", {"trackId": ident, "db": 0})
        source = h.workspace / "dry.wav"
        sine(source, 440)
        h.edit("audio.import", {"trackId": t, "path": str(source), "startBeat": 0})
        dry = level(h)
        info = create(h, t, "effect")
        r, a = info["rackId"], info["branchId"]
        check(dry[0] > .03 and close(level(h), dry, 1e-6), "A new effects rack passes the original signal at unity")
        b = h.edit("rack.branch_add", {"rackId": r, "name": "Process"})["branchId"]
        check(rack(h, t)["branches"][1]["muted"] and close(level(h), dry, 1e-6), "Adding a branch preserves the existing mix")
        eq = h.edit("plugin.builtin", {"rackId": r, "branchId": b, "type": "eq"})["instanceId"]
        mix(h, r, b, muted=False)
        summed = level(h)
        check(close(summed, [2 * s for s in dry], 1e-6), "The two audio branches sum in parallel", (dry, summed))
        h.edit("plugin.state_set", {"instanceId": eq, "properties": {"phaseInvert": True}})
        cancelled = level(h)
        check(max(cancelled) < .0001, "The same input reaches both branches with sample-aligned polarity cancellation", cancelled)
        h.edit("plugin.state_set", {"instanceId": eq, "properties": {"phaseInvert": False}})
        mix(h, r, b, muted=True, solo=True, gainDb=-6.0206, pan=1)
        solo = level(h)
        check(solo[0] < .0001 and abs(solo[1] - dry[1]) < .001, "Solo auditions a muted branch with its own pan and level", solo)
        mix(h, r, b, solo=False)
        check(close(level(h), dry, 1e-6), "Exiting solo restores the previous branch mute")
        h.edit("plugin.enable", {"instanceId": r, "enabled": False})
        check(close(level(h), dry, 1e-6), "Rack bypass passes dry audio")
        h.edit("plugin.enable", {"instanceId": r, "enabled": True})
        mix(h, r, b, muted=False, pan=0, gainDb=0)
        lane = rack(h, t)["branches"][1]["gainParam"]
        curve = [{"beat": 0, "value": 0}, {"beat": 1.6, "value": 0},
                 {"beat": 2, "value": .7408182207}, {"beat": 4, "value": .7408182207}]
        h.edit("automation.set", {"trackId": t, "param": lane, "points": curve})
        _, (rate, channels) = h.render(4)
        early = rms(channels[0][rate // 4:rate // 2])
        late = rms(channels[0][rate * 5 // 4:rate * 7 // 4])
        check(abs(early - dry[0]) < .001 and abs(late - 2 * dry[0]) < .002,
              "Offline audio follows the branch level automation", (early, late))
        h.edit("tempo.set", {"bpm": 105})
        stored = next(a["points"] for a in h.track(t)["automation"] if a["param"] == lane)
        check(stable(stored) == stable(curve), "Branch automation stays at its beats after a tempo change")
        h.edit("tempo.set", {"bpm": 120})
        reject(h, "rack.branch_set", {"rackId": r, "branchId": b, "gainDb": -9}, "branch gain automation")
        reject(h, "plugin.builtin", {"rackId": r, "branchId": b, "type": "4osc"}, "instrument branch")

        second = h.edit("plugin.builtin", {"trackId": t, "type": "eq"})["instanceId"]
        h.edit("rack.device_move", {"rackId": r, "branchId": b, "instanceId": second, "index": 0})
        check([p["id"] for p in rack(h, t)["branches"][1]["devices"]] == [second, eq], "A device moves from the main chain without changing its identity")
        h.edit("plugin.move", {"instanceId": second, "index": 1})
        check([p["id"] for p in rack(h, t)["branches"][1]["devices"]] == [eq, second], "Devices can be reordered within a serial branch")
        h.edit("edit.undo")
        h.edit("edit.undo")
        check(h.track(t)["plugins"][1]["id"] == second, "Undo returns the device to its previous main-chain slot")
        h.edit("edit.redo")

        preset = h.edit("preset.save", {"kind": "effects", "trackId": t, "name": "Parallel Blend"})
        check(preset["schemaVersion"] == 2 and len(preset["rackLayout"][0]["branches"]) == 2, "Effects presets include branch routing")
        loaded = h.edit("preset.apply", {"presetId": preset["id"], "newTrack": True})["trackId"]
        loaded_rack = rack(h, loaded)
        check(loaded_rack["id"] != r and [p["name"] for p in loaded_rack["branches"]] == ["干声", "Process"]
              and len(loaded_rack["branches"][1]["devices"]) == 2 and not h.track(loaded)["automation"],
              "The effect preset creates independent devices with the saved layout and static mix")
        h.edit("track.delete", {"trackId": loaded})
        duplicate = h.edit("track.duplicate", {"trackId": t})["trackId"]
        copy = rack(h, duplicate)
        check(copy["id"] != r and copy["branches"][1]["id"] != b and copy["branches"][1]["gainAutomated"],
              "Duplicating a track preserves branch automation with independent IDs")
        mix(h, copy["id"], copy["branches"][1]["id"], muted=True)
        check(not rack(h, t)["branches"][1]["muted"], "The duplicated rack mix is independent")
        h.edit("track.delete", {"trackId": duplicate})

        h.edit("transport.play")
        reject(h, "rack.branch_remove", {"rackId": r, "branchId": b}, "Stop playback")
        mix(h, r, a, muted=True)
        check(h.read()["playing"] and rack(h, t)["branches"][0]["muted"], "Branch mixing works during playback")
        h.edit("transport.stop")
        h.edit("transport.seek", {"beat": 0})
        mix(h, r, a, muted=False)
        project = Path(h.edit("project.save")["path"]) / "project.aimusic"
        h.edit("project.open", {"path": str(project)})
        check(rack(h, t)["id"] == r and rack(h, t)["branches"][1]["gainAutomated"], "Reopening the project preserves IDs and branch automation")
        before_freeze = level(h, 1.25, 1.75)
        job = h.edit("track.freeze", {"trackId": t, "mode": "pre_fader"})
        wait_for_job(h.client, job["jobId"])
        check(h.track(t)["frozen"]["mode"] == "pre_fader" and close(level(h, 1.25, 1.75), before_freeze, .002),
              "Freeze renders the same rack mix")
        reject(h, "plugin.remove", {"instanceId": eq}, "Unfreeze")
        h.edit("track.unfreeze", {"trackId": t})
        check(rack(h, t)["branches"][1]["id"] == b and close(level(h, 1.25, 1.75), before_freeze, .002),
              "Unfreeze restores the editable rack and its sound")
        h.edit("rack.branch_remove", {"rackId": r, "branchId": b})
        check(len(rack(h, t)["branches"]) == 1 and close(level(h), dry), "Removing a branch removes its audio and automation")
        h.edit("edit.undo")
        check(rack(h, t)["branches"][1]["gainAutomated"], "Undo restores the removed branch and its automation")
        h.edit("track.delete", {"trackId": t})
        h.edit("edit.undo")
        check(rack(h, t)["id"] == r, "Undo of track deletion restores its rack graph")
        measures.update(dry=dry, summed=summed, polarity_null=cancelled, solo=solo, automation=[early, late])

    with native_host(args.exe) as h:
        t = h.edit("track.add", {"kind": "instrument", "name": "Layered keys"})["trackId"]
        i = h.track(t)["plugins"][0]["id"]
        clip_on(h, t, 0, 4, [(69, .05, 3.8)])
        h.edit("tempo.set", {"bpm": 120})
        unwrapped = level(h)
        m = h.edit("macro.configure", {"trackId": t, "name": "Layer Level", "value": .7,
            "mappings": [mapping(i, "level1", .3, .7)]})["macroId"]
        tuned = level(h)
        info = create(h, t, "instrument", i)
        r, a = info["rackId"], info["branchId"]
        check(unwrapped[0] > .01 and close(level(h), tuned), "Grouping an instrument preserves the sound and existing macro")
        b = h.edit("rack.branch_add", {"rackId": r, "name": "Right Layer"})["branchId"]
        j = h.edit("plugin.builtin", {"rackId": r, "branchId": b, "type": "4osc"})["instanceId"]
        reject(h, "plugin.builtin", {"rackId": r, "branchId": b, "type": "4osc"}, "one instrument")
        mix(h, r, a, pan=-1)
        mix(h, r, b, pan=1)
        layered = level(h)
        check(min(layered) > .015, "The same MIDI clip drives both instrument branches", layered)
        mix(h, r, b, solo=True)
        right = level(h)
        check(right[0] < .0001 and abs(right[1] - layered[1]) < .002, "Layer solo isolates its MIDI-driven audio", right)
        mix(h, r, b, solo=False)
        h.edit("macro.configure", {"trackId": t, "macroId": m,
            "mappings": [mapping(i, "level1", .2, .8), mapping(j, "level1", .8, .2)]})
        h.edit("macro.set", {"trackId": t, "macroId": m, "value": .25})
        values = [params(h, device, "level1")["normalized"] for device in (i, j)]
        check(close(values, [.35, .65]), "One macro reaches native parameters in different branches", values)
        name = h.edit("preset.save", {"kind": "track", "trackId": t, "name": "Layered Tone"})
        copied = h.edit("preset.apply", {"presetId": name["id"], "newTrack": True})["trackId"]
        other = rack(h, copied)
        new_ids = [b["devices"][0]["id"] for b in other["branches"]]
        bank = h.read("macro.get", {"trackId": copied})["macros"][0]
        check([row["instanceId"] for row in bank["mappings"]] == new_ids and not set(new_ids) & {i, j}
              and close([params(h, p, "level1")["normalized"] for p in new_ids], [.35, .65]),
              "Track sound presets rebind macro mappings to the correct new branches")
        clone = h.edit("track.duplicate", {"trackId": t})["trackId"]
        clone_bank = h.read("macro.get", {"trackId": clone})["macros"][0]
        cloned_ids = [branch["devices"][0]["id"] for branch in rack(h, clone)["branches"]]
        check([target["instanceId"] for target in clone_bank["mappings"]] == cloned_ids and clone_bank["id"] != m,
              "Track duplication remaps both branch and macro identities")
        measures.update(layered=layered, right_layer=right)

    if args.instrument and args.effect:
        with native_host(args.exe) as h:
            for path in (args.instrument, args.effect):
                wait_for_job(h.client, h.edit("plugins.scan", {"path": str(path.resolve())})["jobId"])
            serum = next(p for p in h.read("plugins.list") if p["name"] == "Serum")
            effect = next(p for p in h.read("plugins.list") if p["name"] == "Pro-Q 3")
            loaded = h.edit("plugin.load", {"pluginId": serum["id"], "newTrack": True})
            t, i = loaded["trackId"], loaded["instanceId"]
            wait_until(lambda: h.track(t)["plugins"][0]["ready"], "Serum did not load")
            info = create(h, t, "instrument", i)
            r, a = info["rackId"], info["branchId"]
            fx = h.edit("plugin.load", {"pluginId": effect["id"], "rackId": r, "branchId": a})["instanceId"]
            b = h.edit("rack.branch_add", {"rackId": r, "name": "第二层"})["branchId"]
            h.edit("plugin.builtin", {"rackId": r, "branchId": b, "type": "4osc"})
            mix(h, r, a, pan=-1)
            mix(h, r, b, pan=1)
            clip_on(h, t, 0, 4, [(69, .05, 3.8)])
            layers = level(h)
            check(min(layers) > .01 and rack(h, t)["branches"][0]["devices"][1]["id"] == fx,
                  "Serum and Pro-Q 3 run in a serial branch alongside a MIDI-driven layer", layers)
            folder = Path(h.edit("project.save")["path"])
            h.edit("project.open", {"path": str(folder / "project.aimusic")})
            wait_until(lambda: all(p["ready"] for p in rack(h, t)["branches"][0]["devices"]), "Reopened VST3s did not load")
            check(close(level(h), layers, .005), "Real VST3 layers sound the same after reopening the project")
            measures.update(vst3=layers, serum_version=serum["version"], fabfilter_version=effect["version"])

    report = {"ok": True, "checks": checks, "measurements": measures,
              "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/parallel-racks-verification.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Parallel racks: {len(checks)} checks passed, {measures}")


if __name__ == "__main__":
    main()
