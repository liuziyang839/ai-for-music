"""Crash/restart verification against an isolated real host, with formal-file hashes."""
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import subprocess
import time
import uuid
from unittest.mock import patch
from xml.etree import ElementTree

from test_v3 import ROOT, Bridge, HostClient, pcm, rms, wait_until


@contextmanager
def launch(workspace):
    endpoint = workspace / ".runtime/session.json"
    endpoint.unlink(missing_ok=True)
    process = subprocess.Popen([
        str(ROOT / "app/AIForMusic.exe"), "--headless", "--test-inputs", "--workspace", str(workspace),
        "--settings-dir", str(workspace / ".runtime/settings"),
    ], cwd=ROOT, creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        wait_until(lambda: endpoint.exists() or process.poll() is not None, "Host startup timed out")
        assert process.poll() is None, (process.returncode, workspace)
        yield Bridge(HostClient(endpoint), workspace), process
    finally:
        if process.poll() is None:
            process.kill()
            process.wait(timeout=15)


def hashes(project):
    return {name: hashlib.sha256((project / name).read_bytes()).hexdigest()
            for name in ("project.aimusic", "session.tracktionedit")}


def run(report):
    workspace = ROOT / ".runtime" / ("autosave-p0-" + uuid.uuid4().hex[:8])
    workspace.mkdir(parents=True)
    report["workspace"] = str(workspace)
    with launch(workspace) as (host, process):
        host.edit("startup.set", {"action": "last"})
        host.edit("project.create", {"name": "Recovery fixture"})
        import mcp_server
        with patch.object(mcp_server, "host", host.client):
            assert mcp_server.get_recovery_status()["intervalSeconds"] == 120
            assert mcp_server.set_autosave(interval_seconds=1)["intervalSeconds"] == 1
            mcp_server.set_autosave(interval_seconds=120)
        report["mcp_recovery_tools"] = True
        settings = host.read("recovery.status")
        assert settings["enabled"] and settings["intervalSeconds"] == 120, settings
        # The hosted device adds its input-device tree after Session construction.
        # Establish a saved baseline after that real engine initialization.
        host.edit("project.save")
        project = Path(host.read()["projectPath"]).parent
        original = hashes(project)
        revision = host.read()["revision"]
        host.edit("autosave.set", {"intervalSeconds": 1})
        assert host.read()["revision"] == revision
        time.sleep(1.4)
        assert not Path(settings["path"]).exists(), "Unchanged project was autosaved"
        track = host.edit("track.add", {"kind": "instrument", "name": "Recover this track"})["trackId"]
        clip = host.edit("midi.add", {"trackId": track, "startBeat": 2, "lengthBeats": 8, "notes": []})["clipId"]
        notes = [{"pitch": 67, "startBeat": 1, "lengthBeats": 2, "velocity": 99}]
        host.edit("midi.set_notes", {"clipId": clip, "notes": notes})
        snapshot = Path(settings["path"])

        def snapshot_with_notes():
            if not snapshot.is_file() or host.read("recovery.status")["writing"]:
                return None
            content = snapshot.read_bytes()
            saved_clip = ElementTree.fromstring(content).find(f".//MIDICLIP[@id='{clip}']")
            if saved_clip is not None and saved_clip.find(".//NOTE[@p='67']") is not None:
                return content
            return None

        # An earlier timer tick can finish saving track.add before the MIDI edits.
        saved = wait_until(snapshot_with_notes, "No autosave containing the MIDI note")
        snapshot_hash = hashlib.sha256(saved).hexdigest()
        assert hashes(project) == original
        # Repeated timer ticks must not rewrite an unchanged edit or change undo.
        undo = host.read()["undo"]
        time.sleep(1.5)
        assert hashlib.sha256(snapshot.read_bytes()).hexdigest() == snapshot_hash
        assert host.read()["undo"] == undo
        process.kill()
        process.wait(timeout=15)
    with launch(workspace) as (host, process):
        assert host.read("recovery.status")["pending"]
        assert hashes(project) == original
        blocked = host.client.request("project.save", expected_revision=host.read()["revision"])
        assert not blocked["ok"] and hashes(project) == original
        host.edit("recovery.choose", {"version": "saved"})
        assert host.read()["tracks"] == []
        assert snapshot.exists() and hashes(project) == original
        # Kill without saving, so the other option is still offered next time.
        process.kill()
        process.wait(timeout=15)
    with launch(workspace) as (host, process):
        assert host.read("recovery.status")["pending"]
        revision = host.read()["revision"]
        request_id = str(uuid.uuid4())
        first = host.client.request("recovery.choose", {"version": "autosave"}, expected_revision=revision, request_id=request_id)
        assert first["ok"], first
        assert host.client.request("recovery.choose", {"version": "autosave"}, expected_revision=revision, request_id=request_id) == first
        restored = host.track(track)["clips"][0]
        assert restored["id"] == clip and restored["notes"] == notes, restored
        assert hashes(project) == original and snapshot.exists()
        host.edit("project.save")
        assert hashes(project) != original and not snapshot.exists()
        report["recovery"] = {"both_choices_preserve_versions": True, "formal_hashes_before": original,
                              "restored_notes": notes, "retry_deduplicated": True}
        # Autosave during recording must leave transport running and files intact.
        audio = host.edit("track.add", {"kind": "audio", "name": "Continuous recording"})["trackId"]
        host.edit("track.arm", {"trackId": audio, "enabled": True})
        host.edit("transport.record")
        saved = hashes(project)
        wait_until(lambda: snapshot.exists() and not host.read("recovery.status")["writing"], "No recording autosave")
        before = host.metrics().get("frames", 0)
        time.sleep(1.5)
        assert host.read()["recording"] and host.metrics().get("frames", 0) > before + 48000
        assert hashes(project) == saved
        host.edit("transport.stop")
        recorded = host.track(audio)["clips"]
        assert recorded
        rate, channels = pcm(recorded[0]["file"])
        signal = channels[0][rate // 10:-rate // 10]
        assert len(signal) > rate and rms(signal) > .07
        jump = max(abs(b - a) for a, b in zip(signal, signal[1:]))
        assert jump < .004, ("Discontinuity in recorded sine during autosave", jump)
        report["recording_max_adjacent_delta"] = jump
        report["recording_continued"] = True
        host.edit("autosave.set", {"enabled": False, "intervalSeconds": 3})
        host.edit("project.save")
        host.edit("track.rename", {"trackId": audio, "name": "Disabled autosave"})
        time.sleep(3.4)
        assert not snapshot.exists()
    with launch(workspace) as (host, _):
        settings = host.read("recovery.status")
        assert not settings["enabled"] and settings["intervalSeconds"] == 3
        assert not settings["pending"]
        report["settings_persisted"] = True


def main():
    report = {"ok": False}
    try:
        run(report)
        report["ok"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        path = ROOT / ".runtime/autosave-verification.json"
        path.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(json.dumps(report, ensure_ascii=False))


if __name__ == "__main__":
    main()
