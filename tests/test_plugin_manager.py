"""Catalog policy, isolated scanning and project placeholder round trips."""
from __future__ import annotations

import argparse
import shutil
from pathlib import Path

from realtime_lock import realtime_suite
from test_isolation_real_plugins import read_edit
from test_isolation_phase1 import isolation, parameter, plugin, source_file
from test_v3 import ROOT, native_host, wait_until


FIXTURE = ROOT / "build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3"


def run_scan(host, method, params):
    job = host.edit(method, params)
    def finished():
        status = host.read("jobs.get", job)
        return status["result"] if not status["running"] else None
    return wait_until(finished, f"{method} did not finish", timeout=100)


def manager(host):
    revision = host.read()["revision"]
    result = {row["key"]: row for row in host.read("plugins.manager_list")}
    assert host.read()["revision"] == revision
    return result


def saved_plugin(path, instance):
    return next(node for node in read_edit(path.parent / "session.tracktionedit").iter("PLUGIN")
                if node.get("id") == instance)


def project_round_trip(host, fixture):
    assert run_scan(host, "plugins.scan", {"path": str(fixture)})["ok"]
    entry, = manager(host).values()
    key = entry["key"]
    assert entry["state"] == "ok" and entry["reason"] is None and entry["format"] == "VST3", entry
    before = host.read("edit.history")
    hidden = host.edit("plugins.set_state", {"key": key, "state": "hidden"})
    assert hidden["state"] == "hidden" and hidden["reason"] == "user"
    assert all(row["id"] != key for row in host.read("plugins.list"))
    assert host.read("edit.history") == before

    track = host.edit("track.add", {"name": "Fixture track", "kind": "audio"})["trackId"]
    instance = host.edit("plugin.load", {"pluginId": key, "trackId": track})["instanceId"]
    wait_until(lambda: plugin(host, instance)["ready"], "Hidden plugin did not load")
    parameter(host, instance, "Gain", .27)
    host.edit("project.save")
    path = Path(host.read()["projectPath"])
    payload = saved_plugin(path, instance).attrib["state"]
    assert payload
    host.edit("project.open", {"path": str(path)})
    wait_until(lambda: plugin(host, instance)["ready"], "Hidden plugin did not reopen")

    before = host.read()
    blocked = host.edit("plugins.set_state", {"key": key, "state": "blocked"})
    assert blocked["state"] == "blocked" and blocked["reason"] == "user"
    assert host.read()["revision"] == before["revision"]
    assert all(row["id"] != key for row in host.read("plugins.list"))
    rejected = host.client.request("plugin.load", {"pluginId": key, "newTrack": True}, expected_revision=before["revision"])
    assert not rejected["ok"] and rejected["errorCode"] == "plugin_blocked", rejected
    assert len(host.read()["tracks"]) == len(before["tracks"])
    host.edit("project.open", {"path": str(path)})
    placeholder = plugin(host, instance)
    assert not placeholder["ready"] and placeholder["errorCode"] == "plugin_blocked", placeholder
    assert not placeholder["hasEditor"]
    host.edit("project.save")
    assert saved_plugin(path, instance).attrib["state"] == payload
    return key, path, instance


def scan_recovery(host, fixture):
    invalid = host.workspace / "Retry fixture.vst3"
    invalid.write_bytes(b"Invalid VST3 file")
    failure = run_scan(host, "plugins.scan", {"path": str(invalid)})
    assert not failure["ok"], failure
    failed, = [row for row in manager(host).values() if Path(row["path"]) == invalid]
    assert failed["state"] == "blocked" and failed["reason"] == "scan_failed" and failed["scanError"], failed
    invalid.unlink()
    shutil.copytree(fixture, invalid)
    # VST3 bundles require their binary to have the bundle's base name.
    binary, = invalid.glob("Contents/*/*.vst3")
    binary.rename(binary.with_name(invalid.name))
    skipped = run_scan(host, "plugins.scan", {"path": str(invalid)})
    assert not skipped["ok"] and skipped["errorCode"] == "plugin_blocked", skipped
    result = run_scan(host, "plugins.rescan", {"key": failed["key"]})
    assert result["ok"], result
    rows = manager(host)
    assert failed["key"] not in rows
    recovered, = [row for row in rows.values() if Path(row["path"]).is_relative_to(invalid)]
    assert recovered["state"] == "ok" and recovered["reason"] is None, recovered
    assert any(row["id"] == recovered["key"] for row in host.read("plugins.list"))


def crash_suggestion(host, key):
    track = host.edit("track.add", {"kind": "audio", "name": "Isolation fault"})["trackId"]
    source = host.workspace / "fault-signal.wav"
    source_file(source, seconds=2)
    host.edit("audio.import", {"trackId": track, "path": str(source), "startBeat": 0})
    for count in range(1, 4):
        host.edit("transport.seek", {"beat": 0})
        instance = host.edit("plugin.load", {"trackId": track, "pluginId": key,
            "isolationMode": "per_instance"})["instanceId"]
        wait_until(lambda: isolation(host, instance)["status"] == "running", "Isolated fixture did not start")
        host.edit("transport.play")
        parameter(host, instance, "Fault", .2)
        parameter(host, instance, "Trigger", 1)
        wait_until(lambda: isolation(host, instance)["crashCount"] >= 1, "Worker fault was not observed")
        host.edit("transport.stop")
        row = manager(host)[key]
        assert row["crashCount"] == count and row["reason"] == "crashed" and row["lastCrashAt"] > 0, row
        assert row["state"] == "ok" and row["suggestBlock"] == (count >= 3), row
        host.edit("plugin.remove", {"instanceId": instance})
    assert any(row["id"] == key for row in host.read("plugins.list"))


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--fixture", type=Path, default=FIXTURE)
    args = parser.parse_args()
    fixture = args.fixture.resolve()
    assert fixture.is_dir(), fixture
    with native_host(args.exe, inputs=True) as host:
        key, project, instance = project_round_trip(host, fixture)
        scan_recovery(host, fixture)
        settings = host.workspace / ".runtime/settings"
    with native_host(args.exe, inputs=True, settings_dir=settings) as host:
        assert manager(host)[key]["state"] == "blocked", "Block did not persist in global settings"
        host.edit("project.open", {"path": str(project)})
        assert plugin(host, instance)["errorCode"] == "plugin_blocked"
        assert run_scan(host, "plugins.rescan", {"key": key})["ok"]
        assert manager(host)[key]["state"] == "ok"
        host.edit("project.open", {"path": str(project)})
        wait_until(lambda: plugin(host, instance)["ready"], "Rescanned plugin did not reopen")
        assert abs(parameter(host, instance, "Gain")["normalized"] - .27) < .001
        crash_suggestion(host, key)
    print("Plugin manager passed (hide, block, placeholder state, restart, rescan and crash suggestions)")


if __name__ == "__main__":
    main()
