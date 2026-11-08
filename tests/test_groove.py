"""Exercise project groove capture, preview, undo and rendered timing."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
from xml.etree import ElementTree as ET

from test_drums import clip_on
from test_scenes import pulse_file
from test_transients import HITS, report, write_loop
from test_v3 import ROOT, native_host, pcm, stable
from test_warp import close, pitch, pulse_error, seconds_at


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(ok, label, detail=None):
        if not ok:
            raise AssertionError((label, detail))
        checks.append(label)

    with native_host(args.exe) as host:
        def midi(track, start, length, notes, name="MIDI"):
            return host.edit("midi.add", {"trackId": track, "startBeat": start, "lengthBeats": length, "name": name, "midiChannel": 7,
                "notes": [{"pitch": p, "startBeat": b, "lengthBeats": d, "velocity": v} for p, b, d, v in notes]})["clipId"]

        def add_audio(name, path, start):
            track = host.edit("track.add", {"name": name})["trackId"]
            return track, host.edit("audio.import", {"trackId": track, "path": str(path), "startBeat": start})["clipId"]

        def history():
            state = host.read()
            return stable([state[key] for key in ("revision", "tracks", "grooves", "undo", "redo")])

        def reject(method, params, error, *, stale=False):
            before = history()
            result = host.client.request(method, params, expected_revision=before[0] - stale)
            check(not result["ok"] and error in result["error"] and history() == before, f"{method} rejects {error}", result)

        check(host.read("groove.get") == [] and host.read()["grooves"] == [], "legacy-compatible empty project library")
        guide = host.edit("track.add", {"name": "MIDI 参考", "kind": "instrument", "instrument": False})["trackId"]
        source = midi(guide, 20, 4, [(60, 0, .1, 100), (61, .31, .1, 110), (67, .312, .1, 80),
                                    (62, .47, .1, 50), (63, .79, .1, 80), (64, 1.25, .1, 127)], "四格参考")
        draft = {"clipId": source, "name": "四格律动", "grid": .25, "stepCount": 4}
        before = history()
        preview = host.read("groove.capture_preview", draft)
        check(stable(preview["cells"]) == [
            {"index": i, "offset": offset, "velocity": velocity} for i, (offset, velocity) in
            enumerate([(0, 100), (.06, 110), (-.03, 50), (.04, 80)])] and history() == before,
            "capture previews signed timing and strongest reference accent per cell without edits", preview)
        reject("groove.capture", draft, "Project changed", stale=True)
        saved = host.edit("groove.capture", draft)
        groove_id = saved["id"]
        check({**saved, "id": ""} == preview and host.read("groove.get", {"grooveId": groove_id}) == saved,
              "saving keeps the exact preview independent of the source clip")
        reject("groove.capture", draft, "name already exists")
        sparse = host.edit("groove.capture", {**draft, "name": "只有反拍", "noteIndices": [1, 4]})
        check([cell["index"] for cell in sparse["cells"]] == [1, 3], "selected MIDI notes create sparse grooves")
        host.edit("clip.delete", {"clipIds": [source]})
        check(host.read("groove.get", {"grooveId": groove_id}) == saved, "deleting the reference does not change the saved template")

        drum = host.edit("plugin.builtin", {"newTrack": True, "type": "drum_rack", "name": "目标鼓组"})["trackId"]
        pulse = pulse_file(host.workspace / "Pulse.wav", .6, seconds=.065, onset=.007, duration=.025)
        host.edit("drum.pad_set", {"trackId": drum, "note": 36, "path": str(pulse)})
        first = midi(drum, 0, 2, [(36, i * .25, .1, 90) for i in range(8)], "鼓组")
        second = midi(guide, 8.25, 1, [(55, 0, .1, 90), (57, .25, .1, 90), (59, .5, .1, 90)], "贝斯")
        host.edit("timesig.set", {"beat": 8, "numerator": 7, "denominator": 8})

        project = Path(host.read()["projectPath"])
        host.edit("project.save")
        copied = host.workspace / "Controller fixture"
        shutil.copytree(project.parent, copied)
        project, native = copied / "project.aimusic", copied / "session.tracktionedit"
        xml = ET.parse(native)
        sequence_path = f".//MIDICLIP[@id='{first}']/SEQUENCE"
        sequence = xml.find(sequence_path)
        ET.SubElement(sequence, "CONTROL", b="0.17", type="1", val="1600")
        sequence.findall("NOTE")[1].set("lift", "40")
        sequence.findall("NOTE")[1].set("c", "3")
        xml.write(native, encoding="utf-8", xml_declaration=True)
        host.edit("project.open", {"path": str(project)})
        check(host.read("groove.get", {"grooveId": groove_id}) == saved, "template restores from the project file")

        targets = [{"clipId": first}, {"clipId": second, "noteIndices": [1]}]
        command = {"grooveId": groove_id, "targets": targets, "timing": 1, "velocity": 1}
        before = history()
        plan = host.read("groove.midi_preview", command)
        expected = [0, .31, .47, .79, 1, 1.31, 1.47, 1.79]
        expected_velocity = [105, 115, 55, 85] * 2
        check(plan["changed"] == 9 and history() == before and stable(
            [p["targetBeat"] for p in plan["clips"][0]["positions"]]) == expected, "template repeats in exact quarter-note phase")
        check([p["velocity"] for p in plan["clips"][0]["positions"]] == expected_velocity and
              plan["clips"][1]["positions"][0]["index"] == 1, "relative accents and an explicit note selection share the preview")
        half = host.read("groove.midi_preview", {**command, "timing": .5, "velocity": 0})
        check(close(half["clips"][0]["positions"][1]["targetBeat"], .28) and half["clips"][0]["accented"] == 0,
              "timing strength is independent of velocity")
        phase = host.read("groove.midi_preview", {**command, "phase": "bar", "targets": [{"clipId": second}]})
        check(close(phase["clips"][0]["positions"][0]["targetBeat"], .06), "bar phase follows the containing 7/8 bar start")
        reject("groove.midi_apply", {**command, "targets": [targets[0], {"clipId": second, "noteIndices": [99]}]}, "noteIndex")
        reject("groove.midi_apply", command, "Project changed", stale=True)
        reject("groove.midi_preview", {**command, "targets": [targets[0], targets[0]]}, "each groove target")

        applied = host.edit("groove.midi_apply", command)
        after = history()
        check(applied == plan and after[0] == before[0] + 1, "a batch commits exactly the reviewed change in one revision")
        drums = clip_on(host, drum, first)
        bass = clip_on(host, guide, second)
        check(stable([note["startBeat"] for note in drums["notes"]]) == expected
              and [note["velocity"] for note in drums["notes"]] == expected_velocity
              and all(close(note["lengthBeats"], .1) for note in drums["notes"]) and drums["midiChannel"] == 7,
              "note edits preserve lengths and channel")
        check(stable([note["startBeat"] for note in bass["notes"]]) == [0, .31, .5], "only the selected bass note moves")
        host.edit("edit.undo")
        check(history()[1:3] == before[1:3], "one undo restores both target clips")
        host.edit("edit.redo")
        check(history()[1:3] == after[1:3], "redo restores both clips")
        host.edit("project.save")
        saved_sequence = ET.parse(native).find(sequence_path)
        control = saved_sequence.find("CONTROL")
        accented = next(n for n in saved_sequence.findall("NOTE") if close(float(n.get("b")), .31))
        check(close(float(control.get("b")), .17) and control.get("val") == "1600" and accented.get("lift") == "40"
              and accented.get("c") == "3", "MIDI controllers and note attributes remain on the original events")

        _, (rate, audio) = host.render(3)
        def onset(samples):
            threshold = .05 * max(map(abs, samples))
            return next(i for i, sample in enumerate(samples) if abs(sample) > threshold)

        original_onset = onset(pcm(pulse)[1][0])
        times = seconds_at(host, expected)
        heard = [pulse_error(audio[0], rate, time + .02, radius=.018) for time in times]
        errors = [abs(onset(audio[0][frame:frame + round(.05 * rate)]) - original_onset)
                  for frame in (round(time * rate) for time in times)]
        metrics["midi_attack_error_ms"] = max(errors) * 1000 / rate
        metrics["midi_accent_ratio"] = heard[1][0] / heard[2][0]
        check(max(errors) <= 2 and all(amplitude > .005 for amplitude, _ in heard)
              and math.isclose(metrics["midi_accent_ratio"], 115 / 55, rel_tol=.04),
              "rendered drum hits follow timing and relative accents", heard)

        guard = midi(guide, 5, 2, [(40, .15, .15, 90), (41, .45, .1, 90), (42, .95, .3, 90)], "裁剪音符")
        host.edit("clip.resize", {"clipId": guard, "startBeat": 5.2, "lengthBeats": .85})
        limits = host.read("groove.midi_preview", {"grooveId": groove_id, "targets": [{"clipId": guard}]})["clips"][0]
        check([row["status"] for row in limits["positions"]] == ["edge", "moved", "edge"],
              "trimmed pickups and tails keep their boundaries", limits)
        overlap = midi(guide, 2, 1, [(36, .25, .18, 90), (36, .4, .1, 90)])
        collisions = host.read("groove.midi_preview", {"grooveId": groove_id, "targets": [{"clipId": overlap}]})["clips"][0]
        check(collisions["blocked"] == 2 and collisions["moved"] == 0, "overlapping same-pitch notes keep their timing")
        sparse_plan = host.read("groove.midi_preview", {"grooveId": sparse["id"], "targets": [{"clipId": second}], "capture": .1})["clips"][0]
        check(all(p["status"] == "unmatched" for p in sparse_plan["positions"]), "empty cells and tight capture leave unmatched notes alone")

        wave = host.workspace / "参考循环.wav"
        write_loop(wave, stereo=False)
        track, audio_clip = add_audio("音频循环", wave, 12)
        asset = Path(clip_on(host, track, audio_clip)["file"])
        asset_hash = hashlib.sha256(asset.read_bytes()).hexdigest()
        analysis = report(host, audio_clip)
        selected = [hit for hit in analysis["markers"] if hit["editable"]]
        audio_draft = {"clipId": audio_clip, "name": "循环力度", "grid": .25, "stepCount": 24,
                       "audio": {"sourceVersion": analysis["sourceVersion"], "hits": [
                           {"sourceSeconds": hit["sourceSeconds"], "strength": hit["strength"]} for hit in selected]}}
        captured = host.edit("groove.capture", audio_draft)
        check(captured["sourceType"] == "audio" and captured["filled"] >= 6 and
              len({cell["velocity"] for cell in captured["cells"]}) > 2, "audio capture includes detected timing and accents")
        timestamp = asset.stat()
        os.utime(asset, ns=(timestamp.st_atime_ns, timestamp.st_mtime_ns + 2_000_000_000))
        reject("groove.capture", {**audio_draft, "name": "过期素材"}, "Audio source changed")

        key = {"clipId": audio_clip}
        host.edit("warp.enable", {**key, "sourceBpm": 120})
        anchor = {"sourceSeconds": 1.1, "targetBeat": 2.2}
        host.edit("warp.set", {**key, "anchors": [{"sourceSeconds": 0, "targetBeat": 0},
            {"sourceSeconds": HITS[0], "targetBeat": HITS[0] * 2}, anchor, {"sourceSeconds": 3, "targetBeat": 6}]})
        original = host.read("warp.get", key)
        audio_command = {**key, "mode": "groove", "grooveId": groove_id, "sourceSeconds": HITS}
        before = history()
        audio_plan = host.read("audio.transient_preview", audio_command)
        check(audio_plan["moved"] == 8 and audio_plan["positions"][0]["status"] == "aligned" and history() == before,
              "audio groove previews a selected existing anchor move without editing")
        check(anchor in audio_plan["anchors"] and audio_plan["anchors"][0] == original["anchors"][0]
              and audio_plan["anchors"][-1] == original["anchors"][-1], "unselected anchor and clip edges stay pinned")
        audio_command["sourceVersion"] = audio_plan["sourceVersion"]
        check(host.edit("audio.transient_apply", audio_command) == audio_plan, "audio groove commits the reviewed Warp map")
        host.edit("edit.undo")
        check(host.read("warp.get", key) == original, "audio groove has one-step undo")
        host.edit("edit.redo")
        check(host.read("warp.get", key)["anchors"] == audio_plan["anchors"], "redo restores the Warp map")
        _, (rate, rendered) = host.render(18)
        targets = seconds_at(host, [row["targetBeat"] for row in audio_plan["positions"]])
        errors = [pulse_error(rendered[0], rate, target, radius=.04)[1] for target in targets]
        metrics["audio_attack_error_ms"] = max(map(abs, errors)) * 1000
        check(metrics["audio_attack_error_ms"] < 14 and abs(pitch(rendered[0], rate, 6.91) - 440) < 2,
              "warped audio follows the same template and preserves sustained pitch", errors)
        check(hashlib.sha256(asset.read_bytes()).hexdigest() == asset_hash, "source WAV bytes stay intact")

        host.edit("groove.rename", {"grooveId": groove_id, "name": "共同律动"})
        host.edit("project.save")
        host.edit("project.open", {"path": str(project)})
        check(host.read("groove.get", {"grooveId": groove_id})["name"] == "共同律动"
              and host.read("warp.get", key)["anchors"] == audio_plan["anchors"], "renamed template and Warp reopen together")
        host.edit("groove.remove", {"grooveId": groove_id})
        check(clip_on(host, drum, first) == drums and len(host.read("groove.get")) == 2,
              "removing a template retains committed changes")
        host.edit("edit.undo")
        check(host.read("groove.get", {"grooveId": groove_id})["name"] == "共同律动", "template removal is undoable")

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics,
                      "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}, ensure_ascii=False))


if __name__ == "__main__":
    main()
