"""Real-host sample index, preview, asset import and track-view checks."""
from __future__ import annotations

import argparse
from array import array
import json
import math
import os
from pathlib import Path
from tempfile import TemporaryDirectory
import time
import wave

from realtime_lock import realtime_suite
from test_project_hub import launch
from test_v3 import ROOT, wait_until


def audio(path, hz=440, seconds=0.36):
    path.parent.mkdir(parents=True, exist_ok=True)
    rate = 48000
    with wave.open(str(path), "wb") as output:
        output.setparams((1, 2, rate, 0, "NONE", ""))
        output.writeframes(array("h", (round(12000 * math.sin(2 * math.pi * hz * i / rate))
                                         for i in range(round(seconds * rate)))).tobytes())
    return path


def scan(host, **params):
    job = host.read("library.scan", params)
    assert job["kind"] == "library.scan"
    return completed(host, job["jobId"])


def completed(host, job, timeout=300):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        status = host.read("jobs.get", {"jobId": job})
        assert 0 <= status["progress"] <= 1, status
        if not status["running"]:
            assert status["progress"] == 1, status
            return status["result"]
        time.sleep(0.05)
    raise TimeoutError(f"Library scan {job} did not finish")


def contracts(exe, workspace, folders):
    kick = audio(folders / "Cloud Tapes/Kicks/Kick starter.wav")
    loop = audio(folders / "Cloud Tapes/Drum Loops/Beat 128_BPM C#min.wav")
    guitar = audio(folders / "Glass Rooms/Guitars/Phrase Loop 90bpm F# Major.wav")
    midi = folders / "Glass Rooms/Keys/Keys Am.mid"
    midi.parent.mkdir(parents=True)
    midi.write_bytes(bytes.fromhex("4d546864000000060000000101e04d54726b0000000d00903c648360803c0000ff2f00"))
    with launch(exe, workspace) as host:
        assert host.read("library.folders_get") == {"folders": []}
        assert host.read("library.folders_set", {"folders": [str(folders)]}) == {"folders": [str(folders)]}
        first = scan(host)
        assert first["ok"] and first["updated"] == first["total"] == 4, first
        results = host.read("library.search", {"kind": "loop", "bpmMin": 126, "bpmMax": 130, "key": "C#min"})
        assert results["total"] == 1, results
        row, = results["items"]
        assert row["filename"] == loop.name and row["pack"] == "Cloud Tapes" and row["category"] == "loop_drum", row
        assert row["key"] == "C#m" and row["bpm"] == 128 and row["folder"] == str(folders), row
        assert (row["sampleRate"], row["channels"], row["durationSeconds"]) == (48000, 1, 0.36), row
        assert host.read("library.search", {"key": "F# Major"})["items"][0]["path"] == str(guitar)
        assert host.read("library.search", {"kind": "midi", "key": "Am"})["items"][0]["path"] == str(midi)
        cats = {r["category"]: (r["count"], r["packs"]) for r in host.read("library.categories")["categories"]}
        assert cats["kick"] == (1, ["Cloud Tapes"]), cats
        by_pack = host.read("library.search", {"pack": "cLoUd tApEs", "limit": 1})
        assert by_pack["total"] == 2 and by_pack["items"][0]["pack"] == "Cloud Tapes", by_pack
        assert host.read("library.search", {"pack": "Cloud"}) == {"total": 0, "items": []}
        assert host.read("library.search", {"pack": "Glass Rooms", "kind": "midi"})["items"][0]["path"] == str(midi)
        assert host.read("library.search", {"limit": 1, "offset": 3, "sort": "pack"})["total"] == 4
        host.read("library.favorite", {"path": str(kick), "favorite": True})
        host.read("library.tag", {"path": str(kick), "tags": ["Warm", "tape", "warm"]})
        assert host.read("library.search", {"query": "warm tape", "favorites": True})["items"][0]["tags"] == ["Warm", "tape"]
        cached = scan(host)
        assert cached["ok"] and cached["cached"] == 4 and cached["updated"] == cached["removed"] == 0, cached
        audio(kick, seconds=0.42)
        guitar.unlink()
        changed = scan(host)
        assert changed["ok"] and changed["cached"] == 2 and changed["updated"] == changed["removed"] == 1, changed
        assert host.read("library.search", {"favorites": True})["items"][0]["durationSeconds"] == 0.42

        project = host.edit("project.create", {"name": "Sample drag", "template": "blank"})["project"]["path"]
        track = host.edit("track.add", {"name": "Samples", "kind": "audio"})["trackId"]
        host.edit("project.save")
        host.edit("transport.play")
        before = host.read()
        preview = host.read("library.preview", {"path": str(loop), "on": True, "syncToTempo": True, "gainDb": -6})
        assert preview["active"] and preview["synced"] and abs(preview["durationSeconds"] - .384) <= 1 / 48000, preview
        assert host.read("library.preview_status")["path"] == str(loop)
        midi_preview = host.read("library.preview", {"path": str(midi), "on": True})
        assert midi_preview["active"] and midi_preview["durationSeconds"] == .5, midi_preview
        host.read("library.preview", {"path": str(kick), "on": True})
        assert host.read("library.preview_status")["path"] == str(kick)
        wait_until(lambda: not host.read("library.preview_status")["active"], "Library preview did not finish")
        after = host.read()
        assert after["playing"] and after["tracks"] == before["tracks"]
        assert (after["revision"], after["undo"], after["project"]["dirty"]) == (
            before["revision"], before["undo"], before["project"]["dirty"])
        host.edit("transport.stop")
        host.edit("audio.import", {"trackId": track, "path": str(kick), "startBeat": 0})
        assert (Path(project).parent / "Assets" / kick.name).read_bytes() == kick.read_bytes()
        host.edit("project.save")
        host.edit("app.quit")
        assert host.process.wait(timeout=20) == 0
    with launch(exe, workspace) as host:
        assert host.read("library.folders_get") == {"folders": [str(folders)]}
        row, = host.read("library.search", {"favorites": True})["items"]
        assert row["path"] == str(kick) and row["tags"] == ["Warm", "tape"]
    return {"first": first, "cached": cached, "changed": changed}


def track_view(exe, workspace):
    with launch(exe, workspace) as host:
        project = host.edit("project.create", {"name": "Track heights"})["project"]["path"]
        tracks = [host.edit("track.add", {"name": name, "kind": "audio"})["trackId"] for name in ("A", "B")]
        host.edit("project.save")
        before = host.read()
        assert not before["project"]["dirty"] and all("height" not in host.track(t) for t in tracks)
        host.read("track.view", {"trackIds": tracks, "height": 400})
        host.read("track.view", {"trackId": tracks[0], "height": 24})
        assert [host.track(t)["height"] for t in tracks] == [24, 400]
        for height in (23, 401, 24.5):
            response = host.client.request("track.view", {"trackIds": tracks, "height": height})
            assert not response["ok"], response
        invalid = host.client.request("track.view", {"trackIds": [tracks[0], "missing"], "height": 200})
        assert not invalid["ok"] and host.track(tracks[0])["height"] == 24
        host.read("track.view", {"trackId": tracks[0], "height": None})
        assert "height" not in host.track(tracks[0])
        assert host.read()["undo"] == before["undo"] and not host.read()["project"]["dirty"]
        host.edit("project.save")
        host.edit("project.open", {"path": project})
        assert "height" not in host.track(tracks[0]) and host.track(tracks[1])["height"] == 400, [(host.track(t).get("height"), type(host.track(t).get("height"))) for t in tracks]
        host.read("track.view", {"trackIds": tracks, "height": None})
        assert all("height" not in host.track(t) for t in tracks)


def benchmark(exe, workspace, folders):
    for batch in range(100):
        # NTFS supports at most 1,024 links to each individual file.
        exemplar = audio(folders.parent / f"Fixture {batch:03}.wav", seconds=.001)
        directory = folders / f"Pack {batch:03}" / "Kicks"
        directory.mkdir(parents=True)
        for i in range(1000):
            os.link(exemplar, directory / f"Kick {i:03}.wav")
    with launch(exe, workspace) as host:
        job = host.read("library.scan", {"folders": [str(folders)]})
        host.read("jobs.cancel", {"jobId": job["jobId"]})
        result = completed(host, job["jobId"])
        assert result["cancelled"] and host.read("library.search", {"limit": 1})["total"] == 0, result
        first = scan(host, folders=[str(folders)])
        assert first["ok"] and first["updated"] == 100_000, first
        began = time.monotonic()
        warm = scan(host, folders=[str(folders)])
        seconds = time.monotonic() - began
        assert warm["ok"] and warm["cached"] == 100_000 and warm["updated"] == warm["removed"] == 0, warm
        assert seconds < 10, (seconds, warm)
        return {"coldSeconds": first["elapsedSeconds"], "warmSeconds": seconds, "cached": warm["cached"]}


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only", choices=("contracts", "track_view", "benchmark"))
    args = parser.parse_args()
    report = {}
    for name in ("contracts", "track_view", "benchmark"):
        if args.only and args.only != name:
            continue
        print("START", name, flush=True)
        with TemporaryDirectory(dir=ROOT / ".runtime", prefix="library-") as tmp:
            base = Path(tmp)
            extra = () if name == "track_view" else (base / "Packs",)
            report[name] = globals()[name](args.exe, base / "Host", *extra) or "passed"
    (ROOT / ".runtime/sample-library.json").write_text(json.dumps(report, indent=2), encoding="utf8")
    print(json.dumps(report, indent=2))
    print(f"{len(report)} passed")


if __name__ == "__main__":
    main()
