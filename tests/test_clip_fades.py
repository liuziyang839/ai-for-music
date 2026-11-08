"""Exercise arrangement fades against the host's actual WAV output."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import wave

from test_routing import amplitude
from test_v3 import ROOT, native_host, stable


def tone(path, frequency, channel):
    rate = 48000
    with wave.open(str(path), "wb") as stream:
        stream.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        frames = (round(8000 * math.sin(2 * math.pi * frequency * i / rate)) for i in range(2 * rate))
        frame = struct.Struct("<h2x" if channel == 0 else "<2xh")
        stream.writeframes(b"".join(frame.pack(value) for value in frames))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(condition, name):
        if not condition:
            raise AssertionError(name)
        checks.append(name)

    def close(actual, expected, tolerance=1e-7):
        return math.isclose(actual, expected, abs_tol=tolerance, rel_tol=0)

    with native_host(args.exe) as h:
        def add(name):
            return h.edit("track.add", {"name": name, "kind": "audio"})["trackId"]

        def load(track, source, beat):
            return h.edit("audio.import", {"trackId": track, "path": str(source), "startBeat": beat})["clipId"]

        def size(clip_id, start, length):
            h.edit("clip.resize", {"clipId": clip_id, "startBeat": start, "lengthBeats": length})

        def clip(clip_id):
            return next(c for t in h.read()["tracks"] for c in t["clips"] if c["id"] == clip_id)

        def history():
            s = h.read()
            return stable([s["revision"], s["canUndo"], s["canRedo"], s["tracks"]])

        def reject(method, params, message, revision=None):
            before = history()
            try:
                h.client.call(method, params, expected_revision=before[0] if revision is None else revision)
            except RuntimeError as error:
                check(message.casefold() in str(error).casefold(), f"{method} rejects {message}")
            else:
                raise AssertionError(f"{method} accepted invalid edit: {params}")
            check(history() == before, "rejection preserves clip state, revision and history")

        def pair(left, right, **fields):
            return {"leftClipId": left, "rightClipId": right, **fields}

        left_file, right_file = (h.workspace / name for name in ("弦尾.wav", "下一句.wav"))
        tone(left_file, 220, 0)
        tone(right_file, 440, 1)
        track = add("接缝")
        left = load(track, left_file, 0)
        right = load(track, right_file, 1)
        size(left, 0, 2)
        size(right, 2, 3)
        initial = clip(left)
        check(initial["fadeInCurve"] == "linear" and initial["fadeOutCurve"] == "linear",
              "audio created before choosing a curve uses the linear default")
        h.edit("clip.audio_set", {"clipId": left, "fadeInEndBeat": 0.16, "fadeInCurve": "smooth"})
        h.edit("clip.audio_set", {"clipId": right, "fadeOutStartBeat": 4.84, "fadeOutCurve": "slow"})
        check(close(clip(left)["fadeInMs"], 80) and close(clip(right)["fadeOutMs"], 80), "handle beats write exact fade durations")
        check(clip(left)["fadeInCurve"] == "smooth" and clip(right)["fadeOutCurve"] == "slow", "individual curves are stored")
        reject("clip.audio_set", {"clipId": left, "fadeInEndBeat": 1, "fadeInMs": 500}, "duration or an edge beat")
        reject("clip.audio_set", {"clipId": left, "fadeOutStartBeat": 2.5}, "stay inside")
        reject("clip.audio_set", {"clipId": left, "fadeInCurve": "bad", "gainDb": -6}, "Unknown fade curve")
        before = [clip(left), clip(right)]
        assets = [Path(c["file"]) for c in before]
        hashes = [hashlib.sha256(path.read_bytes()).hexdigest() for path in assets]
        _, (rate, dry) = h.render(6)
        payload = pair(right, left, lengthMs=200, curve="linear")
        state = history()
        preview = h.read("clip.crossfade_preview", payload)
        check(history() == state, "preview never edits the project")
        check(preview["leftClipId"] == left and preview["rightClipId"] == right, "clip IDs can be supplied in either order")
        check(close(preview["startSeconds"], .9) and close(preview["endSeconds"], 1.1), "adjacent clips expand around their original cut")
        reject("clip.crossfade", payload, "Project changed", revision=state[0] - 1)
        check(h.edit("clip.crossfade", payload) == preview, "apply matches the preview")
        a, b = clip(left), clip(right)
        check(close(a["lengthBeats"], 2.2) and close(b["startBeat"], 1.8) and close(b["offsetBeats"], .8),
              "only the joined edges change and the right source phase is preserved")
        check(close(a["fadeOutStartBeat"], 1.8) and close(b["fadeInEndBeat"], 2.2) and close(a["fadeOutMs"], 200),
              "the two inner fade endpoints coincide with the overlap")
        check(close(a["fadeInMs"], 80) and close(b["fadeOutMs"], 80) and a["fadeInCurve"] == "smooth" and b["fadeOutCurve"] == "slow",
              "the untouched outer fades retain their lengths and shapes")
        _, (rate, linear) = h.render(6)
        interval = slice(round(.9 * rate) + 2, round(1.1 * rate) - 2)
        bounds = (round(.9 * rate) - 2, round(1.1 * rate) + 2)
        for index, frequency in enumerate((220, 440)):
            reference = amplitude(dry[index], rate, frequency, .4 if index == 0 else 1.5, .1)
            midpoint = amplitude(linear[index], rate, frequency, .975, .05) / reference
            metrics[f"linear_midpoint_{index}"] = midpoint
            check(close(midpoint, .5, .004), f"equal-gain WAV midpoint follows channel {index + 1}'s linear curve")
            check(dry[index][:bounds[0]] == linear[index][:bounds[0]] and dry[index][bounds[1]:] == linear[index][bounds[1]:],
                  "audio outside the junction is sample-identical")
        check(stable([clip(left), clip(right)]) == stable([a, b]), "rendering leaves the crossfade editable")
        h.edit("edit.undo")
        check(stable([clip(left), clip(right)]) == stable(before), "one undo restores both edges and both fade settings")
        h.edit("edit.redo")
        check(stable([clip(left), clip(right)]) == stable([a, b]), "one redo restores the crossfade")
        overlap = h.edit("clip.crossfade", pair(left, right, curve="equal_power"))
        check(close(overlap["lengthMs"], 200) and close(clip(right)["startBeat"], 1.8), "existing overlap can change curve in place")
        _, (rate, power) = h.render(6)
        for index, frequency in enumerate((220, 440)):
            reference = amplitude(dry[index], rate, frequency, .4 if index == 0 else 1.5, .1)
            midpoint = amplitude(power[index], rate, frequency, .975, .05) / reference
            metrics[f"power_midpoint_{index}"] = midpoint
            check(close(midpoint, math.sqrt(.5), .007), f"equal-power WAV midpoint follows channel {index + 1}'s sine curve")
            check(power[index][interval] != linear[index][interval], "curve selection changes the rendered audio")
        before_split = [clip(left), clip(right)]
        _, split = h.edit("clip.split", {"clipId": left, "beat": 1.96})["clipIds"]
        check(close(clip(left)["fadeOutMs"], 80) and close(clip(split)["fadeOutMs"], 120),
              "splitting inside a crossfade keeps complementary portions of the outgoing curve")
        _, (_, sliced) = h.render(6)
        split_delta = max(abs(a - b) for original, fragments in zip(power, sliced) for a, b in zip(original, fragments))
        metrics["split_max_sample_delta"] = split_delta
        check(split_delta <= 2e-6, "splitting within the crossfade preserves the rendered waveform")
        h.edit("edit.undo")
        check(stable([clip(left), clip(right)]) == stable(before_split), "undo of a split restores the original crossfade envelope")
        h.edit("project.save")
        project = h.read()["projectPath"]
        saved = [clip(left), clip(right)]
        h.edit("project.open", {"path": project})
        check(stable([clip(left), clip(right)]) == stable(saved), "saved geometry, source phase and curves survive reopening")
        _, (_, reopened) = h.render(6)
        check(reopened == power, "reopened equal-power mix is sample-identical")
        check(hashes == [hashlib.sha256(path.read_bytes()).hexdigest() for path in assets], "source files are byte-identical")
        shorter = h.edit("clip.crossfade", pair(left, right, lengthMs=60))
        check(close(shorter["startSeconds"], .97) and close(shorter["endSeconds"], 1.03), "existing overlap can be resized around its midpoint")
        hard = h.edit("clip.crossfade", pair(left, right, lengthMs=0))
        check(close(hard["startSeconds"], 1) and clip(left)["fadeOutMs"] == 0 and clip(right)["fadeInMs"] == 0,
              "zero explicitly restores a cut at the overlap midpoint")
        check(h.render(6)[1][1] == dry, "restoring the original cut reproduces the initial WAV")

        short_track = add("片段余量")
        last = load(short_track, left_file, 0)
        upcoming = load(short_track, right_file, 4)
        reject("clip.crossfade_preview", pair(last, upcoming), "unused source audio")
        reject("clip.crossfade_preview", pair(left, upcoming), "same track")
        size(upcoming, 4.1, 3)
        reject("clip.crossfade_preview", pair(last, upcoming), "Bring the two clips together")
        size(last, 0, 3.8)
        size(upcoming, 4, 3.3)
        h.edit("clip.move", {"clipId": upcoming, "startBeat": 3.8})
        limited = h.read("clip.crossfade_preview", pair(last, upcoming, lengthMs=500))
        check(limited["clamped"] and close(limited["lengthMs"], 100) and close(limited["startBeat"], 3.8),
              "one-sided source handles limit extension without shifting the visible audio")
        overlap_track = add("第三段")
        outer = load(overlap_track, left_file, 0)
        inner = load(overlap_track, right_file, 2)
        reject("clip.crossfade_preview", pair(outer, inner, curve="smooth"), "equal-gain")
        middle = load(overlap_track, right_file, 1)
        reject("clip.crossfade_preview", pair(outer, inner), "third audio clip")
        size(middle, 1, .5)
        reject("clip.crossfade_preview", pair(outer, middle), "without containment")

        warped = add("变速接缝")
        w_left, w_right = load(warped, left_file, 4), load(warped, right_file, 5)
        anchors = [{"sourceSeconds": 0, "targetBeat": 0}, {"sourceSeconds": 1, "targetBeat": 1.6},
                   {"sourceSeconds": 2, "targetBeat": 4}]
        for item in (w_left, w_right):
            h.edit("warp.enable", {"clipId": item, "sourceBpm": 120})
            h.edit("warp.set", {"clipId": item, "anchors": anchors})
        size(w_left, 4, 2)
        size(w_right, 6, 2.5)
        h.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 120, "transition": "step"},
            {"beat": 4, "bpm": 115, "transition": "linear"}, {"beat": 9, "bpm": 160, "transition": "step"}]})
        original_warp = h.read("warp.get", {"clipId": w_right})
        junction = h.edit("clip.crossfade", pair(w_left, w_right, lengthMs=140))
        new_warp = h.read("warp.get", {"clipId": w_right})
        check(junction["startBeat"] < 6 < junction["endBeat"] and close(junction["lengthMs"], 140),
              "Warp crossfade fits a time duration inside a tempo ramp")
        check(new_warp["anchors"] == original_warp["anchors"] and close(new_warp["sourceEnd"], original_warp["sourceEnd"])
              and close(new_warp["offsetBeats"], original_warp["offsetBeats"] + junction["startBeat"] - 6),
              "Warp extension changes the visible head while preserving anchors and the source phase at the other edge")
        h.edit("track.solo", {"trackId": warped, "enabled": True})
        _, (rate, warped_wav) = h.render(9)
        around_middle = (junction["startSeconds"] + junction["endSeconds"]) / 2 - .02
        warped_levels = [amplitude(channel, rate, frequency, around_middle, .04)
                         for channel, frequency in zip(warped_wav, (220, 440))]
        metrics["warped_crossfade_amplitudes"] = warped_levels
        check(all(level > .02 for level in warped_levels), "the tempo-ramped overlap actually renders both pitched sources")

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics}))


if __name__ == "__main__":
    main()
