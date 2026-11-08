"""Recover real hosted MIDI inputs without recording and verify saved clips."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET

from test_midi_cycle import at_pitch, event, note, pitches
from test_midi_punch import clip_on, span
from test_v3 import ROOT, native_host, stable, wait_until


STOPPED = [*note(69, .1, .4, 103), event(.20, "cc", 64, 127), event(.45, "cc", 64, 0),
           *[dict(m, channel=2) for m in note(76, .55, .72, 87)], *note(72, .76, 1.12, 92)]
PLAYBACK = [*note(69, .30, .49, 103), event(.39, "cc", 1, 38), event(.54, "cc", 1, 0),
            *note(76, .61, .83, 91)]
CYCLE = [*note(67, .25, .45, 97), *note(71, .88, 1.13, 87),
         *note(76, 1.24, 1.51, 110), *note(81, 1.70, 1.90, 92)]


def lead(host, name="Recall 乐器", *, arm=True):
    track = host.edit("track.add", {"kind": "instrument", "name": name})["trackId"]
    host.edit("track.gain", {"trackId": track, "db": 0})
    if arm:
        host.edit("track.arm", {"trackId": track, "enabled": True})
    return track


def trigger(host, token):
    previous = host.metrics().get("midiOrigin", -1)
    (host.workspace / ".runtime/test-midi-trigger.txt").write_text(token, encoding="utf-8")
    return wait_until(lambda: (m if (m := host.metrics()).get("midiOrigin", -1) > previous else None),
                      "Manual MIDI driver did not start")["midiOrigin"]


def await_input(host, seconds, origin=None):
    def ready():
        m = host.metrics()
        first = m.get("midiOrigin", -1)
        return first >= 0 and (origin is None or first == origin) and m["frames"] - first >= seconds * 48000
    wait_until(ready, "MIDI input script did not finish")


def preview(host, track, **params):
    return host.read("midi.recall_preview", {"trackId": track, **params})


def apply(host, plan):
    return host.client.call("midi.recall_apply", {"previewId": plan["previewId"]},
                            expected_revision=plan["revision"])["result"]["clipIds"]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks = []

    def check(condition, description, details=None):
        if not condition:
            raise AssertionError((description, details) if details is not None else description)
        checks.append(description)

    def project_state(host):
        s = host.read()
        return stable({k: s[k] for k in ("tracks", "revision", "canUndo", "canRedo")})

    with native_host(args.exe, inputs=True, midi_script={"clock": "manual", "events": STOPPED}) as host:
        host.edit("tempo.set", {"bpm": 120})
        host.edit("track.gain", {"trackId": "master", "db": 0})
        track = lead(host)
        other = lead(host, "Unarmed", arm=False)
        device = wait_until(lambda: next((i["inputId"] for i in host.metrics().get("routes", [])
                                         if i["trackId"] == track and i["live"]), None),
                            "MIDI input was not routed to the armed track")
        host.edit("track.input", {"trackId": other, "inputId": device})
        original = clip_on(host, track, 5.45, 2.0, [(57, .0, .1)])
        host.edit("transport.seek", {"beat": 5.5})
        empty = preview(host, track)
        check(empty["performances"] == [] and "previewId" not in empty, "An empty input history offers no write")
        origin = trigger(host, "stopped")
        await_input(host, 1.19, origin)
        state = project_state(host)
        p = preview(host, track)
        check(p["mode"] == "cursor" and p["performances"][0]["noteCount"] == 3 and project_state(host) == state,
              "Stopped live input is previewed without changing the project", p)
        check(not preview(host, other)["performances"], "A shared device does not send history to an unmonitored track")
        first, second = p["clips"]
        notes = first["passes"][0]["notes"]
        check(first["channel"] == 1 and second["channel"] == 2 and first["overlapClipIds"] == [original],
              "Original channels and existing overlaps are reported", p)
        check(first["startBeat"] == 5.5 and abs(second["startBeat"] - 6.4) < .002
              and abs(notes[0]["length"] - .60) < .002 and notes[0]["velocity"] == 103,
              "Cursor placement keeps device timing, note lengths and velocity", p)
        moved = preview(host, track, performanceId=p["selectedId"], anchorBeat=12)
        check(moved["clips"][0]["startBeat"] == 12 and project_state(host) == state,
              "AI may review a different stopped anchor without moving the transport")
        saved_original = host.track(track)["clips"][0]
        request = {"previewId": p["previewId"]}
        reply = host.client.request("midi.recall_apply", request, expected_revision=p["revision"], request_id="same-recall")
        repeat = host.client.request("midi.recall_apply", request, expected_revision=p["revision"], request_id="same-recall")
        check(reply["ok"] and repeat == reply, "Retrying the same apply request returns the same two clips", reply)
        created = reply["result"]["clipIds"]
        clips = host.track(track)["clips"]
        check(len(clips) == 3 and stable(clips[0]) == stable(saved_original),
              "Applying inserts the reviewed clips and preserves existing material")
        reject = host.client.request("midi.recall_apply", {"previewId": moved["previewId"]}, expected_revision=reply["revision"])
        check(not reject["ok"] and "preview expired" in reject["error"] and len(host.track(track)["clips"]) == 3,
              "A stale reviewed placement is rejected even with the new revision", reject)
        host.edit("edit.undo")
        check([c["id"] for c in host.track(track)["clips"]] == [original], "One undo removes both recovered channels")
        host.edit("edit.redo")
        check(stable(host.track(track)["clips"]) == stable(clips), "Redo restores the exact MIDI notes")
        result, (rate, samples) = host.render(9)
        check(at_pitch(samples[0], rate, 69, 2.81) > .004 and at_pitch(samples[0], rate, 76, 3.23) > .004,
              "Recovered notes play through the native instrument at the expected pitches")
        folder = Path(host.edit("project.save")["path"])
        document = ET.parse(folder / "session.tracktionedit")
        recovered = next(c for c in document.iter("MIDICLIP") if c.get("id") == created[0])
        check(len(recovered.findall("SEQUENCE/CONTROL")) == 2, "Both sustain messages persist in the native project")
        host.edit("project.open", {"path": str(folder / "project.aimusic")})
        check(stable(host.track(track)["clips"]) == stable(clips) and not preview(host, track)["performances"],
              "Reopening keeps applied clips and starts a fresh input history")

        host.edit("track.arm", {"trackId": other, "enabled": True})
        origin = trigger(host, "shared")
        await_input(host, .88, origin)
        held = preview(host, track)
        check(held.get("closedNotes") and preview(host, other).get("previewId"),
              "Shared monitored inputs retain independent track histories and close currently held notes", held)
        await_input(host, 1.19, origin)
        completed = preview(host, track)
        check(not completed.get("closedNotes") and completed["selectedId"] == held["selectedId"],
              "Releasing the key updates new previews of the same phrase", completed)
        ids = apply(host, held)
        written = next(c for c in host.track(track)["clips"] if c["id"] == ids[0])
        held_note = next(n for n in held["clips"][0]["passes"][0]["notes"] if n["pitch"] == 72)
        saved_note = next(n for n in written["notes"] if n["pitch"] == 72)
        check(abs(held_note["length"] - saved_note["lengthBeats"]) < 1e-6,
              "New input does not silently change a reviewed preview")

        host.edit("project.new")
        track = lead(host)
        host.edit("transport.record")
        origin = trigger(host, "formal")
        await_input(host, 1.19, origin)
        host.edit("transport.stop")
        check(any(c["notes"] for c in host.track(track)["clips"]) and not preview(host, track)["performances"],
              "Formal recording writes its notes once and leaves no duplicate input recall")

    with native_host(args.exe, inputs=True, midi_script={"clock": "playing", "startBeat": 5.5, "events": PLAYBACK}) as host:
        track = lead(host)
        host.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 120, "transition": "linear"}, {"beat": 12, "bpm": 180}]})
        start = host.read("tempo.convert", {"beats": [5.5]})[0]["seconds"]
        expected = host.read("tempo.convert", {"seconds": [start + .30, start + .61]})
        host.edit("transport.seek", {"beat": 5.5})
        host.edit("transport.play")
        await_input(host, .91)
        host.edit("transport.stop")
        host.edit("transport.seek", {"beat": 2})
        p = preview(host, track)
        times = p["clips"][0]["passes"][0]["notes"]
        check(p["mode"] == "timeline" and [n["pitch"] for n in times] == [69, 76]
              and all(abs(n["beat"] - t["beat"]) < .08 for n, t in zip(times, expected)),
              "Playback capture follows performed positions through the tempo ramp after a seek", (times, expected))
        check(p["clips"][0]["passes"][0]["controllerCount"] == 2, "Playback also captures live modulation")
        apply(host, p)

    with native_host(args.exe, inputs=True, midi_script={"clock": "playing", "startBeat": 4, "events": CYCLE}) as host:
        host.edit("tempo.set", {"bpm": 120})
        track = lead(host)
        host.edit("transport.loop", {"enabled": True, "startBeat": 4, "endBeat": 6})
        host.edit("transport.seek", {"beat": 4})
        host.edit("transport.play")
        await_input(host, 1.94)
        host.edit("transport.stop")
        p = preview(host, track)
        lane, = p["clips"]
        check(p["mode"] == "cycle" and abs(lane["startBeat"] - 4) < .002 and abs(lane["endBeat"] - 6) < .002,
              "Loop recall places both passes inside the performed loop bounds", p)
        check([pitches(t["notes"]) for t in lane["passes"]] == [{67, 71}, {71, 76, 81}],
              "A held note is closed at the end of one pass and continued at the next", p)
        clip_id, = apply(host, p)
        clip, = host.track(track)["clips"]
        check(span(clip) == (4, 6) and pitches(clip["notes"]) == {71, 76, 81},
              "The most recent lap is selected on the timeline", clip)
        stack = host.read("midi_takes.get", {"clipId": clip_id})
        check([pitches(t["notes"]) for t in stack["takes"]] == [{67, 71}, {71, 76, 81}],
              "Loop passes remain editable in the MIDI take panel")
        host.edit("midi_takes.choose", {"clipId": clip_id, "takeId": 1})
        check(67 in pitches(host.track(track)["clips"][0]["notes"]), "Choosing the earlier take changes playback")
        project = Path(host.edit("project.save")["path"]) / "project.aimusic"
        chosen = host.read("midi_takes.get", {"clipId": clip_id})
        host.edit("project.open", {"path": str(project)})
        check(stable(host.read("midi_takes.get", {"clipId": clip_id})) == stable(chosen),
              "The take stack and selected ranges survive reopening")

    report = {"ok": True, "checks": checks, "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/midi-recall-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"MIDI recall: {len(checks)} checks passed")


if __name__ == "__main__":
    main()
