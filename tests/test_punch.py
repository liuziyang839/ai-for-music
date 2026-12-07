"""Record through the native hosted audio device and measure automatic punch edits."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

from test_routing import amplitude, sine
from test_takes import max_difference
from test_v3 import ROOT, native_host, rms, stable, wait_until


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(value, description):
        if not value:
            raise AssertionError(description)
        checks.append(description)

    def reject(host, method, params, reason):
        before = host.read()
        result = host.client.request(method, params, expected_revision=before["revision"])
        check(not result["ok"] and reason in result["error"], f"{method} rejects {reason}")
        after = host.read()
        check(all(stable(before[key]) == stable(after[key]) for key in ("revision", "undo", "redo", "punch", "tracks")),
              "rejected operation leaves the edit and recording plan intact")

    def range_of(clip):
        return round(clip["startBeat"], 6), round(clip["startBeat"] + clip["lengthBeats"], 6)

    with native_host(args.exe, inputs=True) as host:
        punch = lambda: host.read()["punch"]
        check(punch() == {"enabled": False, "startBeat": 0, "endBeat": 4, "preRollBars": 1, "postRollBars": 0,
                          "countIn": False, "midiMode": "replace", "phase": "idle"}, "older projects open with inactive punch markers")
        lead = host.edit("track.add", {"name": "Main voice", "kind": "audio"})["trackId"]
        room = host.edit("track.add", {"name": "Room microphone", "kind": "audio"})["trackId"]
        inputs = wait_until(lambda: {entry["name"]: entry["id"] for entry in host.read()["inputs"] if entry["type"] == "audio"},
                            "Hosted audio inputs not available")
        for target in ("master", lead, room):
            host.edit("track.gain", {"trackId": target, "db": 0})
        for target, name in ((lead, "Test sine"), (room, "Test silence")):
            host.edit("track.input", {"trackId": target, "inputId": inputs[name]})
            host.edit("track.arm", {"trackId": target, "enabled": True})
        guide = host.workspace / "Guide.wav"
        sine(guide, 330)
        clip_id = host.edit("audio.import", {"trackId": lead, "path": str(guide), "startBeat": 2})["clipId"]
        original = host.render(12)[1]
        host.edit("transport.loop", {"enabled": True, "startBeat": 8, "endBeat": 12})
        reject(host, "transport.punch", {"enabled": True, "startBeat": 4.5, "endBeat": 4.51}, "at least 20 milliseconds")
        plan = {"enabled": True, "startBeat": 4.5, "endBeat": 5, "preRollBars": 1, "postRollBars": 1}
        host.edit("transport.punch", plan)
        check(host.read()["loop"] == {"enabled": False, "startBeat": 8, "endBeat": 12}, "punch keeps separate loop markers")
        host.edit("edit.undo")
        check(host.read()["loop"]["enabled"] and not punch()["enabled"], "one undo restores the earlier recording mode")
        host.edit("edit.redo")

        host.edit("transport.record")
        started = host.read()
        check(started["recording"] and started["playing"] and started["punch"]["phase"] == "pre_roll"
              and 0.49 <= started["positionBeats"] < 1, "one measure of playback leads up to punch-in")
        host.edit("transport.stop")
        check(host.track(lead)["clips"][0]["id"] == clip_id and not host.track(room)["clips"]
              and not host.read()["recording"], "stopping before the first marker keeps the existing arrangement")

        pressed_at = host.read()["positionBeats"]
        host.edit("transport.record")
        recording_revision = host.read()["revision"]
        reject(host, "transport.punch", {"endBeat": 5.5}, "Stop recording")
        reject(host, "track.arm", {"trackId": lead, "enabled": False}, "Stop recording")
        wait_until(lambda: punch()["phase"] == "capturing", "The punch-in marker was not reached")
        check(len(host.track(lead)["clips"]) == 1, "the prior clip is present until the pass is committed")
        wait_until(lambda: punch()["phase"] == "post_roll" and not host.read()["recording"], "The punch-out marker was not reached")
        after_out = host.read()
        check(after_out["playing"] and after_out["positionBeats"] < 9 and host.track(lead)["clips"][0].get("takeStack"),
              "the take commits at punch-out while the transport keeps playing through the post-roll")
        wait_until(lambda: not host.read()["playing"], "The transport did not stop automatically")
        # The transport stops at the end of the post-roll; with "return after recording" on (the default) the
        # playhead then goes back to where Record was pressed, before the pre-roll.
        wait_until(lambda: abs(host.read()["positionBeats"] - pressed_at) <= 0.025, "The playhead did not return to where Record was pressed")
        finished = host.read()
        check(abs(finished["positionBeats"] - pressed_at) <= 0.025 and not finished["recording"] and finished["undo"] == "Record"
              and finished["revision"] == recording_revision + 1,
              "automatic completion is one undoable edit, then the playhead returns to where Record was pressed")
        stale = host.client.request("track.gain", {"trackId": lead, "db": -4}, expected_revision=recording_revision)
        check(not stale["ok"] and "Project changed" in stale["error"], "an AI write from before automatic completion conflicts")

        (comp,) = host.track(lead)["clips"]
        (room_clip,) = host.track(room)["clips"]
        check(range_of(comp) == (2, 6) and range_of(room_clip) == (4.5, 5), "short punches create sample-aligned clips on both audio inputs")
        check([(part["startBeat"], part["endBeat"], part["takeId"]) for part in comp["takeStack"]["sections"]]
              == [(2, 4.5, 1), (4.5, 5, 2), (5, 6, 1)], "comp switches exactly the marked phrase")
        take = comp["takeStack"]["takes"][1]
        check((take["startBeat"], take["endBeat"]) == (4.5, 5) and Path(take["file"]).is_file(),
              "punch take advertises its true available start and end")
        peaks = host.read("audio.peaks", {"clipId": comp["id"], "takeId": 2, "points": 128})["peaks"]
        check(max(abs(x) for x in peaks[160:192]) > 0.1 and not any(peaks[:160] + peaks[192:]),
              "take waveform is empty before and after its recorded window")
        reject(host, "takes.choose", {"clipId": comp["id"], "takeId": 2, "startBeat": 4.4, "endBeat": 4.6}, "extends beyond")
        replaced = host.render(12)[1]
        rate, (samples, _) = replaced
        old = original[1][0]
        first, last = round(2.25 * rate), round(2.5 * rate)
        outside = max(abs(a - b) for a, b in zip(old[:first] + old[last:], samples[:first] + samples[last:]))
        measurements["outsideMaxDifference"] = outside
        measurements["punchFrequencyAmplitude"] = amplitude(samples, rate, 220, 2.30, 0.1)
        check(outside <= 2e-6, f"audio outside the punch remains unchanged (delta {outside})")
        check(measurements["punchFrequencyAmplitude"] > 0.12 and amplitude(samples, rate, 330, 2.30, 0.1) < 0.001,
              "export contains the new input in the punch and no duplicate guide signal")
        host.edit("edit.undo")
        check(host.track(lead)["clips"][0]["id"] == clip_id and not host.track(room)["clips"]
              and max_difference(original, host.render(12)[1]) <= 2e-6, "one undo restores the earlier audio on both tracks")
        host.edit("edit.redo")
        check(max_difference(replaced, host.render(12)[1]) <= 2e-6, "redo restores the exact punch audio")

        host.edit("track.arm", {"trackId": room, "enabled": False})
        host.edit("transport.punch", {"startBeat": 2.5, "endBeat": 5.5, "preRollBars": 0, "postRollBars": 0})
        host.edit("transport.record")
        wait_until(lambda: host.read()["positionBeats"] >= 3.3, "Second pass did not reach the middle of the range")
        host.edit("transport.record")
        stack = host.read("takes.get", {"clipId": comp["id"]})
        check(len(stack["takes"]) == 3 and stack["takes"][2]["startBeat"] == 2.5 and 3.2 < stack["takes"][2]["endBeat"] < 5.5,
              "stopping early adds just the recorded portion to the same stack")
        check(any(section["takeId"] == 2 and section["startBeat"] == 4.5 for section in stack["sections"]),
              "early stopping keeps the prior comp beyond the new capture")
        early_rate, (early_samples, _) = host.render(12)[1]
        check(amplitude(early_samples, early_rate, 220, 1.38, 0.1) > 0.12
              and amplitude(early_samples, early_rate, 330, 1.80, 0.1) > 0.105,
              "a punch without pre-roll reads from the correct source offset")
        copied = host.workspace / "Copied punch"
        host.edit("project.save_as", {"path": str(copied)})
        check(punch()["startBeat"] == 2.5 and punch()["preRollBars"] == 0
              and all(Path(take["file"]).is_relative_to(copied) for take in host.read("takes.get", {"clipId": comp["id"]})["takes"]),
              "saving a copy persists the recording settings, comp choices and managed media")
        host.edit("takes.choose", {"clipId": comp["id"], "takeId": 1})
        check(max_difference(original, host.render(12)[1]) <= 2e-6, "the full original can be chosen after opening the copied project")

        host.edit("project.new")
        track = host.edit("track.add", {"name": "Guide events", "kind": "audio"})["trackId"]
        host.edit("track.input", {"trackId": track, "inputId": inputs["Test sine"]})
        host.edit("track.arm", {"trackId": track, "enabled": True})
        for start in (0, 4):
            host.edit("audio.import", {"trackId": track, "path": str(guide), "startBeat": start})
        host.edit("transport.punch", {"enabled": True, "startBeat": 3.5, "endBeat": 4.5, "preRollBars": 0})
        host.edit("transport.record")
        wait_until(lambda: not host.read()["recording"], "Multi-clip punch did not stop")
        check([range_of(clip) for clip in host.track(track)["clips"]] == [(0, 3.5), (3.5, 4.5), (4.5, 8)],
              "a punch spanning two events trims their intersections without shifting other audio")
        host.edit("edit.undo")
        check([range_of(clip) for clip in host.track(track)["clips"]] == [(0, 4), (4, 8)], "undo restores both original events")
        host.edit("transport.loop", {"enabled": True, "startBeat": 0, "endBeat": 4})
        check(not punch()["enabled"] and punch()["startBeat"] == 3.5, "looping switches modes without clearing the punch markers")

        host.edit("project.new")
        track = host.edit("track.add", {"name": "Silent input", "kind": "audio"})["trackId"]
        host.edit("track.input", {"trackId": track, "inputId": inputs["Test silence"]})
        host.edit("track.arm", {"trackId": track, "enabled": True})
        host.edit("timesig.set", {"numerator": 6, "denominator": 8})
        host.edit("transport.punch", {"enabled": True, "startBeat": 4.5, "endBeat": 5, "countIn": True})
        host.edit("transport.record")
        check(abs(host.read()["positionBeats"] - 1.5) < 0.3, "one pre-roll bar follows the 6/8 meter")
        wait_until(lambda: host.metrics().get("peak", 0) > 0.005 and punch()["phase"] == "pre_roll",
                   "Pre-roll click did not reach the hosted speakers", timeout=3)
        check(not host.read()["metronome"], "pre-roll click does not change the project's metronome setting")
        wait_until(lambda: not host.read()["recording"], "Counted punch did not stop")
        check(rms(host.render(8)[1][1][0]) < 1e-5, "the count-in is audible to the performer and absent from the recorded mix")

        host.edit("transport.punch", {"startBeat": 0, "endBeat": 0.04, "preRollBars": 2})
        host.edit("transport.record")
        wait_until(lambda: not host.read()["recording"], "First-beat punch did not stop")
        check(any(range_of(c) == (0, 0.04) for c in host.track(track)["clips"]), "a 20 ms punch at the project start records at its exact range")

    report = {"ok": True, "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest(),
              "checks": checks, "measurements": measurements}
    (ROOT / ".runtime/punch-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"{len(checks)} punch recording checks passed", flush=True)


if __name__ == "__main__":
    main()
