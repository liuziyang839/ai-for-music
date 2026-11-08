"""Exercise named clip switches through native playback, a VST3 and MIDI output."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil

from integration import wait_for_job
from test_midi_punch import PUNCH, SCRIPT, clip_on, instrument
from test_multiout import FIXTURE
from test_routing import amplitude
from test_v3 import ROOT, native_host, stable, wait_until


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--plugin", type=Path, default=FIXTURE)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    checks = []

    def check(ok, name, details=None):
        if not ok:
            raise AssertionError((name, details))
        checks.append(name)

    def slots(host, track, rows):
        return host.edit("articulation.map_set", {"trackId": track, "slots": rows})["slots"]

    def mark(host, clip, beat, ident):
        return host.edit("articulation.marker_set", {"clipId": clip, "beat": beat, "id": ident})

    def lane(host, clip):
        return host.read("articulation.clip_get", {"clipId": clip})["lane"]

    def add_clip(host, track, beats, length=6, channel=1):
        notes = [{"pitch": 60, "startBeat": beat, "lengthBeats": 0.78, "velocity": 100} for beat in beats]
        return host.edit("midi.add", {"trackId": track, "startBeat": 0, "lengthBeats": length, "notes": notes,
                                     "midiChannel": channel, "name": "Named articulation proof"})["clipId"]

    def reject(host, method, payload, error, stale=False):
        before = host.read()
        result = host.client.request(method, payload, expected_revision=before["revision"] - int(stale))
        after = host.read()
        check(not result["ok"] and error in result["error"]
              and all(stable(after[key]) == stable(before[key]) for key in ("tracks", "revision", "undo", "redo")),
              f"{method} rejects {error} without a partial edit", result)

    def frequencies(wave, beat):
        rate, channels = wave
        # Test fixtures use 120 BPM. Measure soon after the note is struck.
        return [amplitude(channels[0], rate, hz, offset=beat * .5 + .015, duration=.225) for hz in (220, 275)]

    def signal(wave, beat, selected):
        measured = frequencies(wave, beat)
        return measured[selected] > .03 and measured[1 - selected] < .01

    keys = [{"name": "长音", "kind": "key", "number": 1, "value": 93},
            {"name": "断奏", "kind": "key", "number": 2, "value": 97}]

    with native_host(args.exe) as h:
        h.edit("tempo.set", {"bpm": 120})
        path = args.plugin.resolve()
        scanned = wait_for_job(h.client, h.edit("plugins.scan", {"path": str(path)})["jobId"])
        check(scanned["ok"], "The native VST3 probe scans", scanned)
        plug = next(p for p in h.read("plugins.list") if p["name"] == "AFM Multi Out Test")
        load = h.edit("plugin.load", {"newTrack": True, "pluginId": plug["id"]})
        track, synth = load["trackId"], load["instanceId"]
        clip = add_clip(h, track, (0, 2, 4), length=6)
        notes = h.track(track)["clips"][0]["notes"]
        long, short = slots(h, track, keys)
        changed = mark(h, clip, 2, short["id"])
        check(changed["initialId"] == long["id"] and changed["changes"] == [{"beat": 2.0, "id": short["id"]}]
              and h.track(track)["clips"][0]["notes"] == notes, "Names and markers leave musical notes intact")
        wave = h.render(6)[1]
        check(signal(wave, 0, 0) and signal(wave, 2, 1) and signal(wave, 4, 1),
              "Same-beat latching switches reach a hosted VST3 before the notes and stay active",
              [frequencies(wave, b) for b in (0, 2, 4)])
        h.edit("edit.undo")
        check(lane(h, clip)["changes"] == [], "Undo removes a marker")
        h.edit("edit.redo")
        check(lane(h, clip)["changes"] == changed["changes"], "Redo restores the marker")
        reject(h, "articulation.marker_set", {"clipId": clip, "beat": 6, "id": short["id"]}, "inside the clip")
        reject(h, "articulation.marker_set", {"clipId": clip, "beat": 1, "id": short["id"]}, "Project changed", stale=True)
        reject(h, "articulation.map_set", {"trackId": track, "slots": [long, {**short, "name": long["name"]}]}, "unique")
        reject(h, "articulation.map_set", {"trackId": track, "slots": [{**long, "kind": "cc", "number": 123}]}, "Out of range")

        rack = h.edit("rack.create", {"trackId": track, "kind": "instrument", "instanceIds": [synth]})
        h.edit("rack.zones_set", {"rackId": rack["rackId"], "zones": [{"branchId": rack["branchId"],
            "zone": {"keys": {"low": 48, "high": 96}, "transpose": 12}}]})
        wave = h.render(6)[1]
        check(signal(wave, 0, 0) and signal(wave, 2, 1), "Rack zones leave the keyswitch pitch and velocity intact",
              [frequencies(wave, b) for b in (0, 2)])
        split = h.edit("clip.split", {"clipId": clip, "beat": 3})["clipIds"]
        right = split[1]
        check(lane(h, right)["initialId"] == short["id"] and lane(h, right)["changes"] == [],
              "A split clip recovers the switch before its visible start")
        wave = h.render(6)[1]
        check(signal(wave, 4, 1), "The trimmed right clip plays with the preceding switch", frequencies(wave, 4))
        right_notes = next(c["notes"] for c in h.track(track)["clips"] if c["id"] == right)
        h.edit("midi.set_notes", {"clipId": right, "notes": right_notes})
        check(lane(h, right)["initialId"] == short["id"], "Editing notes on the trimmed clip preserves the source switch")
        h.edit("edit.undo")
        h.edit("edit.undo")
        check(len(h.track(track)["clips"]) == 1 and lane(h, clip)["changes"] == changed["changes"], "Undo reunites the clip and its lane")

        slot = {**short, "name": "短弓"}
        check(slots(h, track, [long, slot])[1]["id"] == short["id"], "Renaming keeps the slot's persistent ID")
        scene = h.edit("scene.save", {"name": "奏法检查"})["sceneId"]
        scene_clip = h.edit("scene.cell_set", {"sceneId": scene, "trackId": track, "clipId": clip, "loop": True})["clipId"]
        check(lane(h, scene_clip)["changes"] == changed["changes"], "Scene copies carry the named switches")
        mark(h, scene_clip, 1, long["id"])
        check(len(lane(h, scene_clip)["changes"]) == 2 and lane(h, clip)["changes"] == changed["changes"],
              "Scene and arrangement markers can be edited independently")
        h.edit("project.save")
        manifest = Path(h.read()["projectPath"])
        h.edit("project.open", {"path": str(manifest)})
        check(h.read("articulation.map_get", {"trackId": track})["slots"][1]["name"] == "短弓" and
              lane(h, clip)["changes"] == changed["changes"] and len(lane(h, scene_clip)["changes"]) == 2,
              "Save and reopen preserve the map, timeline lane and scene lane")

        alternate = h.workspace / "Loop proof"
        shutil.copytree(manifest.parent, alternate)
        project = alternate / "session.tracktionedit"
        # Tracktion modifier attributes can contain a literal colon. Preserve
        # its project XML and change only the test clip's source loop.
        text = project.read_text(encoding="utf-8-sig")
        text, count = re.subn(rf'<MIDICLIP\b(?=[^>]*\bid="{clip}")[^>]*>',
            lambda m: re.sub(r'\sloop(?:Start|Length)Beats="[^"]*"', "", m[0][:-1]) + ' loopStartBeats="0" loopLengthBeats="4">',
            text)
        check(count == 1, "The looping test only changes the intended MIDI clip")
        project.write_text(text, encoding="utf-8")
        h.edit("project.open", {"path": str(alternate / "project.aimusic")})
        check(h.track(track)["clips"][0]["looped"], "The host reopens the looped fixture")
        wave = h.render(6)[1]
        check(signal(wave, 0, 0) and signal(wave, 2, 1) and signal(wave, 4, 0),
              "Each clip loop reinitialises its named state before playing",
              [frequencies(wave, b) for b in (0, 2, 4)])

    with native_host(args.exe, inputs=True, capture_midi_output=True) as h:
        h.edit("tempo.set", {"bpm": 120})
        track = h.edit("track.add", {"kind": "audio", "name": "Native MIDI output proof"})["trackId"]
        clip = add_clip(h, track, (0, 1, 2, 3, 4), channel=2)
        long, short, cc, program = slots(h, track, [keys[0], {**keys[1], "channel": 5},
            {"name": "控制", "kind": "cc", "number": 74, "value": 88},
            {"name": "换音色", "kind": "program", "number": 7, "channel": 4}])
        for beat, row in ((1, short), (2, cc), (3, program)):
            mark(h, clip, beat, row["id"])
        (h.workspace / ".runtime/test-midi-output").write_text(track, encoding="utf-8")
        wait_until(lambda: h.metrics().get("midiOutputTrack") == track, "MIDI output fixture connected")

        def sequence():
            return h.metrics().get("midiOutput", [])

        def triples(events):
            return [(event["status"], event["number"], event["value"]) for event in events]

        def play_from(beat, until):
            h.edit("transport.seek", {"beat": beat})
            start = h.metrics()["frames"]
            h.edit("transport.play")
            wait_until(lambda: h.read()["positionBeats"] >= until, f"Played through beat {until}")
            h.edit("transport.stop")
            wait_until(lambda: h.metrics()["frames"] > start + 480, "MIDI output was sampled")
            return [event for event in sequence() if event["frame"] >= start]

        events = play_from(0, 3.4)
        data = triples(events)
        expected = [(0x91, 1, 93), (0x81, 1, 0), (0x94, 2, 97), (0x84, 2, 0),
                    (0xB1, 74, 88), (0xC3, 7, 0)]
        present = [e for e in data if e in expected]
        check(present == expected and all(e["size"] <= 3 for e in events),
              "Real MIDI output receives key edges, CC and program on the requested channels", data)
        events = play_from(1.25, 1.65)
        data = triples(events)
        check(expected[2] in data and expected[3] in data and (0x91, 60, 100) in data
              and data.index(expected[3]) < data.index((0x91, 60, 100)),
              "Starting mid-note chases the last switch before reconstructing the held note", data)
        events = play_from(2.25, 2.65)
        data = triples(events)
        check(expected[4] in data and data.index(expected[4]) < data.index((0x91, 60, 100)),
              "Starting mid-clip chases the active CC selection", data)
        events = play_from(3.25, 3.65)
        data = triples(events)
        check(expected[5] in data and data.index(expected[5]) < data.index((0x91, 60, 100)),
              "Starting mid-clip chases the active program selection", data)

    with native_host(args.exe, inputs=True, midi_script=SCRIPT) as h:
        track = instrument(h)
        clip = clip_on(h, track, 3.5, 7, [(60, .55, .65), (62, 1.7, .6), (65, 2.5, .9), (67, 4.7, .85)])
        _, accent = slots(h, track, [{"name": "普通", "kind": "cc", "number": 74, "value": 45},
                                     {"name": "强调", "kind": "cc", "number": 74, "value": 90}])
        before = mark(h, clip, 3, accent["id"])
        h.edit("transport.punch", PUNCH)
        h.edit("transport.record")
        wait_until(lambda: not h.read()["recording"] and not h.read()["playing"], "Punched take reached the end of post-roll")
        takes = h.read("midi_takes.get", {"clipId": clip})
        check(len(takes["takes"]) == 2 and lane(h, clip) == before, "A real MIDI punch preserves the clip's shared lane")
        h.edit("midi_takes.choose", {"clipId": clip, "takeId": 1, "startBeat": 5.5, "endBeat": 7.5})
        check(lane(h, clip) == before, "Changing the active take leaves the named switch at the same position")

    report = {"ok": True, "checks": checks, "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    if args.report:
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False))


if __name__ == "__main__":
    main()
