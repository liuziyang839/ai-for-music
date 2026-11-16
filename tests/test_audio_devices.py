"""Real native device selection, rollback, tone and engine-settings isolation checks."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import time
import uuid
import xml.etree.ElementTree as ET
from unittest.mock import patch

from test_v3 import ROOT, native_host, stable, wait_until

CURRENT_KEYS = {"type", "output", "input", "sampleRate", "bufferSize", "availableSampleRates",
                "availableBufferSizes", "outputChannelNames", "outputLatencyMs", "inputLatencyMs", "systemDefaultOutput", "isVirtual"}


def user_settings_fingerprint():
    folder = Path(os.environ.get("APPDATA", Path.home())) / "AIForMusic"
    return {str(path.relative_to(folder)): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in folder.rglob("*") if path.is_file()} if folder.exists() else {}


def selection(current):
    return {key: current[key] for key in ("type", "output", "input", "sampleRate", "bufferSize")}


def history(host):
    state = host.read()
    return stable({key: state[key] for key in ("revision", "undo", "redo", "canUndo", "canRedo",
                                              "bpm", "tracks", "master", "playing", "recording")})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    options = parser.parse_args()
    checks, skipped, switched, failed_opens = [], [], [], []
    protected = user_settings_fingerprint()

    def check(condition, message):
        if not condition:
            raise AssertionError(message)
        checks.append(message)

    def unchanged(host, before):
        check(history(host) == before, "Audio command preserves project, revision, undo and redo")

    settings_dir = ROOT / ".runtime" / ("audio-settings-" + uuid.uuid4().hex[:8])
    saved = None
    with native_host(options.exe, audio_devices=True, settings_dir=settings_dir) as host:
        devices = host.read("audio.devices")
        current = devices["current"]
        check(set(devices) in ({"types", "current"}, {"types", "current", "error"})
              and set(current) == CURRENT_KEYS, "audio.devices returns the exact documented shape")
        check(all(set(t) == {"name", "outputs", "inputs"} and isinstance(t["outputs"], list)
                  and isinstance(t["inputs"], list) for t in devices["types"]), "Device types contain input and output lists")
        if os.name == "nt":
            check({"Windows Audio", "Windows Audio (Exclusive Mode)", "Windows Audio (Low Latency Mode)", "DirectSound"}
                  <= {t["name"] for t in devices["types"]}, "All four Windows backends are available")
            check(any("ASIO" == t["name"] for t in devices["types"]), "Bundled ASIO backend is enabled")
        check(all(isinstance(current[k], (int, float)) and math.isfinite(current[k]) and current[k] >= 0
                  for k in ("sampleRate", "bufferSize", "outputLatencyMs", "inputLatencyMs")), "Current rates and latencies are finite")
        state = host.read()
        check(state["audioDeviceType"] == (current["type"] if current["output"] else "")
              and state["audioOutputIsVirtual"] == current["isVirtual"], "Quiet session snapshot includes type and virtual-output flag")

        # Keep a redo branch populated throughout all device operations.
        track = host.edit("track.add", {"name": "Routing survives device changes"})["trackId"]
        host.edit("track.gain", {"trackId": track, "db": -9})
        host.edit("edit.undo")
        before = history(host)
        host.client.call("audio.devices", expected_revision=-1)
        unchanged(host, before)
        for params in ({"type": "AFM nonexistent backend"}, {"output": "AFM nonexistent output"},
                       {"input": "AFM nonexistent input"}):
            reply = host.client.request("audio.set", params)
            check(not reply["ok"] and any(word in reply["error"].lower() for word in ("not found", "unknown")),
                  "Invalid device/backend gives a clear error")
            check(selection(host.read("audio.devices")["current"]) == selection(current), "Invalid selection keeps the previous setup")
            unchanged(host, before)

        if not devices.get("error") and current["output"]:
            same = host.read("audio.set", selection(current))
            check(selection(same) == selection(current), "Applying current setup succeeds without a project edit")
            unchanged(host, before)
            check(host.read("audio.test_tone", {"seconds": .2}) == {"played": True, "device": current["output"]},
                  "Hardware test tone starts on the current output")
            unchanged(host, before)
            # JUCE normally rounds unsupported rates; the command must reject and roll back instead.
            unsupported = next((rate for rate in (12345, 23456, 54321) if rate not in current["availableSampleRates"]), None)
            if unsupported:
                reply = host.client.request("audio.set", {"sampleRate": unsupported})
                check(not reply["ok"] and "previous setup restored" in reply["error"], "Unsupported setup reports failure and rolls back")
                check(selection(host.read("audio.devices")["current"]) == selection(current), "Failed open retains the working sample rate and buffer")
                check(host.read("audio.test_tone", {"seconds": .2})["played"], "Previous output still plays after failed setup")
                unchanged(host, before)

            # Try both an alternate endpoint and another backend. Unavailable/exclusive hardware may refuse to open.
            candidates = [(t["name"], output) for t in devices["types"] for output in t["outputs"]
                          if t["name"] != "ASIO" and (t["name"], output) != (current["type"], current["output"])]
            endpoint_switched = backend_switched = False
            for device_type, output in candidates:
                is_backend = device_type != current["type"]
                if (is_backend and backend_switched) or (not is_backend and endpoint_switched):
                    continue
                response = host.client.request("audio.set", {"type": device_type, "output": output, "input": ""})
                if not response["ok"]:
                    failed_opens.append({"type": device_type, "output": output, "error": response["error"]})
                    check(selection(host.read("audio.devices")["current"]) == selection(current), "Unavailable alternate restores the working device")
                    continue
                changed = response["result"]
                check((changed["type"], changed["output"], changed["input"]) == (device_type, output, ""), "Alternate backend/device opens with capture disabled")
                check(not [i for i in host.read()["inputs"] if i["type"] == "audio"], "Recording inputs list updates when capture is disabled")
                check(host.track(track)["outputId"] == "master", "Master routing survives the output change")
                unchanged(host, before)
                check(host.read("audio.test_tone", {"seconds": .2, "frequency": 660})["device"] == output, "Test tone follows the selected device")
                # Persistence must be synchronous: tests terminate the child without normal app shutdown.
                xml = ET.parse(settings_dir / "Settings.xml")
                device_setup = xml.find("./VALUE[@name='audio_device_setup']/DEVICESETUP")
                check(device_setup is not None and device_setup.get("audioOutputDeviceName") == output
                      and device_setup.get("deviceType") == device_type, "New device choice is persisted in the isolated settings directory")
                switched.append(selection(changed))
                restored = host.read("audio.set", selection(current))
                check(selection(restored) == selection(current), "Original device, input, sample rate and buffer are restored")
                check(bool([i for i in host.read()["inputs"] if i["type"] == "audio"]) == bool(current["input"]),
                      "Recording inputs return after restoring capture")
                unchanged(host, before)
                endpoint_switched |= not is_backend
                backend_switched |= is_backend
                if endpoint_switched and backend_switched:
                    break
            if not endpoint_switched:
                skipped.append("No alternate output could be opened")
            if not backend_switched:
                skipped.append("No alternate backend could be opened")
            saved = selection(host.read("audio.devices")["current"])
        else:
            skipped.append("Hardware switching/tone/persistence: no open audio output")
            reply = host.client.request("audio.test_tone", {})
            check(not reply["ok"] and "No audio output" in reply["error"], "No-hardware tone failure is clear")

    if saved:
        with native_host(options.exe, audio_devices=True, settings_dir=settings_dir) as host:
            check(selection(host.read("audio.devices")["current"]) == saved, "Device choice survives a new engine process")

    # Deterministic callback test even on CI machines without speakers.
    with native_host(options.exe, inputs=True) as host:
        hosted_settings = host.workspace / ".runtime/settings/Settings.xml"
        before = history(host)
        current = host.read("audio.devices")["current"]
        check(current["type"] == "Hosted Device" and current["isVirtual"], "Hosted devices are explicitly marked virtual")
        check(host.read("audio.test_tone", {"seconds": .6}) == {"played": True, "device": "Hosted Device"}, "Hosted tone starts independently of edit playback")
        metrics = wait_until(lambda: m if (m := host.metrics()).get("peak", 0) > .1 else None, "Tone never reached the output callback")
        check(abs(metrics["peak"] - 10 ** (-18 / 20)) < .001, "Tone callback reaches -18 dBFS peak")
        time.sleep(.8)
        wait_until(lambda: host.metrics().get("peak", 1) < .0001, "Tone did not stop")
        check(not host.read()["playing"], "Tone finishes with transport stopped")
        unchanged(host, before)
        for params in ({"seconds": .1}, {"seconds": 3.1}, {"frequency": -440}, {"seconds": True}):
            check(not host.client.request("audio.test_tone", params)["ok"], "Invalid tone values are rejected")
        wait_until(lambda: hosted_settings.exists(), "Hosted settings were not saved")
        check(ET.parse(hosted_settings).find("./VALUE[@name='audio_device_setup']/DEVICESETUP").get("deviceType") == "Hosted Device",
              "Hosted test preferences are stored only in the temporary settings directory")
        # Offline rendering in this suite also verifies worker settings isolation.
        host.edit("midi.add", {"trackId": host.edit("track.add", {"name": "Worker", "kind": "instrument"})["trackId"],
                              "startBeat": 0, "lengthBeats": 1, "notes": [{"pitch": 60, "startBeat": 0, "lengthBeats": .5, "velocity": 80}]})
        host.render(beats=2)
        check(any(host.workspace.rglob("*.settings/Settings.xml")), "Offline render worker uses its own settings directory")

    # A legacy hosted setup and a missing physical setup both recover to system hardware on startup.
    for legacy_type, output in (("Hosted Device", "Hosted Device"), ("Windows Audio", "AFM missing saved output")):
        recovery_dir = ROOT / ".runtime" / ("audio-recovery-" + uuid.uuid4().hex[:8])
        recovery_dir.mkdir(parents=True)
        (recovery_dir / "Settings.xml").write_text(
            '<PROPERTIES><VALUE name="audio_device_setup"><DEVICESETUP deviceType="' + legacy_type
            + '" audioOutputDeviceName="' + output + '" audioDeviceRate="48000"/></VALUE></PROPERTIES>', encoding="utf-8")
        with native_host(options.exe, audio_devices=True, settings_dir=recovery_dir) as host:
            devices = host.read("audio.devices")
            check(devices["current"]["type"] != "Hosted Device" and devices["current"]["output"] != output,
                  "Startup discards legacy hosted or unavailable saved output")
            if devices.get("error"):
                skipped.append("Startup fallback hardware unavailable")
            else:
                check(devices["current"]["output"] == devices["current"]["systemDefaultOutput"], "Startup fallback uses the Windows default output")
                persisted = ET.parse(recovery_dir / "Settings.xml").find("./VALUE[@name='audio_device_setup']/DEVICESETUP")
                check(persisted.get("deviceType") == devices["current"]["type"]
                      and persisted.get("audioOutputDeviceName") == devices["current"]["output"],
                      "Startup persists the recovered hardware instead of the failed saved setup")

    with native_host(options.exe) as host:
        check("No audio output" in host.client.request("audio.test_tone", {})["error"], "Headless mode without hardware reports a clear tone error")
        types = host.read("audio.devices")["types"]
        candidate = next((t for t in types if t["outputs"] and t["name"] != "Hosted Device"), None)
        if candidate:
            response = host.client.request("audio.set", {"type": candidate["name"], "output": candidate["outputs"][0], "input": ""})
            if response["ok"]:
                check(host.read("audio.test_tone", {"seconds": .2})["played"], "A headless process can enable hardware through audio.set")
                check(ET.parse(host.workspace / ".runtime/settings/Settings.xml").find("./VALUE[@name='defaultWaveDevice_" + candidate["name"] + "']") is not None,
                      "Headless selection initialises Tracktion wave routing and its default output")
            else:
                skipped.append("Headless hardware activation unavailable: " + response["error"])

    unused_env = ROOT / ".runtime" / ("audio-unused-env-" + uuid.uuid4().hex[:8])
    with patch.dict(os.environ, {"AFM_SETTINGS_DIR": str(unused_env)}), native_host(options.exe, inputs=True) as host:
        wait_until(lambda: (host.workspace / ".runtime/settings/Settings.xml").exists(), "Explicit settings directory was ignored")
        check(not unused_env.exists(), "--settings-dir takes precedence over AFM_SETTINGS_DIR")

    check(user_settings_fingerprint() == protected, "All tests and render workers leave APPDATA/AIForMusic completely unchanged")
    report = {"ok": True, "checksPassed": len(checks), "checks": checks, "skipped": skipped,
              "switched": switched, "failedOpens": failed_opens}
    (ROOT / ".runtime/audio-devices-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
