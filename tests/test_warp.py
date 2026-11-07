"""Measure the real pitch, transients and source trims of native Warp clips."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import wave

from integration import wait_for_job
from test_stems import float_wav
from test_v3 import ROOT, native_host, rms, stable, wait_until


PULSES = (0.8, 1.65, 3.1)
ANCHORS = [{"sourceSeconds": s, "targetBeat": b}
           for s, b in ((0, 0), (0.8, 1), (1.65, 4), (3.1, 5), (4, 8))]
TEMPO = [{"beat": 0, "bpm": 100, "transition": "linear"}, {"beat": 4, "bpm": 175, "transition": "step"},
         {"beat": 6, "bpm": 80, "transition": "step"}]


def write_source(path, sample_rate=48000, tone=True):
    samples = []
    for i in range(4 * sample_rate):
        t = i / sample_rate
        pulse = sum(math.exp(-((t - p) / 0.01) ** 2) for p in PULSES)
        audio = 0.7 * pulse * math.sin(math.tau * 2100 * t)
        if tone:
            audio += 0.12 * math.sin(math.tau * 440 * t)
        samples.append(round(32767 * audio))
    with wave.open(str(path), "wb") as out:
        out.setparams((1, 2, sample_rate, 0, "NONE", "not compressed"))
        out.writeframes(struct.pack("<" + "h" * len(samples), *samples))


def pulse_error(samples, rate, at, radius=0.08):
    window = round(0.003 * rate)
    center = round(at * rate)
    strength, offset = max(
        (rms(samples[i:i + window]), (i + window / 2) / rate - at)
        for i in range(max(0, center - round(radius * rate)), center + round(radius * rate), max(1, window // 4))
    )
    return strength, offset


def pitch(samples, rate, at, duration=0.14):
    window = samples[round(at * rate):round((at + duration) * rate)]
    crossings = [i + (-a / (b - a)) for i, (a, b) in enumerate(zip(window, window[1:])) if a <= 0 < b]
    assert len(crossings) > 10, (at, "missing tone")
    return (len(crossings) - 1) * rate / (crossings[-1] - crossings[0])


def describe(host, clip_id):
    return host.read("warp.get", {"clipId": clip_id})


def import_audio(host, name, *, sample_rate=48000, tone=True, start=1):
    path = host.workspace / (name + ".wav")
    write_source(path, sample_rate, tone)
    track_id = host.edit("track.add", {"name": name, "kind": "audio"})["trackId"]
    clip_id = host.edit("audio.import", {"trackId": track_id, "path": str(path), "startBeat": start})["clipId"]
    return track_id, clip_id


def close(a, b, tolerance=1e-7):
    return abs(a - b) < tolerance


def seconds_at(host, beats):
    return [p["seconds"] for p in host.read("tempo.convert", {"beats": beats})]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks, metrics = [], {}

    def check(ok, label):
        if not ok:
            raise AssertionError(label)
        checks.append(label)

    def verify_audio(host, targets, tones, label, rendered=None):
        rate, (left, _) = rendered if rendered else host.render(14)[1]
        errors = []
        for at in seconds_at(host, targets):
            strength, error = pulse_error(left, rate, at)
            assert strength > 0.045 and abs(error) < 0.012, (label, at, strength, error)
            errors.append(round(1000 * error, 3))
        metrics[label + "_pulse_errors_ms"] = errors
        check(len(errors) == len(targets), f"{label} audio attacks match target beats within 12 ms")
        estimates = [pitch(left, rate, t) for t in seconds_at(host, tones)]
        check(all(close(freq, 440, 2) for freq in estimates), f"{label} maintains 440 Hz under stretch and compression")
        metrics[label + "_pitch_hz"] = [round(freq, 3) for freq in estimates]

    with native_host(args.exe) as host:
        track, clip = import_audio(host, "Tone and percussion")
        params = {"clipId": clip}
        initial = describe(host, clip)
        asset = Path(host.track(track)["clips"][0]["file"])
        checksum = hashlib.sha256(asset.read_bytes()).hexdigest()
        check(initial["available"] and not initial["enabled"] and initial["sourceDuration"] == 4, "imported audio reports source duration")
        revision = host.read()["revision"]
        source = host.read("audio.peaks", {**params, "view": "source", "points": 512})
        check(host.read()["revision"] == revision and len(source["peaks"]) == 1024, "source waveform and Warp discovery are read-only")
        enabled = host.edit("warp.enable", {**params, "sourceBpm": 90})
        check(enabled["lengthBeats"] == 6 and enabled["sourceEnd"] == 4, "known loop BPM sets exact length without cropping source")
        host.edit("edit.undo")
        check(describe(host, clip) == initial, "one undo disables Warp and restores initial timing")
        host.edit("edit.redo")
        check(describe(host, clip) == enabled, "redo restores the map")

        mapped = host.edit("warp.set", {**params, "anchors": ANCHORS})
        check(mapped["anchors"] == ANCHORS and mapped["lengthBeats"] == 8, "independent source and beat anchors are saved")
        check(host.track(track)["clips"][0]["warp"]["anchorCount"] == 5, "the snapshot advertises warped clips")
        waveform = host.read("audio.peaks", {**params, "points": 512})["peaks"]
        for beat in (1, 4, 5):
            bin_index = round(512 * beat / 8)
            check(max(waveform[2 * (bin_index - 2):2 * (bin_index + 2)]) > 0.5, f"arranger waveform places the source attack at beat {beat}")
        check(source == host.read("audio.peaks", {**params, "view": "source", "points": 512}), "source view is unchanged by Warp")

        before = host.read()
        bad = [ANCHORS[0], {**ANCHORS[1], "targetBeat": 0}, ANCHORS[-1]]
        for anchors, reason in ((bad, "advance"), (ANCHORS[:-1], "end of the source"),
                                ([ANCHORS[0], {**ANCHORS[-1], "targetBeat": 0.01}], "10 and 600 BPM")):
            reply = host.client.request("warp.set", {**params, "anchors": anchors}, expected_revision=before["revision"])
            check(not reply["ok"] and reason in reply["error"], f"invalid anchors are rejected ({reason})")
        reply = host.client.request("warp.set", {**params, "anchors": ANCHORS}, expected_revision=before["revision"] - 1)
        check(not reply["ok"] and "Project changed" in reply["error"], "stale requests cannot replace anchors")
        after = host.read()
        check(all(stable(before[k]) == stable(after[k]) for k in ("tracks", "undo", "redo", "revision")), "rejections leave edit and history intact")
        verify_audio(host, [2, 5, 6], [1.3, 2.7, 5.2, 7], "fixed")

        host.edit("tempo.replace", {"points": TEMPO})
        host.edit("timesig.set", {"beat": 3.25, "numerator": 7, "denominator": 8})
        check(describe(host, clip) == mapped, "a ramp, tempo step and meter change retain all target beats")
        verify_audio(host, [2, 5, 6], [1.3, 2.7, 5.2, 7], "variable")

        host.edit("clip.resize", {**params, "startBeat": 1.4, "lengthBeats": 7.2})
        cropped = describe(host, clip)
        check(close(cropped["offsetBeats"], 0.4) and close(cropped["sourceStart"], 0.32), "left trim preserves source-to-grid mapping inside a tempo ramp")
        host.edit("clip.move", {**params, "startBeat": 5.2})
        moved = describe(host, clip)
        check(all(close(cropped[k], moved[k]) for k in ("offsetBeats", "lengthBeats", "sourceStart", "sourceEnd")),
              "moving across a tempo boundary preserves the trimmed source range")
        left, right = host.edit("clip.split", {**params, "beat": 7.3})["clipIds"]
        a, b = describe(host, left), describe(host, right)
        check(a["anchors"] == b["anchors"] == ANCHORS and close(a["sourceEnd"], b["sourceStart"]),
              "split parts share source audio and have complementary trims")
        check(close(b["offsetBeats"], 2.5) and close(b["sourceEnd"], moved["sourceEnd"]), "split uses an integrated beat offset across a tempo step")
        verify_audio(host, [5.8, 8.8, 9.8], [5.24, 6.15, 8.95, 10.6], "split")
        host.edit("edit.undo")
        host.edit("tempo.replace", {"points": [{"beat": 0, "bpm": 138, "transition": "step"},
                                             {"beat": 5.2, "bpm": 60, "transition": "step"}]})
        changed = describe(host, clip)
        check(all(close(changed[k], moved[k]) for k in ("offsetBeats", "sourceStart", "sourceEnd")), "tempo edits retain the Warp offset at a new step")
        host.edit("edit.undo")

        marker = host.edit("marker.set", {"name": "Warp range", "startBeat": 7, "endBeat": 10})
        edit = {"markerId": marker["id"], "operation": "copy", "beforeBeat": 14}
        check(host.read("section.preview", {**edit, "operation": "move"})["splitClips"] == 1,
              "section preview counts the original clip split by a move")
        result = host.edit("section.apply", edit)
        copied = next(c for c in host.track(track)["clips"] if close(c["startBeat"], result["startBeat"]))
        copy = describe(host, copied["id"])
        check(copy["anchors"] == ANCHORS and close(copy["offsetBeats"], 2.2) and close(copy["lengthBeats"], 3),
              "section copy keeps the right source window")
        host.edit("warp.set", {"clipId": copied["id"], "anchors": ANCHORS[:2] + ANCHORS[3:]})
        check(describe(host, clip)["anchors"] == ANCHORS, "editing a section copy leaves the original Warp map intact")
        host.edit("edit.undo")
        host.edit("edit.undo")

        path = host.read()["projectPath"]
        host.edit("project.save")
        host.edit("project.open", {"path": path})
        opened = describe(host, clip)
        check(all(close(opened[k], moved[k]) for k in ("offsetBeats", "lengthBeats", "sourceStart", "sourceEnd")) and opened["anchors"] == ANCHORS,
              "project reopens with the original source map and trim")
        disabled = host.edit("warp.disable", params)
        check(not disabled["enabled"] and close(disabled["sourceStart"], opened["sourceStart"]) and close(disabled["sourceEnd"], opened["sourceEnd"]),
              "disabling Warp restores ordinary playback of the exact same source window")
        host.edit("edit.undo")
        check(describe(host, clip) == opened, "undo restores Warp after disabling")
        check(hashlib.sha256(asset.read_bytes()).hexdigest() == checksum, "the project audio file is byte-identical")

        bounced = wait_for_job(host.client, host.edit("track.bounce", {"trackId": track, "startBeat": 5.2, "endBeat": 12.4,
                                                                       "muteSource": False})["jobId"])
        check(bounced["ok"] and Path(bounced["path"]).is_file(), "bounce writes an ordinary audio clip")
        rate, stereo = float_wav(bounced["path"])
        start, first = seconds_at(host, [5.2, 5.8])
        strength, error = pulse_error(stereo[::2], rate, first - start)
        check(strength > 0.045 and abs(error) < 0.012, "the bounced source contains the rendered Warp")

    with native_host(args.exe, inputs=True) as host:
        track, clip = import_audio(host, "Live 44.1 kHz", sample_rate=44100, tone=False)
        host.edit("warp.enable", {"clipId": clip})
        host.edit("warp.set", {"clipId": clip, "anchors": ANCHORS})
        host.edit("tempo.replace", {"points": TEMPO})
        target_times = seconds_at(host, [2, 5, 6])
        rate, (left, _) = host.render(10)[1]
        check(all(peak > 0.045 and abs(error) < 0.012 for peak, error in (pulse_error(left, rate, t) for t in target_times)),
              "44.1 kHz source follows Warp in the resampled render")
        host.edit("transport.play")

        def output_attacks():
            # The device reports any run above its 0.005 threshold. Ignore
            # quiet window tails and compare the three audible attacks.
            strong = [p for p in host.metrics().get("pulses", []) if p["peak"] > 0.035]
            return strong if len(strong) >= 3 else None

        pulses = wait_until(output_attacks, "Warped audio did not reach the hosted output", timeout=7)
        host.edit("transport.stop")
        live_times = [p["frame"] / 48000 for p in pulses[:3]]
        live_errors = [abs((live_times[i] - live_times[0]) - (target_times[i] - target_times[0])) for i in (1, 2)]
        metrics["live_pulse_spacing_errors_ms"] = [round(e * 1000, 3) for e in live_errors]
        check(max(live_errors) < 0.03, f"realtime audio output follows Warp and resamples correctly ({live_errors})")

    print(json.dumps({"ok": True, "checks": checks, "metrics": metrics}, ensure_ascii=False))


if __name__ == "__main__":
    main()
