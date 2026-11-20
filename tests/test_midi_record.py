"""Record through the bridge paths used by the desktop record button and chord UI."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from realtime_lock import realtime_suite
from test_v3 import ROOT, native_host, stable, wait_until


SCRIPT = [
    {"seconds": 0.20, "kind": "on", "number": 72, "value": 109},
    {"seconds": 0.45, "kind": "off", "number": 72, "value": 0},
]
SOURCES = ("virtual", "trigger", "trigger_processor", "audition", "audition_processor")
STATES = ("scratch", "blank", "arrangement", "reopened")


def instrument(host):
    return host.edit("track.add", {"name": "Record target", "kind": "instrument"})["trackId"]


def arrange(host, state):
    if state == "scratch":
        host.edit("project.close", {"unsaved": "discard"})
        assert host.read()["project"]["scratch"]
    else:
        host.edit("project.create", {"name": state, "template": "arrangement" if state == "arrangement" else "blank",
                                     "unsaved": "discard"})
        assert not host.read()["project"]["scratch"]
        assert len(host.read()["tracks"]) == (4 if state == "arrangement" else 0)
    track = instrument(host)
    if state == "reopened":
        host.edit("project.save")
        host.edit("project.open", {"path": host.read()["projectPath"]})
    return track


def record(exe, state, source):
    events = SCRIPT if source == "virtual" else []
    with native_host(exe, inputs=True, test_midi=True,
                     midi_script={"clock": "recording", "events": events}, audio_config={"loopback": True}) as host:
        track = arrange(host, state)
        args = {"trackId": track}
        assert host.track(track)["input"] == "all_midi_in", host.track(track)
        if source.endswith("_processor"):
            host.edit("chordpads.set", {**args, "enabled": True, "strumMs": 0})
        host.edit("track.arm", {**args, "enabled": True})
        before = stable(host.track(track)["clips"])
        host.edit("transport.record")
        assert host.read()["recording"]
        if source == "virtual":
            pitches, velocity, onset, release = [72], 109, 0.20, 0.45
            onset_end, release_end = onset, release
        else:
            audition = source.startswith("audition")
            method = "chordpads.audition" if audition else "chordpads.trigger"
            selection = {"voice": "KeyQ"} if audition else {"pad": 0}
            onset = wait_position(host, 0.17)
            velocity = 101
            fields = {"pitches": [57, 60, 64]} if audition else {}
            answer = host.read(method, {**args, **selection, **fields, "on": True, "velocity": velocity})
            pitches = answer["pitches" if audition else "notes"]
            assert sorted(pitches) == ([57, 60, 64] if audition else [48, 60, 64, 67]), answer
            onset_end = host.read()["positionSeconds"]
            release = wait_position(host, onset + 0.22)
            host.read(method, {**args, **selection, "on": False})
            release_end = host.read()["positionSeconds"]
        wait_position(host, release + 0.14)
        host.edit("transport.stop")
        clips = host.track(track)["clips"]
        assert len(clips) == 1, clips
        clip = clips[0]
        notes = sorted(clip["notes"], key=lambda n: n["pitch"])
        assert [n["pitch"] for n in notes] == sorted(pitches), notes
        assert all(n["velocity"] == velocity for n in notes), notes
        # The hosted device renders 480 frames at 48 kHz (10 ms per block).
        # Live bridge actions occur between two independent playhead reads.
        # Measure distance to that interval, then allow four blocks for onset
        # and six for duration, including the note-off dispatch.
        on_error, length_error = 0.0, 0.0
        bpm = host.read()["bpm"]
        for note in notes:
            start = (clip["startBeat"] + note["startBeat"]) * 60 / bpm
            duration = note["lengthBeats"] * 60 / bpm
            on_error = max(on_error, onset - start, start - onset_end)
            length_error = max(length_error, release - onset_end - duration, duration - (release_end - onset))
            assert on_error <= 0.040 and length_error <= 0.060, (on_error, length_error, note)
        host.edit("edit.undo")
        assert stable(host.track(track)["clips"]) == before
        host.edit("edit.redo")
        assert stable(host.track(track)["clips"]) == stable(clips)
        return {"notes": len(notes), "onsetErrorSeconds": on_error, "lengthErrorSeconds": length_error}


def wait_position(host, at):
    position = 0.0

    def advanced():
        nonlocal position
        position = host.read()["positionSeconds"]
        return position >= at

    wait_until(advanced, f"Recording did not reach {at:.3f}s")
    return position


def disconnected(exe):
    with native_host(exe, inputs=True, midi_script=[]) as host:
        track = instrument(host)
        args = {"trackId": track}
        host.edit("track.input", {**args, "inputId": None})
        host.edit("track.arm", {**args, "enabled": True})
        before = host.read()
        response = host.client.request("transport.record", {}, expected_revision=before["revision"])
        after = host.read()
        assert response["ok"] is False and response["errorCode"] == "no_midi_input", response
        assert not after["recording"] and after["revision"] == before["revision"]
        assert host.track(track)["input"] is None


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", help="One STATE/SOURCE case")
    args = parser.parse_args()
    report = {}
    for state in STATES:
        for source in SOURCES:
            key = f"{state}/{source}"
            if args.only and key != args.only:
                continue
            print("START", key, flush=True)
            report[key] = record(args.exe, state, source)
    if not args.only:
        disconnected(args.exe)
        report["disconnected"] = "passed"
    assert report
    path = ROOT / ".runtime/midi-record.json"
    path.write_text(json.dumps(report, indent=2), encoding="utf8")
    print(f"{len(report)} passed")


if __name__ == "__main__":
    main()
