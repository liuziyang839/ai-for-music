"""End-to-end checks against the compiled host, not a simulated audio backend."""
from __future__ import annotations
import argparse
import asyncio
import hashlib
import json
import math
import os
import platform
import site
import struct
import subprocess
import sys
import time
import uuid
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ai"))
site.addsitedir(str(ROOT / ".tools" / "python"))
from client import HostClient

def check(condition, message):
    if not condition:
        raise AssertionError(message)

def wait_for_job(client, job_id, timeout=180):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        status = client.call("jobs.get", {"jobId": job_id})["result"]
        if not status["running"]:
            check(status["result"].get("ok"), str(status["result"]))
            return status["result"]
        time.sleep(0.1)
    raise TimeoutError(f"Job {job_id} did not finish")

async def check_mcp(endpoint):
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client
    env = dict(os.environ, PYTHONPATH=str(ROOT / ".tools" / "python"), AI_FOR_MUSIC_ENDPOINT=str(endpoint))
    params = StdioServerParameters(command=sys.executable, args=[str(ROOT / "ai" / "mcp_server.py")], env=env)
    async with stdio_client(params) as (read, write):
        async with ClientSession(read, write) as session:
            await session.initialize()
            tools = await session.list_tools()
            names = {t.name for t in tools.tools}
            check("edit_project" in names or "add_track" in names, "MCP editing tool not exposed")
            result = await session.call_tool("get_session" if "get_session" in names else "get_project", {})
            check(not result.isError, "MCP session read failed")
            payload = json.loads(result.content[0].text)
            state = payload["result"] if "get_session" in names else payload
            check((payload.get("ok", True)) and state["tracks"], "MCP returned no native session")
            return [t.name for t in tools.tools]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", type=Path, default=ROOT / "app" / "AIForMusic.exe")
    ap.add_argument("--plugin", type=Path)
    ap.add_argument("--instrument", type=Path)
    options = ap.parse_args()
    workspace = ROOT / ".runtime" / ("verification-" + uuid.uuid4().hex[:8])
    workspace.mkdir(parents=True)
    endpoint = workspace / ".runtime" / "session.json"
    report = {"applicationSha256": hashlib.sha256(options.exe.read_bytes()).hexdigest(),
              "platform": platform.platform(), "workspace": str(workspace), "checks": [], "renders": []}
    child = subprocess.Popen([str(options.exe), "--headless", "--workspace", str(workspace),
                              "--settings-dir", str(workspace / ".runtime/settings")], cwd=ROOT,
                             creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        deadline = time.monotonic() + 45
        while not endpoint.exists():
            check(child.poll() is None, f"Native host exited: {child.returncode}; inspect startup-error.log")
            check(time.monotonic() < deadline, "Native host did not publish its endpoint")
            time.sleep(0.1)
        client = HostClient(endpoint)
        def edit(method, params=None, **overrides):
            revision = client.call("session.get")["revision"]
            params = {"unsaved": "save", **(params or {})} if method in {"project.new", "project.open"} else params
            response = client.request(method, params or {}, expected_revision=revision, **overrides)
            check(response.get("ok"), str(response))
            return response

        edit("project.create", {"name": "Integration fixture"})
        state = client.call("session.get")
        request_id = str(uuid.uuid4())
        payload = {"name": "Audio verification"}
        first = client.request("track.add", payload, expected_revision=state["revision"], request_id=request_id)
        second = client.request("track.add", payload, expected_revision=state["revision"], request_id=request_id)
        check(first == second and first["ok"], "Duplicate request did not return the original result")
        track = first["result"]["trackId"]
        check(len(client.call("session.get")["result"]["tracks"]) == 1, "Retry created a duplicate track")
        conflict = client.request("track.add", {"name": "stale"}, expected_revision=state["revision"])
        check(not conflict["ok"], "Stale revision was accepted")
        report["checks"].extend(["native startup", "idempotent retry", "revision conflict rejection"])

        source = workspace / "sine.wav"
        with wave.open(str(source), "wb") as output:
            output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            output.writeframes(b"".join(struct.pack("<hh", *([round(math.sin(i * 2 * math.pi * 440 / 48000) * 8192)] * 2))
                                       for i in range(48000)))
        edit("audio.import", {"trackId": track, "path": str(source), "startSeconds": 0})
        render1 = wait_for_job(client, edit("render.start", {"seconds": 1.0})["result"]["jobId"])
        check(render1["frames"] == 48000 and render1["sampleRate"] == 48000, "Incorrect render duration or rate")
        check(0.01 < render1["rms"] < 0.2, "Imported audio rendered silence or unexpected gain")
        edit("track.gain", {"trackId": track, "db": -18})
        render2 = wait_for_job(client, edit("render.start", {"seconds": 1.0})["result"]["jobId"])
        check(abs(20 * math.log10(render2["rms"] / render1["rms"]) + 6) < 0.15, "Track gain did not change audio by 6 dB")
        report["checks"].extend(["project-managed audio import", "real 48kHz/24-bit WAV rendering", "measured 6dB audio gain change"])
        report["renders"].extend([render1, render2])
        edit("edit.undo")
        after_undo = client.call("session.get")["result"]
        check(abs(after_undo["tracks"][0]["gainDb"] + 12) < 0.1, "Undo failed to restore track gain: " + json.dumps(after_undo))
        edit("project.save")
        project = client.call("session.get")["result"]["projectPath"]
        edit("project.open", {"path": project})
        check(client.call("session.get")["result"]["tracks"][0]["clips"], "Project reopen lost audio clips")
        report["checks"].extend(["gain undo", "project save and reopen"])

        if options.plugin:
            scan = wait_for_job(client, edit("plugins.scan", {"path": str(options.plugin)})["result"]["jobId"])
            types = client.call("plugins.list")["result"]
            check(types, "Scan did not register any VST3 plugin")
            selected_effect = next(p for p in types if Path(p["path"]).resolve() == options.plugin.resolve())
            check(not selected_effect["instrument"], "Effect test requires an effect plugin")
            loaded = edit("plugin.load", {"trackId": track, "pluginId": selected_effect["id"]})["result"]
            deadline = time.monotonic() + 30
            parameters = []
            while time.monotonic() < deadline:
                parameters = client.call("plugin.parameters", {"instanceId": loaded["instanceId"]})["result"]
                if parameters:
                    break
                time.sleep(0.1)
            check(parameters, "Loaded plugin exposed no parameters")
            output_parameter = next((p for p in parameters if p["name"].lower() in ("output level", "output gain")), None)
            if output_parameter:
                target = max(0.05, output_parameter["normalized"] - 0.05)
                changed = edit("plugin.parameter_set", {"instanceId": loaded["instanceId"],
                    "parameterId": output_parameter["id"], "normalized": target})["result"]
                check(abs(changed["normalized"] - target) < 0.002, "External parameter change did not take effect")
                edit("project.save")
                edit("project.open", {"path": project})
                restored = client.call("plugin.parameters", {"instanceId": loaded["instanceId"]})["result"]
                restored_value = next(p["normalized"] for p in restored if p["id"] == output_parameter["id"])
                check(abs(restored_value - target) < 0.002, "Project reopen lost the external plugin parameter: "
                    + json.dumps({"before": output_parameter, "changed": changed, "target": target,
                        "restored": next(p for p in restored if p["id"] == output_parameter["id"])}))
                report["checks"].extend(["native external-plugin parameter edit", "external-plugin state save and restore"])
            effect_render = wait_for_job(client, edit("render.start", {"seconds": 1})["result"]["jobId"])
            check(effect_render["rms"] > 0, "External VST3 processing produced silence")
            if output_parameter and changed["text"].endswith(" dB") and output_parameter["text"].endswith(" dB"):
                expected_db = float(changed["text"].split()[0]) - float(output_parameter["text"].split()[0])
                measured_db = 20 * math.log10(effect_render["rms"] / render1["rms"])
                check(abs(measured_db - expected_db) < 0.2, f"Plugin gain did not affect rendered audio: {measured_db} vs {expected_db} dB")
                report["checks"].append("measured external-plugin output gain after project restore")
            report["plugin"] = {"description": selected_effect, "exposedParameters": len(parameters)}
            report["renders"].append(effect_render)
            report["checks"].extend(["separate-process VST3 scan", "actual VST3 instance", "VST3 parameter discovery", "VST3 offline audio processing"])

        edit("project.new")
        synth_track = edit("track.add", {"name": "First melody"})["result"]["trackId"]
        edit("plugin.builtin", {"trackId": synth_track})
        notes = [{"pitch": pitch, "startBeat": i * 0.5, "lengthBeats": 0.4, "velocity": 90}
                 for i, pitch in enumerate([60, 64, 67, 72, 67, 64, 62, 60])]
        edit("midi.add", {"trackId": synth_track, "name": "First melody", "startBeat": 0, "lengthBeats": 16, "notes": notes})
        invalid = client.request("midi.add", {"trackId": synth_track, "name": "Invalid", "startBeat": 0,
                                             "lengthBeats": 4, "notes": [{"pitch": 200, "startBeat": 0, "lengthBeats": 1, "velocity": 90}]},
                                 expected_revision=client.call("session.get")["revision"])
        check(not invalid["ok"], "Invalid MIDI pitch was accepted")
        check(len(client.call("session.get")["result"]["tracks"][0]["clips"]) == 1, "Invalid MIDI request partially changed the session")
        synth_render = wait_for_job(client, edit("render.start", {"seconds": 4})["result"]["jobId"])
        check(synth_render["rms"] > 0.0001, "Native MIDI synthesizer rendered silence")
        edit("project.save")
        report["renders"].append(synth_render)
        report["demoProject"] = client.call("session.get")["result"]["projectPath"]
        report["checks"].extend(["MIDI range validation without partial edits", "native MIDI synthesizer sound"])
        if options.instrument:
            edit("project.new")
            wait_for_job(client, edit("plugins.scan", {"path": str(options.instrument)})["result"]["jobId"])
            instrument = next(p for p in client.call("plugins.list")["result"] if Path(p["path"]).resolve() == options.instrument.resolve())
            check(instrument["instrument"], "Instrument test requires an instrument plugin")
            instrument_track = edit("track.add", {"name": instrument["name"]})["result"]["trackId"]
            edit("plugin.load", {"trackId": instrument_track, "pluginId": instrument["id"]})
            edit("midi.add", {"trackId": instrument_track, "name": "VST3 instrument test", "startBeat": 0,
                "lengthBeats": 16, "notes": notes})
            instrument_render = wait_for_job(client, edit("render.start", {"seconds": 4})["result"]["jobId"])
            check(instrument_render["rms"] > 0.0001, "External VST3 instrument rendered silence")
            edit("project.save")
            report["instrument"] = instrument
            report["renders"].append(instrument_render)
            report["checks"].extend(["separate-process instrument scan", "actual VST3 instrument MIDI rendering"])
        report["mcpTools"] = asyncio.run(check_mcp(endpoint))
        report["checks"].append("official MCP SDK handshake, discovery and native session read")
        report["ok"] = True
        print(json.dumps(report, ensure_ascii=False, indent=2))
    finally:
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=10)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait(timeout=5)
        report_path = ROOT / ".runtime" / "verification.json"
        report_path.parent.mkdir(exist_ok=True)
        report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")

if __name__ == "__main__":
    main()
