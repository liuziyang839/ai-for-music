"""Verify slice-to-pads commits, playback and portable samples in the native host."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path

from integration import wait_for_job
from test_drums import clip_on
from test_stems import float_wav
from test_transients import HITS, write_loop
from test_v3 import ROOT, native_host, rms, stable, wait_until


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(value, label, details=None):
        if not value:
            raise AssertionError((label, details))
        checks.append(label)

    with native_host(args.exe, inputs=True) as h:
        def add_loop(name, start, *, stereo=True, rate=48000):
            wave = h.workspace / f"{name}.wav"
            write_loop(wave, rate=rate, stereo=stereo)
            track = h.edit("track.add", {"name": name})["trackId"]
            clip = h.edit("audio.import", {"trackId": track, "path": str(wave), "startBeat": start})["clipId"]
            h.edit("track.gain", {"trackId": track, "db": -3})
            h.edit("track.pan", {"trackId": track, "pan": .3})
            h.edit("clip.audio_set", {"clipId": clip, "gainDb": -4, "fadeInMs": 320, "fadeInCurve": "smooth",
                                     "fadeOutMs": 230, "fadeOutCurve": "equal_power"})
            return track, clip

        def history():
            state = h.read()
            return stable([state[k] for k in ("tracks", "undo", "redo")])

        def reject(method, params, reason, *, stale=False):
            before = h.read()["revision"], history()
            result = h.client.request(method, params, expected_revision=before[0] - stale)
            check(not result["ok"] and reason in result["error"], f"{method} rejects {reason}", result)
            check((h.read()["revision"], history()) == before, "rejection preserves history and arrangement")

        def finished(job_id):
            def poll():
                status = h.read("jobs.get", {"jobId": job_id})
                return status["result"] if not status["running"] else None
            return wait_until(poll, "slice render did not finish", timeout=20)

        def start(params):
            revision = h.read()["revision"]
            response = h.client.call("audio.transient_apply", params, expected_revision=revision)
            check(response["revision"] == revision, "queueing the worker leaves the edit revision unchanged")
            return response["result"]["jobId"]

        def validate(plan, result, source, channels):
            kit = h.read("drum.rack_get", {"trackId": result["trackId"]})["pads"]
            midi = clip_on(h, result["trackId"], result["clipId"])
            assets = Path(h.read()["projectPath"]).parent / "Assets/Drums"
            check(midi["type"] == "midi" and abs(midi["startBeat"] - source["startBeat"]) < 1e-8
                  and abs(midi["lengthBeats"] - source["lengthBeats"]) < 1e-8, "new editable MIDI spans the visible source")
            check(len(kit) == len(midi["notes"]) == len(plan["pads"]) == result["padCount"],
                  "one pad and one MIDI note for each slice")
            for pad, note, spec in zip(kit, midi["notes"], plan["pads"]):
                assert pad["note"] == note["pitch"] == spec["note"] and note["velocity"] == 127 and not pad["missing"]
                assert math.isclose(midi["startBeat"] + note["startBeat"], spec["startBeat"], abs_tol=1e-8)
                assert math.isclose(note["lengthBeats"], spec["endBeat"] - spec["startBeat"], abs_tol=1e-8)
                path = Path(pad["file"])
                assert path.parent == Path(result["path"]) and path.is_relative_to(assets)
                rate, pcm = float_wav(path, channels)
                assert rate == plan["sampleRate"] == 48000 and len(pcm) == channels * spec["frames"]
            check(True, "pad mappings, trigger beats, and managed float WAV frames match the preview")
            return kit, midi

        def compare(dry, sliced, source, name, threshold):
            first = round(source["startSeconds"] * 48000)
            last = first + round(source["lengthSeconds"] * 48000)
            errors = []
            for a, b in zip(dry, sliced):
                expected, observed = a[first:last], b[first:last]
                errors.append(rms([x - y for x, y in zip(expected, observed)]) / rms(expected))
            metrics[f"{name}_relative_rms_error"] = errors
            check(max(errors) < threshold, f"{name} playback retains timing, clip gain, fades and stereo balance", errors)

        track, clip = add_loop("反相立体声", 1.237)
        sibling = h.edit("clip.duplicate", {"clipId": clip, "startBeat": 18})["clipId"]
        source = clip_on(h, track, clip)
        asset = Path(source["file"])
        digest = hashlib.sha256(asset.read_bytes()).hexdigest()
        project = Path(h.read()["projectPath"])
        before = history()
        params = {"clipId": clip, "mode": "pads", "sourceSeconds": list(reversed(HITS))}
        plan = h.read("audio.transient_preview", params)
        check(history() == before and plan["muteSource"] and [p["note"] for p in plan["pads"]] == list(range(36, 45)),
              "preview is read-only and sorts the cuts into consecutive pads")
        params["sourceVersion"] = plan["sourceVersion"]
        reject("audio.transient_preview", {**params, "firstNote": 127}, "MIDI note 127")
        reject("audio.transient_preview", {**params, "sourceSeconds": [i / 20 for i in range(1, 33)]}, "31 cut points")
        reject("audio.transient_apply", params, "Project changed", stale=True)

        def no_stage():
            return not list((project.parent / "Assets/Drums").glob("*")) and not list(project.parent.glob("render-*.tracktionedit"))

        job_id = start(params)
        h.edit("jobs.cancel", {"jobId": job_id})
        check(finished(job_id)["cancelled"] and history() == before and no_stage(),
              "cancellation removes staged audio and preserves the original arrangement")
        job_id = start(params)
        h.edit("track.rename", {"trackId": track, "name": "Updated during rendering"})
        stale = finished(job_id)
        check(not stale["ok"] and "Project changed" in stale["error"] and len(h.read()["tracks"]) == 1 and no_stage(),
              "a concurrent project edit invalidates the pending render")
        h.edit("edit.undo")
        check(history()[0] == before[0], "the concurrent edit is the only recorded change")

        job_id = start(params)
        stat = asset.stat()
        os.utime(asset, ns=(stat.st_atime_ns, stat.st_mtime_ns + 2_000_000_000))
        stale = finished(job_id)
        check(not stale["ok"] and "Audio source changed" in stale["error"] and no_stage(),
              "replacing a source version during the job prevents publication")
        params.pop("sourceVersion")
        plan = h.read("audio.transient_preview", params)
        params["sourceVersion"] = plan["sourceVersion"]

        _, (_, dry) = h.render(9)
        revision = h.read()["revision"]
        result = wait_for_job(h.client, start(params))
        check(h.read()["revision"] == revision + 1, "the completed kit publishes one revision")
        kit, midi = validate(plan, result, source, channels=2)
        check(clip_on(h, track, clip)["muted"] and not clip_on(h, track, sibling)["muted"],
              "only the selected source clip is muted")
        before_audition = history()
        h.edit("drum.pad_audition", {"trackId": result["trackId"], "note": 37, "velocity": 127})
        heard = wait_until(lambda: h.metrics().get("pulses"), "slice audition did not produce audio")[-1]
        check(min(heard["leftPeak"], heard["rightPeak"]) > .01 and history() == before_audition,
              "a generated pad can be auditioned in the live device graph", heard)
        _, (_, sliced) = h.render(9)
        compare(dry, sliced, source, "stereo", .04)
        h.edit("edit.undo")
        check(history()[0] == before[0] and all(Path(pad["file"]).exists() for pad in kit),
              "one undo restores the source and retains the managed samples for redo")
        h.edit("edit.redo")
        check(h.read("drum.rack_get", {"trackId": result["trackId"]})["pads"] == kit
              and clip_on(h, track, clip)["muted"], "redo restores the same rack and source mute")
        notes = midi["notes"]
        altered = [{**note, "pitch": notes[1]["pitch"]} if i == 0 else note for i, note in enumerate(notes)]
        h.edit("midi.set_notes", {"clipId": midi["id"], "notes": altered})
        check(stable(clip_on(h, result["trackId"], midi["id"])["notes"]) == stable(altered), "generated notes can be edited normally")
        h.edit("edit.undo")
        h.edit("project.save")
        h.edit("project.open", {"path": str(project)})
        check(h.render(9)[1][1] == sliced and hashlib.sha256(asset.read_bytes()).hexdigest() == digest,
              "reopening plays the same arrangement and leaves the source bytes intact")
        copied = h.workspace / "Copied slices"
        h.edit("project.save_as", {"path": str(copied)})
        check(all(Path(pad["file"]).is_relative_to(copied) and not pad["missing"]
                  for pad in h.read("drum.rack_get", {"trackId": result["trackId"]})["pads"])
              and h.render(9)[1][1] == sliced, "save-as loads and renders its own pad assets")

        h.edit("project.new")
        track, clip = add_loop("裁剪的单声道 Warp", 8, stereo=False, rate=44100)
        h.edit("clip.resize", {"clipId": clip, "startBeat": 9.01343, "lengthBeats": 4})
        h.edit("warp.enable", {"clipId": clip, "sourceBpm": 120})
        h.edit("warp.set", {"clipId": clip, "anchors": [{"sourceSeconds": 0, "targetBeat": 0},
            {"sourceSeconds": 1.1, "targetBeat": 2.3}, {"sourceSeconds": 3, "targetBeat": 6}]})
        h.edit("timesig.set", {"beat": 8, "numerator": 7, "denominator": 8})
        h.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 120, "transition": "step"},
            {"beat": 8, "bpm": 95, "transition": "linear"}, {"beat": 14, "bpm": 135, "transition": "step"}]})
        source = clip_on(h, track, clip)
        warp = h.read("warp.get", {"clipId": clip})
        _, (_, dry) = h.render(16)
        params = {"clipId": clip, "mode": "pads", "sourceSeconds": HITS[1:], "firstNote": 113, "muteSource": False}
        plan = h.read("audio.transient_preview", params)
        result = wait_for_job(h.client, start({**params, "sourceVersion": plan["sourceVersion"]}))
        kit, _ = validate(plan, result, source, channels=1)
        check(kit[0]["note"] == 113 and not result["sourceMuted"] and h.read("warp.get", {"clipId": clip}) == warp,
              "custom note range and keep-source option preserve the original Warp edit")
        h.edit("clip.mute", {"clipId": clip, "enabled": True})
        _, (_, sliced) = h.render(16)
        compare(dry, sliced, source, "warped_mono", .085)
        metrics["stereo_pads"] = len(HITS) + 1
        metrics["warped_mono_pads"] = len(kit)

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics,
                      "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}, ensure_ascii=False))


if __name__ == "__main__":
    main()
