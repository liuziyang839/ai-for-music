"""Verify marker navigation and exports, meter changes, and the audible click."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import uuid

from integration import wait_for_job
from test_routing import sine
from test_stems import float_wav
from test_takes import max_difference
from test_v3 import ROOT, native_host, pcm, rms, stable, wait_until


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, measurements = [], {}

    def check(value, name):
        if not value:
            raise AssertionError(name)
        checks.append(name)

    with native_host(args.exe, inputs=True) as host:
        def reject(method, params, reason):
            before = host.read()
            failed = host.client.request(method, params, expected_revision=before["revision"])
            check(not failed["ok"] and reason in failed["error"], f"{method} rejects {reason}")
            after = host.read()
            keys = ("revision", "markers", "timeSignatureMap", "tracks", "loop", "undo", "redo")
            check(all(stable(before[key]) == stable(after[key]) for key in keys), "rejected command leaves the edit intact")

        def signature(beat, numerator, denominator, **move):
            host.edit("timesig.set", {"beat": beat, "numerator": numerator, "denominator": denominator, **move})

        def seek(beat):
            host.edit("transport.seek", {"beat": beat})
            return host.read()

        def render(**bounds):
            result = wait_for_job(host.client, host.edit("render.start", bounds)["jobId"])
            return result, pcm(result["path"])

        initial = host.read()
        check(initial["markers"] == [] and initial["timeSignatureMap"] ==
              [{"beat": 0, "bar": 1, "numerator": 4, "denominator": 4}], "a new song has an empty locator list and opening meter")
        track = host.edit("track.add", {"name": "MIDI across meter", "kind": "instrument"})["trackId"]
        notes = [{"pitch": 57 + (i % 4), "startBeat": i, "lengthBeats": 0.4, "velocity": 96} for i in range(16)]
        host.edit("midi.add", {"trackId": track, "startBeat": 0, "lengthBeats": 16, "notes": notes})
        original_track = host.track(track)
        baseline = host.render(16)[1]
        signature(7.5, 3, 4)
        signature(4, 7, 8)
        signature(9.75, 5, 8)
        meter_map = host.read()["timeSignatureMap"]
        check([(p["beat"], p["bar"], p["numerator"], p["denominator"]) for p in meter_map] ==
              [(0, 1, 4, 4), (4, 2, 7, 8), (7.5, 3, 3, 4), (9.75, 4, 5, 8)],
              "signatures sort by position and an early change starts a new bar")
        samples = [(4, 2, 1, 4), (4.5, 2, 2, 4), (7, 2, 7, 4), (7.5, 3, 1, 7.5),
                   (9.5, 3, 3, 7.5), (9.75, 4, 1, 9.75), (10.25, 4, 2, 9.75)]
        for beat, bar, meter_beat, ppq in samples:
            s = seek(beat)
            m = s["meter"]
            check((m["bar"], m["beatInBar"], m["barStartBeat"]) == (bar, meter_beat, ppq)
                  and s["positionSeconds"] == beat * 0.5, f"native bar, beat, PPQ and time agree at quarter beat {beat}")
        after_meter = host.render(16)[1]
        # The built-in oscillator chooses a new phase on each render. Compare
        # note onsets and energy while checking the complete MIDI state exactly.
        before_audio, after_audio = baseline[1][0], after_meter[1][0]
        for i in range(16):
            start = i * 24000
            old, new = before_audio[start:start + 24000], after_audio[start:start + 24000]
            old_onset = next(j for j, value in enumerate(old) if abs(value) > 0.001)
            new_onset = next(j for j, value in enumerate(new) if abs(value) > 0.001)
            assert abs(old_onset - new_onset) < 100 and abs(rms(old) - rms(new)) < 1e-5, (i, old_onset, new_onset)
        check(host.track(track)["clips"] == original_track["clips"], "changing meter preserves MIDI placement and audible note timing")

        signature(10.125, 5, 8, fromBeat=9.75)
        check(host.read()["timeSignatureMap"][-1]["beat"] == 10.125, "move a signature to a fractional beat")
        host.edit("edit.undo")
        check(host.read()["timeSignatureMap"] == meter_map, "undo the complete signature move")
        host.edit("edit.redo")
        check(host.read()["timeSignatureMap"][-1]["beat"] == 10.125, "redo restores the moved signature")
        host.edit("edit.undo")
        host.edit("timesig.remove", {"beat": 7.5})
        check(len(host.read()["timeSignatureMap"]) == 3, "remove an intermediate signature")
        host.edit("edit.undo")
        check(host.read()["timeSignatureMap"] == meter_map, "undo restores the removed signature")
        reject("timesig.set", {"beat": 4, "fromBeat": 9.75, "numerator": 5, "denominator": 8}, "unused position")
        reject("timesig.set", {"beat": 4.0001, "numerator": 5, "denominator": 8}, "at least one MIDI tick")
        reject("timesig.remove", {"beat": 0}, "after the beginning")

        last = host.edit("marker.set", {"name": "尾声", "startBeat": 9.75})
        point = host.edit("marker.set", {"name": "主歌", "startBeat": 2})
        data = {"name": "副歌", "startBeat": 4, "endBeat": 7.5, "color": "#e8913a"}
        revision, request_id = host.read()["revision"], str(uuid.uuid4())
        response = host.client.request("marker.set", data, expected_revision=revision, request_id=request_id)
        marker = response["result"]
        check(response == host.client.request("marker.set", data, expected_revision=revision, request_id=request_id),
              "retry returns the same marker instead of duplicating it")
        check(host.read()["markers"] == [point, marker, last], "point and range markers have stable IDs and timeline order")
        renamed = host.edit("marker.set", {"markerId": marker["id"], "name": "副歌备选", "endBeat": None})
        check(renamed["endBeat"] is None and renamed["id"] == marker["id"], "a range can become a point without replacing its ID")
        host.edit("edit.undo")
        check(host.read()["markers"][1] == marker, "undo restores name and range together")
        host.edit("marker.remove", {"markerId": last["id"]})
        host.edit("edit.undo")
        check(host.read()["markers"][-1] == last, "undo restores the same deleted marker")
        reject("marker.set", {"markerId": marker["id"], "startBeat": 8}, "end must be after")
        reject("marker.loop", {"markerId": point["id"]}, "range marker")
        reject("render.start", {"markerId": marker["id"], "startBeat": 4, "endBeat": 7.5}, "explicit export bounds")

        seek(2)
        check(host.edit("marker.jump", {"direction": "next"})["id"] == marker["id"]
              and host.read()["positionBeats"] == 4, "next locator jumps to the following start")
        check(host.edit("marker.jump", {"direction": "previous"})["id"] == point["id"]
              and host.read()["positionBeats"] == 2, "previous locator jumps to the preceding start")
        host.edit("marker.jump", {"markerId": marker["id"], "edge": "end"})
        before = host.read()
        check(before["positionBeats"] == 7.5, "jump to the range's exact end")
        host.edit("marker.loop", {"markerId": marker["id"]})
        loop = host.read()
        check(loop["positionBeats"] == 4 and loop["loop"] == {"enabled": True, "startBeat": 4, "endBeat": 7.5},
              "looping a named section sets both bounds and the playhead")
        host.edit("edit.undo")
        check(host.read()["loop"] == before["loop"] and host.read()["positionBeats"] == 7.5,
              "one undo restores loop bounds and the playhead")

        host.edit("track.mute", {"trackId": track, "enabled": True})
        audio_track = host.edit("track.add", {"kind": "audio", "name": "Section audio"})["trackId"]
        source = host.workspace / "Section.wav"
        sine(source, 330)
        host.edit("audio.import", {"trackId": audio_track, "path": str(source), "startBeat": 3.5})
        output, named = render(markerId=marker["id"])
        _, explicit = render(startBeat=4, endBeat=7.5)
        check("副歌" in Path(output["path"]).name and max_difference(named, explicit) == 0 and len(named[1][0]) == 84000,
              "named main-mix export matches explicit bounds and includes the section label")
        stem_job = host.edit("render.stems", {"markerId": marker["id"], "trackIds": [audio_track], "includeMix": True})["jobId"]
        host.edit("marker.set", {"markerId": marker["id"], "name": "副歌新版"})
        stems = wait_for_job(host.client, stem_job)
        check(stems["marker"] == marker and stems["startSeconds"] == 2 and stems["frames"] == 84000,
              "named stem export snapshots the original marker and exact audio range")
        check(len(stems["files"]) == 2 and all(len(float_wav(f["path"])[1]) == 2 * 84000 for f in stems["files"]),
              "section stems and reference mix contain equal, aligned frame counts")

        host.edit("track.mute", {"trackId": audio_track, "enabled": True})
        seek(2)
        host.edit("transport.metronome", {"enabled": True, "accentBars": True})
        start_frame = host.metrics()["frames"]
        host.edit("transport.play")
        def pulses():
            return [pulse for pulse in host.metrics().get("pulses", []) if pulse["frame"] >= start_frame]
        wait_until(lambda: len(pulses()) >= 13, "metronome did not play all mixed-meter pulses", timeout=10)
        host.edit("transport.stop")
        heard = pulses()[:13]
        expected = [0, 0.5, 1, 1.25, 1.5, 1.75, 2, 2.25, 2.5, 2.75, 3.25, 3.75, 3.875]
        offsets = [(p["frame"] - heard[0]["frame"]) / 48000 for p in heard]
        error = max(abs(a - b) for a, b in zip(offsets, expected))
        accent = [heard[i]["peak"] for i in (2, 9, 12)]
        regular = [p["peak"] for i, p in enumerate(heard) if i not in (2, 9, 12)]
        check(error <= 0.021, "the real metronome follows quarter, eighth and shortened-bar timing")
        check(min(accent) > max(regular) + 0.08, "all three signature boundaries play the audible downbeat accent")
        measurements.update(click_offsets=offsets, click_max_error_seconds=error, downbeat_peaks=accent, regular_peak=max(regular))
        host.edit("transport.metronome", {"enabled": False})

        recording_track = host.edit("track.add", {"kind": "audio", "name": "Mixed-meter punch"})["trackId"]
        source = next(i["id"] for i in host.read()["inputs"] if i["name"] == "Test silence")
        host.edit("track.input", {"trackId": recording_track, "inputId": source})
        host.edit("track.arm", {"trackId": recording_track, "enabled": True})
        host.edit("transport.punch", {"enabled": True, "startBeat": 4.5, "endBeat": 5.5, "preRollBars": 1, "postRollBars": 1})
        host.edit("transport.record")
        check(abs(host.read()["positionBeats"] - 0.5) < 0.25, "pre-roll uses the previous 4/4 bar before a 7/8 punch")
        wait_until(lambda: not host.read()["playing"], "punch post-roll did not complete", timeout=10)
        check(abs(host.read()["positionBeats"] - 9) < 0.12, "post-roll uses the next 3/4 bar")
        clip = host.track(recording_track)["clips"][0]
        check(abs(clip["startBeat"] - 4.5) < 1e-6 and abs(clip["lengthBeats"] - 1) < 1e-6, "punch audio keeps its exact mixed-meter bounds")

        # A signature less than one quarter-note from another must round-trip.
        signature(10.125, 6, 8)
        expected = host.read()
        host.edit("project.save")
        host.edit("project.open", {"path": expected["projectPath"]})
        check(host.read()["markers"] == expected["markers"] and host.read()["timeSignatureMap"] == expected["timeSignatureMap"],
              "markers and fractional signature spacing survive project reopen")
        copy = host.workspace / "Song structure copy"
        host.edit("project.save_as", {"path": str(copy)})
        check(host.read()["markers"] == expected["markers"] and host.read()["timeSignatureMap"] == expected["timeSignatureMap"],
              "save-as preserves marker IDs and the meter map")

    report = {"ok": True, "applicationSha256": hashlib.sha256(args.exe.read_bytes()).hexdigest(),
              "checks": checks, "measurements": measurements}
    (ROOT / ".runtime/song-map-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"{len(checks)} song map checks passed")


if __name__ == "__main__":
    main()
