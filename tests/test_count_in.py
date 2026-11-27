"""Record with the hosted device and scripted MIDI across count-in boundaries."""
from __future__ import annotations

import argparse
import time
from pathlib import Path

from realtime_lock import realtime_suite
from test_midi_cycle import note
from test_pdc import capture_blocks, metrics
from test_v3 import ROOT, native_host, wait_until


def arm(host, kind):
    track = host.edit("track.add", {"kind": kind, "name": "Count-in " + kind})["trackId"]
    host.edit("track.arm", {"trackId": track, "enabled": True})
    return track


def configure(host, bars, start, numerator, changing_tempo):
    host.edit("tempo.set", {"bpm": 180})
    if changing_tempo:
        host.edit("tempo.set", {"beat": 4, "bpm": 90})
    if numerator != 4:
        host.edit("timesig.set", {"numerator": numerator, "denominator": 4})
    host.edit("transport.seek", {"beat": start})
    assert host.edit("transport.count_in", {"bars": bars}) == {
        "bars": bars, "active": False, "currentBeat": 0, "remainingBeats": 0}


def record(exe, bars, start, numerator=4, changing_tempo=False):
    events = [*note(65, -.75, -.50), *note(67, -.24, .06), *note(72, .21, .39)]
    script = {"clock": "playing", "startBeat": start, "events": events}
    with native_host(exe, inputs=True, test_midi=True, midi_script=script, audio_config={}) as host:
        track = arm(host, "instrument")
        audio = arm(host, "audio")
        silence = next(item["id"] for item in host.read()["inputs"] if item["name"] == "Test silence")
        host.edit("track.input", {"trackId": audio, "inputId": silence})
        configure(host, bars, start, numerator, changing_tempo)
        start_seconds = host.read()["positionSeconds"]
        assert not host.read()["metronome"]
        first_frame = metrics(host)["frames"]
        started = time.monotonic()
        host.edit("transport.record")
        snapshot = host.read()
        assert snapshot["recording"], snapshot["countIn"]
        status = snapshot["countIn"]
        assert status["bars"] == bars, status
        if bars:
            expected_beats = bars * numerator
            if status["active"]:
                remaining = status["remainingBeats"]
                assert 1 <= remaining <= expected_beats, status
                assert status["currentBeat"] == (expected_beats - remaining) % numerator + 1, status
                if start == 0:
                    assert snapshot["positionSeconds"] == 0
                assert not host.track(track)["clips"] and not host.track(audio)["clips"]
            else:
                assert snapshot["positionSeconds"] >= start_seconds and not status["remainingBeats"], status
            wait_until(lambda: not host.read()["countIn"]["active"], "Count-in did not reach the original start")
            expected_duration = expected_beats * 60 / 180 if not changing_tempo else 4.0
            assert time.monotonic() - started >= expected_duration - .15
            wait_until(lambda: metrics(host)["capturedFrames"] > first_frame + 24000, "Output capture stalled")
            before_midi = [block for block in capture_blocks(host, first_frame)
                           if block[3] and block[1] / 48000 < start_seconds - .80]
            peak = max((max(abs(sample) for sample in block[4:]) for block in before_midi), default=0)
            assert peak > .0001, ("Count-in click was silent before the first MIDI input", peak, len(before_midi))
            # A request can be serviced after the first click. Verify the start
            # on the hosted audio clock, with room for one 480-sample block.
            actual_start = before_midi[0][1] / 48000
            expected_start = start_seconds - expected_duration
            assert abs(actual_start - expected_start) <= .0101, (actual_start, expected_start, snapshot["countIn"])
        else:
            assert not status["active"] and status["remainingBeats"] == status["currentBeat"] == 0, status
        wait_until(lambda: host.read()["positionSeconds"] >= start_seconds + .58, "Record pass did not advance")
        host.edit("transport.stop")
        duration = host.read()["positionSeconds"] - start_seconds
        midi_clip, = host.track(track)["clips"]
        audio_clip, = host.track(audio)["clips"]
        assert abs(midi_clip["startBeat"] - start) < 1e-5, midi_clip
        assert abs(audio_clip["startBeat"] - start) < .04, audio_clip
        assert [row["pitch"] for row in midi_clip["notes"]] == [72], midi_clip
        assert abs(audio_clip["lengthSeconds"] - duration) < .04, (duration, audio_clip)
        midi_duration = midi_clip["lengthBeats"] * 60 / (90 if changing_tempo else 180)
        assert abs(midi_duration - duration) < .04, (duration, midi_clip)


def cancel_and_persist(exe):
    with native_host(exe, inputs=True, test_midi=True, midi_script=[]) as host:
        track = arm(host, "instrument")
        audio = arm(host, "audio")
        assert host.read()["countIn"]["bars"] == 0
        configure(host, 4, 3, 4, False)
        assert host.edit("edit.undo") == 1 and host.read()["countIn"]["bars"] == 0
        assert host.edit("edit.redo") == 1 and host.read()["countIn"]["bars"] == 4
        before = host.read("edit.history")
        host.edit("transport.record")
        assert host.read()["countIn"]["active"]
        host.edit("transport.stop")
        stopped = host.read()
        assert not (stopped["playing"] or stopped["recording"] or stopped["countIn"]["active"])
        assert abs(stopped["positionBeats"] - 3) < 1e-5
        assert not host.track(track)["clips"] and not host.track(audio)["clips"]
        assert host.read("edit.history") == before
        rejected = host.client.request("transport.count_in", {"bars": 3}, expected_revision=stopped["revision"])
        assert not rejected["ok"], rejected
        host.edit("project.save")
        host.edit("project.open", {"path": host.read()["projectPath"]})
        assert host.read()["countIn"]["bars"] == 4


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    record(args.exe, 1, 0)
    record(args.exe, 2, 8, changing_tempo=True)
    record(args.exe, 1, 6, numerator=3)
    record(args.exe, 0, 0)
    cancel_and_persist(args.exe)
    print("Count-in passed (1 bar at zero, 2 bars with tempo change, 3/4, zero bars, cancellation and persistence)")


if __name__ == "__main__":
    main()
