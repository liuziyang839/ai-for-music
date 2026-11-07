"""Exercise real hosted loop recording and measure the selected takes in WAVs."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import wave

from integration import wait_for_job
from test_routing import amplitude, sine
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until


def constant(path, level, seconds=2):
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, 2, 48000, 0, "NONE", "not compressed"))
        wav.writeframes(struct.pack("<h", level) * round(seconds * 48000))


def max_difference(first, second):
    assert first[0] == second[0] and len(first[1]) == len(second[1])
    return max(abs(a - b) for left, right in zip(first[1], second[1]) for a, b in zip(left, right))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--legacy-exe", type=Path, help="Optional pre-comp executable to record a legacy project")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(value, message):
        if not value:
            raise AssertionError(message)
        checks.append(message)

    def reject(host, method, payload, reason):
        before = host.read()
        response = host.client.request(method, payload, expected_revision=before["revision"])
        after = host.read()
        check(not response["ok"] and reason in response["error"], f"{method} rejects {reason}")
        check(all(stable(before[k]) == stable(after[k]) for k in ("tracks", "undo", "redo", "revision")),
              "rejected action preserves project and history")

    with native_host(args.exe) as host:
        track = host.edit("track.add", {"name": "Vocal 声部", "kind": "audio"})["trackId"]
        for target in ("master", track):
            host.edit("track.gain", {"trackId": target, "db": 0})
        for hz in (220, 330):
            sine(host.workspace / f"{hz}.wav", hz)
        original = host.edit("audio.import", {"trackId": track, "path": str(host.workspace / "220.wav"), "startBeat": 2})["clipId"]
        clean = host.render(8)[1]
        clip = host.edit("takes.import", {"clipId": original, "path": str(host.workspace / "330.wav"), "name": "Alternate"})["clipId"]
        stack = lambda: host.read("takes.get", {"clipId": clip})
        check(len(stack()["takes"]) == 2 and [t["name"] for t in stack()["takes"]] == ["220", "Alternate"],
              "import adds independent source audio without selecting it")
        check(max_difference(clean, host.render(8)[1]) == 0, "conversion preserves the original audio at a nonzero start")
        host.edit("takes.choose", {"clipId": clip, "takeId": 2, "startBeat": 3.5, "endBeat": 5})
        comp = stack()
        check([(r["startBeat"], r["endBeat"], r["takeId"]) for r in comp["sections"]] ==
              [(2, 3.5, 1), (3.5, 5, 2), (5, 6, 1)], "the range replaces just the chosen part")
        chosen = host.render(8)[1]
        sr, (left, _) = chosen
        for at, wanted in ((1.15, 220), (2.05, 330), (2.65, 220)):
            other = 330 if wanted == 220 else 220
            check(amplitude(left, sr, wanted, at, 0.1) > 0.105 and amplitude(left, sr, other, at, 0.1) < 0.001,
                  f"only the selected {wanted} Hz take sounds at {at} s")
        check(len(host.read("audio.peaks", {"clipId": clip, "points": 64})["peaks"]) == 128
              and len(host.read("audio.peaks", {"clipId": clip, "takeId": 2, "points": 32})["peaks"]) == 64,
              "main and individual lanes expose aligned audio peaks")
        host.edit("edit.undo")
        check(max_difference(clean, host.render(8)[1]) == 0, "undo restores audio as well as selection")
        host.edit("edit.redo")
        check(stable(stack()) == stable(comp) and max_difference(chosen, host.render(8)[1]) == 0,
              "redo restores the same sections and audio")
        host.edit("clip.audio_set", {"clipId": clip, "gainDb": -6})
        quieter = host.render(8)[1]
        gain_ratio = rms(quieter[1][0]) / rms(left)
        check(abs(gain_ratio - 0.501187) < 0.001, "clip gain applies once to the composite playback")
        measurements["clip_gain_ratio"] = gain_ratio
        host.edit("clip.split", {"clipId": clip, "beat": 4.2})
        clips = host.track(track)["clips"]
        check(len(clips) == 2 and all(c.get("takeStack") for c in clips), "splitting keeps a take stack on each half")
        check(max_difference(quieter, host.render(8)[1]) == 0, "the split neither drops nor doubles samples")
        host.edit("edit.undo")
        host.edit("clip.move", {"clipId": clip, "startBeat": 6})
        moved = host.render(12)[1]
        check(abs(amplitude(moved[1][0], sr, 330, 4.05, 0.1) - 0.1068113 * gain_ratio) < 0.001,
              "the selected source follows the moved clip")
        host.edit("edit.undo")
        host.edit("tempo.set", {"bpm": 90})
        tempo_delta = max_difference(quieter, host.render(6)[1])
        check(tempo_delta == 0, "changing project tempo preserves absolute take timing and audio")
        measurements["tempo_max_delta"] = tempo_delta
        host.edit("edit.undo")
        check(host.read()["bpm"] == 120 and max_difference(quieter, host.render(8)[1]) == 0,
              "undo restores tempo and comp playback together")
        copy = host.workspace / "Comp Copy"
        host.edit("project.save_as", {"path": str(copy)})
        check(all(Path(t["file"]).is_relative_to(copy) and Path(t["file"]).is_file() for t in stack()["takes"]),
              "Save As relinks all alternatives to the copied media")
        check(max_difference(quieter, host.render(8)[1]) == 0, "the copied project renders the same comp")
        freeze = host.edit("track.freeze", {"trackId": track})["jobId"]
        wait_for_job(host.client, freeze)
        check(max_difference(quieter, host.render(8)[1]) == 0, "the freeze workflow renders the selected takes")
        host.edit("track.unfreeze", {"trackId": track})
        check(stable(stack()["sections"]) == stable(comp["sections"]), "thaw restores the editable stack and selections")

        host.edit("project.new")
        track = host.edit("track.add", {"name": "Transition", "kind": "audio"})["trackId"]
        for target in ("master", track):
            host.edit("track.gain", {"trackId": target, "db": 0})
        for level in (7000, -7000):
            constant(host.workspace / f"{level}.wav", level)
        clip = host.edit("audio.import", {"trackId": track, "path": str(host.workspace / "7000.wav"), "startBeat": 0})["clipId"]
        clip = host.edit("takes.import", {"clipId": clip, "path": str(host.workspace / "-7000.wav")})["clipId"]
        host.edit("takes.choose", {"clipId": clip, "takeId": 2, "startBeat": 2, "endBeat": 4})
        def seam_step():
            rate, samples = host.render(4)[1]
            edge = samples[0][rate - 480:rate + 480]
            return max(abs(a - b) for a, b in zip(edge, edge[1:]))
        faded = seam_step()
        host.edit("takes.crossfade_set", {"clipId": clip, "milliseconds": 0})
        hard = seam_step()
        check(hard > 0.4 and faded < hard / 20, "an 8 ms crossfade smooths the actual sample transition")
        measurements.update(hard_seam_step=hard, faded_seam_step=faded)

    def recorded_frames(host, length):
        start = host.metrics().get("frames", 0)
        wait_until(lambda: host.metrics().get("frames", 0) >= start + length, "The hosted recording input stopped", timeout=12)

    with native_host(args.exe, inputs=True) as host:
        inputs = wait_until(lambda: host.read()["inputs"] if len(host.read()["inputs"]) >= 3 else None, "Hosted inputs are unavailable")
        tracks = [host.edit("track.add", {"name": label, "kind": "audio"})["trackId"] for label in ("Vocal", "Reference")]
        for track, label in zip(tracks, ("Test sine", "Test silence")):
            audio = next(i["id"] for i in inputs if i["name"] == label)
            host.edit("track.input", {"trackId": track, "inputId": audio})
            host.edit("track.arm", {"trackId": track, "enabled": True})
        host.edit("transport.loop", {"enabled": True, "startBeat": 2, "endBeat": 4})
        reject(host, "transport.record", {}, "at least 2 seconds")
        host.edit("transport.loop", {"enabled": True, "startBeat": 2, "endBeat": 6})
        host.edit("transport.seek", {"beat": 10})
        host.edit("transport.record")
        check(host.read()["recording"] and 1.9 <= host.read()["positionBeats"] < 3, "loop recording starts at the left locator")
        reject(host, "transport.loop", {"startBeat": 0}, "Stop recording")
        recorded_frames(host, 218400)
        host.edit("transport.stop")
        first, reference = [host.track(t)["clips"][0] for t in tracks]
        takes = first["takeStack"]["takes"]
        check(len(takes) == 3 and len(reference["takeStack"]["takes"]) == 3 and len({t["file"] for t in takes}) == 3,
              "two simultaneously armed audio tracks each store separate loop takes")
        check([t["endBeat"] for t in takes[:2]] == [6, 6] and 2.1 < takes[-1]["endBeat"] < 4,
              "a partial last pass exposes its shorter available range")
        check(rms(pcm(takes[0]["file"])[1][0]) > 0.08 and rms(pcm(reference["takeStack"]["takes"][0]["file"])[1][0]) < 1e-5,
              "the recorded takes contain audio from their actual assigned inputs")
        check(first["takeStack"]["sections"][0]["takeId"] == 2, "the last complete pass is the default selection")
        check(host.read()["undo"] == "Record", "recorded take stacks are part of the original Record action")
        host.edit("edit.undo")
        check(all(not host.track(t)["clips"] and host.track(t)["armed"] for t in tracks), "one undo removes both recordings and keeps their inputs armed")
        host.edit("edit.redo")
        check(host.track(tracks[0])["clips"][0]["id"] == first["id"], "redo restores the same take stack")
        host.edit("transport.record")
        recorded_frames(host, 110400)
        host.edit("transport.record")
        combined, = host.track(tracks[0])["clips"]
        check(combined["id"] == first["id"] and len(combined["takeStack"]["takes"]) == 5
              and combined["takeStack"]["sections"] == first["takeStack"]["sections"],
              "a later pass appends alternatives and keeps the existing comp")
        clip = combined["id"]
        reject(host, "takes.choose", {"clipId": clip, "takeId": 3, "startBeat": 2, "endBeat": 6}, "beyond this take")
        host.edit("takes.choose", {"clipId": clip, "takeId": 3})
        sections = host.read("takes.get", {"clipId": clip})["sections"]
        check([s["takeId"] for s in sections] == [3, 2], "choosing a partial pass keeps the covered remainder")
        for track in tracks:
            host.edit("track.arm", {"trackId": track, "enabled": False})
        state = host.read()
        host.edit("takes.audition", {"clipId": clip, "takeId": 1})
        wait_until(lambda: host.metrics().get("peak", 0) > 0.025, "Take preview did not reach the hosted audio device")
        check(host.read()["takePreview"] == {"clipId": clip, "takeId": 1} and host.read()["revision"] == state["revision"]
              and host.read("takes.get", {"clipId": clip})["sections"] == sections, "preview is audible and leaves the comp and revision alone")
        host.edit("takes.audition_stop")
        check(host.read()["takePreview"] is None, "stopping preview releases the audio callback")
        path = state["projectPath"]
        host.edit("project.save")
        host.edit("project.open", {"path": path})
        check(stable(host.read("takes.get", {"clipId": clip})["sections"]) == stable(sections),
              "recorded selections persist on reopen")

    if args.legacy_exe:
        with native_host(args.legacy_exe, inputs=True) as old:
            wait_until(lambda: len(old.read()["inputs"]) >= 3, "Legacy hosted inputs are unavailable")
            track = old.edit("track.add", {"name": "Older Cycle", "kind": "audio"})["trackId"]
            old.edit("track.arm", {"trackId": track, "enabled": True})
            old.edit("transport.loop", {"enabled": True, "startBeat": 0, "endBeat": 4})
            old.edit("transport.record")
            recorded_frames(old, 119000)
            old.edit("transport.stop")
            path = old.read()["projectPath"]
            old.edit("project.save")
            original = old.render(4)[1]
        with native_host(args.exe) as host:
            host.edit("project.open", {"path": path})
            stack = host.track(track)["clips"][0]["takeStack"]
            check(len(stack["takes"]) >= 2 and stack["sections"][0]["takeId"] == 1,
                  "an older native take list is accessible and keeps its previously audible recording")
            check(max_difference(original, host.render(4)[1]) < 1e-5, "legacy conversion reproduces the previously audible WAV")

    report = {"ok": True, "checksPassed": len(checks), "checks": checks, "measurements": measurements}
    (ROOT / ".runtime/takes-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
