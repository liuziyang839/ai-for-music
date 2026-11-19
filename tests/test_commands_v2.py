"""Bridge v2 command/undo tests against the real headless native application."""
from __future__ import annotations

import argparse
import copy
import json
import math
import os
import shutil
from pathlib import Path
import struct
import subprocess
import sys
import time
import uuid
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ai"))
from client import HostClient


def check(value, message):
    if not value:
        raise AssertionError(message)


def stable(value):
    if isinstance(value, dict):
        return {k: stable(v) for k, v in value.items() if k not in ("ready", "error")}
    if isinstance(value, list):
        return [stable(v) for v in value]
    return round(value, 6) if isinstance(value, float) else value


def musical(state):
    return stable({k: state[k] for k in ("bpm", "timeSig", "loop", "metronome", "tracks", "master", "lengthBeats")})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app" / "AIForMusic.exe")
    parser.add_argument("--crash-dump-dir", type=Path, help="Opt-in local native crash dump directory")
    parser.add_argument("--plugin", type=Path, help="Optional real VST3 effect for successful folder scans and master-chain checks")
    options = parser.parse_args()
    workspace = ROOT / ".runtime" / ("commands-v2-" + uuid.uuid4().hex[:8])
    workspace.mkdir(parents=True)
    endpoint = workspace / ".runtime" / "session.json"
    checks = []
    undo_count = 0
    methods = set()
    child = subprocess.Popen([str(options.exe), "--headless", "--workspace", str(workspace),
                              "--settings-dir", str(workspace / ".runtime/settings"),
                              *(["--crash-dump-dir", str(options.crash_dump_dir.resolve())] if options.crash_dump_dir else [])], cwd=ROOT,
                             creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        deadline = time.monotonic() + 45
        while not endpoint.exists():
            check(child.poll() is None, "Native process exited during startup")
            check(time.monotonic() < deadline, "Native endpoint timed out")
            time.sleep(0.1)
        client = HostClient(endpoint)

        def read(method="session.get", params=None):
            methods.add(method)
            return client.call(method, params)["result"]

        def edit(method, params=None):
            methods.add(method)
            return client.call(method, params, expected_revision=client.call("session.get")["revision"])["result"]

        def reversible(method, params, verify=lambda state, result: None, label=None):
            nonlocal undo_count
            before = musical(read())
            result = edit(method, params)
            after_state = read()
            verify(after_state, result)
            after = musical(after_state)
            check(after != before, f"{method} did not change musical state")
            check(after_state["canUndo"], f"{method} did not create an undo transaction")
            check(edit("edit.undo"), f"{method}: undo unavailable")
            check(musical(read()) == before, f"{method}: undo did not restore state\n{json.dumps(musical(read()))}\nexpected {json.dumps(before)}")
            check(read()["canRedo"], f"{method}: missing redo")
            check(edit("edit.redo"), f"{method}: redo unavailable")
            check(musical(read()) == after, f"{method}: redo did not restore result")
            check(edit("edit.undo"), f"{method}: second undo unavailable")
            check(musical(read()) == before, f"{method}: second undo did not restore state")
            undo_count += 2
            checks.append(label or method)
            return result

        def reject(method, params):
            before = musical(read())
            history = {k: read()[k] for k in ("undo", "redo", "canUndo", "canRedo")}
            revision = client.call("session.get")["revision"]
            response = client.request(method, params, expected_revision=revision)
            check(not response["ok"], f"Invalid {method} accepted")
            check(client.call("session.get")["revision"] == revision and musical(read()) == before,
                  f"Invalid {method} partially changed the session")
            check({k: read()[k] for k in history} == history, f"Invalid {method} changed undo/redo history")

        def get_track(state, track_id):
            return next(t for t in state["tracks"] if t["id"] == track_id)

        def get_clip(state, clip_id):
            return next(c for t in state["tracks"] for c in t["clips"] if c["id"] == clip_id)

        state = read()
        edit("project.create", {"name": "Commands fixture"})
        required = {"revision", "projectName", "projectPath", "bpm", "timeSig", "loop", "metronome", "undo", "redo",
                    "canUndo", "canRedo", "playing", "positionBeats", "positionSeconds", "lengthBeats", "audioDevice",
                    "sampleRate", "bufferSize", "aiEndpoint", "master", "tracks", "jobs"}
        check(required <= state.keys() and state["lengthBeats"] == 0 and state["aiEndpoint"], "Incomplete session snapshot")
        missing_revision = client.request("track.add", {"name": "must fail"})
        check(not missing_revision["ok"] and "expectedRevision" in missing_revision["error"], "TCP accepted missing revision")
        checks.append("session schema and TCP revision enforcement")

        reversible("track.add", {"name": "Synth", "kind": "instrument", "color": "#123abc", "index": 0},
                   lambda s, r: check(s["tracks"][0]["kind"] == "instrument" and len(s["tracks"][0]["plugins"]) == 1
                                      and s["tracks"][0]["color"] == "#123abc", "Instrument track defaults incorrect"),
                   "track.add instrument/index/color and automatic 4OSC")
        reversible("track.add", {"name": "Empty instrument", "kind": "instrument", "instrument": False},
                   lambda s, r: check(not s["tracks"][0]["plugins"], "instrument:false added a synth"), "track.add instrument:false")
        t1 = edit("track.add", {"name": "MIDI"})["trackId"]
        t2 = edit("track.add", {"name": "Audio", "kind": "audio"})["trackId"]
        reversible("track.rename", {"trackId": t1, "name": "Renamed"},
                   lambda s, r: check(get_track(s, t1)["name"] == "Renamed", "Track rename failed"))
        reversible("track.color", {"trackId": t1, "color": "#be4a7f"},
                   lambda s, r: check(get_track(s, t1)["color"] == "#be4a7f", "Track color failed"))
        reversible("track.pan", {"trackId": t1, "pan": -0.6},
                   lambda s, r: check(abs(get_track(s, t1)["pan"] + 0.6) < 1e-5, "Track pan failed"))
        reversible("track.arm", {"trackId": t1, "enabled": True},
                   lambda s, r: check(get_track(s, t1)["armed"], "Track arm failed"))
        reversible("track.move", {"trackId": t2, "index": 0},
                   lambda s, r: check(s["tracks"][0]["id"] == t2, "Track move failed"))
        reversible("track.delete", {"trackId": t2}, lambda s, r: check(len(s["tracks"]) == 1, "Track delete failed"))
        reversible("track.gain", {"trackId": "master", "db": -9},
                   lambda s, r: check(abs(s["master"]["gainDb"] + 9) < 0.01, "Master gain failed"), "master gain")
        reversible("track.pan", {"trackId": "master", "pan": 0.4},
                   lambda s, r: check(abs(s["master"]["pan"] - 0.4) < 1e-5, "Master pan failed"), "master pan")
        reject("track.color", {"trackId": t1, "color": "blue"})
        reject("track.move", {"trackId": t1, "index": 50})

        notes = [{"pitch": 60, "startBeat": 0.13, "lengthBeats": 0.37, "velocity": 90},
                 {"pitch": 67, "startBeat": 2, "lengthBeats": 2, "velocity": 105}]
        clip_id = edit("midi.add", {"trackId": t1, "name": "Notes", "startBeat": 4, "lengthBeats": 8, "notes": notes})["clipId"]
        check(get_clip(read(), clip_id)["type"] == "midi" and get_track(read(), t1)["kind"] == "instrument", "MIDI kind missing")
        reversible("clip.move", {"clipId": clip_id, "startBeat": 7, "trackId": t2},
                   lambda s, r: check(get_track(s, t2)["clips"][0]["startBeat"] == 7
                                      and get_track(s, t2)["clips"][0]["lengthBeats"] == 8, "Clip move failed"))
        reversible("clip.resize", {"clipId": clip_id, "startBeat": 5, "lengthBeats": 5},
                   lambda s, r: check(get_clip(s, clip_id)["startBeat"] == 5 and get_clip(s, clip_id)["lengthBeats"] == 5,
                                      "Clip resize failed"), "MIDI resize")
        reversible("clip.resize", {"clipId": clip_id, "startBeat": 2, "lengthBeats": 10},
                   lambda s, r: check(abs(get_clip(s, clip_id)["notes"][0]["startBeat"] - 2.13) < 1e-6,
                                      "MIDI left extension moved the notes in the timeline"), "MIDI left extension preserves notes")
        reversible("clip.rename", {"clipId": clip_id, "name": "New notes"},
                   lambda s, r: check(get_clip(s, clip_id)["name"] == "New notes", "Clip rename failed"))
        reversible("clip.mute", {"clipId": clip_id, "enabled": True},
                   lambda s, r: check(get_clip(s, clip_id)["muted"], "Clip mute failed"))
        reversible("clip.duplicate", {"clipId": clip_id},
                   lambda s, r: check(get_clip(s, r["clipId"])["startBeat"] == 12
                                      and get_clip(s, r["clipId"])["notes"] == get_clip(s, clip_id)["notes"], "Default duplicate failed"))
        reversible("clip.duplicate", {"clipId": clip_id, "startBeat": 18, "trackId": t2},
                   lambda s, r: check(get_track(s, t2)["clips"][0]["id"] == r["clipId"], "Cross-track duplicate failed"),
                   "clip.duplicate explicit target")

        def verify_split(s, result):
            left, right = (get_clip(s, i) for i in result["clipIds"])
            check(left["startBeat"] == 4 and left["lengthBeats"] == 3, "Split left range wrong")
            check(right["startBeat"] == 7 and right["lengthBeats"] == 5, "Split right range wrong")
            check(left["notes"][-1]["lengthBeats"] == 1 and right["notes"][0]["startBeat"] == 0
                  and right["notes"][0]["lengthBeats"] == 1, "Split notes not relative to visible clip")
        reversible("clip.split", {"clipId": clip_id, "beat": 7}, verify_split, "MIDI split and crossing note")
        reversible("clip.delete", {"clipIds": [clip_id]}, lambda s, r: check(not get_track(s, t1)["clips"], "Clip deletion failed"))
        reject("clip.delete", {"clipIds": [clip_id, "missing"]})
        reject("clip.split", {"clipId": clip_id, "beat": 4})
        replacement = [{"pitch": 72, "startBeat": 1, "lengthBeats": 1, "velocity": 110}]
        reversible("midi.set_notes", {"clipId": clip_id, "notes": replacement},
                   lambda s, r: check(get_clip(s, clip_id)["notes"] == replacement, "set_notes failed"))
        for field, invalid in (("pitch", 128), ("pitch", 60.5), ("startBeat", -0.1), ("velocity", 0), ("lengthBeats", 9)):
            bad = copy.deepcopy(replacement)
            bad[0][field] = invalid
            reject("midi.set_notes", {"clipId": clip_id, "notes": bad})
        checks.append("atomic MIDI and clip validation")
        reversible("midi.quantize", {"clipId": clip_id, "grid": 0.25},
                   lambda s, r: check(abs(get_clip(s, clip_id)["notes"][0]["startBeat"] - 0.25) < 1e-6, "Quantize failed"))
        reversible("midi.quantize", {"clipId": clip_id, "grid": 0.25, "strength": 0.5, "lengths": True},
                   lambda s, r: check(abs(get_clip(s, clip_id)["notes"][0]["startBeat"] - 0.19) < 1e-6
                                      and abs(get_clip(s, clip_id)["notes"][0]["lengthBeats"] - 0.31) < 1e-6, "Partial quantize failed"),
                   "quantize strength and lengths")

        step = {"clipId": clip_id, "pitch": 36, "startBeat": 1.25, "lengthBeats": 0.2, "velocity": 78, "enabled": True}
        added_note = {"pitch": 36, "startBeat": 1.25, "lengthBeats": 0.2, "velocity": 78}
        reversible("midi.step_set", step,
                   lambda s, r: check(stable(get_clip(s, clip_id)["notes"]) == [notes[0], added_note, notes[1]],
                                      "Step editing disturbed off-grid notes"), "step grid uses the existing MIDI clip and undo history")
        reject("midi.step_set", {**step, "startBeat": 7.9})
        step_clip = edit("midi.add", {"trackId": t1, "startBeat": 4, "lengthBeats": 8, "notes": notes})["clipId"]
        edit("clip.resize", {"clipId": step_clip, "startBeat": 7, "lengthBeats": 5})
        trimmed = get_clip(read(), step_clip)
        check(trimmed["notes"][0]["startsBeforeClip"], "Left-edge sustain was not distinguished from a new attack")
        trimmed_step = {**step, "clipId": step_clip}
        edit("midi.step_set", trimmed_step)
        edit("midi.step_set", trimmed_step)
        check(len(get_clip(read(), step_clip)["notes"]) == 2, "Repeating step insertion duplicated a note")
        edit("midi.step_set", {"clipId": step_clip, "pitch": 67, "startBeat": 0, "enabled": False})
        check(get_clip(read(), step_clip)["notes"][0]["startsBeforeClip"], "Disabling a step deleted a held note that began before the trim")
        edit("clip.resize", {"clipId": step_clip, "startBeat": 4, "lengthBeats": 8})
        restored = get_clip(read(), step_clip)
        check(stable(restored["notes"]) == [*notes, {**added_note, "startBeat": 4.25}], "Editing the step erased trimmed source notes")
        edit("clip.delete", {"clipIds": [step_clip]})
        checks.append("idempotent MIDI steps preserve notes outside a trimmed clip and at its left edge")

        source = workspace / "levels.wav"
        with wave.open(str(source), "wb") as output:
            output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            output.writeframes(b"".join(struct.pack("<hh", *([round(math.sin(i * 2 * math.pi * 440 / 48000)
                                                                    * (3276 if i < 48000 else 26214))] * 2))
                                       for i in range(96000)))
        reversible("audio.import", {"trackId": t2, "path": str(source), "startBeat": 12},
                   lambda s, r: check(get_clip(s, r["clipId"])["startBeat"] == 12, "Beat audio import failed"), "audio.import beats")
        audio = edit("audio.import", {"trackId": t2, "path": str(source), "startBeat": 12})["clipId"]
        revision = client.call("session.get")["revision"]
        full = read("audio.peaks", {"clipId": audio, "points": 64})
        check(full["channels"] == 1 and len(full["peaks"]) == 128, "Peaks shape wrong")
        check(max(abs(x) for x in full["peaks"][:64]) < 0.11 and max(full["peaks"][64:]) > 0.79, "Peaks not covering source")
        check(full == read("audio.peaks", {"clipId": audio, "points": 64}), "Cached peaks changed")
        check(client.call("session.get")["revision"] == revision, "Peaks changed revision")
        check(len(read("audio.peaks", {"clipId": audio, "points": 4096})["peaks"]) == 8192, "High resolution waveform shape wrong")
        asset = Path(get_clip(read(), audio)["file"])
        original_bytes = asset.read_bytes()
        previous_mtime = asset.stat().st_mtime
        with wave.open(str(asset), "wb") as output:
            output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            output.writeframes(bytes(96000 * 4))
        os.utime(asset, (previous_mtime + 2, previous_mtime + 2))
        check(not any(read("audio.peaks", {"clipId": audio, "points": 64})["peaks"]), "Waveform cache ignored changed source")
        asset.write_bytes(original_bytes)
        os.utime(asset, (previous_mtime + 4, previous_mtime + 4))
        check(read("audio.peaks", {"clipId": audio, "points": 64}) == full, "Waveform cache did not rebuild")
        checks.append("waveform resolution and per-file cache invalidation")

        def verify_audio_trim(s, result):
            c = get_clip(s, audio)
            check(c["offsetBeats"] == 2 and c["lengthBeats"] == 2, "Audio offset not adjusted")
            peaks = read("audio.peaks", {"clipId": audio, "points": 32})["peaks"]
            check(min(peaks) < -0.79 and all(abs(v) > 0.79 for v in peaks), "Trimmed peaks did not use the visible source range")
        reversible("clip.resize", {"clipId": audio, "startBeat": 14, "lengthBeats": 2}, verify_audio_trim, "audio trim and cached visible peaks")
        reversible("clip.split", {"clipId": audio, "beat": 14},
                   lambda s, r: check(get_clip(s, r["clipIds"][1])["offsetBeats"] == 2, "Audio split offset wrong"), "audio split")
        reversible("clip.delete", {"clipIds": [clip_id, audio]},
                   lambda s, r: check(all(not t["clips"] for t in s["tracks"]), "Bulk delete failed"), "bulk clip delete")
        reject("audio.peaks", {"clipId": audio, "points": 15})
        reject("audio.peaks", {"clipId": clip_id, "points": 64})
        reject("clip.resize", {"clipId": audio, "startBeat": 11, "lengthBeats": 5})
        checks.append("audio.peaks cache, schema and read-only revision")
        fade_settings = {"clipId": audio, "gainDb": -6, "fadeInMs": 500, "fadeOutMs": 500}
        reversible("clip.audio_set", fade_settings,
                   lambda s, r: check(all(abs(get_clip(s, audio)[k] - fade_settings[k]) < 0.001
                                          for k in ("gainDb", "fadeInMs", "fadeOutMs")), "Audio clip controls did not update"),
                   "clip gain and two fades share one undo transaction")
        reject("clip.audio_set", {"clipId": clip_id, "gainDb": -6})
        reject("clip.audio_set", {**fade_settings, "fadeInMs": 1600})
        reject("clip.audio_set", {"clipId": audio})

        def verify_new_plugin_track(s, result):
            new = get_track(s, result["trackId"])
            check(new["name"] == "New synth" and new["kind"] == "instrument" and new["color"] == "#123456"
                  and [p["id"] for p in new["plugins"]] == [result["instanceId"]], "New track and instrument disagree")
        reversible("plugin.builtin", {"newTrack": True, "name": "New synth", "color": "#123456", "type": "4osc"},
                   verify_new_plugin_track, "new track and plugin insertion undo together")
        reject("plugin.load", {"newTrack": True, "pluginId": "missing"})
        reject("plugin.builtin", {"newTrack": True, "trackId": t1, "type": "4osc"})

        for builtin in ("4osc", "eq", "reverb", "delay", "compressor", "chorus"):
            def verify_plugin(s, result, builtin=builtin):
                plugin = get_track(s, t1)["plugins"][0]
                check(plugin["builtin"] and plugin["enabled"] and plugin["hasEditor"]
                      and plugin["type"] == ("instrument" if builtin == "4osc" else "effect"), "Built-in descriptor wrong")
                check({"id", "name", "manufacturer", "type", "builtin", "enabled", "ready", "error", "hasEditor"} <= plugin.keys(),
                      "Incomplete plugin descriptor")
            reversible("plugin.builtin", {"trackId": t1, "type": builtin}, verify_plugin, f"plugin.builtin {builtin}")
        plugins = [edit("plugin.builtin", {"trackId": t1, "type": kind})["instanceId"] for kind in ("eq", "reverb", "delay")]
        reversible("plugin.enable", {"instanceId": plugins[0], "enabled": False},
                   lambda s, r: check(not get_track(s, t1)["plugins"][0]["enabled"], "Plugin enable failed"))
        reversible("plugin.move", {"instanceId": plugins[2], "index": 0},
                   lambda s, r: check(get_track(s, t1)["plugins"][0]["id"] == plugins[2], "Plugin move to start failed"))
        reversible("plugin.move", {"instanceId": plugins[0], "index": 2},
                   lambda s, r: check(get_track(s, t1)["plugins"][-1]["id"] == plugins[0], "Plugin move to end failed"), "plugin.move end")
        reversible("plugin.remove", {"instanceId": plugins[1]},
                   lambda s, r: check(len(get_track(s, t1)["plugins"]) == 2, "Plugin remove failed"))
        reversible("plugin.builtin", {"trackId": "master", "type": "eq", "index": 0},
                   lambda s, r: check(len(s["master"]["plugins"]) == 1, "Master chain failed"), "master plugin chain")
        parameters = read("plugin.parameters", {"instanceId": plugins[0]})
        check(parameters, "Built-in parameters unavailable")
        checks.append("built-in parameter discovery and hidden fixed plugins")
        parameter = next(p for p in parameters if "gain" in p["name"].lower())
        target = 0.75 if parameter["normalized"] < 0.5 else 0.25
        edit("plugin.parameter_set", {"instanceId": plugins[0], "parameterId": parameter["id"], "normalized": target})
        def parameter_value():
            return next(p["normalized"] for p in read("plugin.parameters", {"instanceId": plugins[0]}) if p["id"] == parameter["id"])
        check(abs(parameter_value() - target) < 1e-5, "Built-in parameter did not change")
        edit("edit.undo")
        check(abs(parameter_value() - parameter["normalized"]) < 1e-5, "Built-in parameter undo failed")
        edit("edit.redo")
        check(abs(parameter_value() - target) < 1e-5, "Built-in parameter redo failed")
        edit("edit.undo")
        undo_count += 2
        checks.append("built-in parameter edit, undo and redo")

        reversible("transport.loop", {"enabled": True, "startBeat": 2, "endBeat": 10},
                   lambda s, r: check(s["loop"] == {"enabled": True, "startBeat": 2, "endBeat": 10}, "Loop failed"))
        reversible("transport.metronome", {"enabled": True}, lambda s, r: check(s["metronome"], "Metronome failed"))
        reversible("timesig.set", {"numerator": 6, "denominator": 8},
                   lambda s, r: check(s["timeSig"] == {"numerator": 6, "denominator": 8}
                                      and get_clip(s, clip_id)["lengthBeats"] == 8, "Time signature changed quarter-note positions"))
        reject("timesig.set", {"numerator": 4, "denominator": 3})
        reject("transport.loop", {"startBeat": 8, "endBeat": 2})
        edit("transport.loop", {"enabled": True, "startBeat": 2, "endBeat": 10})
        reversible("tempo.set", {"bpm": 90},
                   lambda s, r: check(s["bpm"] == 90 and s["loop"]["startBeat"] == 2 and s["loop"]["endBeat"] == 10,
                                      "Tempo did not preserve beat loop range"), "tempo and loop undo together")
        edit("edit.undo")
        edit("timesig.set", {"numerator": 6, "denominator": 8})
        edit("transport.seek", {"beat": 8})
        state = read()
        check(abs(state["positionSeconds"] - 4) < 1e-6 and abs(state["positionBeats"] - 8) < 1e-6, "6/8 seek did not use quarter notes")
        edit("edit.undo")
        check(abs(read()["positionBeats"]) < 1e-6, "Seek undo did not restore playhead")
        edit("edit.undo")
        # Headless has no audio device, so exercise both toggle branches without relying on a running clock.
        edit("transport.toggle")
        edit("transport.stop")
        edit("transport.toggle")
        edit("transport.stop")
        checks.append("transport.toggle and quarter-note seek in 6/8")

        def wait(job_id):
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                job = read("jobs.get", {"jobId": job_id})
                if not job["running"]:
                    check(job["result"]["ok"], str(job))
                    return job["result"]
                time.sleep(0.1)
            raise TimeoutError(job_id)

        folder = workspace / "scan"
        folder.mkdir()
        (folder / "broken.vst3").write_text("not a plugin")
        (folder / "nested").mkdir()
        (folder / "nested" / "also-broken.vst3").write_text("not a plugin either")
        bundle = folder / "bundle.vst3"
        bundle.mkdir()
        (bundle / "do-not-recurse.vst3").write_text("bundle internals")
        scan = edit("plugins.scan_folder", {"path": str(folder)})["jobId"]
        result = wait(scan)
        check(result["added"] == 0 and len(result["failed"]) == 3
              and all(e["path"] and e["error"] for e in result["failed"]), "Folder scan did not isolate every failed plugin")
        check(read()["jobs"][-1]["jobId"] == scan and not read()["jobs"][-1]["running"], "Recent jobs not in snapshot")
        checks.append("sequential scan_folder with three isolated failures and bundle traversal")
        empty = workspace / "empty-scan"
        empty.mkdir()
        for i in range(11):
            wait(edit("plugins.scan_folder", {"path": str(empty)})["jobId"])
        check(len(read()["jobs"]) == 10, "Jobs not limited to last ten")
        checks.append("empty scans and ten-job history limit")

        if options.plugin:
            real_folder = workspace / "real-scan"
            real_folder.mkdir()
            copied_plugin = real_folder / options.plugin.name
            if options.plugin.is_dir():
                shutil.copytree(options.plugin, copied_plugin)
            else:
                shutil.copy2(options.plugin, copied_plugin)
            (real_folder / "bad.vst3").write_text("invalid plugin")
            result = wait(edit("plugins.scan_folder", {"path": str(real_folder)})["jobId"])
            check(result["added"] >= 1 and len(result["failed"]) == 1, "Mixed folder scan did not register successful plugin")
            available = read("plugins.list")
            selected = next(p for p in available if Path(p["path"]) == copied_plugin)
            check(isinstance(selected["category"], str) and not selected["instrument"], "Plugin category/instrument metadata incorrect")
            checks.append("successful folder scan, isolated failure and plugin categories")
            master_id = edit("plugin.load", {"trackId": "master", "pluginId": selected["id"], "index": 0})["instanceId"]
            deadline = time.monotonic() + 30
            while not read()["master"]["plugins"][0]["ready"]:
                check(time.monotonic() < deadline, "Master plugin initialization timed out")
                time.sleep(0.1)
            edit("edit.undo")
            check(not read()["master"]["plugins"], "Master plugin load undo failed")
            edit("edit.redo")
            check(read()["master"]["plugins"][0]["id"] == master_id, "Master plugin load redo lost identity")
            undo_count += 1
            checks.append("external plugin.load master/index and undo/redo")
            parameters = read("plugin.parameters", {"instanceId": master_id})
            parameter = next(p for p in parameters if p["name"].lower() in ("output level", "output gain"))
            target = max(0.05, parameter["normalized"] - 0.05)
            edit("plugin.parameter_set", {"instanceId": master_id, "parameterId": parameter["id"], "normalized": target})
            def external_value():
                return next(p["normalized"] for p in read("plugin.parameters", {"instanceId": master_id}) if p["id"] == parameter["id"])
            check(abs(external_value() - target) < 0.002, "External parameter did not change")
            edit("edit.undo")
            check(abs(external_value() - parameter["normalized"]) < 0.002, "External parameter undo failed")
            edit("edit.redo")
            check(abs(external_value() - target) < 0.002, "External parameter redo failed")
            edit("edit.undo")
            undo_count += 2
            checks.append("external native parameter edit/undo/redo")

        rendered = wait(edit("render.start", {"startBeat": 12, "endBeat": 14})["jobId"])
        check(rendered["frames"] == 48000 and rendered["rms"] > 0.001, "Beat render range failed")
        checks.append("render.start beat range with nonzero start")
        baseline = wait(edit("render.start", {"startBeat": 12, "endBeat": 16})["jobId"])
        edit("clip.audio_set", fade_settings)
        faded = wait(edit("render.start", {"startBeat": 12, "endBeat": 16})["jobId"])

        def window_rms(path, start, end):
            with wave.open(path, "rb") as wav:
                size = wav.getsampwidth()
                wav.setpos(round(wav.getframerate() * start))
                data = wav.readframes(round(wav.getframerate() * (end - start)))
            return math.sqrt(sum(int.from_bytes(data[i:i + size], "little", signed=True) ** 2
                                 for i in range(0, len(data), size)) / (len(data) / size))

        def gain_ratio(start, end):
            return window_rms(faded["path"], start, end) / window_rms(baseline["path"], start, end)

        check(0.48 < gain_ratio(0.7, 0.9) < 0.52, "Clip gain was not applied to the rendered audio")
        check(gain_ratio(0.05, 0.1) < 0.25 and gain_ratio(1.9, 1.95) < 0.25, "Fades did not attenuate both edges of the rendered WAV")
        checks.append("rendered WAV reflects clip gain and fade-in/fade-out")
        edit("project.save")
        original = Path(read()["projectPath"]).parent
        copied = workspace / "Copied Project"
        edit("project.save_as", {"path": str(copied)})
        state = read()
        check(Path(state["projectPath"]).parent == copied and state["projectName"] == copied.name, "Save As did not switch projects")
        copied_audio = get_clip(state, audio)
        check(Path(copied_audio["file"]).is_relative_to(copied) and Path(copied_audio["file"]).exists(), "Save As did not relocate audio assets")
        check((original / "project.aimusic").exists() and (copied / "project.aimusic").exists(), "Save As lost source project")
        check(read("audio.peaks", {"clipId": audio, "points": 64}) == full, "Save As changed waveform")
        edit("project.save")
        edit("project.open", {"path": str(copied / "project.aimusic")})
        reopened = get_clip(read(), audio)
        check(reopened["file"] == copied_audio["file"], "Reopen lost relocated asset")
        check(all(abs(reopened[k] - fade_settings[k]) < 0.001 for k in ("gainDb", "fadeInMs", "fadeOutMs")), "Reopen lost clip gain or fades")
        checks.append("project.save_as copy, switch, assets and reopen")

        report = {"ok": True, "checksPassed": len(checks), "undoChecksPassed": undo_count,
                  "methodsExercised": sorted(methods), "checks": checks, "workspace": str(workspace)}
        (ROOT / ".runtime" / "commands-v2.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(json.dumps(report, indent=2))
    finally:
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=10)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait(timeout=5)


if __name__ == "__main__":
    main()
