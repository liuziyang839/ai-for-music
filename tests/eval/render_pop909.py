"""Render controlled and original POP909 MIDI excerpts with the built-in instruments."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import sys

import mir_eval

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from integration import wait_for_job
from realtime_lock import RealtimeLock
from test_v3 import ROOT, native_host


def read_reference(folder):
    beats = [(float(t), bool(float(down))) for t, _, down in
             (line.split() for line in (folder / "beat_midi.txt").read_text().splitlines())]
    chords = [(float(a), float(b), label) for a, b, label in
              (line.split() for line in (folder / "chord_midi.txt").read_text().splitlines())]
    return beats, chords


def render(host, out, seconds):
    result = wait_for_job(host.client, host.edit("render.start", {"seconds": seconds})["jobId"])
    shutil.copyfile(result["path"], out)


def controlled(host, folder, output):
    source_beats, chord_reference = read_reference(folder)
    # Start after the count-in. Use the chord labels at the original MIDI beat
    # offsets and render an arrangement with explicit beat and downbeat accents.
    start = next(i for i, (t, down) in enumerate(source_beats) if t > 2 and down)
    course = source_beats[start:start + 33]
    marks = [dict(beat=0, bpm=113, transition="step")]
    marks.extend(dict(beat=1 + 4*i, bpm=bpm, transition="step")
                 for i, bpm in enumerate((113, 118, 122, 119, 115, 108, 106, 112)))
    host.edit("tempo.replace", {"points": marks})
    bass = host.edit("track.add", {"name": "POP909 accompaniment", "kind": "instrument"})["trackId"]
    host.edit("plugin.builtin", {"trackId": bass, "type": "4osc"})
    drum = host.edit("track.add", {"name": "Reference pulse", "kind": "instrument", "instrument": False})["trackId"]
    host.edit("plugin.builtin", {"trackId": drum, "type": "afm_drum_machine"})
    host.edit("drum.kit_load", {"trackId": drum, "kit": 808})
    host.edit("track.gain", {"trackId": bass, "db": -8})
    host.edit("track.gain", {"trackId": drum, "db": 0})
    host.edit("track.gain", {"trackId": "master", "db": 0})
    accompaniment, percussion, names = [], [], []
    for i, (seconds, _) in enumerate(course[:-1]):
        name = next((chord for a, b, chord in chord_reference if a - 1e-5 <= seconds < b - 1e-5), "N")
        names.append(name)
        root, bitmap, _ = mir_eval.chord.encode(name)
        if root >= 0:
            steps = [j for j, included in enumerate(bitmap) if included]
            for pitch, velocity in [(36 + root, 103), *[(60 + root + step, 87) for step in steps]]:
                accompaniment.append(dict(pitch=pitch, startBeat=i, lengthBeats=.96, velocity=velocity))
        percussion.append(dict(pitch=36 if i % 4 == 0 else 42, startBeat=i, lengthBeats=.15,
                               velocity=126 if i % 4 == 0 else 100))
    for track, rows in ((bass, accompaniment), (drum, percussion)):
        host.edit("midi.add", {"trackId": track, "startBeat": 1, "lengthBeats": len(course) - 1, "notes": rows})
    times = [p["seconds"] for p in host.read("tempo.convert", {"beats": list(range(1, len(course) + 1))})]
    duration = times[-1]
    render(host, output, duration)
    segments = []
    for i, name in enumerate(names):
        if segments and segments[-1][2] == name:
            segments[-1][1] = times[i + 1]
        else:
            segments.append([times[i], times[i + 1], name])
    return dict(dataset="POP909 controlled renders", id=output.stem, path=output.name, meter=4,
                beats=times[:-1], downbeats=times[:-1:4], chords=segments)


def original(host, folder, output):
    track = folder / f"{folder.name}.mid"
    imported = host.edit("midi.import", {"path": str(track), "adoptTempo": True})
    for track_id in imported["trackIds"]:
        host.edit("plugin.builtin", {"trackId": track_id, "type": "4osc"})
        host.edit("track.gain", {"trackId": track_id, "db": -12})
    source_beats, chords = read_reference(folder)
    duration = 180.
    render(host, output, duration)
    return dict(dataset="POP909 original MIDI render", id=output.stem, path=output.name, meter=4,
                beats=[t for t, _ in source_beats if t < duration],
                downbeats=[t for t, down in source_beats if down and t < duration],
                chords=[(a, min(b, duration), c) for a, b, c in chords if a < duration])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--directory", type=Path, default=ROOT / ".runtime/chord-beat-eval")
    args = parser.parse_args()
    directory = args.directory.resolve()
    result = []
    with RealtimeLock(lane="chord-beat"), native_host(args.exe) as host:
        for folder in sorted((directory / "pop909").iterdir()):
            if not folder.is_dir():
                continue
            host.edit("project.new", {"name": f"POP909 {folder.name} accents"})
            result.append(controlled(host, folder, directory / f"pop909-{folder.name}-controlled.wav"))
            if folder.name == "001":
                host.edit("project.new", {"name": "POP909 original arrangement"})
                result.append(original(host, folder, directory / f"pop909-{folder.name}-original.wav"))
    (directory / "pop909-fixtures.json").write_text(json.dumps(result, indent=2), encoding="utf8")
    print(f"Rendered {len(result)} POP909 fixtures", flush=True)


if __name__ == "__main__":
    main()
