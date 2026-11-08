"""Exercise saved arrangement orders through the native graph and editable copies."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from integration import wait_for_job
from test_arrangement import tone_file
from test_routing import amplitude
from test_stems import float_wav
from test_tempo_map import point
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until
from test_warp import ANCHORS, import_audio, pulse_error


def read_times(host, *beats):
    return [point["seconds"] for point in host.read("tempo.convert", {"beats": list(beats)})]


def add_marker(host, name, start, end=None):
    return host.edit("marker.set", {"name": name, "startBeat": start, "endBeat": end})


def import_tone(host, track, name, beat, frequency, duration):
    file = host.workspace / f"{name}.wav"
    tone_file(file, frequency, duration)
    return host.edit("audio.import", {"trackId": track, "path": str(file), "startBeat": beat})["clipId"]


def save_chain(host, name, steps):
    return host.edit("chain.save", {"name": name, "steps": [{"markerId": marker["id"], "repeats": count} for marker, count in steps]})


def find_track(state, track_id):
    return next(track for track in state["tracks"] if track["id"] == track_id)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--instrument", type=Path)
    parser.add_argument("--effect", type=Path)
    args = parser.parse_args()
    checks, metrics = [], {}
    music_keys = ("tracks", "markers", "timeSignatureMap", "tempoMap", "loop", "punch", "positionSeconds")

    def check(condition, name):
        if not condition:
            raise AssertionError(name)
        checks.append(name)

    def reject(host, method, params, reason, *, read_only=False, stale=False):
        before = host.read()
        revision = before["revision"] - int(stale)
        response = host.client.request(method, params, expected_revision=None if read_only else revision)
        assert not response["ok"] and reason in response["error"], response
        after = host.read()
        check(all(stable(before[key]) == stable(after[key]) for key in (*music_keys, "chains", "revision", "undo", "redo")),
              f"{method} rejects {reason} without changing the project")

    with native_host(args.exe) as host:
        host.edit("tempo.replace", {"points": [point(0, 100, "linear"), point(4, 160), point(8, 80)]})
        host.edit("timesig.set", {"beat": 4, "numerator": 7, "denominator": 8})
        audio = host.edit("track.add", {"name": "Tones", "kind": "audio"})["trackId"]
        midi = host.edit("track.add", {"name": "Chased notes", "kind": "instrument"})["trackId"]
        host.edit("track.mute", {"trackId": midi, "enabled": True})
        for track in (audio, "master"):
            host.edit("track.gain", {"trackId": track, "db": 0})
        first, middle, next_part = read_times(host, 0, 4, 8)
        verse_id = import_tone(host, audio, "Verse", 0, 220, middle - first - 0.025)
        host.edit("clip.audio_set", {"clipId": verse_id, "fadeInMs": 850, "fadeOutMs": 250})
        chorus_id = import_tone(host, audio, "Chorus", 4, 330, next_part - middle - 0.12)
        import_tone(host, audio, "Excluded bridge", 8, 660, 1)
        take = host.workspace / "Chorus alternative.wav"
        tone_file(take, 495, 0.8)
        stack = host.edit("takes.import", {"clipId": chorus_id, "path": str(take)})
        host.edit("takes.choose", {"clipId": stack["clipId"], "takeId": stack["takeId"], "startBeat": 4, "endBeat": 5.25})
        host.edit("midi.add", {"trackId": midi, "startBeat": 0, "lengthBeats": 10, "midiChannel": 3, "notes": [
            {"pitch": 57, "startBeat": 1, "lengthBeats": 1.1, "velocity": 90},
            {"pitch": 62, "startBeat": 4.4, "lengthBeats": 1.8, "velocity": 105},
            {"pitch": 70, "startBeat": 8.5, "lengthBeats": 1, "velocity": 100}]})
        host.edit("automation.set", {"trackId": audio, "param": "volume", "points": [
            {"beat": 0, "value": 0.62}, {"beat": 2, "value": 0.7}, {"beat": 4, "value": 0.75},
            {"beat": 6, "value": 0.68}, {"beat": 9, "value": 0.72}]})
        verse = add_marker(host, "主歌", 1.5, 3.5)
        chorus = add_marker(host, "副歌", 4, 8)
        bridge = add_marker(host, "桥段", 8, 12)
        add_marker(host, "入口", 5.5)
        host.edit("transport.seek", {"beat": 8.5})
        host.edit("transport.loop", {"enabled": True, "startBeat": 8, "endBeat": 12})
        original = host.read()
        song_file = Path(original["projectPath"])
        order = save_chain(host, "演出版", [(chorus, 2), (verse, 1)])
        params = {"chainId": order["id"]}
        alt = save_chain(host, "短版", [(verse, 1), (bridge, 1)])
        check([c["name"] for c in host.read()["chains"]] == ["演出版", "短版"], "multiple named orders coexist")
        check(all(stable(host.read()[key]) == stable(original[key]) for key in music_keys), "saving orders leaves the source arrangement untouched")
        host.edit("edit.undo")
        check(host.read()["chains"] == [order], "one undo removes the last saved order")
        host.edit("edit.redo")
        check(host.read()["chains"] == [order, alt], "redo restores the alternate order")
        reject(host, "chain.save", {"name": order["name"], "steps": order["steps"]}, "already exists")
        reject(host, "chain.save", {**params, "name": order["name"], "steps": order["steps"]}, "Project changed", stale=True)
        reject(host, "chain.save", {"name": "Over limit", "steps": [{"markerId": chorus["id"], "repeats": 32}] * 9}, "256 occurrences")

        before = host.read()["revision"]
        plan = host.read("chain.preview", params)
        sections = plan["occurrences"]
        t1, t2 = read_times(host, verse["startBeat"], verse["endBeat"])
        length = 2 * (next_part - middle) + (t2 - t1)
        check([o["markerId"] for o in sections] == [chorus["id"], chorus["id"], verse["id"]], "each repeat is an ordered occurrence")
        check([o["startBeat"] for o in sections] == [0, 4, 8] and plan["endBeat"] == 10, "expanded order defines a new grid")
        check(abs(plan["seconds"] - length) < 1e-8, "last segment inside a ramp has its exact duration")
        check(host.read()["revision"] == before and plan["automationLanes"] == 1 and plan["markerCount"] == 5,
              "preview is read-only and counts carried automation and locators")
        host.edit("marker.set", {"markerId": chorus["id"], "name": "副歌新版"})
        check(host.read("chain.preview", params)["occurrences"][0]["name"] == "副歌新版", "order refers to the latest marker")
        host.edit("marker.remove", {"markerId": chorus["id"]})
        reject(host, "chain.preview", params, "Marker not found", read_only=True)
        host.edit("edit.undo")
        host.edit("edit.undo")
        host.edit("project.save")
        host.edit("project.open", {"path": str(song_file)})
        check(host.read("chain.preview", params) == plan and host.read()["chains"] == [order, alt], "saved orders survive project reopen")

        before = host.read()
        rendered = wait_for_job(host.client, host.edit("render.start", params)["jobId"])
        rate, (left, _) = pcm(rendered["path"])
        check(abs(len(left) - length * rate) <= 1, "chain mix has the planned sample count")
        for section in sections[:2]:
            start = section["startSeconds"]
            check(amplitude(left, rate, 495, start + 0.12, 0.19) > 0.12, "selected comp take plays in each chorus occurrence")
            check(amplitude(left, rate, 330, start + 0.67, 0.26) > 0.12, "original take resumes after the selected range")
        start = sections[-1]["startSeconds"]
        check(amplitude(left, rate, 220, start + 0.2, 0.25) > 0.12, "verse plays after the two choruses")
        check(amplitude(left, rate, 660, start + 0.2, 0.25) < 0.005, "unselected bridge is absent")
        check(all(stable(host.read()[key]) == stable(before[key]) for key in music_keys), "rendering keeps the source clips, automation, tempo and transport")
        stems = wait_for_job(host.client, host.edit("render.stems", {**params, "includeMix": True, "tailSeconds": 0.5,
                                                                   "trackIds": [audio], "sampleRate": 48000})["jobId"])
        check(stems["playbackOrder"]["chainId"] == order["id"] and stems["endBeat"] == 10, "stem manifest identifies the compiled playback order")
        check(abs(stems["frames"] - (length + 0.5) * rate) <= 1 and len(stems["files"]) == 2, "aligned stems include the requested tail")
        _, stereo = float_wav(stems["files"][0]["path"])
        stem_mix = stereo[::2]
        check(rms(stem_mix[-int(0.3 * rate):]) < 1e-6, "the extra tail is silent with this dry mix")
        check(max(abs(a - b) for a, b in zip(stem_mix, left)) < 5e-6, "stem reference and chain mix match")

        occupied = host.workspace / "Occupied"
        occupied.mkdir()
        sentinel = occupied / "keep.txt"
        sentinel.write_text("keep", encoding="utf-8")
        reject(host, "chain.flatten", {**params, "path": str(occupied)}, "destination must be empty")
        check(sentinel.read_text(encoding="utf-8") == "keep", "an occupied export folder is preserved")
        folder = host.workspace / "Independent take order"
        folder.mkdir()
        raw_edit = song_file.with_name("session.tracktionedit").read_bytes()
        copy = host.edit("chain.flatten", {**params, "path": str(folder)})
        check(host.read()["projectPath"] == str(song_file) and song_file.with_name("session.tracktionedit").read_bytes() == raw_edit,
              "saving a copy keeps the current project open and its saved file intact")
        check(copy["plan"] == plan and Path(copy["path"]).parent == folder, "copy uses the same validated plan")
        host.edit("project.open", {"path": copy["path"]})
        flattened = host.read()
        check(flattened["chains"] == [] and flattened["lengthBeats"] == 10, "editable project contains the new timeline and its full length")
        check(flattened["timeSignatureMap"][0]["numerator"] == 7 and abs(read_times(host, 10)[0] - length) < 1e-8,
              "flattened tempo and meter follow the source sections")
        clips = find_track(flattened, audio)["clips"]
        taken = [c for c in clips if c.get("takeStack")]
        check(len(taken) == 2 and len({clip["id"] for clip in taken}) == 2, "each repeated take comp remains independently editable")
        files = [Path(t["file"]) for clip in taken for t in clip["takeStack"]["takes"]]
        check(all(f.is_relative_to(folder / "Assets") and f.is_file() for f in files) and len(set(files)) == 2,
              "new project copies and reuses its own original take audio")
        notes = find_track(flattened, midi)["clips"]
        check(len(notes) == 3 and all(c["midiChannel"] == 3 for c in notes) and notes[-1]["notes"][0]["startsBeforeClip"],
              "MIDI channel and a note carried across the verse cut survive flattening")
        r, (copied_samples, _) = host.render(10)[1]
        check(r == rate and max(abs(a - b) for a, b in zip(copied_samples, left)) < 5e-6,
              "independent editable copy renders the same order")

    with native_host(args.exe, inputs=True) as host:
        track = host.edit("track.add", {"name": "Live cues", "kind": "audio"})["trackId"]
        a = import_tone(host, track, "Quiet", 0.25, 220, 0.06)
        import_tone(host, track, "Loud", 2.25, 330, 0.06)
        host.edit("clip.audio_set", {"clipId": a, "gainDb": -12})
        order = save_chain(host, "Audition", [(add_marker(host, "Loud", 2, 3), 2), (add_marker(host, "Quiet", 0, 1), 1)])
        params = {"chainId": order["id"]}
        host.edit("transport.seek", {"beat": 3.25})
        host.edit("transport.loop", {"enabled": True, "startBeat": 3, "endBeat": 5})
        original = host.read()
        began = host.edit("chain.play", params)
        check(began["occurrence"] == 0 and began["positionBeat"] == 0, "live audition starts from the first occurrence")
        wait_until(lambda: (host.read()["chainPlayback"] or {}).get("occurrence") == 1, "repeat did not play")
        pulses = wait_until(lambda: (p if len(p := host.metrics().get("pulses", [])) >= 3 else None), "no realtime audio cues")
        times = [p["frame"] / 48000 for p in pulses[:3]]
        error = max(abs((times[i] - times[0]) - i * 0.5) for i in (1, 2))
        metrics["live_max_spacing_error_ms"] = round(error * 1000, 3)
        check(error <= 0.021 and abs(pulses[0]["peak"] - pulses[1]["peak"]) < 0.001
              and 3.8 < pulses[0]["peak"] / pulses[2]["peak"] < 4.2, "realtime output plays the two loud cues then the quieter cue")
        wait_until(lambda: host.read()["chainPlayback"] is None, "playback order did not stop at its end")
        check(host.read()["revision"] == original["revision"] and all(stable(host.read()[k]) == stable(original[k]) for k in music_keys),
              "live audition leaves the source cursor, loop and revision intact")
        cue = host.edit("chain.play", {**params, "occurrence": 2})
        check(cue["occurrence"] == 2 and abs(cue["positionSeconds"] - 1) < 1e-8, "audition can cue the third occurrence")
        host.edit("transport.stop")
        check(host.read()["chainPlayback"] is None and not host.read()["playing"], "global stop cancels audition")
        host.edit("chain.play", params)
        host.edit("track.rename", {"trackId": track, "name": "Live cues edited"})
        check(host.read()["chainPlayback"] is None, "editing the source exits the temporary audition")

    with native_host(args.exe) as host:
        _, clip = import_audio(host, "Warp through repeats", start=1)
        host.edit("warp.enable", {"clipId": clip})
        host.edit("warp.set", {"clipId": clip, "anchors": ANCHORS})
        excerpt = add_marker(host, "Warped excerpt", 4.5, 7)
        order = save_chain(host, "Warp replay", [(excerpt, 2)])
        rendered = wait_for_job(host.client, host.edit("render.start", {"chainId": order["id"]})["jobId"])
        rate, (left, _) = pcm(rendered["path"])
        for seconds in (0.25, 0.75, 1.5, 2.0):
            level, error = pulse_error(left, rate, seconds)
            assert level > 0.04 and abs(error) < 0.015, (seconds, level, error)
        check(True, "each selected Warp attack survives trimming and repeated playback")

    if args.instrument and args.effect:
        with native_host(args.exe) as host:
            track = host.edit("track.add", {"name": "Serum with EQ", "kind": "instrument", "instrument": False})["trackId"]
            for plugin in (args.instrument, args.effect):
                scan = wait_for_job(host.client, host.edit("plugins.scan", {"path": str(plugin)})["jobId"])
                check(len(scan["plugins"]) >= 1, f"scanned {plugin.name}")
                info = next(p for p in host.read("plugins.list") if p["name"].lower().startswith(
                    "serum" if plugin == args.instrument else "pro-q"))
                host.edit("plugin.load", {"trackId": track, "pluginId": info["id"]})
            def devices_ready():
                devices = host.track(track)["plugins"]
                return len(devices) == 2 and all(p["ready"] for p in devices)

            ready = wait_until(devices_ready, "VST3 instances did not load")
            host.edit("midi.add", {"trackId": track, "startBeat": 3.5, "lengthBeats": 4.5, "notes": [
                {"pitch": 60, "startBeat": 0.25, "lengthBeats": 1.1, "velocity": 100}]})
            order = save_chain(host, "VST3 repeats", [(add_marker(host, "Serum cue", 4, 8), 2)])
            mix = wait_for_job(host.client, host.edit("render.start", {"chainId": order["id"]})["jobId"])
            rate, (left, _) = pcm(mix["path"])
            check(ready and min(rms(left[round((t + 0.08) * rate):round((t + 0.3) * rate)]) for t in (0, 2)) > 0.001,
                  "Serum and Pro-Q 3 render both occurrences of a MIDI note held across the cut")

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics}, ensure_ascii=False))


if __name__ == "__main__":
    main()
