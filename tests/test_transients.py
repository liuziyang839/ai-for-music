"""Verify background onset analysis, native slicing, and rendered beat correction."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import time
import wave

from test_v3 import ROOT, native_host, stable, wait_until
from test_warp import pitch, pulse_error, seconds_at


HITS = (0.228, 0.536, 0.717, 1.276, 1.513, 1.967, 2.281, 2.481)


def write_loop(path, rate=48000, stereo=True, hits=HITS, *, tone=True):
    count = 3 * rate
    track = [.04 * math.sin(math.tau * 440 * n / rate) if tone else 0.0 for n in range(count)]
    frequencies = (1800, 120, 4200, 750, 2800, 104, 3600, 900)
    gains = (.53, .43, .11, .38, .3, .47, .16, .4)
    for at, hz, gain in zip(hits, frequencies, gains):
        first = round(at * rate)
        for n in range(min(round(.055 * rate), count - first)):
            t = n / rate
            track[first + n] += gain * math.exp(-t / .013) * math.cos(math.tau * hz * t)
    frame = struct.Struct("<hh" if stereo else "<h")
    with wave.open(str(path), "wb") as file:
        file.setparams((2 if stereo else 1, 2, rate, 0, "NONE", "not compressed"))
        amplitudes = (round(sample * 32767) for sample in track)
        file.writeframes(b"".join(frame.pack(a, -a) if stereo else frame.pack(a) for a in amplitudes))


def report(host, clip_id, **settings):
    def read():
        reply = host.read("audio.transients", {"clipId": clip_id, **settings})
        return reply if reply["status"] == "ready" else None

    return wait_until(read, "transient analysis did not finish", timeout=15)


def points(result):
    return [hit["sourceSeconds"] for hit in result["markers"] if hit["editable"]]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    options = parser.parse_args()
    checks, metrics = [], {}

    def check(ok, label):
        if not ok:
            raise AssertionError(label)
        checks.append(label)

    def close(actual, expected, delta=1e-7):
        return math.isclose(actual, expected, abs_tol=delta, rel_tol=0)

    with native_host(options.exe) as h:
        def add_audio(name, wav, start=0):
            track = h.edit("track.add", {"name": name, "kind": "audio"})["trackId"]
            item = h.edit("audio.import", {"trackId": track, "path": str(wav), "startBeat": start})["clipId"]
            return track, item

        def history():
            s = h.read()
            return stable([s["tracks"], s["revision"], s["undo"], s["redo"]])

        def reject(method, params, reason, revision=None):
            state = history()
            try:
                h.client.call(method, params, expected_revision=state[1] if revision is None else revision)
            except RuntimeError as e:
                check(reason.casefold() in str(e).casefold(), f"{method} rejects {reason}")
            else:
                raise AssertionError(f"{method} accepted {params}")
            check(history() == state, "rejection preserves the arrangement and history")

        wav = h.workspace / "节奏检测.wav"
        write_loop(wav)
        track, item = add_audio("节奏检测", wav)
        h.edit("clip.audio_set", {"clipId": item, "fadeInMs": 500, "fadeInCurve": "smooth", "fadeOutMs": 250})
        original = h.track(track)["clips"][0]
        asset = Path(original["file"])
        digest = hashlib.sha256(asset.read_bytes()).hexdigest()
        base = {"clipId": item}
        state = history()
        pending = h.read("audio.transients", base)
        check(pending["status"] == "analyzing", "source analysis starts in the background")
        analyzed = report(h, item)
        detected = points(analyzed)
        check(history() == state, "polling and analysis leave revision and undo history untouched")
        check(len(detected) == len(HITS), f"all eight attacks are detected in a stereo file with opposing channels: {detected}")
        errors = [1000 * (observed - expected) for observed, expected in zip(detected, HITS)]
        metrics["detection_errors_ms"] = errors
        check(max(map(abs, errors)) <= 5, f"attack timing is within 5 ms: {errors}")
        check(all(close(mark["beat"], 2 * mark["sourceSeconds"]) for mark in analyzed["markers"]),
              "source and timeline positions are separate and accurate")
        less = points(report(h, item, sensitivity=0))
        check(0 < len(less) < len(detected) and set(less) <= set(detected), "sensitivity filters weaker attacks")
        separated = points(report(h, item, minimumGapMs=300))
        check(len(separated) < len(detected) and all(b - a >= .3 for a, b in zip(separated, separated[1:])),
              "minimum spacing removes nearby competing hits")
        subset = points(report(h, item, startSeconds=.4, endSeconds=1.0))
        check(len(subset) == 2 and all(.4 < value < 1 for value in subset), "analysis can cover a source subrange")
        check(h.read("audio.peaks", {**base, "view": "source", "points": 128, "startSeconds": .4, "endSeconds": 1.0})
              != h.read("audio.peaks", {**base, "view": "source", "points": 128}), "cropped source waveform matches the analysis view")

        _, (rate, dry) = h.render(6)
        slices = {**base, "mode": "slice", "sourceSeconds": detected, "sourceVersion": analyzed["sourceVersion"]}
        preview = h.read("audio.transient_preview", slices)
        check(preview["sliceCount"] == 9 and [m["beforeBeat"] for m in preview["positions"]] == [2 * s for s in detected],
              "slice preview maps all cuts to the arrangement")
        reject("audio.transient_apply", slices, "Project changed", revision=h.read()["revision"] - 1)
        reject("audio.transient_preview", {**slices, "sourceSeconds": [0.0005]}, "at least 1 ms")
        reject("audio.transient_preview", {**slices, "sourceSeconds": [0.5, 0.5]}, "each transient once")
        result = h.edit("audio.transient_apply", slices)
        fragments = h.track(track)["clips"]
        check([c["id"] for c in fragments] == result["clipIds"] and result["clipIds"][0] == item,
              "all nine slice IDs are ordered and the first clip retains its ID")
        check(all(c["file"] == original["file"] and close(c["offsetBeats"], c["startBeat"]) for c in fragments),
              "slices share the original source and its timeline phase")
        _, (_, chopped) = h.render(6)
        metrics["slice_max_sample_delta"] = max(abs(a - b) for c, d in zip(dry, chopped) for a, b in zip(c, d))
        check(metrics["slice_max_sample_delta"] <= 2e-6, "slices across existing fades preserve the mix")
        h.edit("edit.undo")
        check(stable(h.track(track)["clips"]) == stable([original]), "one undo restores all original audio and fades")
        h.edit("edit.redo")
        check(stable(h.track(track)["clips"]) == stable(fragments), "one redo restores every slice")
        h.edit("edit.undo")

        align = {**slices, "mode": "quantize", "grid": .5}
        partial = h.read("audio.transient_preview", {**align, "strength": .5})
        expected = [round(s * 4) / 2 for s in HITS]
        check(all(close(p["targetBeat"], (p["beforeBeat"] + goal) / 2) for p, goal in zip(partial["positions"], expected)),
              "50 percent strength moves each transient halfway to the grid")
        conflict = h.read("audio.transient_preview", {**align, "sourceSeconds": [.49, .51]})
        check(conflict["conflicts"] == 1 and conflict["moved"] == 1 and all(
            p["status"] != "conflict" or close(p["targetBeat"], p["beforeBeat"]) for p in conflict["positions"]),
              "competing hits preserve order and the skipped hit remains pinned")
        plan = h.read("audio.transient_preview", align)
        check([p["targetBeat"] for p in plan["positions"]] == expected and plan["moved"] == 8,
              "full strength aligns the expected eight attacks")
        applied = h.edit("audio.transient_apply", align)
        check(applied == plan, "apply commits exactly the reviewed alignment")
        warp = h.read("warp.get", base)
        check(warp["anchors"] == plan["anchors"] and warp["startBeat"] == 0 and warp["lengthBeats"] == 6,
              "applied Warp keeps both visible clip edges")
        after = report(h, item)
        check(all(close(m["beat"], goal) for m, goal in zip([m for m in after["markers"] if m["editable"]], expected)),
              "detected markers report their updated timeline beats")
        _, (rate, corrected) = h.render(6)
        errors = []
        for goal in seconds_at(h, expected):
            rms, error = pulse_error(corrected[0], rate, goal, radius=.05)
            check(rms > .007 and abs(error) < .014, f"the rendered attack reaches {goal:g} seconds (error {1000 * error:.2f} ms)")
            errors.append(1000 * error)
        metrics["rendered_attack_errors_ms"] = errors
        measured = pitch(corrected[0], rate, .93)
        metrics["preserved_pitch_hz"] = measured
        check(close(measured, 440, 2), "corrected sustained audio retains its original pitch")
        same = h.read("audio.transient_preview", align)
        check(not same["canApply"] and all(p["status"] == "existing_anchor" for p in same["positions"]),
              "an already pinned Warp anchor is preserved on a repeat plan")
        h.edit("project.save")
        project = h.read()["projectPath"]
        h.edit("project.open", {"path": project})
        check(h.read("warp.get", base) == warp and h.render(6)[1][1] == corrected,
              "saved transient Warp and audio survive reopening")
        check(hashlib.sha256(asset.read_bytes()).hexdigest() == digest, "source WAV is byte-identical")
        stale = h.read("audio.transient_preview", {**align, "sourceSeconds": [.8]})
        current = asset.stat()
        os.utime(asset, ns=(current.st_atime_ns, current.st_mtime_ns + 2_000_000_000))
        reject("audio.transient_apply", {**align, "sourceVersion": stale["sourceVersion"]}, "Audio source changed")
        check(report(h, item)["sourceVersion"] != analyzed["sourceVersion"], "file replacement invalidates the analysis cache")

        mono = h.workspace / "mono-44100.wav"
        write_loop(mono, 44100, stereo=False)
        trim_track, trimmed = add_audio("裁剪与变速", mono, start=8)
        h.edit("clip.resize", {"clipId": trimmed, "startBeat": 9, "lengthBeats": 4})
        h.edit("warp.enable", {"clipId": trimmed, "sourceBpm": 120})
        h.edit("warp.set", {"clipId": trimmed, "anchors": [{"sourceSeconds": 0, "targetBeat": 0},
            {"sourceSeconds": 1.1, "targetBeat": 2.3}, {"sourceSeconds": 3, "targetBeat": 6}]})
        h.edit("timesig.set", {"beat": 8, "numerator": 7, "denominator": 8})
        h.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 120, "transition": "step"},
            {"beat": 8, "bpm": 95, "transition": "linear"}, {"beat": 14, "bpm": 135, "transition": "step"}]})
        trimmed_before = h.read("warp.get", {"clipId": trimmed})
        mono_hits = report(h, trimmed)
        check(close(mono_hits["startSeconds"], .5) and close(mono_hits["endSeconds"], 2.5)
              and len(points(mono_hits)) == 7 and all(.5 < at < 2.5 for at in points(mono_hits)),
              "44.1 kHz detection follows the cropped window on a tempo ramp")
        trim_edit = {"clipId": trimmed, "sourceVersion": mono_hits["sourceVersion"], "mode": "quantize",
                     "sourceSeconds": [1.1, *points(mono_hits)], "grid": .25}
        changed = h.edit("audio.transient_apply", trim_edit)
        final_warp = h.read("warp.get", {"clipId": trimmed})
        check(any(p["status"] == "existing_anchor" and close(p["sourceSeconds"], 1.1) for p in changed["positions"]),
              "manually set Warp anchors stay pinned")
        check(all(close(trimmed_before[k], final_warp[k]) for k in ("sourceStart", "sourceEnd", "startBeat", "lengthBeats"))
              and {"sourceSeconds": 1.1, "targetBeat": 2.3} in final_warp["anchors"],
              "cropped source phase and visible boundaries survive correction across tempo and meter changes")
        trimmed_snapshot = h.track(trim_track)["clips"]
        crop_cut = {**trim_edit, "mode": "slice", "sourceSeconds": points(mono_hits)[:2]}
        crop_preview = h.read("audio.transient_preview", crop_cut)
        h.edit("audio.transient_apply", crop_cut)
        check(all(close(c["startBeat"], p["targetBeat"]) for c, p in zip(h.track(trim_track)["clips"][1:], crop_preview["positions"])),
              "slicing a warped clip follows the mapped attack beats")
        h.edit("edit.undo")
        check(stable(h.track(trim_track)["clips"]) == stable(trimmed_snapshot), "undo restores the existing warped clip")

        silent = h.workspace / "silent.wav"
        write_loop(silent, hits=(), tone=False)
        _, silent_item = add_audio("静音", silent, start=18)
        check(report(h, silent_item)["markers"] == [], "silence produces no transient candidates")

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics}))


if __name__ == "__main__":
    main()
