"""Record distinct passes through the hosted MIDI device and verify native playback."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import xml.etree.ElementTree as ET

from test_routing import amplitude
from test_v3 import ROOT, native_host, stable, wait_until


LOOP_START, LOOP_END, LOOP_SECONDS = 3.5, 7, 1.4


def event(seconds, kind, number, value=0):
    return {"seconds": seconds, "kind": kind, "number": number, "value": value}


def note(pitch, start, end, velocity=96, off=19):
    return [event(start, "on", pitch, velocity), event(end, "off", pitch, off)]


TAKE_SCRIPT = [
    *note(69, .27, .55, 108), *note(64, .94, 1.15, 83), *note(71, 1.28, 1.53, 77),
    event(.26, "cc", 1, 42), event(.48, "cc", 1, 0),
    *note(72, 1.72, 1.96, 92), *note(76, 2.32, 2.61, 101), event(3.11, "on", 67, 99),
]
OVERDUB_SCRIPT = [*note(69, .29, .50), *note(76, 2.34, 2.58)]


def setup(host, mode):
    host.edit("tempo.set", {"bpm": 150})
    host.edit("timesig.set", {"numerator": 7, "denominator": 8})
    host.edit("track.gain", {"trackId": "master", "db": 0})
    track = host.edit("track.add", {"kind": "instrument", "name": "MIDI 循环"})["trackId"]
    host.edit("track.gain", {"trackId": track, "db": 0})
    host.edit("track.arm", {"trackId": track, "enabled": True})
    host.edit("transport.loop", {"startBeat": LOOP_START, "endBeat": LOOP_END, "enabled": True})
    host.edit("transport.midi_cycle", {"mode": mode})
    return track


def record_until(host, seconds):
    host.edit("transport.record")

    def finished():
        metrics = host.metrics()
        origin = metrics.get("midiOrigin", -1)
        return origin >= 0 and metrics["frames"] >= origin + round(seconds * 48000)

    wait_until(finished, "Scripted MIDI recording did not reach the expected audio frame", timeout=15)


def pitches(notes):
    return {n["pitch"] for n in notes}


def at_pitch(samples, rate, pitch, seconds):
    return amplitude(samples, rate, 440 * 2 ** ((pitch - 69) / 12), seconds, .10)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(condition, message, details=None):
        if not condition:
            raise AssertionError((message, details) if details is not None else message)
        checks.append(message)

    def reject(host, method, params, message):
        before = host.read()
        reply = host.client.request(method, params, expected_revision=before["revision"])
        after = host.read()
        assert not reply["ok"] and message in reply["error"], reply
        assert (before["revision"], before["undo"], before["redo"]) == (after["revision"], after["undo"], after["redo"])

    with native_host(args.exe, inputs=True, midi_script=TAKE_SCRIPT) as host:
        track = setup(host, "takes")
        record_until(host, 3.36)
        reject(host, "transport.midi_cycle", {"mode": "overdub"}, "Stop recording")
        host.edit("transport.stop")
        clip, = host.track(track)["clips"]
        clip_id = clip["id"]
        params = {"clipId": clip_id}
        read_stack = lambda: host.read("midi_takes.get", params)
        stack = read_stack()
        takes = stack["takes"]
        check(clip["startBeat"] == LOOP_START and clip["lengthBeats"] == LOOP_END - LOOP_START,
              "MIDI-only 7/8 cycle records at 150 BPM in a nonzero 1.4-second range")
        check([t["lap"] for t in takes] == [1, 2, 3] and [t["complete"] for t in takes] == [True, True, False],
              "Two complete passes and the partial pass are kept independently")
        check([pitches(t["notes"]) for t in takes] == [{69, 64, 71}, {71, 72, 76}, {67}],
              "Distinct captured pitches and a held note survive the cycle seam", takes)
        check(pitches(clip["notes"]) == {71, 72, 76} and stack["sections"][0]["takeId"] == 2,
              "The most recent full pass supplies the initial comp")
        edge = next(n for n in takes[0]["notes"] if n["pitch"] == 71)
        next_edge = next(n for n in takes[1]["notes"] if n["pitch"] == 71)
        held = takes[2]["notes"][0]
        check(abs(edge["startBeat"] + edge["lengthBeats"] - 3.5) < 1e-7 and abs(next_edge["startBeat"]) < 1e-7
              and abs(held["startBeat"] + held["lengthBeats"] - (takes[2]["endBeat"] - LOOP_START)) < 1e-7,
              "Notes split at loop boundaries and close cleanly on stop")
        host.edit("edit.undo")
        check(host.track(track)["clips"] == [], "Undo removes the complete recording and its comp")
        host.edit("edit.redo")
        check(stable(read_stack()) == stable(stack), "Redo restores all sources and the comp")
        reject(host, "midi_takes.choose", {**params, "takeId": 3, "startBeat": LOOP_START, "endBeat": LOOP_END}, "endBeat")
        host.edit("transport.seek", {"beat": 9})
        before = host.read()
        host.edit("midi_takes.audition", {**params, "takeId": 1})
        wait_until(lambda: host.read()["midiTakePreview"] == {**params, "takeId": 1} and host.metrics().get("peak", 0) > .005,
                   "MIDI take preview did not play through the native instrument")
        check(host.read()["revision"] == before["revision"] and stable(read_stack()) == stable(stack),
              "Audition plays through the instrument with no edit or take selection change")
        host.edit("transport.stop")
        after = host.read()
        check(not after["playing"] and after["midiTakePreview"] is None and after["loop"] == before["loop"]
              and after["positionBeats"] == before["positionBeats"] and after["undo"] == before["undo"]
              and after["revision"] == before["revision"], "Stopping audition restores cursor, loop and history")

        cut = LOOP_START + 1.8
        host.edit("midi_takes.choose", {**params, "takeId": 1, "startBeat": LOOP_START, "endBeat": cut})
        comp = read_stack()
        check([s["takeId"] for s in comp["sections"]] == [1, 2] and abs(comp["sections"][1]["startBeat"] - cut) < 1e-8,
              "A selected interval composes with the neighboring take")
        check(pitches(host.track(track)["clips"][0]["notes"]) == {69, 76}, "The resulting clip contains only the chosen phrases")
        _, (sr, (left, _)) = host.render(8)
        target = [at_pitch(left, sr, pitch, at) for pitch, at in ((69, 1.75), (76, 2.40))]
        other = [at_pitch(left, sr, pitch, at) for pitch, at in ((72, 1.75), (64, 2.40))]
        check(min(target) > .01 and max(other) < min(target) * .35,
              "The exported waveform contains the chosen performances", (target, other))
        metrics["comp_tone_amplitudes"] = target
        host.edit("edit.undo")
        check(stable(read_stack()) == stable(stack), "Undo restores the original take selection")
        host.edit("edit.redo")
        check(stable(read_stack()) == stable(comp), "Redo restores the edit without changing the source lanes")
        host.edit("midi_takes.rename", {**params, "takeId": 1, "name": "主奏 A"})
        host.edit("midi_takes.choose", {**params, "takeId": 3})
        check(pitches(host.track(track)["clips"][0]["notes"]) == {67, 76}, "Choosing the partial pass preserves the uncovered tail")
        host.edit("edit.undo")
        split = host.edit("clip.split", {**params, "beat": cut})
        check(all(c.get("midiTakeStack") and len(c["midiTakeStack"]["takes"]) == 3 for c in host.track(track)["clips"]),
              "Splitting preserves source takes on both clips")
        right = split["clipIds"][1]
        right_clip = next(c for c in host.track(track)["clips"] if c["id"] == right)
        host.edit("midi.set_notes", {"clipId": right, "notes": right_clip["notes"]})
        check(next(c for c in host.track(track)["clips"] if c["id"] == right)["offsetBeats"] == right_clip["offsetBeats"],
              "Editing comp notes after a trim preserves the takes' alignment")
        host.edit("edit.undo")
        host.edit("edit.undo")

        project = Path(host.edit("project.save")["path"])
        edit = ET.parse(project / "session.tracktionedit")
        state = next(c for c in edit.iter("MIDICLIP") if c.attrib.get("id") == clip_id)
        source, _, _, composite = state.find("TAKES").findall("SEQUENCE")
        check(len(source.findall("CONTROL")) >= 2 and len(composite.findall("CONTROL")) >= 2,
              "Captured controller events are stored in the source and copied into the comp")
        saved = read_stack()
        host.edit("project.open", {"path": str(project / "project.aimusic")})
        check(stable(read_stack()) == stable(saved) and host.read()["midiCycleMode"] == "takes",
              "Reopening preserves the mode, renamed sources, coverage and chosen ranges")

    with native_host(args.exe, inputs=True, midi_script=OVERDUB_SCRIPT) as host:
        track = setup(host, "overdub")
        original = host.edit("midi.add", {"trackId": track, "startBeat": LOOP_START, "lengthBeats": LOOP_END - LOOP_START,
            "notes": [{"pitch": 60, "startBeat": 1.64, "lengthBeats": .2, "velocity": 80}]})["clipId"]
        record_until(host, 2.75)
        during = host.metrics()
        origin = during["midiOrigin"]
        replay = [p for p in during["pulses"] if abs((p["frame"] - origin) / 48000 - (LOOP_SECONDS + .29)) < .05]
        check(bool(replay) and replay[0]["peak"] > .005 and host.read()["recording"],
              "An earlier pass is heard on the second lap before stopping", during)
        metrics["live_replay_onset_seconds"] = (replay[0]["frame"] - origin) / 48000
        host.edit("transport.record")
        clip, = host.track(track)["clips"]
        check(clip["id"] == original and not clip.get("midiTakeStack") and pitches(clip["notes"]) == {60, 69, 76},
              "Overdub layers both passes into the existing aligned editable clip")
        host.edit("edit.undo")
        check(pitches(host.track(track)["clips"][0]["notes"]) == {60}, "A single undo removes the overdub and preserves the backing notes")
        host.edit("edit.redo")
        check(pitches(host.track(track)["clips"][0]["notes"]) == {60, 69, 76}, "Redo restores the complete overdub")

    # A changing tempo uses one map on every lap. A mixed recording also
    # has to retain the audio engine's two-second minimum and shared undo.
    script = [*note(69, .32, .51), *note(72, 2.68, 2.86)]
    with native_host(args.exe, inputs=True, midi_script=script) as host:
        track = setup(host, "takes")
        audio = host.edit("track.add", {"kind": "audio", "name": "Mic"})["trackId"]
        host.edit("track.arm", {"trackId": audio, "enabled": True})
        reject(host, "transport.record", {}, "at least 2 seconds")
        host.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 150},
            {"beat": LOOP_START, "bpm": 128, "transition": "linear"}, {"beat": 9.5, "bpm": 180}]})
        host.edit("transport.loop", {"enabled": True, "startBeat": LOOP_START, "endBeat": 9.5})
        record_until(host, 3.05)
        host.edit("transport.stop")
        midi, = host.track(track)["clips"]
        wave, = host.track(audio)["clips"]
        takes = host.read("midi_takes.get", {"clipId": midi["id"]})["takes"]
        check([pitches(t["notes"]) for t in takes] == [{69}, {72}] and len(wave["takeStack"]["takes"]) == 2,
              "Audio and MIDI capture both passes across a tempo ramp", (takes, wave.get("takeStack")))
        check(abs(takes[0]["notes"][0]["startBeat"] - takes[1]["notes"][0]["startBeat"]) < .12,
              "Each MIDI lap follows the same beat map through the tempo ramp")
        host.edit("edit.undo")
        check(not host.track(track)["clips"] and not host.track(audio)["clips"], "One undo restores both armed tracks")

    report = {"ok": True, "checks": checks, "measurements": metrics,
              "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/midi-cycle-regression.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
