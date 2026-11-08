"""Verify native macro mappings, automation, WAV output and portable track presets."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

from test_midi_punch import clip_on
from test_v3 import ROOT, native_host, rms, stable, wait_until


LEVEL = "level1"
GAIN = "High-pass gain"


def mapping(instance, param, start, end, curve="linear"):
    return {"instanceId": instance, "parameterId": param, "from": start, "to": end, "curve": curve}


def bank(host, track):
    return host.read("macro.get", {"trackId": track})


def params(host, instance, param):
    return next(p for p in host.read("plugin.parameters", {"instanceId": instance}) if p["id"] == param)


def configure(host, track, name, maps, value=.5):
    return host.edit("macro.configure", {"trackId": track, "name": name, "mappings": maps, "value": value})["macroId"]


def move(host, track, macro, value):
    return host.edit("macro.set", {"trackId": track, "macroId": macro, "value": value})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(condition, label, details=None):
        if not condition:
            raise AssertionError((label, details) if details is not None else label)
        checks.append(label)

    def reject(host, method, payload, expected, *, stale=False):
        before = host.read()
        response = host.client.request(method, payload, expected_revision=before["revision"] - int(stale))
        after = host.read()
        check(not response["ok"] and expected in response["error"]
              and all(stable(before[k]) == stable(after[k]) for k in ("tracks", "revision", "undo", "redo")),
              f"{method} rejects {expected} atomically", response)

    with native_host(args.exe, inputs=True, midi_script=[]) as h:
        track = h.edit("track.add", {"kind": "instrument", "name": "Macro 音色"})["trackId"]
        instrument = h.track(track)["plugins"][0]["id"]
        eq = h.edit("plugin.builtin", {"trackId": track, "type": "eq"})["instanceId"]
        h.edit("tempo.set", {"bpm": 120})
        for target in (track, "master"):
            h.edit("track.gain", {"trackId": target, "db": 0})
        midi = clip_on(h, track, 0, 8, [(69, .05, 7.8)])
        check(not bank(h, track)["macros"] and not bank(h, track)["variations"], "Legacy tracks open with an empty macro bank")
        eq_lane = f"{eq}:{GAIN}"
        original_curve = [{"beat": 0, "value": .35}, {"beat": 6, "value": .35}]
        h.edit("automation.set", {"trackId": track, "param": eq_lane, "points": original_curve})
        maps = [mapping(instrument, LEVEL, .25, .95), mapping(eq, GAIN, .6, .4)]
        macro = configure(h, track, "明暗", maps, .25)
        positions = lambda: [params(h, p, ident)["normalized"] for p, ident in ((instrument, LEVEL), (eq, GAIN))]
        check(all(abs(a - b) < .002 for a, b in zip(positions(), [.425, .55])),
              "One macro applies exact and inverted ranges across two devices", positions())
        h.edit("edit.undo")
        check(not bank(h, track)["macros"] and abs(positions()[1] - .35) < .002,
              "Undoing a new mapping exposes the target's original automation", positions())
        h.edit("edit.redo")
        check(abs(positions()[1] - .55) < .002, "Redo gives the macro control of the mapped parameter", positions())
        check(all(params(h, p, ident).get("macroId") == macro for p, ident in ((instrument, LEVEL), (eq, GAIN))),
              "Both mapped parameters report their owner")
        reject(h, "plugin.parameter_set", {"instanceId": instrument, "parameterId": LEVEL, "normalized": .9}, "controlled by a track macro")
        reject(h, "automation.set", {"trackId": track, "param": eq_lane, "points": []}, "controlled by a track macro")
        reject(h, "macro.configure", {"trackId": track, "name": "Other", "mappings": [maps[0]]}, "controller mapping")
        reject(h, "macro.set", {"trackId": track, "macroId": macro, "value": .8}, "Project changed", stale=True)
        move(h, track, macro, .75)
        check(all(abs(a - b) < .002 for a, b in zip(positions(), [.775, .45])),
              "Moving the named knob drives both processor parameters", positions())
        h.edit("edit.undo")
        check(abs(bank(h, track)["macros"][0]["base"] - .25) < 1e-6 and abs(positions()[0] - .425) < .002,
              "One undo restores the knob and all controlled parameters", positions())
        h.edit("edit.redo")
        check(abs(positions()[0] - .775) < .002, "Redo restores the new sound")

        bright = h.edit("macro.capture_variation", {"trackId": track, "name": "亮"})["variationId"]
        move(h, track, macro, .1)
        dark = h.edit("macro.capture_variation", {"trackId": track, "name": "暗"})["variationId"]
        h.edit("macro.recall_variation", {"trackId": track, "variationId": bright})
        check(len(bank(h, track)["variations"]) == 2 and abs(positions()[1] - .45) < .002, "A variation recalls the complete set of knob positions")
        h.edit("edit.undo")
        check(abs(bank(h, track)["macros"][0]["base"] - .1) < 1e-6, "Variation recall can be undone in one step")
        h.edit("macro.recall_variation", {"trackId": track, "variationId": dark})
        h.edit("transport.play")
        reject(h, "macro.configure", {"trackId": track, "macroId": macro, "name": "Changed"}, "Stop playback")
        move(h, track, macro, 1)
        wait_until(lambda: abs(positions()[0] - .95) < .002, "The macro did not reach the audio graph")
        check(h.read()["playing"] and abs(positions()[1] - .4) < .002, "The macro changes both targets during playback")
        h.edit("transport.stop")

        h.edit("macro.configure", {"trackId": track, "macroId": macro, "value": .25,
                                  "mappings": [maps[0], {**maps[1], "curve": "ease_out"}]})
        check(.4 < positions()[1] < .54 and abs(positions()[0] - .425) < .002, "Easing changes the mapped midpoint without changing its endpoints")
        move(h, track, macro, 0)
        check(abs(positions()[1] - .6) < .002, "An eased inverted range starts at its specified endpoint")
        move(h, track, macro, 1)
        check(abs(positions()[1] - .4) < .002, "An eased inverted range finishes at its specified endpoint")
        move(h, track, macro, .4)
        lane = bank(h, track)["macros"][0]["automationParam"]
        curve = [{"beat": 0, "value": 0}, {"beat": 2, "value": 0}, {"beat": 3, "value": 1}, {"beat": 8, "value": 1}]
        h.edit("automation.set", {"trackId": track, "param": lane, "points": curve})
        _, (rate, samples) = h.render(8)
        low, high = rms(samples[0][rate // 4:3 * rate // 4]), rms(samples[0][2 * rate:3 * rate])
        check(high > .03 and high > 4 * low, "The rendered WAV follows the native macro automation curve", (low, high))
        measurements.update(quiet_rms=low, loud_rms=high)
        h.edit("tempo.set", {"bpm": 90})
        by_id = {a["param"]: a["points"] for a in h.track(track)["automation"]}
        check(stable(by_id[lane]) == stable(curve), "Macro automation keeps its beat positions after a tempo change", by_id)

        folder = Path(h.edit("project.save")["path"])
        h.edit("project.open", {"path": str(folder / "project.aimusic")})
        reopened = bank(h, track)
        check(reopened["macros"][0]["id"] == macro and reopened["macros"][0]["automated"]
              and len(reopened["macros"][0]["mappings"]) == 2 and abs(reopened["macros"][0]["base"] - .4) < 1e-6,
              "Reopen retains native maps, automation, and the saved static knob position", reopened)
        check({v["name"] for v in reopened["variations"]} == {"亮", "暗"}, "Project reopen retains named positions")
        preset = h.edit("preset.save", {"trackId": track, "kind": "track", "name": "Mapped sound"})["id"]
        loaded = h.edit("preset.apply", {"presetId": preset, "newTrack": True})["trackId"]
        fresh = bank(h, loaded)["macros"][0]
        device_ids = {p["id"] for p in h.track(loaded)["plugins"]}
        check(fresh["id"] != macro and {m["instanceId"] for m in fresh["mappings"]} == device_ids
              and not fresh["automated"] and len(bank(h, loaded)["variations"]) == 2,
              "A track preset rebinds the knob and snapshots to new devices without copying song automation", fresh)
        check(abs(params(h, h.track(loaded)["plugins"][0]["id"], LEVEL)["normalized"] - .53) < .002,
              "The loaded preset sounds at its saved macro position")
        reject(h, "preset.apply", {"presetId": preset, "trackId": loaded}, "track without macros")
        duplicate = h.edit("track.duplicate", {"trackId": track})["trackId"]
        dupe = bank(h, duplicate)["macros"][0]
        check(dupe["id"] != macro and {m["instanceId"] for m in dupe["mappings"]} == {p["id"] for p in h.track(duplicate)["plugins"]}
              and dupe["automated"], "Track duplication preserves automation with independent macro and device IDs", dupe)
        h.edit("automation.set", {"trackId": duplicate, "param": dupe["automationParam"], "points": []})
        move(h, duplicate, dupe["id"], .2)
        check(abs(bank(h, track)["macros"][0]["base"] - .4) < 1e-6, "Editing the duplicated knob leaves the original alone")

        h.edit("plugin.remove", {"instanceId": eq})
        check(len(bank(h, track)["macros"][0]["mappings"]) == 1, "Removing a device removes its binding from the active bank")
        h.edit("edit.undo")
        check(len(bank(h, track)["macros"][0]["mappings"]) == 2, "Undo restores the removed device and binding")
        h.edit("automation.set", {"trackId": track, "param": lane, "points": []})
        move(h, track, macro, .65)
        heard = positions()[0]
        h.edit("macro.remove", {"trackId": track, "macroId": macro})
        check(not bank(h, track)["macros"] and abs(positions()[0] - heard) < .002
              and abs(positions()[1] - .35) < .002,
              "Removing the macro retains the last manual sound and restores the underlying EQ curve", positions())
        h.edit("edit.undo")
        check(bank(h, track)["macros"][0]["id"] == macro and len(bank(h, track)["macros"][0]["mappings"]) == 2,
              "Undo restores the entire macro, including its existing variation links")
        check(h.track(track)["clips"][0]["id"] == midi, "Macro edits leave the MIDI arrangement intact")

        branch = h.edit("track.add", {"kind": "audio", "name": "Undo branch"})["trackId"]
        configure(h, branch, "Temporary", [])
        h.edit("edit.undo")
        configure(h, branch, "Kept", [], .7)
        h.edit("project.save")
        h.edit("project.open", {"path": str(folder / "project.aimusic")})
        check([m["name"] for m in bank(h, branch)["macros"]] == ["Kept"],
              "A new macro after undoing the first creation remains attached and saved")

    report = {"ok": True, "checks": checks, "measurements": measurements,
              "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest()}
    (ROOT / ".runtime/track-macros-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Track macros: {len(checks)} checks passed, rendered RMS {measurements}")


if __name__ == "__main__":
    main()
