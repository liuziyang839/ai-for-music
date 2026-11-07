"""Reorder real projects and verify the material on each side of the cuts."""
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
from test_tempo_map import point
from test_v3 import ROOT, native_host, pcm, rms, stable


def tone_file(path, frequency, seconds):
    frames = round(48000 * seconds)
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, 2, 48000, 0, "NONE", "not compressed"))
        wav.writeframes(b"".join(struct.pack("<h", round(14000 * math.sin(2 * math.pi * frequency * i / 48000)))
                                 for i in range(frames)))


def bounds(clip):
    return round(clip["startBeat"], 7), round(clip["startBeat"] + clip["lengthBeats"], 7)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, measurements = [], {}
    state_keys = ("tracks", "tempoMap", "timeSignatureMap", "markers", "punch", "loop", "positionSeconds")

    def check(ok, message):
        if not ok:
            raise AssertionError(message)
        checks.append(message)

    def marker(host, name, start, end=None):
        return host.edit("marker.set", {"name": name, "startBeat": start, "endBeat": end})

    def payload(mark, operation, destination):
        return {"markerId": mark["id"], "operation": operation, "beforeBeat": destination}

    def location(host, beats):
        return host.read("tempo.convert", {"beats": beats})

    def reject(host, method, params, error, *, revision=None):
        old = host.read()
        actual_revision = (old["revision"] if revision is None else revision) if method != "section.preview" else None
        result = host.client.request(method, params, expected_revision=actual_revision)
        check(not result["ok"] and error in result["error"], f"{method} rejects {error}")
        new = host.read()
        keys = tuple(key for key in state_keys if key != "positionSeconds") + ("revision", "undo", "redo")
        check(all(stable(old[k]) == stable(new[k]) for k in keys), "rejected rearrangement changes no musical state or history")

    with native_host(args.exe) as host:
        audio = host.edit("track.add", {"name": "A sustained waveform", "kind": "audio"})["trackId"]
        midi = host.edit("track.add", {"name": "Held MIDI note", "kind": "instrument"})["trackId"]
        host.edit("track.mute", {"trackId": midi, "enabled": True})
        for track in ("master", audio):
            host.edit("track.gain", {"trackId": track, "db": 0})
        path = host.workspace / "Fade through the cuts.wav"
        tone_file(path, 137, 6)
        clip_id = host.edit("audio.import", {"trackId": audio, "path": str(path), "startBeat": 0})["clipId"]
        host.edit("clip.audio_set", {"clipId": clip_id, "fadeInMs": 1700, "fadeOutMs": 1750})
        midi_id = host.edit("midi.add", {"trackId": midi, "startBeat": 0, "lengthBeats": 12, "midiChannel": 3, "notes": [
            {"pitch": 60, "startBeat": 1.5, "lengthBeats": 1.5, "velocity": 90},
            {"pitch": 64, "startBeat": 4.5, "lengthBeats": 0.5, "velocity": 100},
        ]})["clipId"]
        section = marker(host, "副歌", 4, 9)
        cross = marker(host, "跨界参考", 1, 3)
        locator = marker(host, "副歌入口", 4)
        host.edit("transport.loop", {"enabled": True, "startBeat": 4, "endBeat": 9})
        host.edit("transport.punch", {"enabled": False, "startBeat": 1, "endBeat": 3})
        host.edit("transport.seek", {"beat": 10})
        baseline = host.render(12)[1]
        old = host.read()
        request = payload(section, "move", 2)
        preview = host.read("section.preview", request)
        check(preview["startBeat"] == 2 and preview["endBeat"] == 7 and preview["splitClips"] == 2
              and preview["newClips"] == 6 and preview["addedMarkers"] == 1,
              "preview reports the target, split clips and crossing marker")
        check(host.read()["revision"] == old["revision"] and host.read()["undo"] == old["undo"], "preview is read only")
        reject(host, "section.apply", request, "Project changed", revision=old["revision"] - 1)
        reject(host, "section.apply", payload(section, "move", 5), "outside the current section")
        reject(host, "section.preview", payload(locator, "copy", 12), "range marker")

        result = host.edit("section.apply", request)
        state = host.read()
        check(all(result[k] == preview[k] for k in preview) and result["marker"]["id"] == section["id"],
              "apply matches its preview and preserves the moved section ID")
        check(state["positionBeats"] == 2 and state["loop"] == {"enabled": True, "startBeat": 2, "endBeat": 7},
              "cursor and a contiguous loop follow the selected section")
        check(state["punch"]["startBeat"] == 1 and state["punch"]["endBeat"] == 3,
              "a punch range split by the move retains its original locators")
        moved = {m["id"]: m for m in state["markers"]}
        check(moved[locator["id"]]["startBeat"] == 2 and moved[cross["id"]]["endBeat"] == 2
              and any(m["startBeat"] == 7 and m["endBeat"] == 8 for m in state["markers"]),
              "point markers travel and disjoint range fragments stay separately editable")
        clips = host.track(audio)["clips"]
        check([bounds(c) for c in clips] == [(0, 2), (2, 7), (7, 9), (9, 12)]
              and clips[0]["id"] == clip_id and len({c["id"] for c in clips}) == 4
              and len({c["file"] for c in clips}) == 1, "each cut has an independent clip referencing one original WAV")
        notes = host.track(midi)["clips"]
        check(notes[0]["id"] == midi_id and [n["midiChannel"] for n in notes] == [3] * 4
              and notes[0]["notes"][0]["lengthBeats"] == 0.5 and notes[2]["notes"][0]["startsBeforeClip"]
              and notes[2]["notes"][0]["lengthBeats"] == 1.0, "a held MIDI note keeps its visible pieces and channel")
        mixed = host.render(12)[1]
        rate = mixed[0]
        segments = [(0, 1), (2, 4.5), (1, 2), (4.5, 6)]
        predicted = (rate, [sum((channel[round(a * rate):round(b * rate)] for a, b in segments), [])
                            for channel in baseline[1]])
        delta = max_difference(predicted, mixed)
        measurements["permuted_fade_max_delta"] = delta
        check(delta < 0.001, "rendered audio preserves the fade envelopes on both sides of the cuts")
        host.edit("edit.undo")
        check(all(stable(host.read()[key]) == stable(old[key]) for key in state_keys), "one undo restores all project data and transport")
        check(max_difference(baseline, host.render(12)[1]) == 0, "undo restores the original waveform sample for sample")
        host.edit("edit.redo")
        check(max_difference(mixed, host.render(12)[1]) == 0, "redo restores the exact rearranged waveform")
        host.edit("edit.undo")

        result = host.edit("section.apply", payload(section, "copy", 12))
        check(result["marker"]["id"] != section["id"] and (result["startBeat"], result["endBeat"]) == (12, 17),
              "copy adds a new section at the requested original insertion point")
        check([bounds(c) for c in host.track(audio)["clips"]] == [(0, 12), (12, 17)]
              and host.track(audio)["clips"][0]["id"] == clip_id, "a copy at the end leaves the original clip intact")
        repeated = host.render(17)[1]
        check(max(abs(a - b) for a, b in zip(repeated[1][0][6 * rate:], baseline[1][0][2 * rate:round(4.5 * rate)])) < 0.001,
              "the appended copy renders just the original phrase")
        host.edit("project.save")
        saved = host.read()
        host.edit("project.new")
        host.edit("project.open", {"path": saved["projectPath"]})
        check(all(stable(host.read()[key]) == stable(saved[key]) for key in state_keys if key != "positionSeconds")
              and max_difference(repeated, host.render(17)[1]) == 0, "reopened projects retain clips, source fades and section ranges")

    with native_host(args.exe) as host:
        host.edit("tempo.replace", {"points": [point(0, 120), point(2, 100, "linear"), point(12, 180, "linear"),
                                                point(16, 120), point(20, 150)]})
        host.edit("timesig.set", {"beat": 4, "numerator": 7, "denominator": 8})
        host.edit("timesig.set", {"beat": 10.25, "numerator": 5, "denominator": 8})
        host.edit("timesig.set", {"beat": 16, "numerator": 3, "denominator": 4})
        audio = host.edit("track.add", {"name": "Comp and fader", "kind": "audio"})["trackId"]
        midi = host.edit("track.add", {"name": "Cross-ramp MIDI", "kind": "instrument"})["trackId"]
        host.edit("track.mute", {"trackId": midi, "enabled": True})
        for track in ("master", audio):
            host.edit("track.gain", {"trackId": track, "db": 0})
        for frequency in (220, 330):
            sine(host.workspace / f"{frequency}.wav", frequency)
        comp_id = host.edit("audio.import", {"trackId": audio, "path": str(host.workspace / "220.wav"), "startBeat": 3})["clipId"]
        comp_id = host.edit("takes.import", {"clipId": comp_id, "path": str(host.workspace / "330.wav")})["clipId"]
        host.edit("takes.choose", {"clipId": comp_id, "takeId": 2, "startBeat": 4.5, "endBeat": 6.25})
        host.edit("automation.set", {"trackId": audio, "param": "volume", "points": [
            {"beat": 0, "value": 0.65}, {"beat": 5, "value": 0.9}, {"beat": 11.75, "value": 0.55},
            {"beat": 14, "value": 0.65}, {"beat": 21, "value": 0.74},
        ]})
        host.edit("midi.add", {"trackId": midi, "startBeat": 4, "lengthBeats": 10, "notes": [
            {"pitch": 57, "startBeat": 2, "lengthBeats": 0.35, "velocity": 106},
            {"pitch": 62, "startBeat": 9, "lengthBeats": 0.35, "velocity": 106},
        ]})
        section = marker(host, "变速主歌", 5.5, 11.75)
        reject(host, "section.preview", payload(section, "move", 2 + 1 / 3840), "too close to a tempo point")
        old_beats = [0.25, 4.25, 5.55, 6, 7.25, 10.5, 11.74, 11.75, 12.5, 16.125, 19.49, 19.5, 23]
        new_beats = [b if b < 5.5 or b >= 19.5 else b + 7.75 if b < 11.75 else b - 6.25 for b in old_beats]
        old_map = location(host, old_beats)
        original_slices = [0, 5.5, 11.75, 19.5]
        start_times = {p["beat"]: p["seconds"] for p in location(host, original_slices)}
        baseline = host.render(24)[1]
        old = host.read()
        result = host.edit("section.apply", payload(section, "move", 19.5))
        check((result["startBeat"], result["endBeat"]) == (13.25, 19.5),
              "moving later accounts for the closed original gap")
        after = host.read()
        check(any("endBpm" in p for p in after["tempoMap"]), "a cut ramp stores its independent endpoint")
        new_map = location(host, new_beats)
        max_bpm = max(abs(a["bpm"] - b["bpm"]) for a, b in zip(old_map, new_map))
        measurements["permuted_bpm_max_error"] = max_bpm
        check(max_bpm < 1e-8, "both sides of each splice retain their original local tempo")
        target_times = {p["beat"]: p["seconds"] for p in location(host, [0, 5.5, 13.25, 19.5])}
        for source, target in zip(old_map, new_map):
            beat = source["beat"]
            from_beat, to_beat = (0, 0) if beat < 5.5 else (5.5, 13.25) if beat < 11.75 else (11.75, 5.5) if beat < 19.5 else (19.5, 19.5)
            assert abs((source["seconds"] - start_times[from_beat]) - (target["seconds"] - target_times[to_beat])) < 1e-8
        check(True, "retimed pieces keep their elapsed duration even inside ramps")
        meters = {(p["beat"], p["numerator"], p["denominator"]) for p in after["timeSignatureMap"]}
        check((13.25, 7, 8) in meters and (15.25, 7, 8) in meters and (18, 5, 8) in meters,
              "mixed meter travels and the first original downbeat is restored after a short bar")
        arranged_notes = [round(c["startBeat"] + n["startBeat"], 6) for c in host.track(midi)["clips"] for n in c["notes"]]
        check(arranged_notes == [6.75, 13.75], "trimmed MIDI note onsets agree with the permuted beats")
        comp_parts = host.track(audio)["clips"]
        check(len(comp_parts) == 2 and all(c.get("takeStack") and len(c["takeStack"]["takes"]) == 2 for c in comp_parts),
              "splitting a comp keeps alternate takes on both editable pieces")
        new_mix = host.render(24)[1]
        sr = new_mix[0]
        t = old_map[2]["seconds"] + 0.06
        u = new_map[2]["seconds"] + 0.06
        before_amp = amplitude(baseline[1][0], sr, 330, t, 0.075)
        after_amp = amplitude(new_mix[1][0], sr, 330, u, 0.075)
        measurements["automated_comp_amplitude_delta"] = abs(before_amp - after_amp)
        check(before_amp > 0.09 and abs(before_amp - after_amp) < 0.008,
              f"the moved alternate take and its fader automation match ({before_amp:.6f} → {after_amp:.6f})")
        automation = host.track(audio)["automation"][0]["points"]
        seam_values = [p["value"] for p in automation if abs(p["beat"] - 13.25) < 1e-7]
        check(len(seam_values) == 2 and abs(seam_values[0] - seam_values[1]) > 0.04,
              "automation preserves distinct incoming and outgoing values at a splice")

        stem = wait_for_job(host.client, host.edit("render.stems", {"mode": "tracks", "trackIds": [midi],
            "startBeat": 0, "endBeat": 24, "includeMix": False})["jobId"])
        sr, channels = float_wav(stem["files"][0]["path"])
        midi_render = channels[::2]
        for place in location(host, [6.75, 13.75]):
            at = place["seconds"]
            assert rms(midi_render[round((at - 0.022) * sr):round((at - 0.005) * sr)]) < 0.001
            assert rms(midi_render[round((at + 0.012) * sr):round((at + 0.048) * sr)]) > 0.01
        check(True, "actual MIDI playback agrees with both visible onsets after the move")
        host.edit("edit.undo")
        check(all(stable(host.read()[key]) == stable(old[key]) for key in state_keys),
              "undo restores the old ramps, comp offsets and fader automation")

        copy = host.edit("section.apply", payload(section, "copy", 8))
        parts = host.track(audio)["clips"]
        copied_comp = next(c for c in parts if abs(c["startBeat"] - 8) < 1e-6)
        check(copy["marker"]["id"] != section["id"] and copied_comp["id"] != comp_id
              and [t["file"] for t in copied_comp["takeStack"]["takes"]] ==
                  [t["file"] for t in next(c for c in parts if c["id"] == comp_id)["takeStack"]["takes"]],
              "inserting inside the source makes independent comp clips without duplicating media")
        stack = host.read("takes.get", {"clipId": comp_id})
        host.edit("takes.choose", {"clipId": copied_comp["id"], "takeId": 1})
        check(host.read("takes.get", {"clipId": comp_id}) == stack, "editing the copied take leaves the original selections intact")
        exported = wait_for_job(host.client, host.edit("render.start", {"markerId": copy["marker"]["id"]})["jobId"])
        check(len(pcm(exported["path"])[1][0]) > 1000, "the copied marker still drives a real section export")
        host.edit("transport.play")
        reject(host, "section.apply", payload(copy["marker"], "copy", 0), "Stop playback")
        host.edit("transport.stop")
        host.edit("project.save")
        saved = host.read()
        mapping = location(host, [5.5, 8, 10.125, 14.25, 16, 24])
        host.edit("project.open", {"path": saved["projectPath"]})
        check(stable(location(host, [5.5, 8, 10.125, 14.25, 16, 24])) == stable(mapping)
              and all(stable(host.read()[key]) == stable(saved[key]) for key in state_keys if key != "positionSeconds"),
              "a reopened spliced project retains ramp endpoints, meters, automation and take selections")

    print(json.dumps({"ok": True, "checksPassed": len(checks), "checks": checks, "measurements": measurements}, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
