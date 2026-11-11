"""Native crash attribution uses only private hosts and an explicit AV fixture.

The AV process is expected to exit. A separate forced termination must produce
no plugin-crash journal or isolation suggestion. This script does not run by
import and never touches physical audio devices or other application processes.
"""
from __future__ import annotations
import argparse
import hashlib
from contextlib import contextmanager
import json
from pathlib import Path
import subprocess
import sys
import time
import traceback
import uuid

from test_v3 import ROOT, Bridge, HostClient, wait_until
from test_isolation_phase1 import scan, parameter, source_file


@contextmanager
def launch(exe: Path, workspace: Path, crash_dump_dir=None):
    workspace.mkdir(parents=True, exist_ok=True)
    endpoint = workspace / ".runtime/session.json"
    endpoint.unlink(missing_ok=True)  # only this test's private stale endpoint
    child = subprocess.Popen([str(exe.resolve()), "--headless", "--test-inputs", "--workspace", str(workspace),
                              "--settings-dir", str(workspace / ".runtime/settings"),
                              *(["--crash-dump-dir", str(crash_dump_dir.resolve())] if crash_dump_dir else [])], cwd=ROOT,
                             creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        wait_until(lambda: endpoint.exists() or child.poll() is not None, "Native endpoint did not appear", timeout=45)
        assert child.poll() is None, ("Startup failed", child.returncode, str(workspace))
        bridge = Bridge(HostClient(endpoint), workspace)
        wait_until(lambda: bridge.read().get("projectPath"), "Project did not load", timeout=30)
        yield child, bridge
    finally:
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=15)


def prepare(host, fixture):
    description = scan(host, fixture, "AFM Crash Test")
    loaded = host.edit("plugin.load", {"newTrack": True, "pluginId": description["id"], "isolationMode": "in_process"})
    instance = loaded["instanceId"]
    audio = host.workspace / "native-history-source.wav"
    source_file(audio, seconds=12)
    host.edit("audio.import", {"trackId": loaded["trackId"], "path": str(audio), "startBeat": 0})
    host.edit("project.save")
    return description["id"], instance


def run(exe: Path, fixture: Path, crash_dump_dir=None):
    crash_workspace = ROOT / ".runtime" / ("native-crash-history-" + uuid.uuid4().hex[:10])
    forced_workspace = ROOT / ".runtime" / ("native-forced-history-" + uuid.uuid4().hex[:10])
    dumps = crash_dump_dir / crash_workspace.name if crash_dump_dir else None
    with launch(exe, crash_workspace, dumps) as (child, host):
        plugin_id, instance = prepare(host, fixture)
        parameter(host, instance, "Fault", .2)
        host.edit("transport.play")
        try:
            parameter(host, instance, "Trigger", 1)
        except (OSError, EOFError, RuntimeError):
            pass  # The actual native process may exit before the command reply.
        code = child.wait(timeout=30) & 0xffffffff
        assert code == 0xc0000005, ("Expected actual native AV exit", hex(code), str(crash_workspace))
    if dumps:
        dump = next(dumps.glob("*.dmp"))
        assert dump.read_bytes()[:4] == b"MDMP", "Invalid native minidump"
        stack = dump.with_suffix(".txt").read_text(encoding="utf-8")
        assert "exception=0xc0000005" in stack and "AIForMusic!" in stack and ".cpp:" in stack, stack
    journal = crash_workspace / ".runtime/plugin-isolation/native-crashes"
    assert list(journal.glob("native-*.pending")), "Native AV did not write a crash-only journal"
    with launch(exe, crash_workspace) as (_, host):
        candidate = next(item for item in host.read("plugins.list") if item["id"] == plugin_id)
        assert candidate.get("isolationSuggested") and candidate.get("previousCrashCount") == 1, candidate
        history = json.loads((crash_workspace / ".runtime/plugin-isolation/plugin-crashes.json").read_text(encoding="utf-8-sig"))
        event = next(item for item in history["_events"] if item.get("nativeJournalId"))
        assert event["pluginId"] == plugin_id and event["mode"] == "in_process", event
        assert event["exitCode"] == 0xc0000005 and event["phase"] == "processing", event
        assert event["reason"] == "native_unhandled_exception" and event["at"] > 0, event
        assert not list(journal.glob("native-*.pending")), "Consumed native journal remains"
    with launch(exe, crash_workspace) as (_, host):
        candidate = next(item for item in host.read("plugins.list") if item["id"] == plugin_id)
        assert candidate["previousCrashCount"] == 1, "Native journal was counted twice"
    forced_dumps = crash_dump_dir / forced_workspace.name if crash_dump_dir else None
    with launch(exe, forced_workspace, forced_dumps) as (child, host):
        forced_id, _ = prepare(host, fixture)
        host.edit("transport.play")
        child.terminate(); child.wait(timeout=15)
    if forced_dumps:
        assert not list(forced_dumps.glob("*")), "Forced termination produced a crash dump"
    assert not list((forced_workspace / ".runtime/plugin-isolation/native-crashes").glob("native-*.pending"))
    with launch(exe, forced_workspace) as (_, host):
        candidate = next(item for item in host.read("plugins.list") if item["id"] == forced_id)
        assert not candidate.get("isolationSuggested") and not candidate.get("previousCrashCount"), candidate
    return {"nativeAvAttributed": True, "exceptionCode": 0xc0000005, "forcedKillNotAttributed": True,
            "journalMergedOnce": True, "crashWorkspace": str(crash_workspace), "forcedWorkspace": str(forced_workspace)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--fixture", type=Path, default=ROOT / "build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3")
    parser.add_argument("--crash-dump-dir", type=Path, help="Also verify opt-in dumps, symbols and forced-kill exclusion")
    args = parser.parse_args()
    destination = ROOT / ".runtime/isolation-native-history-verification.json"
    report = {"schemaVersion": 1, "executable": str(args.exe.resolve()), "fixture": str(args.fixture.resolve()), "passed": False}
    started = time.monotonic()
    try:
        report["executableSha256"] = hashlib.sha256(args.exe.read_bytes()).hexdigest()
        report.update(run(args.exe, args.fixture, args.crash_dump_dir))
        report["passed"] = True
    except Exception as error:
        report["error"] = str(error)
        report["traceback"] = traceback.format_exc()
    finally:
        report["elapsedSeconds"] = round(time.monotonic() - started, 3)
        destination.parent.mkdir(parents=True, exist_ok=True)
        temporary = destination.with_suffix(".tmp")
        temporary.write_text(json.dumps(report, indent=2), encoding="utf-8")
        temporary.replace(destination)
        print(json.dumps(report, indent=2))
    if not report["passed"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
