"""Check the real timeline, audio graph and recording across tempo changes."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import struct
import wave

from integration import wait_for_job
from test_routing import amplitude, sine
from test_stems import float_wav
from test_takes import max_difference
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until


def point(beat, bpm, transition="step"):
    return {"beat": beat, "bpm": bpm, "transition": transition}


def expected(points, beat):
    seconds = 0
    for i, entry in enumerate(points):
        start, bpm = entry["beat"], entry["bpm"]
        following = points[i + 1] if i + 1 < len(points) else None
        end = following["beat"] if following else math.inf
        delta = min(beat, end) - start
        rate = (following["bpm"] - bpm) / (end - start) if following and entry["transition"] == "linear" else 0
        seconds += 60 * math.log1p(delta * rate / bpm) / rate if rate else 60 * delta / bpm
        if beat < end:
            return seconds, bpm + delta * rate
    raise AssertionError(beat)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--legacy-exe", type=Path, help="Pre-tempo-map app that already writes take stacks")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(ok, label):
        if not ok:
            raise AssertionError(label)
        checks.append(label)

    def replace(host, points):
        host.edit("tempo.replace", {"points": points})

    def convert(host, **kwargs):
        return host.read("tempo.convert", kwargs)

    def reject(host, method, params, reason, *, read_only=False):
        before = host.read()
        failed = host.client.request(method, params, expected_revision=None if read_only else before["revision"])
        check(not failed["ok"] and reason in failed["error"], f"{method} rejects {reason}")
        after = host.read()
        keys = ("tempoMap", "tracks", "loop", "punch", "revision", "undo", "redo")
        check(all(stable(before[k]) == stable(after[k]) for k in keys), "invalid request preserves project and history")

    def render_seconds(host, duration):
        job = wait_for_job(host.client, host.edit("render.start", {"seconds": duration})["jobId"])
        return pcm(job["path"])

    def musical_track(track):
        return stable({**track, "clips": [{key: value for key, value in clip.items()
                                           if key not in ("startSeconds", "lengthSeconds")} for clip in track["clips"]]})

    with native_host(args.exe) as host:
        state = host.read()
        check(len(state["tempoMap"]) == 1 and state["bpm"] == state["currentBpm"] == 120, "old-style projects expose an opening point")
        notes_at = [1, 4.5, 8, 13.5, 17, 21]
        track = host.edit("track.add", {"name": "Notes across tempo", "kind": "instrument"})["trackId"]
        clip = host.edit("midi.add", {"trackId": track, "startBeat": 0.25, "lengthBeats": 23.75, "notes": [
            {"pitch": 60, "startBeat": beat - 0.25, "lengthBeats": 0.2, "velocity": 100} for beat in notes_at
        ]})["clipId"]
        automation = [{"beat": beat, "value": level} for beat, level in [(0, 0.7), (4.5, 0.6), (12.5, 0.8), (22, 0.7)]]
        host.edit("automation.set", {"trackId": track, "param": "volume", "points": automation})
        host.edit("transport.loop", {"enabled": True, "startBeat": 4.5, "endBeat": 17})
        marker = host.edit("marker.set", {"name": "变速段落", "startBeat": 5.125, "endBeat": 17.25})
        host.edit("transport.seek", {"beat": 6.25})
        original = host.read()

        points = [point(0, 120), point(4, 90, "linear"), point(12, 150, "linear"), point(16, 60), point(20, 180)]
        replace(host, points[::-1])
        state = host.read()
        check([{k: p[k] for k in ("beat", "bpm", "transition")} for p in state["tempoMap"]] == points,
              "an unordered map is committed in beat order")
        check(musical_track(state["tracks"][0]) == musical_track(original["tracks"][0]),
              "MIDI clips, notes and automation keep their musical positions")
        check(stable(state["loop"]) == stable(original["loop"]) and state["markers"] == [marker],
              "loop and section locators keep their beats")
        check(abs(state["positionBeats"] - 6.25) < 1e-9 and abs(state["currentBpm"] - 106.875) < 1e-9,
              "playhead stays on its beat and reports the local BPM")
        host.edit("edit.undo")
        state = host.read()
        check(all(stable(state[k]) == stable(original[k]) for k in ("tracks", "tempoMap", "loop", "positionSeconds")),
              "one undo restores the whole map, loop, automation, clips and cursor time")
        host.edit("edit.redo")
        check(abs(host.read()["positionSeconds"] - expected(points, 6.25)[0]) < 1e-9, "redo restores the mapped playhead time")

        beats = [0, 3.25, 4, 4.5, 7, 11.75, 12, 13.5, 16, 16.5, 19.999, 20, 24]
        revision = host.read()["revision"]
        locations = convert(host, beats=beats)
        errors = [abs(place["seconds"] - expected(points, beat)[0]) for place, beat in zip(locations, beats)]
        metrics["time_max_error_seconds"] = max(errors)
        check(max(errors) < 1e-9 and all(abs(place["bpm"] - expected(points, beat)[1]) < 1e-9
                                       for place, beat in zip(locations, beats)), "native conversion integrates both ramps and exact jump boundaries")
        inverse = convert(host, seconds=[entry["seconds"] for entry in locations])
        check(max(abs(p["beat"] - beat) for p, beat in zip(inverse, beats)) < 1e-9 and host.read()["revision"] == revision,
              "elapsed seconds round-trip to beat positions without changing the edit")
        host.edit("timesig.set", {"beat": 6.25, "numerator": 7, "denominator": 8})
        host.edit("timesig.set", {"beat": 10.125, "numerator": 3, "denominator": 4})
        check(stable(convert(host, beats=beats)) == stable(locations), "meter changes inside a ramp leave its time and BPM intact")
        check(host.read()["meter"]["barStartBeat"] == 6.25, "a fractional-beat signature begins its bar during a ramp")

        rate, (left, _) = host.render(24)[1]
        for beat in notes_at:
            t = expected(points, beat)[0]
            assert rms(left[round((t - 0.025) * rate):round((t - 0.004) * rate)]) < 1e-4, (beat, "early")
            assert rms(left[round((t + 0.008) * rate):round((t + 0.028) * rate)]) > 0.002, (beat, "missing")
        check(True, "MIDI onsets in the rendered audio follow the native tempo map")
        duration = expected(points, marker["endBeat"])[0] - expected(points, marker["startBeat"])[0]
        frames = round(duration * 48000)
        named = wait_for_job(host.client, host.edit("render.start", {"markerId": marker["id"]})["jobId"])
        check(abs(len(pcm(named["path"])[1][0]) - frames) <= 1, "section mix renders the integrated duration")
        stems = wait_for_job(host.client, host.edit("render.stems", {"markerId": marker["id"], "trackIds": [track],
                                                                   "includeMix": True})["jobId"])
        check(abs(stems["frames"] - frames) <= 1 and len(stems["files"]) == 2
              and all(len(float_wav(file["path"])[1]) == 2 * stems["frames"] for file in stems["files"]),
              "named stems and reference mix have equal frame counts across both ramps")
        metrics["section_frames"] = stems["frames"]

        host.edit("tempo.set", {"beat": 3.75, "fromBeat": 4, "bpm": 92})
        check(host.read()["tempoMap"][1]["transition"] == "linear" and host.read()["tempoMap"][1]["beat"] == 3.75,
              "moving a point preserves its outgoing transition")
        host.edit("tempo.remove", {"beat": 12})
        check([p["beat"] for p in host.read()["tempoMap"]] == [0, 3.75, 16, 20], "removing a point rejoins adjacent segments")
        host.edit("edit.undo")
        host.edit("edit.undo")
        check(stable(convert(host, beats=beats)) == stable(locations), "undo restores the original curve")
        for method, params, reason in (
            ("tempo.remove", {"beat": 0}, "after beat 0"),
            ("tempo.set", {"beat": 5, "fromBeat": 0, "bpm": 120}, "opening tempo"),
            ("tempo.set", {"beat": 4, "fromBeat": 12, "bpm": 130}, "already exists"),
            ("tempo.set", {"beat": 4.0001, "bpm": 130}, "MIDI tick"),
            ("tempo.set", {"beat": 4, "bpm": 301}, "bpm"),
            ("tempo.replace", {"points": [point(1, 100)]}, "opening point"),
            ("tempo.replace", {"points": [point(0, 100), point(0, 150)]}, "MIDI tick"),
            ("tempo.replace", {"points": [point(0, 20), point(999999, 20)]}, "time limit"),
        ):
            reject(host, method, params, reason)
        reject(host, "tempo.convert", {"beats": [0], "seconds": [0]}, "Choose beats or seconds", read_only=True)
        host.edit("project.save")
        path = host.read()["projectPath"]
        host.edit("project.new")
        host.edit("project.open", {"path": path})
        check(stable(convert(host, beats=beats)) == stable(locations) and host.track(track)["clips"][0]["id"] == clip,
              "saved tempo maps reopen with the same timing and original clips")

    with native_host(args.legacy_exe or args.exe) as source:
        audio = source.edit("track.add", {"name": "Source-speed takes", "kind": "audio"})["trackId"]
        for target in (audio, "master"):
            source.edit("track.gain", {"trackId": target, "db": 0})
        for tone in (220, 330):
            sine(source.workspace / f"{tone}.wav", tone)
        clip = source.edit("audio.import", {"trackId": audio, "path": str(source.workspace / "220.wav"), "startBeat": 2})["clipId"]
        clip = source.edit("takes.import", {"clipId": clip, "path": str(source.workspace / "330.wav")})["clipId"]
        source.edit("takes.choose", {"clipId": clip, "takeId": 2, "startBeat": 3, "endBeat": 5})
        source.edit("project.save")
        before = render_seconds(source, 6)
        path = source.read()["projectPath"]

    with native_host(args.exe) as host:
        host.edit("project.open", {"path": path})
        points = [point(0, 120, "linear"), point(5, 180), point(8, 70)]
        replace(host, points)
        delta = max_difference(before, render_seconds(host, 6))
        metrics["comp_sample_max_delta"] = delta
        check(delta <= 2e-6, "saved take-stack slices and crossfades retain the original samples across a ramp and jump")
        host.edit("clip.move", {"clipId": clip, "startBeat": 5.5})
        pos = expected(points, 5.5)[0]
        comp = host.track(audio)["clips"][0]
        rate, (left, _) = render_seconds(host, 6)
        check(abs(comp["lengthSeconds"] - 2) < 1e-8 and amplitude(left, rate, 330, pos + 0.75, 0.1) > 0.1
              and amplitude(left, rate, 220, pos + 1.75, 0.1) > 0.1, "moving the comp across the jump preserves source duration and both takes")
        host.edit("edit.undo")
        check(max_difference(before, render_seconds(host, 6)) <= 2e-6, "undoing the move restores the exact comp")

        pulse = host.workspace / "Waveform pulse.wav"
        with wave.open(str(pulse), "wb") as wav:
            wav.setparams((1, 2, 48000, 0, "NONE", "not compressed"))
            wav.writeframes(bytes(96000) + struct.pack("<h", 15000) * 960 + bytes(48000 * 2 - 1920))
        wave_clip = host.edit("audio.import", {"trackId": audio, "path": str(pulse), "startBeat": 0})["clipId"]
        peaks = host.read("audio.peaks", {"clipId": wave_clip, "points": 256})["peaks"]
        first_bin = next(i for i, high in enumerate(peaks[1::2]) if high > 0.1)
        loc = convert(host, seconds=[1, 2])
        expected_bin = math.floor(256 * loc[0]["beat"] / loc[1]["beat"])
        check(abs(first_bin - expected_bin) <= 1 and abs(first_bin - 128) > 5,
              "waveform peaks place the pulse at the right beat during a ramp")

    with native_host(args.exe, inputs=True) as host:
        points = [point(0, 180, "linear"), point(8, 90), point(9, 140)]
        replace(host, points)
        host.edit("timesig.set", {"beat": 4, "numerator": 7, "denominator": 8})
        host.edit("transport.metronome", {"enabled": True, "accentBars": True})
        start_frame = wait_until(lambda: host.metrics().get("frames"), "Hosted audio device did not start")
        host.edit("transport.play")

        def pulses():
            return [p for p in host.metrics().get("pulses", []) if p["frame"] >= start_frame]

        click_beats = [0, 1, 2, 3] + [4 + i * 0.5 for i in range(11)]
        wait_until(lambda: len(pulses()) >= len(click_beats), "Tempo-ramp click pulses were missing", timeout=10)
        host.edit("transport.stop")
        heard = pulses()[:len(click_beats)]
        err = max(abs((p["frame"] - heard[0]["frame"]) / 48000 - expected(points, beat)[0])
                  for p, beat in zip(heard, click_beats))
        metrics["click_max_error_seconds"] = err
        check(err < 0.021, "metronome pulses follow the actual ramp with quarter- and eighth-note meter")
        host.edit("transport.metronome", {"enabled": False})

        track = host.edit("track.add", {"name": "Punch across tempo", "kind": "audio"})["trackId"]
        input_id = next(device["id"] for device in host.read()["inputs"] if device["name"] == "Test sine")
        host.edit("track.input", {"trackId": track, "inputId": input_id})
        host.edit("track.arm", {"trackId": track, "enabled": True})
        host.edit("transport.punch", {"enabled": True, "startBeat": 7.5, "endBeat": 9.5, "preRollBars": 1, "postRollBars": 0})
        host.edit("transport.record")
        reject(host, "tempo.set", {"bpm": 100}, "Stop recording")
        wait_until(lambda: not host.read()["recording"], "Automatic punch across tempo did not finish", timeout=10)
        (recorded,) = host.track(track)["clips"]
        check(abs(recorded["startBeat"] - 7.5) < 1e-6 and abs(recorded["startBeat"] + recorded["lengthBeats"] - 9.5) < 1e-6
              and abs(recorded["lengthSeconds"] - (expected(points, 9.5)[0] - expected(points, 7.5)[0])) < 1e-8,
              "punch records exactly the requested beats across both tempo transitions")

    print(json.dumps({"ok": True, "checksPassed": len(checks), "checks": checks, "measurements": metrics}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
