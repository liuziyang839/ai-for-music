"""Build and render TOMI plans on a headless host for listening.

Usage (from the repo root):
  python scripts/tomi_demo.py --source-workspace "E:/Workplace/AI for music/AIForMusic-QA-20261108/AI for Music" \
      --library "F:/LOOP" plans/song.json [more plans...]

The source workspace is only read: its Presets folder and plugin catalog are copied into
.runtime/tomi-demo/workspace. Each plan gets a new project there, one tomi_build, a save,
a WAV render and the ILS structure score. The host runs headless with hardware MIDI
disabled and no audio device.
"""
from __future__ import annotations

import argparse
import asyncio
import contextlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ai"))
import mcp_server  # noqa: E402
from client import HostClient  # noqa: E402


class Host:
    def __init__(self, client: HostClient):
        self.client = client

    def call(self, method, params=None, edit=False):
        revision = None
        if edit:
            revision = self.client.request("session.get", {})["revision"]
        response = self.client.request(method, params or {}, expected_revision=revision)
        if not response.get("ok"):
            raise RuntimeError(f"{method}: {response.get('error')}")
        return response["result"]


@contextlib.contextmanager
def launch(exe: Path, workspace: Path):
    endpoint = workspace / ".runtime/session.json"
    if endpoint.exists():
        try:  # a live host answers; a stale file from a terminated run does not
            HostClient(endpoint).request("session.get", {})
            raise RuntimeError(f"A host is already running on {workspace}; close it or use another workspace")
        except (OSError, ValueError, KeyError):
            endpoint.unlink(missing_ok=True)
    env = dict(os.environ, AFM_DISABLE_HARDWARE_MIDI="1")
    args = [str(exe), "--headless", "--workspace", str(workspace), "--settings-dir", str(workspace / ".runtime/settings")]
    child = subprocess.Popen(args, cwd=ROOT, env=env, creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        deadline = time.monotonic() + 60
        while not endpoint.exists():
            if child.poll() is not None or time.monotonic() > deadline:
                raise RuntimeError(f"Host did not start (exit {child.poll()})")
            time.sleep(0.1)
        yield Host(HostClient(endpoint))
    finally:
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=20)


def prepare(source: Path, workspace: Path) -> None:
    (workspace / ".runtime").mkdir(parents=True, exist_ok=True)
    if (source / "Presets").is_dir():
        shutil.copytree(source / "Presets", workspace / "Presets", dirs_exist_ok=True)
    catalog = source / ".runtime/plugins.xml"
    if catalog.exists():
        shutil.copy2(catalog, workspace / ".runtime/plugins.xml")


def scan(host: Host, folder: str) -> dict:
    host.call("library.folders_set", {"folders": [folder]})
    job = host.call("library.scan", {})
    while True:
        status = host.call("jobs.get", {"jobId": job["jobId"]})
        if not status["running"]:
            return status["result"]
        time.sleep(0.2)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("plans", nargs="+", type=Path)
    parser.add_argument("--source-workspace", type=Path, required=True)
    parser.add_argument("--library", required=True)
    parser.add_argument("--out", type=Path, default=ROOT / ".runtime/tomi-demo")
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--skip-scan", action="store_true")
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--accompaniment", choices=("rules", "polydis"), default="rules")
    parser.add_argument("--texture", default="auto")
    args = parser.parse_args()
    workspace = args.out / "workspace"
    prepare(args.source_workspace, workspace)
    summary = []
    with launch(args.exe, workspace) as host:
        devices = host.call("audio.devices")
        assert devices.get("hardwareMidiAllowed") is False and devices["hardwareMidiInputs"] == devices["hardwareMidiOutputs"] == 0, devices
        if args.skip_scan and not (workspace / ".runtime/library/index.json").exists():
            raise SystemExit("--skip-scan needs an already scanned workspace; this one has no library index")
        if not args.skip_scan:
            print("scan:", json.dumps({k: v for k, v in scan(host, args.library).items() if k != "items"})[:400], flush=True)
        with patch.object(mcp_server, "host", host.client):
            for plan_path in args.plans:
                spec = json.loads(plan_path.read_text(encoding="utf-8"))
                plan, options = spec["plan"], spec.get("options", {})
                name = options.get("name", plan_path.stem) + (" PolyDis" if args.accompaniment == "polydis" else "") + time.strftime(" %m%d-%H%M")
                started = time.monotonic()
                if not args.dry_run:
                    host.call("project.create", {"name": name, "unsaved": "discard"}, edit=True)
                result = mcp_server.tomi_build(plan, bpm=options.get("bpm"), key=options.get("key"), dry_run=args.dry_run,
                                               accompaniment=args.accompaniment, texture=args.texture)
                row = {"name": name, "build": result, "seconds": round(time.monotonic() - started, 1)}
                if result.get("applied"):
                    host.call("project.save", {}, edit=True)
                    rendered = asyncio.run(mcp_server.render_and_analyze())
                    target = args.out / f"{name}.wav"
                    shutil.copy2(rendered["path"], target)
                    row["wav"] = str(target)
                    row["peak_dbfs"] = rendered.get("peak_dbfs")
                    score = asyncio.run(mcp_server.measure_structure_consistency())
                    row["ils"] = {"ms": score["ils_ms"], "wf": score["ils_wf"]}
                    row["project"] = host.call("session.get").get("project")
                summary.append(row)
                print(json.dumps({k: row[k] for k in row if k != "build"}, ensure_ascii=False, default=str)[:1500], flush=True)
    report = args.out / "report.json"
    report.write_text(json.dumps(summary, ensure_ascii=False, indent=2, default=str), encoding="utf-8")
    print("report:", report)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
