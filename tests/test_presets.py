"""Exercise the local sound library and compare WAVs from real VST3 presets."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import time
import uuid

from integration import wait_for_job
from test_takes import max_difference
from test_v3 import ROOT, native_host, rms, stable, wait_until


def preset_file(path):
    raw = path.read_bytes()
    assert raw[:8] == b"AFMPRST1"
    length = struct.unpack_from("<I", raw, 8)[0]
    return json.loads(raw[12:12 + length]), raw[12 + length:]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--instrument", type=Path, help="Installed Serum VST3")
    parser.add_argument("--effect", type=Path, help="Installed Pro-Q 3 VST3")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(value, message):
        if not value:
            raise AssertionError(message)
        checks.append(message)

    with native_host(args.exe) as host:
        def library():
            return host.read("preset.list")

        def save(kind, name, **target):
            return host.edit("preset.save", {"kind": kind, "name": name, **target})

        def load(preset, **target):
            return host.edit("preset.apply", {"presetId": preset["id"], **target})

        def reject(method, params, text):
            before = host.read()
            result = host.client.request(method, params, expected_revision=before["revision"])
            after = host.read()
            check(not result["ok"] and text in result["error"], f"{method} rejects {text}")
            check(all(stable(before[k]) == stable(after[k]) for k in ("tracks", "undo", "redo", "revision", "presetLibraryRevision")),
                  "rejected preset leaves the arrangement and history intact")

        def builtin(track, kind):
            return host.edit("plugin.builtin", {"trackId": track, "type": kind})["instanceId"]

        def params(instance):
            return host.read("plugin.parameters", {"instanceId": instance})

        def param(instance, name, value=None):
            item = next(p for p in params(instance) if p["name"] == name)
            if value is not None:
                host.edit("plugin.parameter_set", {"instanceId": instance, "parameterId": item["id"], "normalized": value})
            return item

        def clip(track):
            note = {"pitch": 57, "startBeat": 0, "lengthBeats": 3.9, "velocity": 95}
            return host.edit("midi.add", {"trackId": track, "startBeat": 2, "lengthBeats": 4, "midiChannel": 2, "notes": [note]})["clipId"]

        check(library() == {"presets": [], "unreadable": 0}, "a fresh workspace has an empty sound library")
        synth = host.edit("track.add", {"kind": "instrument", "name": "Local voice", "color": "#2a8090"})["trackId"]
        oscillator = host.track(synth)["plugins"][0]["id"]
        note_clip = clip(synth)
        host.edit("plugin.state_set", {"instanceId": oscillator, "properties": {"waveShape1": 2, "waveShape2": 0}})
        delay = builtin(synth, "delay")
        host.edit("plugin.state_set", {"instanceId": delay, "properties": {"length": 237}})
        host.edit("plugin.enable", {"instanceId": delay, "enabled": False})
        host.edit("track.gain", {"trackId": synth, "db": -8})
        host.edit("track.pan", {"trackId": synth, "pan": 0.24})
        host.edit("track.rename", {"trackId": synth, "name": "Later name"})
        host.edit("edit.undo")
        before = host.read()
        request = {"kind": "track", "name": "柔和 Pad", "trackId": synth}
        request_id = str(uuid.uuid4())
        first = host.client.request("preset.save", request, expected_revision=before["revision"], request_id=request_id)
        second = host.client.request("preset.save", request, expected_revision=before["revision"], request_id=request_id)
        check(first["ok"] and first == second and len(library()["presets"]) == 1, "a retry saves one preset file")
        track_sound = first["result"]
        path = host.workspace / "Presets" / (track_sound["id"] + ".afmpreset")
        original_header, original_payload = preset_file(path)
        edited = host.edit("preset.update", {"presetId": track_sound["id"], "favorite": True, "name": "暖色 Pad"})
        check(edited["favorite"] and preset_file(path)[1] == original_payload, "rename and favorite preserve the exact sound payload")
        after = host.read()
        check(after["revision"] == before["revision"] and after["redo"] == before["redo"]
              and after["presetLibraryRevision"] == before["presetLibraryRevision"] + 2,
              "library writes preserve the project's undo and redo branch")
        duplicate = save("track", "暖色 Pad", trackId=synth)
        check(duplicate["id"] != track_sound["id"] and len(library()["presets"]) == 2, "same names do not overwrite an existing preset")
        reject("preset.save", {"kind": "effects", "name": " ", "trackId": synth}, "1 to 100 characters")
        reject("preset.apply", {"presetId": "../../escape", "newTrack": True}, "Invalid preset ID")
        check(host.track(synth)["clips"][0]["id"] == note_clip, "saving the library leaves the source MIDI untouched")
        fx = save("effects", "Delay settings", trackId=synth)
        check([d["key"] for d in fx["devices"]] == ["builtin:delay"], "effect presets exclude the instrument")
        reject("preset.apply", {"presetId": fx["id"], "instanceId": oscillator}, "Only a device preset")
        load(fx, trackId=synth)
        applied = host.track(synth)["plugins"]
        check(len(applied) == 3 and applied[0]["id"] == oscillator and not applied[-1]["enabled"], "appending an effect restores bypass and preserves the instrument")
        check(host.read("plugin.state", {"instanceId": applied[-1]["id"]})["properties"]["length"] == 237, "the restored built-in effect has its saved non-automatable setting")
        load(fx, trackId=synth, replaceEffects=True)
        check(len(host.track(synth)["plugins"]) == 2 and host.track(synth)["plugins"][0]["id"] == oscillator,
              "replacing effects leaves the instrument in place")

        host.edit("project.new")
        result = load(track_sound, newTrack=True)
        target = result["trackId"]
        loaded = host.track(target)
        check(loaded["name"] == "暖色 Pad" and loaded["kind"] == "instrument" and loaded["color"] == "#2a8090"
              and abs(loaded["gainDb"] + 8) < 0.001 and abs(loaded["pan"] - 0.24) < 0.001 and not loaded["clips"],
              "a new project loads the saved track type, color and mix with a fresh arrangement")
        check([p["presetKey"] for p in loaded["plugins"]] == ["builtin:4osc", "builtin:delay"]
              and all(p["id"] not in (oscillator, delay) for p in loaded["plugins"]), "track presets allocate fresh device identities")
        host.edit("edit.undo")
        check(not host.read()["tracks"], "one undo removes the whole preset track")
        host.edit("edit.redo")
        check(len(host.track(target)["plugins"]) == 2, "one redo restores the full track")

        group = host.edit("track.add", {"kind": "group", "name": "Destination mix"})["trackId"]
        host.edit("routing.output_set", {"trackIds": [target], "outputId": group})
        dest_clip = clip(target)
        host.edit("automation.set", {"trackId": target, "param": "volume", "points": [{"beat": 0, "value": 0.4}]})
        preserved = host.track(target)
        load(track_sound, trackId=target)
        updated = host.track(target)
        check(updated["clips"][0]["id"] == dest_clip and updated["automation"] == preserved["automation"]
              and updated["outputId"] == group and updated["name"] == preserved["name"], "loading a track sound keeps the existing clips, mix automation and output")

        broken_id = uuid.uuid4().hex
        broken = original_header | {"id": broken_id, "name": "Missing dependency"}
        broken["devices"][-1] = {"key": "vst3:deadbeef:missing:effect", "name": "Missing FX",
                                 "manufacturer": "Unavailable", "version": "1", "instrument": False}
        header = json.dumps(broken, ensure_ascii=False).encode()
        path.with_name(broken_id + ".afmpreset").write_bytes(b"AFMPRST1" + struct.pack("<I", len(header)) + header + original_payload)
        path.with_name("corrupt.afmpreset").write_bytes(b"invalid")
        listing = library()
        check(listing["unreadable"] == 1 and next(p for p in listing["presets"] if p["id"] == broken_id)["missingDevices"] == ["Missing FX"],
              "the browser reports missing dependencies and counts unreadable files")
        reject("preset.apply", {"presetId": broken_id, "trackId": target}, "Missing preset plugins; scan first: Missing FX")

        if args.instrument and args.effect:
            host.edit("project.new")
            for vst in (args.instrument, args.effect):
                wait_for_job(host.client, host.edit("plugins.scan", {"path": str(vst.resolve())})["jobId"])
            catalog = host.read("plugins.list")
            serum = next(p for p in catalog if p["name"] == "Serum")
            proq = next(p for p in catalog if p["manufacturer"] == "FabFilter" and p["name"] in ("Pro-Q 3", "FabFilter Pro-Q 3"))
            result = host.edit("plugin.load", {"pluginId": serum["id"], "newTrack": True})
            track, instrument = result["trackId"], result["instanceId"]
            effect = host.edit("plugin.load", {"pluginId": proq["id"], "trackId": track})["instanceId"]
            wait_until(lambda: all(p["ready"] for p in host.track(track)["plugins"]), "The VST3 chain did not initialise")
            param(instrument, "A RandPhase", 0)
            param(instrument, "A Phase", 0.31)
            param(effect, "Output Level", 0.44)
            note_clip = clip(track)
            original = host.render(8)[1]
            check(rms(original[1][0]) > 0.005, "the real Serum and Pro-Q 3 chain renders audible MIDI")
            serum_sound = save("device", "Serum · 31", instanceId=instrument)
            chain = save("track", "Serum → Pro-Q 3", trackId=track)
            source = host.workspace / "Presets" / (serum_sound["id"] + ".afmpreset")
            header, payload = preset_file(source)
            chunk = re.search(rb"[0-9]+\.[.A-Za-z0-9+]{100,}", payload)
            assert chunk
            length_digits = chunk.group().index(b".")
            malformed = payload[:chunk.start()] + b"9" * length_digits + payload[chunk.start() + length_digits:]
            corrupt_id = uuid.uuid4().hex
            header_bytes = json.dumps(header | {"id": corrupt_id}).encode()
            source.with_name(corrupt_id + ".afmpreset").write_bytes(
                b"AFMPRST1" + struct.pack("<I", len(header_bytes)) + header_bytes + malformed)
            reject("preset.apply", {"presetId": corrupt_id, "instanceId": instrument}, "Invalid VST3 preset state")
            param(instrument, "A Phase", 0.72)
            changed = host.render(8)[1]
            check(max_difference(changed, original) > 0.001, "changing Serum phase measurably changes the saved reference")
            reject("preset.apply", {"presetId": serum_sound["id"], "instanceId": effect}, "Preset belongs to a different plugin")
            result = load(serum_sound, instanceId=instrument)
            measurements["inPlaceMaxDelta"] = max_difference(original, host.render(8)[1])
            check(result["instanceIds"] == [instrument] and host.track(track)["clips"][0]["id"] == note_clip
                  and measurements["inPlaceMaxDelta"] == 0, "in-place Serum recall retains the instance and reproduces the WAV")
            host.edit("edit.undo")
            check(max_difference(changed, host.render(8)[1]) == 0, "undo restores the sound that preceded the recall")
            host.edit("edit.redo")
            check(max_difference(original, host.render(8)[1]) == 0, "redo reproduces the saved Serum sound")
            phase = param(instrument, "A Phase")["id"]
            host.edit("automation.set", {"trackId": track, "param": f"{instrument}:{phase}", "points": [{"beat": 0, "value": 0.53}]})
            curve = host.track(track)["automation"]
            load(serum_sound, instanceId=instrument)
            time.sleep(0.25)
            check(host.track(track)["automation"] == curve, "recalling an external device preserves its existing automation")
            host.edit("project.new")
            result = load(chain, newTrack=True)
            clip(result["trackId"])
            measurements["crossProjectMaxDelta"] = max_difference(original, host.render(8)[1])
            check(measurements["crossProjectMaxDelta"] == 0, "the VST3 device chain renders the same audio in a second project")
            host.edit("project.save")
            host.edit("project.open", {"path": host.read()["projectPath"]})
            check(max_difference(original, host.render(8)[1]) == 0 and any(p["id"] == chain["id"] for p in library()["presets"]),
                  "reopening the project restores both the chain and library")
            measurements.update(serumVersion=serum["version"], proQVersion=proq["version"])

    result = {"ok": True, "checks": checks, "measurements": measurements,
              "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/presets-verification.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(f"{len(checks)} sound preset checks passed")


if __name__ == "__main__":
    main()
