"""Device-isolated song analysis, timeline application, undo and model parity."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import sys
import time
import traceback

from test_v3 import ROOT, native_host
from realtime_lock import RealtimeLock

os.environ["OPENBLAS_NUM_THREADS"] = "1"
os.environ["OMP_NUM_THREADS"] = "1"
os.environ["AFM_DISABLE_HARDWARE_MIDI"] = "1"
import numpy as np
import soundfile as sf

sys.path.insert(0, str(ROOT / "tests/eval"))
from chord_beat import align_chords, label
from spectral_reference import HOP, RATE, chord_labels


def wait(h, job, timeout=120):
    deadline = time.monotonic() + timeout
    progress = 0.
    while time.monotonic() < deadline:
        status = h.read("jobs.get", {"jobId": job})
        assert status["progress"] >= progress, status
        progress = status["progress"]
        if not status["running"]:
            return status["result"]
        time.sleep(.04)
    raise AssertionError(f"Song analysis did not finish: {job}")


def add_audio(h, path):
    track = h.edit("track.add", {"kind": "audio", "name": path.stem})["trackId"]
    clip = h.edit("audio.import", {"trackId": track, "path": str(path.resolve()), "startBeat": 0})["clipId"]
    return track, clip


def song(h, **kwargs):
    revision = h.read()["revision"]
    job = h.read("analysis.song", kwargs)["jobId"]
    result = wait(h, job)
    assert result["ok"], result
    assert h.read()["revision"] == revision
    return job, result


def musical(h):
    state = h.read()
    return {name: state[name] for name in ("harmony", "tempoMap", "timeSignatureMap")}


def at_times(h, beats):
    return [row["seconds"] for row in h.read("tempo.convert", {"beats": beats})]


def own_fixture(directory):
    target = directory / "song-test.wav"
    times = .4 + np.r_[0., np.cumsum(np.repeat([.51, .48, .55, .53], 4))]
    signal = np.zeros(round(times[-1] * RATE))
    chords = []
    for bar, (root, third) in enumerate([(0, 4), (7, 4), (9, 3), (5, 4)]):
        chords.append((times[bar * 4], times[bar * 4 + 4], label({"root": root, "quality": "minor" if third == 3 else "major"})))
        for beat in range(bar * 4, bar * 4 + 4):
            a, b = round(times[beat] * RATE), round(times[beat+1] * RATE)
            t = np.arange(b-a) / RATE
            notes = sum(np.sin(2*np.pi*440*2**((pitch-69)/12)*t) for pitch in (36+root, 60+root, 60+root+third, 67+root))
            gain = .16 if beat % 4 == 0 else .085
            envelope = np.exp(-4*t) * np.minimum(1, (t[-1] - t) / .08) ** 2
            signal[a:b] += gain * notes * envelope
            signal[a:a+100] += np.sin(2*np.pi*3100*t[:100]) * np.exp(-800*t[:100]) * (.22 if beat % 4 else .3)
    sf.write(target, signal, RATE, subtype="PCM_24")
    return target, dict(beats=times[:-1].tolist(), downbeats=times[:-1:4].tolist(), chords=chords)


def application(h, path, truth, beat_model=None, chord_model=None):
    track, clip = add_audio(h, path)
    source = lambda: next(item for item in h.track(track)["clips"] if item["id"] == clip)
    original_clip = source()
    h.edit("harmony.replace", {"chords": [{"startBeat": 0, "endBeat": 90, "root": 2, "quality": "minor"}],
                               "keys": [{"beat": 0, "root": 2, "scale": "minor"}]})
    before = musical(h)
    params = {"beatModel": beat_model} if beat_model else {}
    if chord_model:
        params["chordModel"] = chord_model
    job, result = song(h, trackId=track, **params)
    assert result["clipId"] == clip and len(result["beats"]) >= 4 and result["chords"], result
    assert all(len(row["alternatives"]) == 3 for row in result["chords"])
    preview = result["chords"][0]
    revision = h.read()["revision"]
    selected = h.read("analysis.chord_pick", dict(jobId=job, index=0, alternative=0))
    assert selected["root"] == preview["alternatives"][0]["root"]
    assert selected["quality"] == preview["alternatives"][0]["quality"]
    h.read("analysis.chord_pick", dict(jobId=job, index=0, alternative=0))
    assert revision == h.read()["revision"] and before == musical(h)
    h.edit("analysis.song_apply", dict(jobId=job, tempo="curve", chords=True, key=True, snap="none"))
    assert h.read()["undo"] == "analysis.song_apply"
    for key in ("startSeconds", "lengthSeconds"):
        assert abs(source()[key] - original_clip[key]) <= 1e-6, (key, original_clip, source())
    state = musical(h)
    mapped = []
    meters = state["timeSignatureMap"]
    for index, timeline_item in enumerate(meters):
        first = timeline_item["beat"]
        span = 4 * timeline_item["numerator"] / timeline_item["denominator"]
        end = meters[index + 1]["beat"] if index + 1 < len(meters) else float("inf")
        mapped.extend(first + i * span for i in range(96) if first + i * span < end - 1e-8)
    bar_times = [t for i in range(0, len(mapped), 64) for t in at_times(h, mapped[i:i+64])]
    bar_error = max(min(abs(t - b) for b in bar_times) for t in truth["downbeats"])
    duration = sf.info(path).duration
    estimate = [(a, min(b, duration), label(chord)) for chord in state["harmony"]["chords"]
                for a, b in [at_times(h, [chord["startBeat"], chord["endBeat"]])] if a < duration]
    majmin = align_chords(truth["chords"], estimate, duration)["majmin"]
    h.edit("edit.undo")
    assert musical(h) == before, "One undo must restore all three maps"
    h.edit("edit.redo")
    assert musical(h) == state
    h.edit("edit.undo")
    limits = {"start": truth["downbeats"][1], "end": truth["downbeats"][2]}
    _, cropped = song(h, clipId=clip, range=limits, **params)
    assert cropped["range"] == limits and all(limits["start"] <= row["t"] <= limits["end"] for row in cropped["beats"])
    h.edit("analysis.song_apply", dict(jobId=job, chords=True, key=True, snap="beat", range=limits))
    after_chords = musical(h)["harmony"]["chords"]
    assert (after_chords[0]["startBeat"], after_chords[0]["root"]) == (0, 2)
    assert (after_chords[-1]["endBeat"], after_chords[-1]["root"]) == (90, 2)
    h.edit("edit.undo")
    assert musical(h) == before
    h.edit("analysis.song_apply", dict(jobId=job, tempo="constant"))
    state = musical(h)
    assert len(state["tempoMap"]) == 1 and abs(state["tempoMap"][0]["bpm"] - result["tempo"]["bpm"]) < 1e-6
    here = h.read("tempo.convert", {"seconds": [source()["startSeconds"] + result["downbeats"][0]]})[0]["beat"]
    assert abs(here - 4 * round(here / 4)) < 1e-6, here
    h.edit("edit.undo")
    assert musical(h) == before
    cancelling = h.read("analysis.song", {"clipId": clip, "beatModel": "beat-this-small0"})["jobId"]
    assert h.read("analysis.cancel", {"jobId": cancelling})
    assert wait(h, cancelling)["cancelled"]
    return dict(maxBarErrorMs=bar_error * 1000, majmin=majmin, beats=len(result["beats"]), chords=len(result["chords"]),
                detectedDownbeats=result["downbeats"], passed=bar_error < .030 and majmin >= .75)


def parity(h, path, checkpoint):
    audio, rate = sf.read(path, dtype="float32")
    assert rate == RATE and audio.ndim == 1
    track, clip = add_audio(h, path)
    _, native = song(h, clipId=clip, beatModel="beat-this-small0", chordModel="spectral-chroma")
    reference = chord_labels(audio)
    predicted = []
    for i in range(len(reference)):
        seconds = i * HOP / RATE
        chord = next((row for row in native["chords"] if row["start"] <= seconds < row["end"]), None)
        predicted.append((chord["root"], chord["quality"]) if chord else None)
    matches = sum(a == b for a, b in zip(reference, predicted)) / len(reference)
    assert matches >= .99, matches
    report = {"chordFrameAgreement": matches}
    if checkpoint:
        import torch
        from beat_this.inference import Audio2Beats
        torch.set_num_threads(2)
        beats, downbeats = Audio2Beats(str(checkpoint))(audio, rate)
        error = 0.
        for expected, actual in ((beats, [row["t"] for row in native["beats"]]), (downbeats, native["downbeats"])):
            assert len(expected) == len(actual), (expected, actual)
            if len(expected):
                error = max(error, float(np.max(np.abs(expected - actual))))
        assert error <= .001, error
        report["maxBeatAndDownbeatErrorMs"] = error * 1000
    h.edit("track.delete", {"trackId": track})
    return report


def chord_models(h, path):
    track, clip = add_audio(h, path)
    params = dict(clipId=clip, beatModel="smart-tempo")
    _, default = song(h, **params)
    assert default["models"]["chord"] == "chordino"
    _, alternate = song(h, **params, chordModel="spectral-chroma")
    assert alternate["models"]["chord"] == "spectral-chroma"
    native = default["chords"]
    assert native
    previous = 0.
    for row in native:
        unique = {(c["root"], c["quality"], c.get("bass")) for c in (row, *row["alternatives"])}
        assert len(row["alternatives"]) == 3 and len(unique) == 4
        alternatives = [c["confidence"] for c in row["alternatives"]]
        assert alternatives == sorted(alternatives, reverse=True)
        assert all(0 <= value <= 1 for value in [row["confidence"], *alternatives])
        assert row["confidence"] + sum(alternatives) <= 1 + 1e-9
        assert previous <= row["start"] < row["end"] <= default["range"]["end"]
        previous = row["end"]
    error = h.client.request("analysis.song", {**params, "chordModel": "unknown"})
    assert not error["ok"] and error["error"] == "Unknown song chord model", error
    h.edit("track.delete", {"trackId": track})
    return dict(default=default["models"]["chord"], alternate=alternate["models"]["chord"], nativeSegments=len(native))


def missing(exe, directory, path):
    isolated = directory / "missing-model"
    isolated.mkdir(exist_ok=True)
    target = isolated / exe.name
    shutil.copyfile(exe, target)
    try:
        with native_host(target) as h:
            _, clip = add_audio(h, path)
            job = h.read("analysis.song", {"clipId": clip, "beatModel": "beat-this-small0"})["jobId"]
            result = wait(h, job)
            assert result == dict(ok=False, error="Beat This! model is missing",
                                  errorCode="model_missing", modelId="beat-this-small0"), result
    finally:
        target.unlink(missing_ok=True)
        isolated.rmdir()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--checkpoint", type=Path)
    parser.add_argument("--pop909-index", type=Path)
    args = parser.parse_args()
    directory = ROOT / ".runtime/chord-beat-tests"
    directory.mkdir(exist_ok=True)
    synth, truth = own_fixture(directory)
    report = {}
    def run(name, check):
        try:
            report[name] = check() or {"passed": True}
            report[name].setdefault("passed", True)
        except Exception:
            report[name] = {"passed": False, "error": traceback.format_exc()}

    with RealtimeLock(lane="chord-beat"):
        with native_host(args.exe) as host:
            run("application", lambda: application(host, synth, truth, "smart-tempo", "spectral-chroma"))
            run("parity", lambda: parity(host, synth, args.checkpoint))
            run("chordModels", lambda: chord_models(host, synth))
        if args.pop909_index:
            item = next(row for row in json.loads(args.pop909_index.read_text()) if row["id"] == "pop909-001-controlled")
            with native_host(args.exe) as host:
                run("pop909", lambda: application(host, args.pop909_index.parent / item["path"], item))
        run("missingModel", lambda: missing(args.exe, directory, synth))
    (directory / "report.json").write_text(json.dumps(report, indent=2), encoding="utf8")
    print(json.dumps(report, indent=2))
    return 0 if all(case["passed"] for case in report.values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
