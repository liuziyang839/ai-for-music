"""Exercise saved scenes, native sample output, and editable performance capture."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import struct
import wave

from integration import wait_for_job
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until
from test_warp import ANCHORS, import_audio, pitch

RATE = 48000


def pulse_file(path, level, *, seconds=0.5, onset=0.08, duration=0.035, frequency=330):
    samples = [round(32767 * level * math.sin(math.tau * frequency * (n / RATE - onset)))
               if onset <= n / RATE < onset + duration else 0 for n in range(round(seconds * RATE))]
    with wave.open(str(path), "wb") as writer:
        writer.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        writer.writeframes(struct.pack("<" + "h" * len(samples), *samples))
    return path


def audio(host, track_id, path, beat):
    return host.edit("audio.import", {"trackId": track_id, "path": str(path), "startBeat": beat})["clipId"]


def cell(host, scene_id, track_id, **fields):
    return host.edit("scene.cell_set", {"sceneId": scene_id, "trackId": track_id, **fields})["clipId"]


def grid(host):
    return host.read("scene.get")["scenes"]


def live(host):
    return host.read("scene.get")["playback"]


def advance(host, beat):
    return wait_until(lambda: host.read()["positionBeats"] >= beat, f"transport did not reach beat {beat}")


def pulses(host, count):
    def measured():
        hits = []
        for pulse in host.metrics().get("pulses", []):
            # Ignore brief sub-threshold gaps inside one fixture attack.
            if hits and pulse["frame"] - hits[-1]["frame"] < RATE * 0.045:
                previous = hits[-1]
                for key in ("leftFrame", "rightFrame"):
                    if previous[key] < 0:
                        previous[key] = pulse[key]
                for key in ("peak", "leftPeak", "rightPeak"):
                    previous[key] = max(previous[key], pulse[key])
            else:
                hits.append(dict(pulse))
        return hits if len(hits) >= count else None
    return wait_until(measured, f"expected {count} audio pulses")


def close(a, b, tolerance=1e-6):
    return abs(a - b) <= tolerance


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--instrument", type=Path, help="Optional installed Serum VST3")
    parser.add_argument("--effect", type=Path, help="Optional installed FabFilter Pro-Q 3 VST3")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(condition, label, value=None):
        if not condition:
            raise AssertionError((label, value))
        checks.append(label)

    def reject(host, method, params, error, *, stale=False):
        revision = host.read()["revision"]
        result = host.client.request(method, params, expected_revision=revision - int(stale))
        check(not result["ok"] and error in result["error"] and host.read()["revision"] == revision,
              f"{method} rejects {error} without a revision change", result)

    with native_host(args.exe, inputs=True) as h:
        row = h.edit("scene.save", {"name": "起拍", "color": "#65a8b5"})["sceneId"]
        silent = h.edit("scene.save", {"name": "空行停止", "stopEmpty": True})["sceneId"]
        a = h.edit("track.add", {"name": "Loop", "kind": "audio"})["trackId"]
        b = h.edit("track.add", {"name": "One shot", "kind": "audio"})["trackId"]
        arranger = h.edit("track.add", {"name": "Arrangement", "kind": "audio"})["trackId"]
        a_path = pulse_file(h.workspace / "a.wav", 0.12)
        b_path = pulse_file(h.workspace / "b.wav", 0.22)
        guide = pulse_file(h.workspace / "guide.wav", 0.06, seconds=0.06, onset=0.007, frequency=480)
        sentinel = pulse_file(h.workspace / "sentinel.wav", 0.52, seconds=0.06, onset=0.007)
        a_source, b_source = audio(h, a, a_path, 8), audio(h, b, b_path, 8)
        a_cell = cell(h, row, a, clipId=a_source, name="Loop A")
        b_cell = cell(h, row, b, clipId=b_source, loop=False)
        for beat in (0.5, 1.5, 2.5, 3.5, 4.5):
            audio(h, arranger, guide, beat)
        for beat in (1.35, 2.35, 3.35, 4.35):
            audio(h, a, sentinel, beat)
        check(a_cell != a_source and b_cell != b_source and len(grid(h)[0]["cells"]) == 2,
              "scene clips are separate copies on aligned slots of tracks added after the scene")
        h.edit("scene.move", {"sceneId": row, "index": 1})
        check(grid(h)[1]["id"] == row and grid(h)[1]["cells"][0]["clip"]["id"] == a_cell, "scene move carries its cells")
        h.edit("edit.undo")
        check(grid(h)[0]["id"] == row, "scene move is undoable")
        original = stable(h.read()["tracks"])
        revision = h.read()["revision"]
        h.edit("scene.capture_begin")
        advance(h, 0.15)
        result = h.edit("scene.launch", {"sceneId": row, "quantize": "beat"})
        check(result == {"beat": 1, "clipCount": 2}, "both audio clips share one launch beat", result)
        advance(h, 2.17)
        check(set(live(h)["overrides"]) == {a, b} and b_cell not in live(h)["cells"], "one shot stops and its track stays overridden")
        check(h.edit("scene.launch", {"sceneId": silent, "quantize": "beat"})["beat"] == 3,
              "an empty stop-enabled row stops launched clips at the quantized beat")
        reject(h, "transport.seek", {"beat": 16}, "Finish scene capture")
        advance(h, 3.65)
        check(live(h)["cells"] == {} and set(live(h)["overrides"]) == {a, b}, "quantized stop leaves the slots silent")
        h.edit("scene.return", {"trackId": a})
        advance(h, 4.85)
        check(live(h)["overrides"] == [b], "return switches only the selected track")
        heard = pulses(h, 8)
        check(len(heard) == 8, "untouched arrangement plays, overridden cues are suppressed, and return restores the cue", heard)
        expected_seconds = (0.0, 0.323, 0.5, 0.823, 1.0, 1.5, 1.925, 2.0)
        error = max(abs((event["frame"] - heard[0]["frame"]) / RATE - expected) for event, expected in zip(heard, expected_seconds))
        metrics["live_pulse_max_error_ms"] = round(1000 * error, 3)
        check(error < 0.021, "audio pulses hit the expected grid across launches, repeat, stop and return", heard)
        check(2.6 < heard[1]["peak"] / heard[3]["peak"] < 3.05 and heard[6]["peak"] > heard[1]["peak"],
              "real output contains both first launches, only the loop repeats, and the arrangement cue returns", heard)
        check(h.read()["revision"] == revision and stable(h.read()["tracks"]) == original,
              "live commands leave the project and undo history available")
        h.edit("transport.stop")
        check(live(h)["capture"]["state"] == "ready" and live(h)["capture"]["clipCount"] == 3,
              "global stop finalizes the capture at the audio clock", live(h))
        reject(h, "scene.capture_write", {"startBeat": 0}, "overlap")
        check(stable(h.read()["tracks"]) == original, "rejected placement leaves arrangement and capture intact")
        written = h.edit("scene.capture_write")
        check(written["startBeat"] == 12 and len(written["clipIds"]) == 3, "capture appends at the next bar")
        by_track = [[(c["startBeat"], c["lengthBeats"]) for c in h.track(t)["clips"] if c["id"] in written["clipIds"]]
                    for t in (a, b, arranger)]
        check(stable(by_track) == [[(13.0, 1.0), (14.0, 1.0)], [(13.0, 1.0)], []],
              "each actual audio run becomes one exact independent timeline clip", by_track)
        h.edit("edit.undo")
        check(stable(h.read()["tracks"]) == original and len(grid(h)[0]["cells"]) == 2, "one undo removes all captured placements")
        h.edit("edit.redo")
        project = h.read()["projectPath"]
        h.edit("project.save")
        h.edit("project.open", {"path": project})
        check(grid(h)[0]["cells"][0]["clip"]["id"] == a_cell and live(h)["overrides"] == [], "save/reopen keeps scene IDs and resets live routing")
        copied_track = h.edit("track.duplicate", {"trackId": a})["trackId"]
        copied = next(c["clip"] for c in grid(h)[0]["cells"] if c["trackId"] == copied_track)
        check(copied["id"] != a_cell and copied["warp"]["anchorCount"] == 2, "duplicating a track preserves independent scene media")
        h.edit("edit.undo")
        check(all(c["trackId"] != copied_track for c in grid(h)[0]["cells"]), "undo removes the duplicate cells")
        h.edit("scene.cell_set", {"sceneId": row, "trackId": b, "clipId": None})
        check(len(grid(h)[0]["cells"]) == 1, "explicit null clears a cell")
        h.edit("edit.undo")
        check(len(grid(h)[0]["cells"]) == 2, "undo restores the removed cell")
        reject(h, "scene.remove", {"sceneId": row}, "Project changed", stale=True)

    with native_host(args.exe, inputs=True) as h:
        h.edit("timesig.set", {"beat": 4, "numerator": 7, "denominator": 8})
        track, source = import_audio(h, "Warped scene", start=8)
        h.edit("warp.enable", {"clipId": source})
        h.edit("warp.set", {"clipId": source, "anchors": ANCHORS})
        h.edit("clip.resize", {"clipId": source, "startBeat": 9, "lengthBeats": 2})
        h.edit("clip.audio_set", {"clipId": source, "fadeInMs": 200, "fadeOutMs": 250})
        row = h.edit("scene.save", {"name": "Warp cuts"})["sceneId"]
        cell_id = cell(h, row, track, clipId=source)
        h.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 110, "transition": "linear"},
                                           {"beat": 8, "bpm": 140, "transition": "step"}]})
        source_clip = grid(h)[0]["cells"][0]["clip"]
        check(close(source_clip["lengthBeats"], 2) and close(source_clip["offsetBeats"], 1)
              and source_clip["warp"]["anchorCount"] == 5, "trimmed Warp keeps its source phase through a tempo-map edit", source_clip)
        h.edit("transport.seek", {"beat": 4.25})
        h.edit("transport.play")
        advance(h, 4.4)
        check(h.edit("scene.launch", {"sceneId": row})["beat"] == 7.5, "bar quantization uses the 7/8 downbeat")
        advance(h, 7.78)
        begun = h.edit("scene.capture_begin")
        check(7.5 < begun["startBeat"] < 9.5, "capture can begin in an active Warp cycle", begun)
        advance(h, 9.85)
        ended = h.edit("scene.capture_end")
        h.edit("transport.stop")
        result = h.edit("scene.capture_write", {"startBeat": 16})
        captured = [c for c in h.track(track)["clips"] if c["id"] in result["clipIds"]]
        check(len(captured) == 2 and close(captured[0]["startBeat"], 16)
              and close(captured[0]["offsetBeats"], 1 + begun["startBeat"] - 7.5)
              and close(captured[0]["lengthBeats"], 9.5 - begun["startBeat"]),
              "a partial first cycle starts at its original audio phase", captured)
        check(close(captured[1]["offsetBeats"], 1) and
              close(captured[1]["lengthBeats"], ended["startBeat"] + ended["lengthBeats"] - 9.5, 0.06),
              "a partial last cycle ends with the performance and retains its anchors", captured)
        check(all(c["warp"]["anchorCount"] == 5 for c in captured)
              and grid(h)[0]["cells"][0]["clip"]["id"] == cell_id, "capture keeps Warp maps and the source cell independently editable")
        rendered = wait_for_job(h.client, h.edit("render.start", {"startBeat": 16, "endBeat": 19})["jobId"])
        rate, (samples, _) = pcm(rendered["path"])
        check(rms(samples) > 0.005 and abs(pitch(samples, rate, 0.12) - 440) < 4,
              "captured Warp audio renders with its original pitch")
        h.edit("transport.loop", {"enabled": True, "startBeat": 4, "endBeat": 7.5})
        reject(h, "scene.capture_begin", {}, "turn off the timeline loop")
        h.edit("transport.seek", {"beat": 6.9})
        h.edit("transport.play")
        advance(h, 7.02)
        check(h.edit("scene.launch", {"sceneId": row})["beat"] == 4, "bar launch queues at the arrangement loop wrap")
        wait_until(lambda: track in live(h)["overrides"], "scene did not launch across the loop wrap")
        h.edit("transport.stop")

    with native_host(args.exe, inputs=True) as h:
        # At 123 BPM and 480 samples, the wrap at 1.99 and stop at 2
        # both fall within the same block.
        h.edit("tempo.set", {"beat": 0, "bpm": 123})
        track = h.edit("track.add", {"name": "Short loop", "kind": "audio"})["trackId"]
        source = audio(h, track, pulse_file(h.workspace / "short.wav", 0.22), 8)
        h.edit("clip.resize", {"clipId": source, "startBeat": 8, "lengthBeats": 0.99})
        row = h.edit("scene.save", {"name": "Same block stop"})["sceneId"]
        cell(h, row, track, clipId=source)
        h.edit("scene.capture_begin")
        advance(h, 0.15)
        check(h.edit("scene.launch", {"sceneId": row, "quantize": "beat"})["beat"] == 1,
              "fractional cycle is queued at beat one")
        advance(h, 1.5)
        check(h.edit("scene.stop", {"quantize": "beat"})["beat"] == 2, "stop is queued beyond the upcoming wrap")
        advance(h, 2.2)
        h.edit("transport.stop")
        saved = h.edit("scene.capture_write", {"startBeat": 12})
        runs = [c for c in h.track(track)["clips"] if c["id"] in saved["clipIds"]]
        check(len(runs) == 2 and close(runs[0]["lengthBeats"], 0.99) and close(runs[1]["lengthBeats"], 0.01)
              and close(runs[1]["startBeat"], 13.99), "captures a loop boundary and a stop in the same audio block", runs)

    with native_host(args.exe, inputs=True) as h:
        a = h.edit("track.add", {"name": "Audio left", "kind": "audio"})["trackId"]
        m = h.edit("track.add", {"name": "MIDI right", "kind": "instrument", "instrument": not args.instrument})["trackId"]
        for path, prefix in ((args.instrument, "serum"), (args.effect, "pro-q")):
            if path:
                scan = wait_for_job(h.client, h.edit("plugins.scan", {"path": str(path)})["jobId"])
                check(bool(scan.get("plugins")), f"scanned {path.name}")
                info = next(plugin for plugin in h.read("plugins.list") if plugin["name"].lower().startswith(prefix))
                h.edit("plugin.load", {"trackId": m, "pluginId": info["id"]})
        wait_until(lambda: h.track(m)["plugins"] and all(p["ready"] for p in h.track(m)["plugins"]), "instruments are not ready")
        h.edit("track.pan", {"trackId": a, "pan": -1})
        h.edit("track.pan", {"trackId": m, "pan": 1})
        row = h.edit("scene.save", {"name": "MIDI and audio"})["sceneId"]
        source = audio(h, a, pulse_file(h.workspace / "left.wav", 0.65, onset=0.1), 8)
        cell(h, row, a, clipId=source)
        midi = cell(h, row, m, lengthBeats=1, name="MIDI cue")
        note = {"pitch": 69, "startBeat": 0.2, "lengthBeats": 0.12, "velocity": 110}
        h.edit("midi.set_notes", {"clipId": midi, "notes": [note]})
        h.edit("midi.channel_set", {"clipId": midi, "midiChannel": 1})
        check(stable(grid(h)[0]["cells"][1]["clip"]["notes"]) == [note], "empty scene MIDI is editable with regular note commands")
        h.edit("transport.seek", {"beat": 0.2})
        h.edit("scene.capture_begin")
        h.edit("scene.launch", {"sceneId": row, "quantize": "beat"})
        heard = pulses(h, 2)
        check(all(p["leftFrame"] >= 0 and p["rightFrame"] >= 0 for p in heard[:2]),
              "audio and hosted MIDI are both present in each live loop", heard)
        error = max(abs(p["leftFrame"] - p["rightFrame"]) / RATE for p in heard[:2])
        metrics["audio_midi_onset_difference_ms"] = round(error * 1000, 3)
        check(error < 0.022, "audio and MIDI hit the same musical beat in the real output", heard)
        h.edit("transport.stop")
        saved = h.edit("scene.capture_write", {"startBeat": 12})
        midi_out = [c for c in h.track(m)["clips"] if c["id"] in saved["clipIds"]]
        check(len(midi_out) >= 2 and stable(midi_out[0]["notes"]) == [note] and midi_out[0]["id"] != midi,
              "captured MIDI clips keep editable notes and the original instrument track", midi_out)
        rendered = wait_for_job(h.client, h.edit("render.start", {"startBeat": 12, "endBeat": 16})["jobId"])
        _, (left, right) = pcm(rendered["path"])
        check(rms(left) > 0.004 and rms(right) > 0.003, "written audio and MIDI render through the same mix and plugin chain")

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics}, ensure_ascii=False))


if __name__ == "__main__":
    main()
