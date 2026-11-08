"""Exercise portable drum pads, exact audio timing and shared pattern placements."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from integration import wait_for_job
from test_routing import amplitude
from test_scenes import advance, pulse_file
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until


def clip_on(host, track, clip_id):
    return next(clip for clip in host.track(track)["clips"] if clip["id"] == clip_id)


def scene_clip(host, scene, track):
    return next(cell["clip"] for row in host.read("scene.get")["scenes"] if row["id"] == scene
                for cell in row["cells"] if cell["trackId"] == track)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--effect", type=Path)
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(ok, label, details=None):
        if not ok:
            raise AssertionError((label, details))
        checks.append(label)

    def reject(host, method, fields, reason, *, stale=False):
        before = host.read()
        response = host.client.request(method, fields, expected_revision=before["revision"] - int(stale))
        after = host.read()
        check(not response["ok"] and reason in response["error"], f"{method} rejects {reason}", response)
        check(all(stable(before[k]) == stable(after[k]) for k in ("revision", "tracks", "scenes", "drumPatterns", "undo", "redo")),
              "rejection leaves the arrangement, rack and history intact")

    with native_host(args.exe, inputs=True) as h:
        check(h.read("drum.pattern_get") == [], "legacy projects begin with an empty pattern library")
        track = h.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "采样鼓"})["trackId"]
        kit = h.read("drum.rack_get", {"trackId": track})
        check(kit["pads"] == [] and h.track(track)["plugins"][0]["drumRack"], "the sampler is a real instrument on its own track")

        source = {
            36: pulse_file(h.workspace / "底鼓.wav", .55, seconds=.3, onset=0, duration=.28, frequency=220),
            42: pulse_file(h.workspace / "闭镲.wav", .55, seconds=.125, onset=0, duration=.1, frequency=880),
            46: pulse_file(h.workspace / "开镲.wav", .55, seconds=.6, onset=0, duration=.6, frequency=660),
        }
        for note, options in ((36, {"gated": True, "tune": 12, "pan": -.75}),
                              (42, {"choke": 1, "pan": 1}), (46, {"choke": 1, "pan": -1})):
            kit = h.edit("drum.pad_set", {"trackId": track, "note": note, "path": str(source[note]), **options})
        pads = {pad["note"]: pad for pad in kit["pads"]}
        project = Path(h.read()["projectPath"]).parent
        check(all(Path(pad["file"]).parent == project / "Assets/Drums"
                  and Path(pad["file"]).read_bytes() == source[note].read_bytes() for note, pad in pads.items()),
              "pad sources are independent, byte-identical project assets")
        reject(h, "drum.pad_set", {"trackId": track, "note": 36, "startSeconds": .2, "endSeconds": .1}, "32 sample frames")
        reject(h, "drum.pad_set", {"trackId": track, "note": 42, "path": str(h.workspace / "missing.wav")}, "Choose a mono")
        h.edit("edit.undo")
        check([pad["note"] for pad in h.read("drum.rack_get", {"trackId": track})["pads"]] == [36, 42], "one undo removes the imported pad")
        h.edit("edit.redo")
        check(h.read("drum.rack_get", {"trackId": track}) == kit, "redo restores the same loaded file and pad settings")
        before = h.read()
        h.edit("drum.pad_audition", {"trackId": track, "note": 42, "velocity": 127})
        heard = wait_until(lambda: h.metrics().get("pulses"), "pad preview did not produce audio")
        check(heard[-1]["rightPeak"] > .05 and heard[-1]["leftPeak"] < 1e-6
              and all(h.read()[key] == before[key] for key in ("revision", "undo", "redo")), "pad audition uses the device chain without changing history", heard[-1])

        draft = {"name": "隔拍鼓", "stepCount": 16, "stepBeats": .25, "swing": .2, "lanes": [
            {"note": 36, "steps": [{"index": 4, "repeats": 3, "velocity": 96, "gate": .5}]},
            {"note": 46, "cycle": 8, "steps": [{"index": 0}]},
            {"note": 42, "cycle": 8, "steps": [{"index": 1, "offset": -.1}]},
        ]}
        preview = h.read("drum.pattern_preview", draft)
        expected = preview["notes"]
        check(h.read()["revision"] == before["revision"] and [n["startBeat"] for n in stable(expected)] == [0, .275, 1, 1.1, 1.2, 2, 2.275],
              "read-only preview compiles exact swing, offset, repeated rows and ratchets", expected)
        check([n["lengthBeats"] for n in stable(expected) if n["pitch"] == 36] == [.05] * 3, "per-step gate uses each ratchet's share of the cell")
        reject(h, "drum.pattern_save", {**draft, "lanes": [draft["lanes"][0]] * 2}, "unique")
        pattern = h.edit("drum.pattern_save", draft)
        key = {"trackId": track, "patternId": pattern["id"]}
        first = h.edit("drum.pattern_place", {**key, "startBeat": 0})["clipId"]
        second = h.edit("clip.duplicate", {"clipId": first, "startBeat": 8})["clipId"]
        fixed = h.edit("drum.pattern_place", {**key, "startBeat": 12, "linked": False})["clipId"]
        scene = h.edit("scene.save", {"name": "共享鼓"})["sceneId"]
        cell = h.edit("drum.pattern_place", {**key, "sceneId": scene})["clipId"]
        check(all(stable(item["notes"]) == stable(expected) for item in
                  (clip_on(h, track, first), clip_on(h, track, second), clip_on(h, track, fixed), scene_clip(h, scene, track))),
              "timeline, independent copy and scene MIDI match the preview")
        check(h.read("drum.pattern_get", {"patternId": pattern["id"]})["references"] == 3,
              "timeline duplicates and scene cells reference the same pattern")
        reject(h, "drum.pattern_place", {**key, "sceneId": scene}, "empty scene cell")
        reject(h, "drum.pattern_save", {"patternId": pattern["id"], "stepCount": 17}, "overlap")
        reject(h, "drum.pattern_save", {"patternId": pattern["id"], "swing": .3}, "Project changed", stale=True)
        reject(h, "midi.set_notes", {"clipId": first, "notes": []}, "Detach the drum pattern")
        reject(h, "drum.pattern_remove", {"patternId": pattern["id"]}, "every placement")

        output, (rate, (left, right)) = h.render(4)
        onset = next(i for i, value in enumerate(right[:rate // 4]) if abs(value) > .003)
        metrics["choke_trigger_error_ms"] = abs(onset / rate - .1375) * 1000
        metrics["open_hat_before"] = amplitude(left, rate, 660, .08, .05)
        metrics["open_hat_after"] = rms(left[round(.145 * rate):round(.195 * rate)])
        check(metrics["choke_trigger_error_ms"] < 0.25 and metrics["open_hat_before"] > .06
              and metrics["open_hat_after"] < 1e-6 and amplitude(right, rate, 880, .145, .05) > .06,
              "closed hat chokes open hat at the in-block MIDI time; one-shot survived its note-off", metrics)
        check(all(amplitude(left, rate, 440, at + .004, .016) > .06 for at in (.5, .55, .6))
              and rms(left[round(.532 * rate):round(.544 * rate)]) < 1e-6, "tuned gated kick renders three separate hits")
        check(output["frames"] == 96000 and rate == 48000, "real 48 kHz WAV has the expected duration")

        h.edit("drum.pattern_save", {"patternId": pattern["id"], "swing": .3})
        check(clip_on(h, track, first)["notes"] == clip_on(h, track, second)["notes"] == scene_clip(h, scene, track)["notes"]
              and stable(clip_on(h, track, fixed)["notes"]) == stable(expected), "editing updates every linked placement and leaves the independent copy")
        h.edit("edit.undo")
        check(stable(scene_clip(h, scene, track)["notes"]) == stable(expected)
              and stable(clip_on(h, track, second)["notes"]) == stable(expected), "one undo restores all placements and the library")
        variant = h.edit("drum.pattern_clone", {"patternId": pattern["id"], "clipId": second, "name": "变奏"})
        h.edit("drum.pattern_save", {"patternId": variant["id"], "swing": .1})
        check(clip_on(h, track, second)["drumPatternId"] == variant["id"] and stable(clip_on(h, track, first)["notes"]) == stable(expected),
              "make unique changes only the selected placement")
        h.edit("drum.pattern_detach", {"clipId": second})
        h.edit("midi.set_notes", {"clipId": second, "notes": [{"pitch": 42, "startBeat": 0, "lengthBeats": .2, "velocity": 100}]})
        h.edit("drum.pattern_remove", {"patternId": variant["id"]})
        check(len(clip_on(h, track, second)["notes"]) == 1 and "drumPatternId" not in clip_on(h, track, second),
              "detached notes stay editable and an unused pattern can be removed")

        h.edit("transport.seek", {"beat": 24})
        h.edit("scene.capture_begin")
        h.edit("scene.launch", {"sceneId": scene, "quantize": "immediate"})
        advance(h, 26.35)
        h.edit("transport.stop")
        captured = h.edit("scene.capture_write", {"startBeat": 24})["clipIds"]
        check(len(captured) == 1 and "drumPatternId" not in clip_on(h, track, captured[0])
              and scene_clip(h, scene, track)["id"] == cell, "captured scene performance contains independent editable notes")

        h.edit("clip.resize", {"clipId": first, "startBeat": .25, "lengthBeats": 3.75})
        h.edit("drum.pattern_save", {"patternId": pattern["id"], "stepCount": 12})
        trimmed = clip_on(h, track, first)
        check(trimmed["offsetBeats"] == .25 and trimmed["lengthBeats"] == 3.75 and scene_clip(h, scene, track)["lengthBeats"] == 3,
              "pattern length changes resize full cells and preserve a trimmed placement's source offset")
        split = h.edit("clip.split", {"clipId": first, "beat": 1.5})["clipIds"]
        h.edit("drum.pattern_save", {"patternId": pattern["id"], "swing": .15})
        check([clip_on(h, track, cid)["offsetBeats"] for cid in split] == [.25, 1.5]
              and all(clip_on(h, track, cid)["drumPatternId"] == pattern["id"] for cid in split), "split pieces keep source phase after shared edits")

        marker = h.edit("marker.set", {"name": "Drum section", "startBeat": 0, "endBeat": 4})["id"]
        chain = h.edit("chain.save", {"name": "Drum order", "steps": [{"markerId": marker, "repeats": 2}]})["id"]
        copied = h.workspace / "独立编排"
        h.edit("chain.flatten", {"chainId": chain, "path": str(copied)})
        h.edit("project.open", {"path": str(copied / "project.aimusic")})
        rebuilt = h.read("drum.rack_get", {"trackId": track})
        check(all(Path(pad["file"]).is_relative_to(copied / "Assets") and not pad["missing"] for pad in rebuilt["pads"])
              and h.read("drum.pattern_get", {"patternId": pattern["id"]})["references"] >= 4, "flattened playback order owns its copied samples and linked patterns")
        check(all(type(pad[key]) in (int, float) for pad in rebuilt["pads"]
                  for key in ("gainDb", "pan", "tune", "choke", "startSeconds", "endSeconds")),
              "reopened pad settings keep numeric types for the editor")
        h.edit("project.open", {"path": str(copied / "project.aimusic")})
        clock = h.metrics()["frames"]
        h.edit("drum.pad_audition", {"trackId": track, "note": 42, "velocity": 127})
        pulse = wait_until(lambda: next((p for p in h.metrics().get("pulses", []) if p["frame"] >= clock), None),
                           "first audition after opening a different project was silent")
        check(pulse["rightPeak"] > .05, "first audition works on a newly opened project", pulse)
        _, (_, (left, right)) = h.render(8)
        check(rms(left) > .01 and rms(right) > .01, "flattened order renders the moved drum hits")

        saved = h.workspace / "项目副本"
        h.edit("project.save_as", {"path": str(saved)})
        copied_assets = copied / "Assets"
        copied_assets.rename(copied / "Original Assets Offline")
        h.edit("project.open", {"path": str(saved / "project.aimusic")})
        check(all(Path(pad["file"]).is_relative_to(saved / "Assets") and not pad["missing"]
                  for pad in h.read("drum.rack_get", {"trackId": track})["pads"]), "save-as reopens with the source project's assets offline")
        _, (_, (saved_left, saved_right)) = h.render(8)
        check(saved_left == left and saved_right == right, "save-as produces the same audio")
        saved_pads = h.read("drum.rack_get", {"trackId": track})["pads"]
        pad_file = Path(next(pad["file"] for pad in saved_pads if pad["note"] == 42))
        pad_file.rename(pad_file.with_suffix(".offline"))
        h.edit("project.open", {"path": str(saved / "project.aimusic")})
        check([pad["note"] for pad in h.read("drum.rack_get", {"trackId": track})["pads"] if pad["missing"]] == [42],
              "missing sample leaves a recoverable pad mapping")
        kit = h.edit("drum.pad_set", {"trackId": track, "note": 42, "path": str(source[42])})
        restored = next(pad for pad in kit["pads"] if pad["note"] == 42)
        original = next(pad for pad in saved_pads if pad["note"] == 42)
        check({**restored, "file": original["file"]} == original and Path(restored["file"]).read_bytes() == source[42].read_bytes(),
              "replacing the missing file restores its pad and settings")

        if args.effect:
            scanned = wait_for_job(h.client, h.edit("plugins.scan", {"path": str(args.effect)})["jobId"])
            check(bool(scanned["plugins"]), f"scanned {args.effect.name}")
            effect = next(item for item in h.read("plugins.list") if item["name"].startswith("Pro-Q 3"))
            h.edit("plugin.load", {"trackId": track, "pluginId": effect["id"]})
            wait_until(lambda: all(p["ready"] for p in h.track(track)["plugins"]), "external effect did not initialise")
        stems = wait_for_job(h.client, h.edit("render.stems", {"mode": "tracks", "startBeat": 0, "endBeat": 8,
            "trackIds": [track], "sampleRate": 96000, "bitDepth": 24})["jobId"])
        rate, (stem, _) = pcm(stems["files"][0]["path"])
        check(rate == 96000 and len(stem) == 384000 and rms(stem) > .01, "drum rack follows the mixer and renders a 96 kHz stem")
        frozen = wait_for_job(h.client, h.edit("track.freeze", {"trackId": track, "mode": "instrument", "tailSeconds": .2})["jobId"])
        check(frozen["ok"] and h.track(track)["frozen"], "instrument freeze renders the kit and preserves its source")
        reject(h, "drum.pattern_save", {"patternId": pattern["id"], "swing": .2}, "Unfreeze")
        h.edit("track.unfreeze", {"trackId": track})
        check(len(h.read("drum.rack_get", {"trackId": track})["pads"]) == 3, "unfreeze restores the decoded kit and editable MIDI")

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics}, ensure_ascii=False))


if __name__ == "__main__":
    main()
