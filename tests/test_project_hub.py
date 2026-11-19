"""Project hub acceptance against a real host and an isolated workspace."""
from __future__ import annotations

import argparse
from array import array
from contextlib import contextmanager
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import traceback
import wave
import zipfile
import xml.etree.ElementTree as ET

from realtime_lock import RealtimeLock
from test_v3 import Bridge, HostClient, ROOT, wait_until


@contextmanager
def launch(exe, workspace, project=None):
    workspace.mkdir(parents=True, exist_ok=True)
    endpoint = workspace / ".runtime/session.json"
    endpoint.unlink(missing_ok=True)
    args = [str(exe.resolve()), "--headless", "--test-inputs", "--workspace", str(workspace)]
    if project:
        args.append(str(project))
    child = subprocess.Popen(args, cwd=ROOT, creationflags=subprocess.CREATE_NO_WINDOW,
                             env={**os.environ, "AFM_DISABLE_HARDWARE_MIDI": "1"})
    try:
        wait_until(lambda: endpoint.exists() or child.poll() is not None, "Host did not start", timeout=45)
        assert child.poll() is None, (child.returncode, workspace)
        host = Bridge(HostClient(endpoint), workspace)
        host.process = child
        yield host
    finally:
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=20)


def fail(host, method, params=None, error=None):
    response = host.client.request(method, params, expected_revision=host.read()["revision"])
    assert not response["ok"], response
    if error:
        assert error in response["error"], response
    return response


def add_track(host, name="Audio"):
    return host.edit("track.add", {"name": name, "kind": "audio"})["trackId"]


def create(host, name, **params):
    return Path(host.edit("project.create", {"name": name, **params})["project"]["path"])


def list_projects(host, **params):
    return host.read("projects.list", params)["projects"]


def quit_host(host, **params):
    host.edit("app.quit", params)
    assert host.process.wait(timeout=20) == 0


def test_library(exe, workspace):
    with launch(exe, workspace) as h:
        assert h.read()["project"] == {"path": None, "scratch": True, "dirty": False}
        assert not (workspace / "Projects").exists()
        assert not (workspace / ".runtime/recent.txt").exists()
        assert list_projects(h, scope="recent") == []
        templates = h.read("templates.list")
        assert {t["id"] for t in templates} == {"blank", "arrangement", "beat", "vocals", "mix"}
        extra = workspace / "Library"
        created = []
        for t, count in zip(templates, (0, 4, 3, 2, 2), strict=True):
            name = "Fixture " + t["id"]
            path = create(h, name, template=t["id"], location=str(extra), bpm=102, key={"root": 5, "mode": "minor"},
                          timeSig={"numerator": 7, "denominator": 8}, sampleRate=44100)
            assert path == extra / name / "project.aimusic" and path.is_file()
            created.append(path)
            state = h.read()
            assert len(state["tracks"]) == count, state["tracks"]
            assert state["bpm"] == 102 and state["timeSig"] == {"numerator": 7, "denominator": 8}
            assert state["midiEditor"]["root"] == 5
            h.edit("project.close")
            assert h.edit("project.open", {"path": str(path)})["project"]["path"] == str(path)
            metadata = json.loads(path.with_name("project-meta.json").read_text(encoding="utf-8-sig"))
            assert metadata["bpm"] == 102 and metadata["sampleRate"] == 44100 and metadata["trackCount"] == count
        assert {folder.name for folder in extra.iterdir()} == {"Fixture " + t["id"] for t in templates}
        h.edit("projects.folders_set", {"folders": [str(extra)]})
        h.edit("projects.pin", {"path": str(created[0]), "pinned": True})
        h.edit("projects.star", {"path": str(created[0]), "starred": True})
        h.edit("projects.tag", {"path": str(created[0]), "tags": ["Reference"]})
        cards = list_projects(h, scope="all", query="reference")
        assert len(cards) == 1 and cards[0]["pinned"] and cards[0]["starred"]
        fail(h, "project.rename", {"path": str(created[-1]), "name": "Active"}, "open")
        fail(h, "project.trash", {"path": str(created[-1])}, "open")
        with launch(exe, workspace / "SecondHost", created[0]) as second:
            assert second.read()["project"]["path"] == str(created[0])
            fail(h, "project.rename", {"path": str(created[0]), "name": "Locked"}, "another host")
            fail(h, "project.trash", {"path": str(created[0])}, "another host")
            quit_host(second)
        copied = Path(h.edit("project.duplicate", {"path": str(created[0]), "name": "Copy"})["path"])
        renamed = Path(h.edit("project.rename", {"path": str(copied), "name": "Renamed"})["path"])
        assert renamed.is_file() and not copied.exists()
        trash = h.edit("project.trash", {"path": str(renamed)})
        assert not renamed.exists() and h.read("projects.trash_list") == [trash]
        assert h.edit("project.restore_trash", {"id": trash["id"]})["path"] == str(renamed)
        assert renamed.exists()
        h.edit("project.trash", {"path": str(renamed)})
        assert h.edit("projects.trash_empty") == [] and h.read("projects.trash_list") == []
        saved_template = h.edit("template.save_current", {"name": "Reusable mix", "category": "User"})
        new = create(h, "From user template", template=saved_template["id"])
        assert len(h.read()["tracks"]) == 2
        assert h.edit("template.delete", {"id": saved_template["id"]})
        new.with_name("project-meta.json").unlink()
        h.edit("project.close")
        assert list_projects(h, scope="recent")[0]["metadata"]
        assert new.with_name("project-meta.json").is_file()
        h.edit("startup.set", {"action": "last"})
        quit_host(h)
    legacy = workspace / ".runtime/recent.txt"
    legacy.write_text(str(new), encoding="utf-8")
    with launch(exe, workspace) as h:
        assert h.read()["project"]["path"] == str(new)
        rows = json.loads(legacy.read_text(encoding="utf-8-sig"))
        assert len(rows) == 1 and rows[0]["lastOpenResult"] == "ok"
        quit_host(h)
    new.write_text("invalid", encoding="utf-8")
    before = sorted((workspace / "Projects").iterdir())
    with launch(exe, workspace) as h:
        assert h.read()["project"]["scratch"]
        cards = list_projects(h, scope="recent")
        assert len(cards) == 1 and cards[0]["path"] == str(new) and cards[0]["status"] == "failed" and cards[0]["error"]
        assert sorted((workspace / "Projects").iterdir()) == before
        new.unlink()
        assert list_projects(h, scope="recent")[0]["status"] == "missing"
        quit_host(h)


def test_unsaved(exe, workspace):
    with launch(exe, workspace) as h:
        project = create(h, "Source")
        other = create(h, "Other")
        h.edit("project.open", {"path": str(project)})
        add_track(h, "Save me")
        assert h.read()["project"]["dirty"]
        for method, params in (
            ("project.open", {"path": str(other)}), ("project.create", {"name": "Blocked"}),
            ("project.close", {}), ("app.quit", {}),
        ):
            response = fail(h, method, params, "unsaved_changes")
            assert response["errorCode"] == "unsaved_changes" and response["projectName"] == "Source"
            assert h.read()["project"]["path"] == str(project)
        assert not (workspace / "Projects/Blocked").exists()
        h.edit("project.open", {"path": str(other), "unsaved": "save"})
        h.edit("project.open", {"path": str(project)})
        assert [t["name"] for t in h.read()["tracks"]] == ["Save me"]
        add_track(h, "Discard me")
        h.edit("project.close", {"unsaved": "discard"})
        h.edit("project.open", {"path": str(project)})
        assert [t["name"] for t in h.read()["tracks"]] == ["Save me"]
        add_track(h, "Save on quit")
        quit_host(h, unsaved="save")
    with launch(exe, workspace, project) as h:
        assert [t["name"] for t in h.read()["tracks"]] == ["Save me", "Save on quit"]
        add_track(h, "Discard on quit")
        quit_host(h, unsaved="discard")
    with launch(exe, workspace, project) as h:
        assert [t["name"] for t in h.read()["tracks"]] == ["Save me", "Save on quit"]
        quit_host(h)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def test_versions_and_copy(exe, workspace):
    with launch(exe, workspace) as h:
        path = create(h, "Versions")
        track = add_track(h, "First")
        h.edit("project.save")
        first = h.read("project.versions")[0]["id"]
        h.edit("autosave.set", {"versions": 2, "intervalSeconds": 1})
        for i in range(4):
            versions = {v["id"] for v in h.read("project.versions")}
            h.edit("track.rename", {"trackId": track, "name": f"Automatic {i}"})
            wait_until(lambda: any(v["kind"] == "auto" and v["id"].startswith("auto-") and v["id"] not in versions
                                  for v in h.read("project.versions")), "Autosave missing")
        versions = h.read("project.versions")
        assert sum(v["kind"] == "auto" for v in versions) == 2, versions
        automatic = next(v["id"] for v in versions if v["kind"] == "auto")
        manifest_before = digest(path)
        file = path.with_name("session.tracktionedit")
        edit_before = digest(file)
        stage_marker = workspace / ".afm-test-save-as-failure"
        stage_marker.touch()
        failed = workspace / "Failed copy"
        fail(h, "project.save_as", {"path": str(failed)}, "Injected project write failure")
        stage_marker.unlink()
        assert not failed.exists() and not list(workspace.glob(".afm-stage-*"))
        assert digest(path) == manifest_before and digest(file) == edit_before and h.read()["project"]["dirty"]
        copy = h.edit("project.version_open", {"id": automatic, "name": "Snapshot copy", "unsaved": "discard"})
        assert copy["project"]["path"] != str(path) and copy["tracks"][0]["name"] == "Automatic 3"
        assert digest(file) == edit_before
        restored = h.edit("project.version_restore", {"path": str(path), "id": first})
        assert restored["project"]["path"] == str(path) and restored["tracks"][0]["name"] == "First"
        assert len([v for v in h.read("project.versions") if v["kind"] == "manual"]) >= 2
        quit_host(h)


def write_tone(path, seconds):
    rate = 48000
    block = array("h", (round(8192 * math.sin(2 * math.pi * 375 * i / rate)) for i in range(rate))).tobytes()
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as sound:
        sound.setparams((1, 2, rate, 0, "NONE", "not compressed"))
        for _ in range(seconds):
            sound.writeframesraw(block)


def render(h, method="render.start", **params):
    job = h.edit(method, params)["jobId"]
    status = wait_until(lambda: (s if not (s := h.read("jobs.get", {"jobId": job}))["running"] else None),
                        "Render timed out", timeout=540)
    result = status["result"]
    assert result["ok"], result
    return result


def wave_payload(path):
    with open(path, "rb") as raw:
        assert raw.read(4) == b"RIFF"
        raw.seek(12)
        while header := raw.read(8):
            tag, size = struct.unpack("<4sI", header)
            if tag == b"data":
                return raw.tell(), size
            raw.seek(size + size % 2, 1)
    raise AssertionError(f"No wave data: {path}")


def compare_parts(long, parts):
    start, size = wave_payload(long)
    total = 0
    with open(long, "rb") as whole:
        whole.seek(start)
        for path in parts:
            offset, left = wave_payload(path)
            total += left
            with open(path, "rb") as segment:
                segment.seek(offset)
                while left:
                    count = min(left, 1024 * 1024)
                    actual, expected = whole.read(count), segment.read(count)
                    assert actual == expected, (path, total - left)
                    left -= count
    assert total == size, (total, size)


def test_media(exe, workspace):
    source = workspace / "Outside/input.wav"
    write_tone(source, 2)
    with launch(exe, workspace) as h:
        track = add_track(h)
        h.edit("audio.import", {"trackId": track, "path": str(source), "startBeat": 0})
        assert h.read()["project"]["scratch"]
        scratch_source = h.read("project.media_report")[0]
        assert scratch_source["status"] == "internal", scratch_source
        h.edit("project.save")
        assert not h.read()["project"]["scratch"]
        imported = h.read("project.media_report")[0]
        assert imported["status"] == "internal" and imported["path"] != scratch_source["path"]
        h.edit("project.relink", {"from": imported["path"], "to": str(source)})
        assert h.read("project.media_report")[0]["status"] == "external"
        moved = workspace / "Moved/input.wav"
        moved.parent.mkdir()
        source.rename(moved)
        assert h.read("project.media_report")[0]["status"] == "missing"
        assert h.edit("project.relink_search", {"folder": str(moved.parent)})["changed"] == 1
        assert h.edit("project.collect", {"paths": [str(moved)]})["media"][0]["status"] == "internal"
        h.edit("edit.undo")
        assert h.read("project.media_report")[0]["status"] == "external"
        h.edit("edit.redo")
        assert h.read("project.media_report")[0]["status"] == "internal"
        before = render(h, seconds=2, bitDepth=32)
        archive = workspace / "audio.zip"
        h.edit("project.archive_export", {"path": str(archive), "includeMedia": True})
        with zipfile.ZipFile(archive) as zipped:
            index = json.loads(zipped.read("archive-manifest.json"))
            assert all(hashlib.sha256(zipped.read(row["path"])).hexdigest() == row["sha256"] for row in index["files"])
        destination = workspace / "Imported"
        imported = h.edit("project.archive_import", {"zip": str(archive), "location": str(destination)})
        h.edit("project.open", {"path": imported["path"], "unsaved": "discard"})
        after = render(h, seconds=2, bitDepth=32)
        compare_parts(before["path"], [after["path"]])
        legacy_source = h.read("project.media_report")[0]["path"]
        h.edit("project.close")
        session = destination / "session.tracktionedit"
        saved = ET.parse(session)
        for node in saved.iter():
            if node.get("source"):
                node.set("source", legacy_source)
        saved.write(session, encoding="utf-8", xml_declaration=True)
        renamed = h.edit("project.rename", {"path": imported["path"], "name": "Moved Archive"})
        h.edit("project.open", {"path": renamed["path"]})
        after_rename = render(h, seconds=2, bitDepth=32)
        compare_parts(before["path"], [after_rename["path"]])
        unsafe = workspace / "unsafe.zip"
        with zipfile.ZipFile(unsafe, "w") as zipped:
            zipped.writestr("../outside.txt", "escaped")
        rejected = workspace / "Rejected"
        fail(h, "project.archive_import", {"zip": str(unsafe), "location": str(rejected)}, "Unsafe")
        assert not rejected.exists() and not (workspace / "outside.txt").exists() and not list(workspace.glob(".afm-stage-*"))
        quit_host(h)


def test_monitor(exe, workspace):
    with launch(exe, workspace) as h:
        project = create(h, "Monitor")
        track = add_track(h)
        device = next(i["id"] for i in h.read()["inputs"] if i["type"] == "audio")

        def assert_peak(audible):
            frame = h.metrics().get("frames", 0)
            data = wait_until(lambda: (m if (m := h.metrics()).get("frames", 0) >= frame + 24000 else None),
                              "Hosted input stopped")
            assert (data["peak"] > 0.01) == audible, data

        h.edit("track.input", {"trackId": track, "inputId": device})
        h.edit("transport.play")
        assert h.track(track)["monitor"] == "auto"
        assert_peak(False)
        h.edit("track.monitor", {"trackId": track, "mode": "in"})
        assert not h.track(track)["armed"]
        assert_peak(True)
        h.edit("track.arm", {"trackId": track, "enabled": True})
        h.edit("track.monitor", {"trackId": track, "mode": "off"})
        assert h.track(track)["armed"]
        assert_peak(False)
        h.edit("project.save")
        h.edit("project.open", {"path": str(project)})
        assert h.track(track)["monitor"] == "off" and h.track(track)["armed"]
        h.edit("transport.play")
        assert_peak(False)
        h.edit("track.monitor", {"trackId": track, "mode": "auto"})
        assert_peak(True)
        other = add_track(h, "Shared input")
        h.edit("track.input", {"trackId": other, "inputId": device})
        h.edit("track.monitor", {"trackId": other, "mode": "in"})
        h.edit("track.monitor", {"trackId": track, "mode": "off"})
        assert_peak(True)
        h.edit("track.monitor", {"trackId": other, "mode": "off"})
        assert_peak(False)
        quit_host(h, unsaved="discard")


def test_long_export(exe, workspace):
    source = workspace / "tone.wav"
    write_tone(source, 1200)
    with launch(exe, workspace) as h:
        create(h, "Long export")
        track = add_track(h)
        h.edit("audio.import", {"trackId": track, "path": str(source), "startBeat": 0})
        mix = render(h, seconds=1200, bitDepth=32)
        segments = [render(h, startBeat=i * 600, endBeat=(i + 1) * 600, bitDepth=32) for i in range(4)]
        assert mix["frames"] == 1200 * 48000 and mix["peak"] > 0.01, mix
        compare_parts(mix["path"], [part["path"] for part in segments])
        short_peak = max(x["peakWorkingSetBytes"] for x in segments)
        long_peak = mix["peakWorkingSetBytes"]
        assert 0 < short_peak and 0 < long_peak < 650 * 1024**2
        assert long_peak - short_peak < 128 * 1024**2, (long_peak, short_peak)
        stems = render(h, "render.stems", startBeat=0, endBeat=2400, trackIds=[track], bitDepth=32)
        assert stems["frames"] == mix["frames"]
        stem_segments = [render(h, "render.stems", startBeat=i * 600, endBeat=(i + 1) * 600,
                                trackIds=[track], bitDepth=32)["files"][0] for i in range(4)]
        compare_parts(stems["files"][0]["path"], [part["path"] for part in stem_segments])
        cue = h.edit("cue.add", {"name": "Headphones"})["id"]
        h.edit("cue.send_set", {"trackId": track, "cueId": cue, "db": 0, "preFader": False})
        cue_mix = render(h, "render.cue", seconds=1200, cueId=cue, bitDepth=32)
        assert cue_mix["frames"] == mix["frames"] and cue_mix["peak"] > 0.01, cue_mix
        cue_segments = [render(h, "render.cue", startBeat=i * 600, endBeat=(i + 1) * 600,
                               cueId=cue, bitDepth=32) for i in range(4)]
        compare_parts(cue_mix["path"], [part["path"] for part in cue_segments])
        for exported, parts in ((stems["files"][0], stem_segments), (cue_mix, cue_segments)):
            peak = exported["peakWorkingSetBytes"]
            assert 0 < peak < 650 * 1024**2 and peak - max(x["peakWorkingSetBytes"] for x in parts) < 128 * 1024**2
        quit_host(h, unsaved="discard")
        return {"frames": mix["frames"], "longPeakWorkingSetBytes": long_peak, "shortPeakWorkingSetBytes": short_peak,
                "stemPeakWorkingSetBytes": stems["files"][0]["peakWorkingSetBytes"],
                "cuePeakWorkingSetBytes": cue_mix["peakWorkingSetBytes"]}


CASES = {"library": test_library, "unsaved": test_unsaved, "versions_and_copy": test_versions_and_copy,
         "media": test_media, "monitor": test_monitor, "long_export": test_long_export}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--only")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/project-hub.json")
    options = parser.parse_args()
    selected = set(options.only.split(",")) if options.only else set(CASES)
    assert selected and selected <= set(CASES), selected
    report = {"cases": {}}
    options.report.parent.mkdir(exist_ok=True, parents=True)
    for name, test in CASES.items():
        if name not in selected:
            continue
        workspace = Path(tempfile.mkdtemp(prefix=f"project-hub-{name}-", dir=options.report.parent))
        try:
            if name in {"monitor", "long_export"}:
                with RealtimeLock(lane="project-hub", poll=30):
                    result = test(options.exe, workspace)
            else:
                result = test(options.exe, workspace)
            report["cases"][name] = {"passed": True, **(result or {})}
            shutil.rmtree(workspace)
            print(f"PASS {name}", flush=True)
        except Exception as error:
            report["cases"][name] = {"passed": False, "error": repr(error), "workspace": str(workspace)}
            print(f"FAIL {name}: {error!r}", flush=True)
            traceback.print_exc()
        finally:
            options.report.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    if not all(row["passed"] for row in report["cases"].values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
