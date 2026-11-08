"""Verify key, velocity and selector zones in the native MIDI and audio paths."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import shutil

from integration import wait_for_job
from test_midi_cycle import event
from test_midi_recall import trigger
from test_parallel_racks import create, mix, rack
from test_routing import amplitude
from test_v3 import ROOT, native_host, rms, stable, wait_until


def layers(host):
    host.edit("tempo.set", {"bpm": 120})
    track = host.edit("track.add", {"kind": "instrument", "name": "键区乐器"})["trackId"]
    initial = host.track(track)["plugins"][0]["id"]
    info = create(host, track, "instrument", initial)
    ident, left = info["rackId"], info["branchId"]
    right = host.edit("rack.branch_add", {"rackId": ident, "name": "重奏"})["branchId"]
    host.edit("plugin.builtin", {"rackId": ident, "branchId": right, "type": "4osc"})
    mix(host, ident, left, name="低音", pan=-1)
    mix(host, ident, right, pan=1)
    return track, ident, left, right


def make_clip(host, track, rows, length=10):
    notes = [{"pitch": pitch, "startBeat": beat, "lengthBeats": duration, "velocity": velocity}
             for pitch, beat, duration, velocity in rows]
    return host.edit("midi.add", {"trackId": track, "name": "Range proof", "startBeat": 0,
                                  "lengthBeats": length, "notes": notes})["clipId"]


def change(host, ident, settings):
    return host.edit("rack.zones_set", {"rackId": ident, "zones": [{"branchId": key, "zone": value} for key, value in settings.items()]})


def select(host, ident, position):
    return host.edit("rack.selector_set", {"rackId": ident, "position": position})


def band(low, high, **extras):
    return {"low": low, "high": high, **extras}


def sound(host):
    return host.render(10)[1]


def levels(wave, start, end):
    rate, channels = wave
    return tuple(rms(c[round(start * rate):round(end * rate)]) for c in channels)


def segment_levels(wave):
    return [levels(wave, i + .19, i + .46) for i in range(5)]


def left_only(row):
    return row[0] > .008 and row[1] < .0001


def right_only(row):
    return row[1] > .008 and row[0] < .0001


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--legacy-exe", type=Path, help="Prior parallel-racks release")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(condition, label, details=None):
        if not condition:
            raise AssertionError((label, details) if details is not None else label)
        checks.append(label)

    def reject(host, method, payload, reason):
        before = host.read()
        result = host.client.request(method, payload, expected_revision=before["revision"])
        after = host.read()
        check(not result["ok"] and reason in result["error"]
              and all(stable(before[k]) == stable(after[k]) for k in ("tracks", "revision", "undo", "redo")),
              f"{method} rejects {reason} atomically", result)

    with native_host(args.exe) as h:
        track, ident, a, b = layers(h)
        rows = [(57, .1, 1.45, 100), (72, 2.1, 1.45, 100), (69, 4.1, 1.45, 45),
                (69, 6.1, 1.45, 110), (66, 8.1, 1.45, 100)]
        clip = make_clip(h, track, rows)
        start_clips = stable(h.track(track)["clips"])
        original = segment_levels(sound(h))
        check(min(original[0]) > .02 and rack(h, track)["selector"]["position"] == 0, "Default zones pass both layers unchanged")
        change(h, ident, {a: {"keys": band(0, 59)}, b: {"keys": band(60, 127)}})
        keys = segment_levels(sound(h))
        check(left_only(keys[0]) and all(right_only(r) for r in keys[1:]), "A key split routes real audio to the expected branch", keys)
        h.edit("edit.undo")
        check(all(z["zone"]["keys"]["high"] == 127 for z in rack(h, track)["branches"]), "One undo restores all branch zones")
        h.edit("edit.redo")
        check(rack(h, track)["branches"][0]["zone"]["keys"]["high"] == 59, "Redo restores the entire keyboard split")
        reject(h, "rack.zones_set", {"rackId": ident, "zones": [
            {"branchId": a, "zone": {"keys": band(10, 40)}},
            {"branchId": b, "zone": {"velocity": band(40, 45, fadeOut=6)}}]}, "fadeOut")
        change(h, ident, {a: {"velocity": band(1, 64)}, b: {"velocity": band(65, 127)}})
        forces = segment_levels(sound(h))
        check(left_only(forces[2]) and right_only(forces[3]), "Soft and hard strikes on the same key reach different instruments", forces)

        change(h, ident, {a: {"keys": band(0, 71, fadeOut=12)}, b: {"keys": band(60, 127, fadeIn=12)}})
        before = h.read()
        plan = h.read("rack.preview_note", {"rackId": ident, "pitch": 66, "velocity": 100})
        check([r["velocity"] for r in plan["routes"]] == [42, 50] and h.read()["revision"] == before["revision"],
              "Preview reports the exact reduced velocity for each overlapping key fade")
        fades = segment_levels(sound(h))
        check(.001 < fades[4][0] < original[4][0] and .001 < fades[4][1] < original[4][1],
              "Overlap fades reduce the actual velocity response of both layers", (fades[4], original[4]))
        change(h, ident, {a: {"keys": band(0, 59), "transpose": 12}, b: {"keys": band(60, 127)}})
        rate, channels = sound(h)
        a4 = amplitude(channels[0], rate, 440, .15, .35)
        a3 = amplitude(channels[0], rate, 220, .15, .35)
        check(a4 > .02 and a4 > 8 * a3, "The branch transposes audio while keeping the source note", (a4, a3))
        check(stable(h.track(track)["clips"]) == start_clips, "Zone editing leaves the MIDI clip intact")

        change(h, ident, {a: {"selector": band(0, 63)}, b: {"selector": band(64, 127)}})
        select(h, ident, 104)
        check(right_only(segment_levels(sound(h))[0]), "The shared selector changes which branch receives new notes")
        h.edit("clip.delete", {"clipIds": [clip]})
        make_clip(h, track, [(69, .10, 3.15, 96), (74, 4.1, 1.45, 96), (76, 6.1, 1.45, 96)])
        lane = rack(h, track)["selector"]["param"]
        curve = [{"beat": 0, "value": 0}, {"beat": 1.9, "value": 0},
                 {"beat": 2, "value": 1}, {"beat": 10, "value": 1}]
        h.edit("automation.set", {"trackId": track, "param": lane, "points": curve})
        wave = sound(h)
        held = levels(wave, 1.12, 1.36)
        released = levels(wave, 1.85, 1.99)
        new = levels(wave, 2.2, 2.5)
        check(left_only(held) and max(released) < .0001 and right_only(new),
              "Timeline switching holds existing notes until release and sends new notes to the new branch", (held, released, new))
        check(rack(h, track)["selector"]["position"] == 104 and rack(h, track)["selector"]["automated"],
              "Playback and export keep the stored manual selector position")
        reject(h, "rack.selector_set", {"rackId": ident, "position": 30}, "selector automation")
        h.edit("tempo.set", {"bpm": 110})
        points = next(p["points"] for p in h.track(track)["automation"] if p["param"] == lane)
        check(stable(points) == stable(curve), "The selector automation remains at the same beats after tempo changes")
        h.edit("tempo.set", {"bpm": 120})

        preset = h.edit("preset.save", {"trackId": track, "kind": "track", "name": "Playable split"})
        check(preset["schemaVersion"] == 3 and preset["rackLayout"][0]["selector"] == 104,
              "Track presets carry the stored selector and the branch zones")
        copied = h.edit("preset.apply", {"presetId": preset["id"], "newTrack": True})["trackId"]
        restored = rack(h, copied)
        check(restored["selector"]["position"] == 104 and not restored["selector"]["automated"]
              and restored["branches"][0]["zone"]["selector"]["high"] == 63, "Preset recall restores the split without song automation")
        h.edit("track.mute", {"trackId": track, "enabled": True})
        make_clip(h, copied, [(69, .1, 1.45, 96)])
        check(right_only(segment_levels(sound(h))[0]), "The reloaded preset routes actual sound using its saved position")
        h.edit("track.delete", {"trackId": copied})
        h.edit("track.mute", {"trackId": track, "enabled": False})
        duplicate = h.edit("track.duplicate", {"trackId": track})["trackId"]
        copy = rack(h, duplicate)
        check(copy["selector"]["automated"] and copy["selector"]["param"] != lane and copy["branches"][0]["id"] != a,
              "Track duplication gives the selector an independent automation target")
        h.edit("automation.set", {"trackId": duplicate, "param": copy["selector"]["param"], "points": []})
        select(h, copy["id"], 120)
        check(rack(h, track)["selector"]["position"] == 104, "Changing a copied rack's selector leaves the original alone")
        h.edit("track.mute", {"trackId": track, "enabled": True})
        check(right_only(segment_levels(sound(h))[0]), "Duplicated filters follow the duplicated selector")
        h.edit("track.delete", {"trackId": duplicate})
        h.edit("track.mute", {"trackId": track, "enabled": False})
        project = Path(h.edit("project.save")["path"]) / "project.aimusic"
        h.edit("project.open", {"path": str(project)})
        check(rack(h, track)["selector"]["param"] == lane and right_only(levels(sound(h), 2.2, 2.5)),
              "Reopen restores the native selector, zones and timeline result")
        wait_for_job(h.client, h.edit("track.freeze", {"trackId": track, "mode": "instrument"})["jobId"])
        frozen = sound(h)
        check(h.track(track)["frozen"]["mode"] == "instrument" and left_only(levels(frozen, 1.12, 1.36))
              and right_only(levels(frozen, 2.2, 2.5)), "Source freeze prints the same zones and selector automation")
        h.edit("track.unfreeze", {"trackId": track})
        check(rack(h, track)["selector"]["param"] == lane and rack(h, track)["selector"]["automated"],
              "Unfreeze restores editable zones and selector automation")
        measurements.update(keys=keys, velocity=forces, key_fades=fades[4], transpose=[a4, a3], held=held, released=released, selected=new)

    live = [
        event(.15, "on", 69, 25), event(.28, "cc", 64, 127), event(.37, "on", 69, 110),
        event(.62, "off", 69), event(1.10, "off", 69), event(1.17, "on", 76, 100), event(1.32, "off", 76),
        event(1.52, "cc", 64, 0),
    ]
    with native_host(args.exe, inputs=True, midi_script={"clock": "manual", "events": live}) as h:
        track, ident, a, b = layers(h)
        make_clip(h, track, [], 16)
        mix(h, ident, b, muted=True)
        change(h, ident, {a: {"velocity": band(70, 127), "selector": band(0, 63), "transpose": 12}})
        h.edit("track.arm", {"trackId": track, "enabled": True})
        h.edit("transport.play")
        origin = trigger(h, "zones-held")

        def observe(start, end, condition, message):
            def sample():
                metrics = h.metrics()
                frames = metrics.get("frames", -1)
                return metrics if origin + start * 48000 <= frames <= origin + end * 48000 and condition(metrics["peak"]) else None
            return wait_until(sample, message, timeout=3)["peak"]

        skipped = observe(.19, .34, lambda v: v < .001, "A soft strike leaked into the hosted instrument")
        overlap = observe(.73, .95, lambda v: v > .015, "The rejected repeated note stopped an admitted note")
        select(h, ident, 110)
        sustain = observe(1.22, 1.46, lambda v: v > .015, "Selector move or note-off cut the sustained live note")
        quiet = observe(1.88, 2.20, lambda v: v < .001, "Releasing the pedal left a hanging transposed note")
        h.edit("transport.stop")
        check(True, "Hosted MIDI handles rejected overlaps, a live selector move, and sustain release without stuck notes")
        measurements["live_peaks"] = [skipped, overlap, sustain, quiet]

    if args.legacy_exe:
        with native_host(args.legacy_exe) as previous:
            track, ident, a, _ = layers(previous)
            make_clip(previous, track, [(69, .1, 1.45, 100)])
            old = levels(sound(previous), .19, .46)
            preset = previous.edit("preset.save", {"trackId": track, "kind": "track", "name": "Legacy layers"})
            assert preset["schemaVersion"] == 2
            file = previous.workspace / "Presets" / (preset["id"] + ".afmpreset")
            project = Path(previous.edit("project.save")["path"]) / "project.aimusic"
        with native_host(args.exe) as current:
            current.edit("project.open", {"path": str(project)})
            before = levels(sound(current), .19, .46)
            check(rack(current, track)["selector"]["param"] is None and max(abs(x - y) for x, y in zip(old, before)) < .002,
                  "A prior-version rack opens with unchanged transparent MIDI")
            change(current, ident, {a: {"keys": band(0, 40)}})
            check(right_only(levels(sound(current), .19, .46)), "The first zone edit upgrades the existing rack in place")
            current.edit("edit.undo")
            check(rack(current, track)["selector"]["param"] is None and min(levels(sound(current), .19, .46)) > .02,
                  "Undo of the first edit restores the original rack and routing")
            (current.workspace / "Presets").mkdir(exist_ok=True)
            shutil.copy2(file, current.workspace / "Presets" / file.name)
            new = current.edit("preset.apply", {"presetId": preset["id"], "newTrack": True})["trackId"]
            check(rack(current, new)["branches"][0]["zone"]["keys"]["high"] == 127, "Version 2 rack presets still load with full ranges")

    report = {"ok": True, "checks": checks, "measurements": measurements,
              "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/rack-zones-verification.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Rack zones: {len(checks)} checks passed, {measurements}")


if __name__ == "__main__":
    main()
