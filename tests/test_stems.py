"""Render aligned WAV batches from a real native project and measure their audio."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import time
import uuid
import wave

from test_routing import amplitude, sine
from test_v3 import ROOT, native_host, stable


def float_wav(path, channels=2):
    data = Path(path).read_bytes()
    assert data[:4] == b"RIFF" and data[8:12] == b"WAVE"
    fmt, samples = None, None
    offset = 12
    while offset + 8 <= len(data):
        chunk, size = struct.unpack_from("<4sI", data, offset)
        payload = data[offset + 8:offset + 8 + size]
        if chunk == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", payload)
            if fmt[0] == 0xFFFE:
                assert struct.unpack_from("<I", payload, 24)[0] == 3
            else:
                assert fmt[0] == 3
        if chunk == b"data":
            samples = [sample[0] for sample in struct.iter_unpack("<f", payload)]
        offset += 8 + size + size % 2
    assert fmt is not None and fmt[1] == channels and fmt[5] == 32 and samples is not None
    return fmt[2], samples


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    checks = []

    def check(value, name):
        if not value:
            raise AssertionError(name)
        checks.append(name)

    with native_host(args.exe) as host:
        def add(name, kind):
            return host.edit("track.add", {"name": name, "kind": kind})["trackId"]

        def gain(track, value):
            host.edit("track.gain", {"trackId": track, "db": value})

        def send(track, target, **levels):
            host.edit("routing.send_set", {"trackId": track, "returnId": target, **levels})

        def wait(job_id):
            deadline = time.monotonic() + 55
            observations = []
            while True:
                job = host.read("jobs.get", {"jobId": job_id})
                assert job["kind"] == "stems", job
                if not job["running"]:
                    return job["result"], observations
                observations.append(job["result"]["completed"])
                assert time.monotonic() < deadline, job
                time.sleep(0.025)

        def reject(method, payload, error):
            state = host.read()
            reply = host.client.request(method, payload, expected_revision=state["revision"])
            check(not reply["ok"] and error in reply["error"] and host.read()["revision"] == state["revision"],
                  f"{method} rejects {error} before modifying the project")

        a, b = add("A / 鼓:220", "audio"), add("B / 贝斯:330", "audio")
        group, return1, return2 = add("Band", "group"), add("Room", "return"), add("Parallel", "return")
        silent = add("Empty return", "return")
        for track, freq, start in ((a, 220, 0), (b, 330, 1)):
            file = host.workspace / f"{freq}.wav"
            sine(file, freq)
            host.edit("audio.import", {"trackId": track, "path": str(file), "startBeat": start})
            gain(track, 0)
        host.edit("routing.output_set", {"trackIds": [a, b], "outputId": group})
        gain(group, -6)
        gain(return1, -3)
        gain("master", -6)
        send(group, return1, db=-6)
        send(a, return2, db=-12, preFader=True)
        send(return1, return2, db=-20)

        original = host.read()
        project = Path(original["projectPath"]).parent
        exports = project / "Exports"
        reject("render.stems", {"startBeat": 0, "endBeat": 3, "trackIds": [a]}, "Track is unavailable")
        reject("render.stems", {"startBeat": 0, "endBeat": 3, "tailSeconds": 2}, "last clip")
        reject("render.stems", {"startBeat": 0, "endBeat": 3, "sampleRate": 88200}, "Unsupported stem sample rate")
        check(not exports.exists(), "validation writes no export folder")

        params = {"startBeat": 0.25, "endBeat": 4, "mode": "mix_stems", "includeMix": True}
        request_id = str(uuid.uuid4())
        request = host.client.request("render.stems", params, expected_revision=original["revision"], request_id=request_id)
        assert request["ok"], request
        duplicate = host.client.request("render.stems", params, expected_revision=original["revision"], request_id=request_id)
        check(request == duplicate and request["result"]["total"] == 5, "a repeated request reuses the five-file job")
        job_id = request["result"]["jobId"]
        check(not list(exports.glob("Stems-*")), "the final folder stays hidden during rendering")
        copy_target = host.workspace / "Should not copy"
        reject("project.save_as", {"path": str(copy_target)}, "Wait for background jobs before copying the project")
        check(not copy_target.exists(), "a rejected project copy writes no destination folder")
        gain(group, 6)
        edited = stable(host.read()["tracks"])
        result, progress = wait(job_id)
        check(result["ok"], result.get("error", "the mix stem batch completes"))
        check(progress and sorted(progress) == progress and max(progress) > 0, "the job reports completed files while running")
        check(stable(host.read()["tracks"]) == edited, "render isolation never changes the live project")
        folder = Path(result["path"])
        check(folder.parent == exports and list(exports.glob("Stems-*")) == [folder], "exactly one final batch was published")
        check(not list(exports.glob(".afm-partial-*")) and not list(project.glob("render-*.tracktionedit")), "temporary batch files were removed")
        manifest = json.loads((folder / "stems.json").read_text(encoding="utf-8-sig"))
        check(manifest["format"] == "ai-for-music-stems" and manifest["startSeconds"] == 0.125 and manifest["frames"] == 90000,
              "manifest records the nonzero start and exact common frame count")
        check(all("path" not in f and Path(f["fileName"]).name == f["fileName"] for f in manifest["files"]),
              "manifest stays portable with relative file names")
        samples = {}
        for entry in result["files"]:
            rate, signal = float_wav(entry["path"])
            check(rate == 48000 and len(signal) == result["frames"] * 2, "all exported float WAVs align")
            samples[entry["trackId"]] = signal
        check(set(samples) == {"master", group, return1, return2, silent}, "mix export avoids double-counting grouped source tracks")
        check(max(abs(v) for v in samples[silent]) == 0, "an unused return exports aligned silence")
        grouped = amplitude(samples[group][::2], 48000, 220, 0.5)
        check(abs(grouped - 3500 / 32768 * 10 ** (-6 / 20)) < 0.001,
              "a gain change after the job starts does not enter later renders")
        wet1 = amplitude(samples[return1][::2], 48000, 220, 0.5)
        wet2 = amplitude(samples[return2][::2], 48000, 220, 0.5)
        check(wet1 > 0.01 and wet2 > 0.02, "the return files retain sends from source tracks and groups")
        factor = 10 ** (-6 / 20)
        error = max(abs((g + r1 + r2) * factor - mix)
                    for g, r1, r2, mix in zip(samples[group], samples[return1], samples[return2], samples["master"]))
        check(error < 2e-6, "the sum of stems through the master gain matches the reference")

        host.edit("track.mute", {"trackId": group, "enabled": True})
        host.edit("track.solo", {"trackId": a, "enabled": True})
        host.edit("track.pan", {"trackId": b, "pan": 1})
        state = stable(host.read()["tracks"])
        tracks = host.edit("render.stems", {"mode": "tracks", "trackIds": [a, a, b], "startBeat": 0,
                                           "endBeat": 5, "sampleRate": 44100, "bitDepth": 24, "tailSeconds": 0.5})
        individual, _ = wait(tracks["jobId"])
        assert individual["ok"], individual
        check(len(individual["files"]) == 2, "the selected source files publish")
        by_id = {f["trackId"]: f for f in individual["files"]}
        check("鼓" in Path(by_id[a]["path"]).name, "Windows-safe file names preserve Unicode track names")
        for entry in individual["files"]:
            with wave.open(entry["path"], "rb") as pcm:
                check(pcm.getparams()[:4] == (2, 3, 44100, 132300), "24-bit export includes the chosen common tail length")
                pcm.setpos(pcm.getnframes() - 4096)
                check(not any(pcm.readframes(4096)), "tail extends every file with its own natural silence")
        check(abs(by_id[a]["peak"] - 3500 / 32768) < 0.002 and by_id[b]["rms"] > 0.025,
              "source export retains track gain and includes material muted in the mix")
        check(stable(host.read()["tracks"]) == state, "source export preserves mute, solo and pan in the live project")

        previous_folders = set(exports.glob("Stems-*"))
        job = host.edit("render.stems", {"startBeat": 0, "endBeat": 100})
        host.edit("jobs.cancel", {"jobId": job["jobId"]})
        stopped, _ = wait(job["jobId"])
        check(stopped["cancelled"] and not stopped["ok"] and set(exports.glob("Stems-*")) == previous_folders,
              "cancelling never publishes a partial export")
        check(not list(exports.glob(".afm-partial-*")) and not list(project.glob("render-*.tracktionedit")),
              "cancel removes temporary WAVs and the snapshot")

        instrument = add("Synth", "instrument")
        host.edit("midi.add", {"trackId": instrument, "name": "A4", "startBeat": 0, "lengthBeats": 2,
                               "notes": [{"pitch": 69, "startBeat": 0, "lengthBeats": 1, "velocity": 90}]})
        host.edit("track.rename", {"trackId": instrument, "name": "Alternative"})
        host.edit("edit.undo")

        def history():
            state = host.read()
            return state["undo"], state["redo"]

        before = history()
        assert before[1] == "track.rename", before
        job = host.edit("render.stems", {"mode": "tracks", "trackIds": [instrument], "startBeat": 0,
                                        "endBeat": 2, "sampleRate": 96000})
        high_rate, _ = wait(job["jobId"])
        check(high_rate["ok"] and high_rate["frames"] == 96000 and high_rate["files"][0]["rms"] > 0.001,
              "96 kHz floating-point export renders MIDI instruments")
        check(history() == before, "saving the render snapshot preserves undo and redo")
        host.edit("edit.redo")
        check(host.track(instrument)["name"] == "Alternative", "the previous edit can be redone after exporting")

    report = {"ok": True, "checksPassed": len(checks), "checks": checks, "maxReconstructionError": error}
    (ROOT / ".runtime" / "stems-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    import sys
    if '--separation' in sys.argv:
        sys.argv.remove('--separation')
        if '--stage' in sys.argv and sys.argv[sys.argv.index('--stage') + 1] == 'integration':
            index = sys.argv.index('--stage')
            del sys.argv[index:index + 2]
            from test_stem_integration import main as integration_gate
            raise SystemExit(integration_gate())
        from stem_separation_gate import main as separation_gate
        raise SystemExit(separation_gate())
    main()
