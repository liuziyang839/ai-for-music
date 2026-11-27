"""Render aligned WAV batches from a real native project and measure their audio."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import socket
import struct
from tempfile import TemporaryDirectory
from threading import Thread
import time
import uuid
import wave

from test_routing import amplitude, sine
from test_v3 import ROOT, native_host, stable


@contextmanager
def model_http_server(payload):
    requests = []
    fixture = {"corrupt": False}
    cutoff = len(payload) // 4

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args):
            pass

        def do_GET(self):
            if self.path != "/model.onnx":
                self.send_error(404)
                return
            byte_range = self.headers.get("Range")
            requests.append(byte_range)
            if byte_range is None:
                start = 0
                self.send_response(200)
            else:
                if not byte_range.startswith("bytes=") or not byte_range.endswith("-"):
                    self.send_error(416)
                    return
                try:
                    start = int(byte_range[6:-1])
                except ValueError:
                    self.send_error(416)
                    return
                if not 0 <= start < len(payload):
                    self.send_error(416)
                    return
                self.send_response(206)
                self.send_header("Content-Range", f"bytes {start}-{len(payload) - 1}/{len(payload)}")
            self.send_header("Content-Length", str(len(payload) - start))
            self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            if len(requests) == 1:
                self.wfile.write(payload[:cutoff])
                self.wfile.flush()
                self.connection.shutdown(socket.SHUT_WR)
                return
            body = bytes([payload[0] ^ 1]) + payload[1:] if fixture["corrupt"] else payload
            self.wfile.write(body[start:])

    with ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
        thread = Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        thread.start()
        try:
            yield f"http://127.0.0.1:{server.server_port}/model.onnx", requests, fixture
        finally:
            server.shutdown()
            thread.join()


def model_download_gate():
    from unittest.mock import patch

    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    args = parser.parse_args()
    original = args.exe.resolve()
    model_id = "kim-mel-roformer"
    payload = bytes(range(256)) * 4096
    digest = hashlib.sha256(payload).hexdigest()
    runtime = ROOT / ".runtime"
    runtime.mkdir(exist_ok=True)
    workspace = None
    with TemporaryDirectory(prefix="stem-http-", dir=runtime) as temp, model_http_server(payload) as server:
        url, requests, fixture = server
        application = Path(temp)
        exe = application / original.name
        shutil.copy2(original, exe)
        for dll in original.parent.glob("*.dll"):
            shutil.copy2(dll, application / dll.name)
        shutil.copytree(original.parent / "models", application / "models")
        manifest_path = application / "models/manifest.json"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
        optional = next(item for item in manifest["optionalStemModels"] if item["id"] == model_id)
        optional.update(bytes=len(payload), sha256=digest, url="https://invalid.invalid/model.onnx")
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        try:
            with patch.dict(os.environ, {"AFM_STEMS_TEST_DOWNLOAD_URL": url}), native_host(exe, inputs=True) as host:
                workspace = host.workspace
                model = workspace / "Models" / optional["file"]
                partial = model.with_name(model.name + ".part")
                revision = host.read()["revision"]

                def status():
                    models = host.read("stems.models_status")["tiers"]
                    assert [entry["tier"] for entry in models] == ["fast", "quality", "vocals"], models
                    return models[-1]

                def download():
                    started = host.read("stems.model_download", {"id": model_id})
                    assert started["id"] == model_id
                    deadline = time.monotonic() + 30
                    while time.monotonic() < deadline:
                        job = host.read("stems.status", {"jobId": started["jobId"]})
                        assert job["kind"] == "stem_model_download" and job["id"] == model_id, job
                        assert job["totalBytes"] == len(payload), job
                        if not job["running"]:
                            return job
                        time.sleep(0.05)
                    raise AssertionError("Model download did not finish")

                assert not status()["downloaded"] and requests == []
                interrupted = download()
                assert interrupted["state"] == "failed" and not interrupted["result"]["ok"], interrupted
                assert not model.exists() and 0 < partial.stat().st_size < len(payload)
                resumed_from = partial.stat().st_size
                resumed = download()
                assert resumed["state"] == "completed" and resumed["receivedBytes"] == len(payload), resumed
                assert requests == [None, f"bytes={resumed_from}-"], requests
                assert model.read_bytes() == payload and status()["downloaded"] and not partial.exists()
                assert download()["result"]["cached"] and len(requests) == 2

                model.unlink()
                fixture["corrupt"] = True
                tampered = download()
                assert tampered["state"] == "failed" and "SHA-256" in tampered["result"]["error"], tampered
                assert tampered["error"] == tampered["result"]["error"], tampered
                assert not model.exists() and not partial.exists() and not status()["downloaded"]
                assert requests == [None, f"bytes={resumed_from}-", None], requests
                assert host.read()["revision"] == revision
        finally:
            if workspace is not None:
                assert workspace.resolve().is_relative_to(runtime.resolve())
                shutil.rmtree(workspace)
    summary = {"ok": True, "checks": ["explicit_download", "interrupted_transfer", "range_resume",
                                     "verified_cache_reuse", "same_length_tampering", "revision_preserved"]}
    (runtime / "stem-model-download.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary))


def vocals_gate():
    from unittest.mock import patch
    from test_stem_integration import fixture, metrics, no_scratch, np, samples, start, wait
    from test_v3 import wait_until

    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--model", type=Path, required=True)
    parser.add_argument("--fallback-only", action="store_true")
    args = parser.parse_args()
    runtime = ROOT / ".runtime"
    manifest = json.loads((args.exe.resolve().parent / "models/manifest.json").read_text(encoding="utf-8-sig"))
    model = next(row for row in manifest["optionalStemModels"] if row["id"] == "kim-mel-roformer")
    with args.model.open("rb") as stream:
        assert hashlib.file_digest(stream, "sha256").hexdigest() == model["sha256"]
    assert args.model.stat().st_size == model["bytes"]
    workspace = None
    checks = []

    def active(host, job):
        status = host.read("stems.status", {"jobId": job})
        inference_messages = ("Kim Mel-Band RoFormer CPU 推理", "Kim Mel-Band RoFormer GPU 推理")
        return status if status["running"] and status.get("message") in inference_messages else None

    changes = {"AFM_STEMS_PROVIDER": "auto", "AFM_STEMS_TEST_GPU_OOM": ""}
    if args.fallback_only:
        changes["AFM_STEMS_PROVIDER"] = "directml"
        changes["AFM_STEMS_TEST_GPU_OOM"] = "initialization"
    try:
        with patch.dict(os.environ, changes), native_host(args.exe, inputs=True, audio_config={}) as host:
            workspace = host.workspace
            short_track, clip, _ = fixture(host, rate=48000, seconds=8, start=0)
            assert host.read("stems.estimate", {"clipId": clip, "tier": "vocals"})["segments"] == 2
            status = host.read("stems.models_status")["tiers"][-1]
            assert status["id"] == model["id"] and not status["downloaded"], status
            before = host.read()
            rejected = host.client.request("stems.separate", {"clipId": clip, "tier": "vocals"},
                                           expected_revision=before["revision"])
            assert not rejected["ok"] and "下载" in rejected["error"], rejected
            assert host.read()["revision"] == before["revision"] and not (workspace / "Models").exists()
            checks.append("missing_model_requires_explicit_download")

            target = workspace / "Models" / model["file"]
            target.parent.mkdir()
            shutil.copyfile(args.model, target)
            assert host.read("stems.models_status")["tiers"][-1]["downloaded"]
            if args.fallback_only:
                result, observed = wait(host, start(host, clip, tier="vocals", mode="instrumental"))
                assert result["ok"] and result["execution"]["provider"] == "CPUExecutionProvider", result
                assert "Injected DirectML" in result["execution"]["fallbackReason"], result
                assert set(samples(result)) == {"instrumental"}, result
                assert result["maximumReconstructionError"] <= 1e-6, result
                checks.extend(["injected_directml_failure_retries_on_cpu", "instrumental_only"])
                report = {"result": result, "observed": observed}
            else:
                with target.open("r+b") as stream:
                    first = stream.read(1)
                    stream.seek(0)
                    stream.write(bytes([first[0] ^ 1]))
                rejected, _ = wait(host, start(host, clip, tier="vocals"))
                assert not rejected["ok"] and "SHA-256" in rejected["error"], rejected
                with target.open("r+b") as stream:
                    stream.write(first)
                no_scratch(host)
                checks.append("tampered_model_refuses_inference")

                for phase in ("cancel", "clip", "file"):
                    job = start(host, clip, tier="vocals")
                    wait_until(lambda: active(host, job), "Kim inference did not start", timeout=120)
                    if phase == "clip":
                        host.edit("clip.audio_set", dict(clipId=clip, gainDb=-3))
                    elif phase == "file":
                        source_clip = next(item for item in host.track(short_track)["clips"] if item["id"] == clip)
                        source_file = Path(source_clip["file"]).resolve()
                        assert source_file.is_relative_to(workspace.resolve())
                        stats = source_file.stat()
                        os.utime(source_file, ns=(stats.st_atime_ns, stats.st_mtime_ns + 2_000_000_000))
                    else:
                        host.read("stems.cancel", {"jobId": job})
                    expected = stable(host.read()["tracks"])
                    result, _ = wait(host, job)
                    assert not result["ok"] and result["cancelled"] == (phase == "cancel"), result
                    assert stable(host.read()["tracks"]) == expected
                    no_scratch(host)
                checks.extend(["cancel_during_inference", "changed_clip_refuses_publication",
                               "changed_source_file_refuses_publication"])

                host.edit("track.delete", {"trackId": short_track})
                track, clip, truth = fixture(host, rate=48000, seconds=60, start=0,
                                             source_name="One minute.wav")
                unrelated = host.edit("track.add", {"kind": "audio", "name": "Playback updates"})["trackId"]
                host.edit("transport.loop", dict(startBeat=0, endBeat=120, enabled=True))
                host.edit("transport.play")
                time.sleep(.3)
                initial = metrics(host)
                started = time.monotonic()
                job = start(host, clip, tier="vocals")
                for index in range(80):
                    host.edit("track.rename", {"trackId": unrelated, "name": f"Playback update {index}"})
                    time.sleep(.25)
                result, observed = wait(host, job, timeout=1800)
                time.sleep(.5)
                final = metrics(host)
                elapsed = time.monotonic() - started
                published = host.read()
                assert published["playing"]
                assert result["ok"] and result["tier"] == "vocals" and result["model"] == model["id"], result
                assert result["execution"]["provider"] == "CPUExecutionProvider", result
                assert result["frames"] == truth.shape[0], result
                values = samples(result)
                assert set(values) == {"vocals", "instrumental"}
                error = float(np.abs(sum(values.values()) - truth).max())
                assert error <= 1e-6 and result["maximumReconstructionError"] <= 1e-6, (error, result)
                assert result["peakWorkingSetBytes"] <= 8_000_000_000, result
                assert result["elapsedSeconds"] <= 600, result
                assert final["callbackOverruns"] == initial["callbackOverruns"] and final["captureOverflows"] == 0
                assert final["frames"] - initial["frames"] >= max(19, elapsed - .7) * 48000
                assert next(item for item in host.track(track)["clips"] if item["id"] == clip)["muted"]
                # Stopping transport adds its own undo action.
                assert published["undo"] == "stems.separate", published["undo"]
                host.edit("edit.undo")
                assert not any(item["id"] == result["folderId"] for item in host.read()["tracks"])
                assert not next(item for item in host.track(track)["clips"] if item["id"] == clip)["muted"]
                host.edit("transport.stop")
                checks.extend(["cpu_default_provider", "one_minute_playback", "lossless_reconstruction", "single_undo"])
                report = {"result": result, "observed": observed, "audioSeconds": 60, "sampleRate": 48000,
                          "endToEndSeconds": result["elapsedSeconds"], "peakWorkingSetBytes": result["peakWorkingSetBytes"],
                          "maximumReconstructionError": error, "callbackOverruns": 0, "captureOverflows": 0}
            no_scratch(host)
    finally:
        if workspace is not None:
            assert workspace.resolve().is_relative_to(runtime.resolve())
            shutil.rmtree(workspace)
    report.update(ok=True, checks=checks)
    label = "fallback" if args.fallback_only else "playback"
    (runtime / f"stem-vocals-{label}.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({"ok": True, "checks": checks, "report": f"stem-vocals-{label}.json"}))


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
        if '--stage' in sys.argv and sys.argv[sys.argv.index('--stage') + 1] == 'model-download':
            index = sys.argv.index('--stage')
            del sys.argv[index:index + 2]
            raise SystemExit(model_download_gate())
        if '--stage' in sys.argv and sys.argv[sys.argv.index('--stage') + 1] == 'vocals':
            index = sys.argv.index('--stage')
            del sys.argv[index:index + 2]
            from realtime_lock import realtime_suite
            raise SystemExit(realtime_suite()(vocals_gate)())
        if '--stage' in sys.argv and sys.argv[sys.argv.index('--stage') + 1] == 'integration':
            index = sys.argv.index('--stage')
            del sys.argv[index:index + 2]
            from test_stem_integration import main as integration_gate
            raise SystemExit(integration_gate())
        from stem_separation_gate import main as separation_gate
        raise SystemExit(separation_gate())
    main()
