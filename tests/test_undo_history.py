"""Bridge history for grouped edits, recording and temporary render actions."""
from __future__ import annotations

import argparse
import time
from pathlib import Path

from realtime_lock import realtime_suite
from test_fader_live import live, target
from test_midi_record import SCRIPT, wait_position
from test_v3 import ROOT, native_host


def history(host):
    return host.read("edit.history")


def labels(rows):
    assert [row["index"] for row in rows] == list(range(len(rows)))
    return [row["label"] for row in rows]


def history_edits(host):
    assert history(host) == {"undo": [], "redo": [], "limit": 100}
    start = int(time.time() * 1000)
    track = host.edit("track.add", {"name": "Original", "kind": "instrument"})["trackId"]
    clip = host.edit("midi.add", {"trackId": track, "startBeat": 0, "lengthBeats": 2,
        "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": 1, "velocity": 90}]})["clipId"]
    host.edit("clip.move", {"clipId": clip, "startBeat": 4})
    host.edit("clip.rename", {"clipId": clip, "name": "Moved"})
    host.edit("track.rename", {"trackId": track, "name": "Renamed"})
    revision = host.read()["revision"]
    before = history(host)
    expected = ["track.rename", "clip.rename", "clip.move", "midi.add", "track.add"]
    assert labels(before["undo"]) == expected, before
    assert all(start <= row["at"] <= time.time() * 1000 + 1 for row in before["undo"]), before
    assert host.read()["revision"] == revision

    assert host.edit("edit.undo", {"steps": 3}) == 3
    track_state = host.track(track)
    assert track_state["name"] == "Original" and track_state["clips"][0]["startBeat"] == 0
    after = history(host)
    assert labels(after["redo"]) == list(reversed(expected[:3])) and after["limit"] == 100
    assert [row["at"] for row in after["redo"]] == [row["at"] for row in reversed(before["undo"][:3])]
    assert host.edit("edit.redo", {"steps": 2}) == 2
    assert host.track(track)["clips"][0]["name"] == "Moved"
    assert host.track(track)["clips"][0]["startBeat"] == 4

    branch = history(host)
    for method in ("edit.undo", "edit.redo"):
        for invalid in (0, -1, 101, 1.5, "3", None, True):
            response = host.client.request(method, {"steps": invalid}, expected_revision=host.read()["revision"])
            assert not response["ok"] and "steps" in response["error"], response
    assert history(host) == branch
    host.edit("harmony.audition", {"trackId": track, "pitches": [48, 64, 67]})
    host.edit("harmony.audition", {"trackId": track, "stop": True})
    assert history(host) == branch, "Audition added an entry or erased redo"
    assert host.render(8)[0]["ok"]
    assert history(host) == branch, "Rendering added an entry or erased redo"
    host.edit("track.rename", {"trackId": track, "name": "New branch"})
    assert history(host)["redo"] == []
    assert host.edit("edit.redo", {"steps": 100}) == 0
    return track


def record_and_drag(host, track):
    revision = host.read()["revision"]
    before = history(host)["undo"]
    live(host, "history-fader", "begin", target(track), revision=revision)
    live(host, "history-fader", "update", value=-7, revision=revision)
    live(host, "history-fader", "update", value=-5, revision=revision)
    assert history(host)["undo"] == before
    live(host, "history-fader", "end", value=-5, revision=revision)
    after = history(host)["undo"]
    assert labels(after) == ["track.gain", *labels(before)], after

    host.edit("transport.seek", {"beat": 0})
    host.edit("track.arm", {"trackId": track, "enabled": True})
    before = history(host)["undo"]
    host.edit("transport.record")
    assert history(host)["undo"] == before
    wait_position(host, .65)
    host.edit("transport.stop")
    after = history(host)["undo"]
    assert labels(after) == ["Record", *labels(before)], after
    assert len(host.track(track)["clips"]) == 2
    assert host.edit("edit.undo") == 1 and len(host.track(track)["clips"]) == 1
    assert host.edit("edit.redo") == 1 and len(host.track(track)["clips"]) == 2


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    with native_host(args.exe, inputs=True, test_midi=True,
                     midi_script={"clock": "recording", "events": SCRIPT}) as host:
        record_and_drag(host, history_edits(host))
    print("Undo history passed")


if __name__ == "__main__":
    main()
