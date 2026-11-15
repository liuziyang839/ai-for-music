"""Exercise portable drum pads, exact audio timing and shared pattern placements."""
from __future__ import annotations

import argparse
import copy
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time
import traceback
import xml.etree.ElementTree as ET
import zipfile

from integration import wait_for_job
from realtime_lock import realtime_suite
from test_pdc import capture_blocks, metrics as device_metrics
from test_routing import amplitude
from test_scenes import advance, pulse_file
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until

sys.path.insert(0, str(ROOT / ".tools/python"))


def clip_on(host, track, clip_id):
    return next(clip for clip in host.track(track)["clips"] if clip["id"] == clip_id)


def scene_clip(host, scene, track):
    return next(cell["clip"] for row in host.read("scene.get")["scenes"] if row["id"] == scene
                for cell in row["cells"] if cell["trackId"] == track)


def regression(args):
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

    return {"checks": checks, "metrics": metrics, "workspace": str(h.workspace)}


def pattern_reference(draft):
    """Independent rational-beat reference for deterministic lane timing."""
    length = Fraction(str(draft["stepBeats"])) * draft["stepCount"]
    swing = Fraction(str(draft.get("swing", 0)))
    notes = []
    for lane in draft["lanes"]:
        grid = Fraction(str(lane.get("stepBeats", draft["stepBeats"])))
        count = max(1, int(length / grid + Fraction(1, 2)))
        cycle = lane.get("cycle", 0) or count
        cells = []
        for index in range(count):
            step = next((item for item in lane["steps"] if item["index"] == index % cycle), None)
            if step is None:
                continue
            start = max(Fraction(0), (index + (swing if index % 2 else 0) + Fraction(str(step.get("offset", 0)))) * grid)
            if start < length:
                cells.append((index, start, step))
        for position, (index, start, step) in enumerate(cells):
            end = min(length, (index + 1 + (swing if (index + 1) % 2 else 0)) * grid)
            if position + 1 < len(cells):
                end = min(end, cells[position + 1][1])
            spacing = (end - start) / step.get("repeats", 1)
            duration = max(Fraction(1, 1000), spacing * Fraction(str(step.get("gate", .8))))
            for repeat in range(step.get("repeats", 1)):
                notes.append(dict(pitch=lane["note"], startBeat=float(start + repeat * spacing),
                                  lengthBeats=float(duration), velocity=step.get("velocity", 100)))
    return sorted(notes, key=lambda note: (round(note["startBeat"], 9), note["pitch"]))


def assert_notes(actual, expected, ppq=960):
    actual = sorted(actual, key=lambda note: (round(note["startBeat"], 9), note["pitch"]))
    assert len(actual) == len(expected), (actual, expected)
    errors = []
    for found, wanted in zip(actual, expected):
        assert (found["pitch"], found["velocity"]) == (wanted["pitch"], wanted["velocity"]), (found, wanted)
        for field in ("startBeat", "lengthBeats"):
            error = abs(found[field] - wanted[field]) * ppq
            errors.append(error)
            assert error <= 1, (field, error, found, wanted)
    return max(errors, default=0)


def assert_export(h, track, expected):
    import mido
    exported = h.edit("midi.export", dict(scope="track", trackId=track))
    midi = mido.MidiFile(exported["path"])
    onsets = []
    for row in midi.tracks:
        tick = 0
        for event in row:
            tick += event.time
            if event.type == "note_on" and event.velocity:
                onsets.append((event.note, event.velocity, tick))
    onsets.sort(key=lambda item: (item[2], item[0]))
    wanted = sorted(((n["pitch"], n["velocity"], n["startBeat"] * midi.ticks_per_beat) for n in expected),
                    key=lambda item: (round(item[2]), item[0]))
    assert len(onsets) == len(wanted), (onsets, wanted)
    errors = []
    for found, target in zip(onsets, wanted):
        assert found[:2] == target[:2], (found, target)
        errors.append(abs(found[2] - target[2]))
    assert max(errors, default=0) <= 1, errors
    return dict(ppq=midi.ticks_per_beat, maximumOnsetErrorTicks=max(errors, default=0), noteCount=len(onsets))


def lane_rates(exe):
    with native_host(exe) as h:
        track = h.edit("plugin.builtin", dict(newTrack=True, type="drum_rack"))["trackId"]
        draft = dict(name="独立步进", stepCount=16, stepBeats=.25, lanes=[
            dict(note=36, stepBeats=.25, steps=[dict(index=i, velocity=110) for i in range(0, 16, 4)]),
            dict(note=38, stepBeats=.125, steps=[dict(index=i, velocity=70 + i) for i in range(32)]),
            dict(note=42, stepBeats=1/3, steps=[dict(index=i, velocity=80) for i in range(12)]),
            dict(note=46, steps=[dict(index=1)]),
        ])
        expected = pattern_reference(draft)
        preview = h.read("drum.pattern_preview", draft)
        assert [lane["stepCount"] for lane in preview["pattern"]["lanes"]] == [16, 32, 12, 16]
        assert all(abs(found - wanted) < 1e-14 for found, wanted in
                   zip([lane["stepBeats"] for lane in preview["pattern"]["lanes"]], [.25, .125, 1/3, .25]))
        maximum_error = assert_notes(preview["notes"], expected)
        saved = h.edit("drum.pattern_save", draft)
        placed = h.edit("drum.pattern_place", dict(patternId=saved["id"], trackId=track, startBeat=0))["clipId"]
        saved["references"] = 1
        maximum_error = max(maximum_error, assert_notes(clip_on(h, track, placed)["notes"], expected))
        exports = [assert_export(h, track, expected)]

        varied = copy.deepcopy(draft)
        varied["swing"] = .3
        varied["lanes"][1].update(cycle=5, steps=[dict(index=1, offset=-.2, repeats=3, gate=.5), dict(index=4)])
        varied["lanes"][2].update(cycle=3, steps=[dict(index=0), dict(index=1, offset=.1)])
        expected_varied = pattern_reference(varied)
        h.edit("drum.pattern_save", dict(patternId=saved["id"], **varied))
        maximum_error = max(maximum_error, assert_notes(clip_on(h, track, placed)["notes"], expected_varied))
        exports.append(assert_export(h, track, expected_varied))
        h.edit("edit.undo")
        assert_notes(clip_on(h, track, placed)["notes"], expected)
        assert h.read("drum.pattern_get", dict(patternId=saved["id"])) == saved
        h.edit("edit.redo")
        assert_notes(clip_on(h, track, placed)["notes"], expected_varied)
        stored = h.read("drum.pattern_get", dict(patternId=saved["id"]))
        h.edit("project.save")
        project = h.read()["projectPath"]
        xml = ET.parse(Path(project).with_name("session.tracktionedit")).getroot()
        rows = xml.find("AFM_DRUM_PATTERNS/AFM_DRUM_PATTERN").findall("LANE")
        assert ["stepBeats" in row.attrib for row in rows] == [True, True, True, False]
        h.edit("project.open", dict(path=project))
        assert h.read("drum.pattern_get", dict(patternId=saved["id"])) == stored
        assert_notes(clip_on(h, track, placed)["notes"], expected_varied)
        h.edit("drum.pattern_save", dict(patternId=saved["id"], stepBeats=.5))
        assert [lane["stepCount"] for lane in h.read("drum.pattern_get", dict(patternId=saved["id"]))["lanes"]] == [32, 64, 24, 16]
        h.edit("edit.undo")
        assert h.read("drum.pattern_get", dict(patternId=saved["id"])) == stored
        assert_notes(clip_on(h, track, placed)["notes"], expected_varied)

        rounded = h.read("drum.pattern_preview", dict(name="Half up", stepCount=10, stepBeats=.25,
                         lanes=[dict(note=42, stepBeats=1/3, steps=[])]))["pattern"]["lanes"][0]
        assert rounded["stepCount"] == 8, rounded
        triplet_half = h.read("drum.pattern_preview", dict(name="Triplet half up", stepCount=7, stepBeats=1/6,
                              lanes=[dict(note=42, stepBeats=1/3, steps=[])]))["pattern"]["lanes"][0]
        assert triplet_half["stepCount"] == 4, triplet_half
        minimum = h.read("drum.pattern_preview", dict(name="Minimum", stepCount=1, stepBeats=1/16,
                         lanes=[dict(note=42, stepBeats=1, steps=[dict(index=0)])]))
        assert minimum["pattern"]["lanes"][0]["stepCount"] == 1 and len(minimum["notes"]) == 1
        for denominator in (1, 2, 3, 4, 6, 8, 12, 16):
            rate = 1 / denominator
            preview = h.read("drum.pattern_preview", dict(name="Rate", stepBeats=rate, stepCount=16,
                             lanes=[dict(note=36, stepBeats=rate, steps=[dict(index=15)])]))
            assert preview["pattern"]["lanes"][0]["stepCount"] == 16
            assert abs(preview["pattern"]["lanes"][0]["stepBeats"] - rate) < 1e-14
            assert_notes(preview["notes"], [dict(pitch=36, startBeat=15*rate, lengthBeats=.8*rate, velocity=100)])
        wide = dict(name="Wide", stepCount=128, stepBeats=1,
                    lanes=[dict(note=36, stepBeats=1/16, cycle=2048, steps=[dict(index=2047)])])
        assert h.read("drum.pattern_preview", wide)["notes"][0]["startBeat"] == 2047/16
        invalid = [dict(wide, lanes=[dict(note=36, stepBeats=1/16, cycle=2049, steps=[])]),
                   dict(wide, lanes=[dict(note=36, stepBeats=1/16, steps=[dict(index=2048)])]),
                   dict(wide, stepBeats=.3), dict(wide, lanes=[dict(note=36, stepBeats=.3, steps=[])]),
                   dict(name="Tail", stepCount=10, stepBeats=.25, swing=.4,
                        lanes=[dict(note=36, stepBeats=1/3, cycle=9, steps=[])])]
        for fields in invalid:
            before = h.read()
            response = h.client.request("drum.pattern_save", fields, expected_revision=before["revision"])
            assert not response["ok"], response
            after = h.read()
            assert all(stable(before[key]) == stable(after[key]) for key in ("revision", "tracks", "drumPatterns", "undo", "redo"))
        return dict(maximumNoteErrorTicks=maximum_error, midiExports=exports, rates=[.25, .125, 1/3],
                    counts=[16, 32, 12], cyclesAndSwing=True, inheritedGridPersists=True,
                    undoRedoReopen=True, roundingAndBounds=True, workspace=str(h.workspace))


def legacy_notes(exe):
    fixture = ROOT / "tests/fixtures/builtin-legacy-golden.zip"
    with native_host(exe) as h:
        folder = h.workspace / "Legacy-copy"
        with zipfile.ZipFile(fixture) as archive:
            manifest = json.loads(archive.read("manifest.json"))
            for relative, digest in manifest["files"].items():
                target = (folder / relative).resolve()
                assert target.is_relative_to(folder.resolve()), relative
                data = archive.read(relative)
                assert hashlib.sha256(data).hexdigest() == digest, relative
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
        edit_path = folder / "project/session.tracktionedit"
        root = ET.parse(edit_path).getroot()
        clip_xml = root.find("TRACK/MIDICLIP")
        expected = [dict(pitch=int(n.attrib["p"]), startBeat=float(n.attrib["b"]),
                         lengthBeats=float(n.attrib["l"]), velocity=int(n.attrib["v"])) for n in clip_xml.findall("SEQUENCE/NOTE")]
        h.edit("project.open", dict(path=str(folder / manifest["projectPath"])))
        actual = h.track(manifest["trackId"])["clips"][0]["notes"]
        maximum_error = assert_notes(actual, expected)
        h.edit("project.save")
        h.edit("project.open", dict(path=h.read()["projectPath"]))
        assert h.track(manifest["trackId"])["clips"][0]["notes"] == actual
        h.edit("project.new")

        # This project predates shared patterns. Add the old on-disk lane schema
        # to its private copy and exercise recompilation after reopening it.
        root = ET.parse(edit_path).getroot()
        library = ET.SubElement(root, "AFM_DRUM_PATTERNS")
        pattern_id = "12" * 16
        pattern = ET.SubElement(library, "AFM_DRUM_PATTERN", dict(id=pattern_id, name="Legacy inherited grid",
                                 stepCount="16", stepBeats="0.3", swing="0.2", seed="0"))
        row = ET.SubElement(pattern, "LANE", dict(note="36", cycle="3"))
        ET.SubElement(row, "STEP", dict(index="1", velocity="96", repeats="2", offset="-0.1", gate="0.5"))
        reference = pattern_reference(dict(stepCount=16, stepBeats=.3, swing=.2,
                                      lanes=[dict(note=36, cycle=3, steps=[dict(index=1, velocity=96, repeats=2, offset=-.1, gate=.5)])]))
        clip_xml = root.find("TRACK/MIDICLIP")
        clip_xml.set("AFM_DRUM_PATTERN_ID", pattern_id)
        clip_xml.set("length", "2.4")
        sequence = clip_xml.find("SEQUENCE")
        sequence.clear()
        sequence.set("ver", "1")
        sequence.set("channelNumber", "1")
        for n in reference:
            ET.SubElement(sequence, "NOTE", dict(p=str(n["pitch"]), b=str(n["startBeat"]),
                          l=str(n["lengthBeats"]), v=str(n["velocity"]), c="0"))
        ET.ElementTree(root).write(edit_path, encoding="utf-8", xml_declaration=True)
        h.edit("project.open", dict(path=str(folder / manifest["projectPath"])))
        pattern = h.read("drum.pattern_get", dict(patternId=pattern_id))
        assert pattern["lanes"][0]["stepBeats"] == .3 and pattern["lanes"][0]["stepCount"] == 16
        h.edit("drum.pattern_save", dict(patternId=pattern_id, stepBeats=.3, swing=.3,
               lanes=[dict(note=36, cycle=3, stepBeats=.3, steps=[dict(index=1, velocity=96, repeats=2, offset=-.1, gate=.5)])]))
        h.edit("edit.undo")
        maximum_error = max(maximum_error, assert_notes(h.track(manifest["trackId"])["clips"][0]["notes"], reference))
        maximum_error = max(maximum_error, assert_notes(h.read("drum.pattern_preview", dict(patternId=pattern_id))["notes"], reference))
        return dict(fixtureSha256=hashlib.sha256(fixture.read_bytes()).hexdigest(), fixtureNotes=len(expected),
                    legacyPatternNotes=len(reference), missingLaneRate=True, legacyNonstandardPatternRate=.3,
                    maximumNoteErrorTicks=maximum_error, workspace=str(h.workspace))


def setup_live(h):
    h.edit("tempo.set", dict(bpm=120))
    h.edit("track.gain", dict(trackId="master", db=0))
    track = h.edit("plugin.builtin", dict(newTrack=True, type="drum_rack"))["trackId"]
    h.edit("track.gain", dict(trackId=track, db=0))
    source = pulse_file(h.workspace / "live-pulse.wav", .5, seconds=.03, onset=0, duration=.02, frequency=1000)
    h.edit("drum.pad_set", dict(trackId=track, note=36, path=str(source)))
    pattern = h.edit("drum.pattern_save", dict(name="Live steps", stepCount=16, stepBeats=.25,
                                              lanes=[dict(note=36, steps=[])]))
    clips = [h.edit("drum.pattern_place", dict(patternId=pattern["id"], trackId=track, startBeat=i*4))["clipId"] for i in range(12)]
    return track, pattern["id"], clips


def live_save(h, pattern, velocity):
    steps = [] if velocity is None else [dict(index=12, velocity=velocity)]
    return h.edit("drum.pattern_save", dict(patternId=pattern, lanes=[dict(note=36, steps=steps)]))


def continuity(blocks):
    # Transport start is asynchronous. Begin once the clock has advanced an
    # eighth of a second, before the first live edit at beat one.
    playing = [i for i, block in enumerate(blocks) if block[3]]
    assert playing, "No playing blocks captured"
    first = next((i for i in playing if blocks[i][1] >= 6000), None)
    assert first is not None, "Playback clock did not advance"
    active = blocks[first:playing[-1]+1]
    gaps = []
    for previous, current in zip(active, active[1:]):
        if current[0] - previous[0] != 480 or current[1] - previous[1] != 480 or current[3] != 1:
            gaps.append(dict(previous=previous[:4], current=current[:4]))
    assert not gaps, dict(discontinuities=gaps)
    return dict(blockCount=len(active), discontinuities=gaps, first=active[0][:4], last=active[-1][:4])


def peak_at(blocks, beat, output_latency):
    center = round(beat * 24000)
    peak = 0
    for block in blocks:
        start = block[1] - block[2] - output_latency
        for offset in range(max(0, center-1440-start), min(480, center+2400-start)):
            peak = max(peak, abs(block[4+offset*2]), abs(block[5+offset*2]))
    return peak


def finish_capture(h):
    # Metrics publish asynchronously. Drain past the final playing callback so
    # the last save and transport stop cannot escape the overrun assertion.
    final_frame = device_metrics(h)["frames"] + 9600
    h.edit("transport.stop")
    return wait_until(lambda: (data if (data := h.metrics()).get("capturedFrames", 0) >= final_frame else None),
                      "Live output capture did not drain")


def live_edits(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track, pattern, clips = setup_live(h)
        scene = h.edit("scene.save", dict(name="Live placement"))["sceneId"]
        baseline = device_metrics(h)
        h.edit("transport.seek", dict(beat=0))
        h.edit("transport.play")
        advance(h, 1)
        live_save(h, pattern, 110)
        assert all(clip_on(h, track, clip)["notes"][0]["velocity"] == 110 for clip in clips)
        advance(h, 5)
        live_save(h, pattern, 40)
        assert all(clip_on(h, track, clip)["notes"][0]["velocity"] == 40 for clip in clips)
        advance(h, 9)
        live_save(h, pattern, None)
        assert all(clip_on(h, track, clip)["notes"] == [] for clip in clips)
        before = h.read()["positionBeats"]
        cloned = h.edit("drum.pattern_clone", dict(patternId=pattern, clipId=clips[-1]))
        h.edit("drum.pattern_detach", dict(clipId=clips[-2]))
        h.edit("drum.pattern_place", dict(patternId=cloned["id"], trackId=track, startBeat=48))
        h.edit("drum.pattern_place", dict(patternId=pattern, trackId=track, sceneId=scene))
        state = h.read()
        assert state["playing"] and state["positionBeats"] >= before, state
        assert "drumPatternId" not in clip_on(h, track, clips[-2])
        advance(h, 13)
        final = finish_capture(h)
        blocks = capture_blocks(h)
        peaks = [peak_at(blocks, beat, final["outputLatencySamples"]) for beat in (3, 7, 11)]
        assert peaks[0] > .05 and peaks[1] > .01 and abs(peaks[1]/peaks[0]-40/110) < .01 and peaks[2] < 1e-6, peaks
        assert final["callbackOverruns"] - baseline["callbackOverruns"] == 0, final
        assert final["captureOverflows"] == 0, final
        result = dict(peaks=peaks, velocityRatio=peaks[1]/peaks[0], callbackOverruns=0,
                      continuity=continuity(blocks), clonePlaceDetachDuringPlayback=True,
                      maximumCallbackMicros=final["maxProcessingMicros"], workspace=str(h.workspace))
        # Repeat on the actively looping scene cell to cover launcher sequences.
        h.edit("transport.seek", dict(beat=0))
        baseline = device_metrics(h)
        first_frame = baseline["frames"]
        h.edit("scene.launch", dict(sceneId=scene, quantize="immediate"))
        advance(h, 1)
        live_save(h, pattern, 110)
        assert scene_clip(h, scene, track)["notes"][0]["velocity"] == 110
        advance(h, 5)
        live_save(h, pattern, 40)
        assert scene_clip(h, scene, track)["notes"][0]["velocity"] == 40
        advance(h, 9)
        live_save(h, pattern, None)
        assert scene_clip(h, scene, track)["notes"] == []
        advance(h, 13)
        final = finish_capture(h)
        blocks = capture_blocks(h, first_frame)
        peaks = [peak_at(blocks, beat, final["outputLatencySamples"]) for beat in (3, 7, 11)]
        assert peaks[0] > .05 and peaks[1] > .01 and abs(peaks[1]/peaks[0]-40/110) < .01 and peaks[2] < 1e-6, peaks
        assert final["callbackOverruns"] - baseline["callbackOverruns"] == 0 and final["captureOverflows"] == 0, final
        result["scene"] = dict(peaks=peaks, velocityRatio=peaks[1]/peaks[0], callbackOverruns=0, continuity=continuity(blocks))
        return result


def rapid_saves(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track, pattern, clips = setup_live(h)
        live_save(h, pattern, 100)
        h.edit("transport.play")
        advance(h, .5)
        baseline = device_metrics(h)
        before = h.read("drum.pattern_get", dict(patternId=pattern))
        before_notes = [clip_on(h, track, clip)["notes"] for clip in clips]
        revision = h.read()["revision"]
        started, updates = time.perf_counter(), []
        for index in range(20):
            time.sleep(max(0, started + index/20 - time.perf_counter()))
            at = time.perf_counter()
            response = h.client.call("drum.pattern_save", dict(patternId=pattern,
                                     lanes=[dict(note=36, steps=[dict(index=12, velocity=50+index)])]), expected_revision=revision)
            revision = response["revision"]
            updates.append(dict(atSeconds=at-started, elapsedMs=(time.perf_counter()-at)*1000))
        time.sleep(max(0, started + 1 - time.perf_counter()))
        duration = time.perf_counter() - started
        assert updates[-1]["atSeconds"] < 1 and all(b["atSeconds"]-a["atSeconds"] < .3 for a, b in zip(updates, updates[1:])), updates
        final_pattern = h.read("drum.pattern_get", dict(patternId=pattern))
        final_notes = [clip_on(h, track, clip)["notes"] for clip in clips]
        rejected = h.client.request("drum.pattern_save", dict(patternId=pattern,
                                    lanes=[dict(note=36, steps=[dict(index=10000)])]), expected_revision=revision)
        assert not rejected["ok"] and h.read()["revision"] == revision, rejected
        assert h.read("drum.pattern_get", dict(patternId=pattern)) == final_pattern
        rejected = h.client.request("drum.pattern_save", dict(patternId=pattern, stepCount=128, stepBeats=1,
                                    lanes=[dict(note=36, stepBeats=1/16, cycle=1, steps=[dict(index=0, repeats=8)])]),
                                    expected_revision=revision)
        assert not rejected["ok"] and "note limit" in rejected["error"] and h.read()["revision"] == revision, rejected
        assert h.read("drum.pattern_get", dict(patternId=pattern)) == final_pattern
        h.edit("edit.undo")
        assert h.read("drum.pattern_get", dict(patternId=pattern)) == before
        assert [clip_on(h, track, clip)["notes"] for clip in clips] == before_notes
        h.edit("edit.redo")
        assert h.read("drum.pattern_get", dict(patternId=pattern)) == final_pattern
        assert [clip_on(h, track, clip)["notes"] for clip in clips] == final_notes
        time.sleep(.35)
        live_save(h, pattern, 30)
        h.edit("edit.undo")
        assert h.read("drum.pattern_get", dict(patternId=pattern)) == final_pattern
        live_save(h, pattern, 60)
        middle = h.read("drum.pattern_get", dict(patternId=pattern))
        h.edit("track.pan", dict(trackId=track, pan=.2))
        live_save(h, pattern, 70)
        h.edit("edit.undo")
        assert h.read("drum.pattern_get", dict(patternId=pattern)) == middle
        assert h.read()["playing"]
        final = finish_capture(h)
        assert final["callbackOverruns"] - baseline["callbackOverruns"] == 0, final
        assert final["captureOverflows"] == 0, final
        return dict(updates=updates, saves=20, durationSeconds=duration, singleUndoRestoresAllPlacements=True,
                    redoRestoresFinal=True, rejectedSavePreservesGroup=True, timeoutAndInterleavingBoundaries=True,
                    callbackOverruns=0, continuity=continuity(capture_blocks(h)), workspace=str(h.workspace))


def recording_rejection(exe):
    with native_host(exe, inputs=True, midi_script=[]) as h:
        track, pattern, clips = setup_live(h)
        recorder = h.edit("track.add", dict(kind="instrument", name="Record guard"))["trackId"]
        h.edit("track.arm", dict(trackId=recorder, enabled=True))
        h.edit("transport.seek", dict(beat=64))
        h.edit("transport.record")
        assert h.read()["recording"]
        rejected = []
        for method, params in (("drum.pattern_save", dict(patternId=pattern, swing=.2)),
                               ("drum.pattern_clone", dict(patternId=pattern)),
                               ("drum.pattern_place", dict(patternId=pattern, trackId=track, startBeat=48)),
                               ("drum.pattern_detach", dict(clipId=clips[0]))):
            before = h.read()
            response = h.client.request(method, params, expected_revision=before["revision"])
            assert not response["ok"] and "recording" in response["error"], response
            after = h.read()
            assert after["recording"] and all(stable(after[key]) == stable(before[key])
                                             for key in ("revision", "tracks", "drumPatterns", "undo", "redo")), (before, after)
            rejected.append(method)
        h.edit("transport.stop")
        return dict(rejected=rejected, atomic=True, workspace=str(h.workspace))


@realtime_suite("regression", "live", "rapid")
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--effect", type=Path)
    parser.add_argument("--only", help="Comma-separated acceptance cases")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/drums.json")
    args = parser.parse_args()
    cases = dict(regression=lambda: regression(args), lane_rates=lambda: lane_rates(args.exe),
                 legacy=lambda: legacy_notes(args.exe), live=lambda: live_edits(args.exe),
                 rapid=lambda: rapid_saves(args.exe), recording=lambda: recording_rejection(args.exe))
    selected = args.only.split(",") if args.only else list(cases)
    assert set(selected) <= set(cases), selected
    report = dict(passed=False, executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                  baseCommit=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(),
                  cases={}, unverified=[])
    args.report.parent.mkdir(parents=True, exist_ok=True)
    for name in selected:
        print("START drums", name, flush=True)
        started = time.monotonic()
        try:
            report["cases"][name] = dict(passed=True, metrics=cases[name]())
        except Exception:
            report["cases"][name] = dict(passed=False, error=traceback.format_exc())
        report["cases"][name]["seconds"] = round(time.monotonic()-started, 3)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print("DONE drums", name, report["cases"][name]["passed"], flush=True)
    report["passed"] = all(row["passed"] for row in report["cases"].values())
    report["complete"] = set(selected) == set(cases)
    report["unverified"] = [name for name in cases if name not in selected]
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False))
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
