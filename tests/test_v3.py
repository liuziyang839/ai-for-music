"""v3 checks against the real engine, including offline audio and hosted input devices."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import copy
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import time
import uuid
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ai"))
from client import HostClient
from integration import wait_for_job

FOUR_OSC_PROPERTIES = {
    "waveShape1", "waveShape2", "waveShape3", "waveShape4",
    "voices1", "voices2", "voices3", "voices4",
    "lfoWaveShape1", "lfoWaveShape2", "lfoSync1", "lfoSync2", "lfoBeat1", "lfoBeat2",
    "ampAnalog", "filterType", "filterSlope", "distortionOn", "reverbOn", "delayOn", "chorusOn",
    "delay", "voiceMode", "voices",
}


def stable(value):
    if isinstance(value, dict):
        return {key: stable(item) for key, item in value.items() if key not in ("ready", "error")}
    if isinstance(value, list):
        return [stable(item) for item in value]
    return round(value, 6) if isinstance(value, float) else value


def pcm(path):
    with wave.open(str(path), "rb") as reader:
        channels, width, rate = reader.getnchannels(), reader.getsampwidth(), reader.getframerate()
        raw = reader.readframes(reader.getnframes())
    scale = 2 ** (8 * width - 1)
    values = [int.from_bytes(raw[i:i + width], "little", signed=True) / scale for i in range(0, len(raw), width)]
    return rate, [values[channel::channels] for channel in range(channels)]


def rms(values):
    return math.sqrt(sum(value * value for value in values) / max(1, len(values)))


def harmonic_ratio(values, rate, frequency=440):
    # Integer-second window at A4, so the DFT bins have no leakage.
    values = values[rate:rate * 3]
    amplitudes = []
    for harmonic in range(1, 7):
        angle = 2 * math.pi * frequency * harmonic / rate
        real = sum(v * math.cos(i * angle) for i, v in enumerate(values))
        imag = sum(v * math.sin(i * angle) for i, v in enumerate(values))
        amplitudes.append(math.hypot(real, imag))
    return math.sqrt(sum(a * a for a in amplitudes[1:])) / max(amplitudes[0], 1e-15)


def assert_hardware_midi_isolated(devices):
    assert devices.get('hardwareMidiAllowed') is False, devices
    assert devices['hardwareMidiInputs'] == devices['hardwareMidiOutputs'] == 0, devices


@contextmanager
def native_host(exe, *, inputs=False, midi_script=None, capture_midi_output=False, audio_devices=False, settings_dir=None,
                paired_inputs=False, audio_config=None, crash_dump_dir=None, test_midi=False, test_latency=False):
    workspace = ROOT / ".runtime" / ("v3-inputs-" if inputs else "v3-")
    workspace = workspace.with_name(workspace.name + uuid.uuid4().hex[:8])
    workspace.mkdir(parents=True)
    endpoint = workspace / ".runtime/session.json"
    if midi_script is not None or capture_midi_output or paired_inputs or audio_config is not None:
        assert inputs
        endpoint.parent.mkdir()
        if midi_script is not None:
            (endpoint.parent / "test-midi.json").write_text(json.dumps(midi_script), encoding="utf-8")
        if capture_midi_output:
            (endpoint.parent / "test-midi-output").touch()
        if paired_inputs:
            (endpoint.parent / "test-paired-inputs").touch()
        if audio_config is not None:
            (endpoint.parent / "test-audio.json").write_text(json.dumps(audio_config), encoding="utf-8")
    args = [str(exe.resolve()), "--headless", "--workspace", str(workspace),
            "--settings-dir", str(settings_dir or workspace / ".runtime/settings")]
    if audio_devices:
        args.append("--audio-devices")
    if inputs:
        args.append("--test-inputs")
    if test_midi:
        assert inputs and not audio_devices
        args.append("--test-midi")
    if test_latency:
        assert inputs and not audio_devices
        args.append("--test-latency")
    if crash_dump_dir is not None:
        args.extend(["--crash-dump-dir", str(crash_dump_dir.resolve())])
    environment = dict(os.environ)
    # Test-input parents also spawn render/analysis children without --test-inputs.
    environment['AFM_DISABLE_HARDWARE_MIDI'] = '1'
    child = subprocess.Popen(args, cwd=ROOT, env=environment, creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        deadline = time.monotonic() + 45
        while not endpoint.exists():
            if child.poll() is not None:
                raise AssertionError(f"Native startup failed: {child.returncode}; {workspace}")
            if time.monotonic() > deadline:
                raise TimeoutError("Native endpoint timed out")
            time.sleep(0.05)
        bridge = Bridge(HostClient(endpoint), workspace)
        bridge.process = child
        bridge.legacy_project_switch = True
        project = bridge.read().get("project")
        if isinstance(project, dict) and project["scratch"]:
            bridge.edit("project.create", {"name": "Test project"})
        if not inputs:
            assert_hardware_midi_isolated(bridge.read('audio.devices'))
        yield bridge
    except Exception as error:
        startup_error = workspace / "startup-error.log"
        detail = startup_error.read_text(encoding="utf8") if startup_error.exists() else "none"
        error.add_note(f"Owned native host pid={child.pid}, workspace={workspace}, "
                       f"exitCode={child.poll()}, startupError={detail}")
        raise
    finally:
        if child.poll() is None:
            child.terminate()
            child.wait(timeout=10)


class Bridge:
    def __init__(self, client, workspace):
        self.client, self.workspace = client, workspace
        self.legacy_project_switch = False

    def read(self, method="session.get", params=None):
        return self.client.call(method, params)["result"]

    def edit(self, method, params=None):
        if self.legacy_project_switch and method in {"project.new", "project.open"}:
            params = {"unsaved": "save", **(params or {})}
        return self.client.call(method, params, expected_revision=self.read()["revision"])["result"]

    def track(self, track_id):
        return next(t for t in self.read()["tracks"] if t["id"] == track_id)

    def render(self, beats=16):
        result = wait_for_job(self.client, self.edit("render.start", {"startBeat": 0, "endBeat": beats})["jobId"])
        return result, pcm(result["path"])

    def metrics(self):
        try:
            return json.loads((self.workspace / ".runtime/test-inputs.json").read_text(encoding="utf-8-sig"))
        except (OSError, json.JSONDecodeError):
            return {}


def wait_until(predicate, message, timeout=8):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(0.05)
    raise AssertionError(message)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--plugin", type=Path, help="Optional installed VST3 for native external-plugin rejection checks")
    options = parser.parse_args()
    checks, measurements = [], {}

    def check(condition, message):
        if not condition:
            raise AssertionError(message)
        checks.append(message)

    def reject(host, method, params, contains=None):
        before = host.read()
        response = host.client.request(method, params, expected_revision=before["revision"])
        check(not response["ok"] and (not contains or contains in response["error"]), f"{method}: rejects {contains or 'invalid payload'}")
        after = host.read()
        check(before["revision"] == after["revision"] and stable(before["tracks"]) == stable(after["tracks"]), f"{method}: validation is atomic")
        check([before[k] for k in ("undo", "redo", "canUndo", "canRedo")] ==
              [after[k] for k in ("undo", "redo", "canUndo", "canRedo")], f"{method}: rejection preserves history")

    with native_host(options.exe) as host:
        state = host.read()
        check(state["recording"] is False and isinstance(state["inputs"], list), "v3 session recording/input schema")
        audio = host.edit("track.add", {"name": "Sine", "kind": "audio"})["trackId"]
        check(host.track(audio)["automation"] == [] and host.track(audio)["input"] is None, "empty track lanes and null input")
        revision = host.read()["revision"]
        params = host.read("automation.params", {"trackId": audio})
        check([p["param"] for p in params] == ["volume", "pan"] and all("valueText" in p for p in params), "volume/pan automation discovery order and text")
        check(host.read()["revision"] == revision, "automation.params is read-only without expectedRevision")
        host.edit("track.gain", {"trackId": audio, "db": 0})
        params = host.read("automation.params", {"trackId": audio})
        check(abs(params[0]["value"] - math.exp(-6 / 20)) < 1e-6 and params[1]["value"] == 0.5, "native fader normalization: 0 dB = 0.740818; pan center = 0.5")
        source = host.workspace / "sine.wav"
        with wave.open(str(source), "wb") as output:
            output.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            second = b"".join(struct.pack("<hh", *([round(math.sin(i * 2 * math.pi * 440 / 48000) * 4096)] * 2)) for i in range(48000))
            output.writeframes(second * 8)
        host.edit("audio.import", {"trackId": audio, "path": str(source), "startBeat": 0})
        before = stable(host.track(audio))
        curve = [{"beat": 16, "value": 1}, {"beat": 0, "value": 0}]
        host.edit("automation.set", {"trackId": audio, "param": "volume", "points": curve})
        after = stable(host.track(audio))
        check(after["automation"][0]["points"] == list(reversed(curve)), "automation.set sorts normalized points")
        host.edit("edit.undo")
        check(stable(host.track(audio)) == before, "automation.set single-step undo")
        host.edit("edit.redo")
        check(stable(host.track(audio)) == after, "automation.set redo")
        result, (rate, samples) = host.render()
        quarters = [rms(samples[0][i * rate * 2:(i + 1) * rate * 2]) for i in range(4)]
        check(all(b > a * 1.25 for a, b in zip(quarters, quarters[1:])), "rendered four-bar 0-to-1 volume automation raises every bar's RMS")
        check(quarters[-1] > quarters[0] * 5, "volume automation raises late RMS by more than 5x")
        measurements["volumeBarRms"] = quarters
        host.edit("automation.set", {"trackId": audio, "param": "volume", "points": []})
        check(not host.track(audio)["automation"], "empty points remove the automation lane")
        host.edit("automation.set", {"trackId": audio, "param": "pan", "points": [{"beat": 0, "value": 0}, {"beat": 16, "value": 1}]})
        result, (rate, samples) = host.render()
        early = [rms(channel[rate // 2:rate * 2]) for channel in samples]
        late = [rms(channel[rate * 6:rate * 15 // 2]) for channel in samples]
        check(early[0] > early[1] * 3 and late[1] > late[0] * 3, "rendered pan curve moves left to right")
        measurements["panEarlyRms"], measurements["panLateRms"] = early, late
        for points in (None, [{"beat": -1, "value": 0}], [{"beat": 0, "value": 1.1}], [{"beat": 0}], [False], [{"beat": 0, "value": 0}] * 10001):
            reject(host, "automation.set", {"trackId": audio, "param": "volume", "points": points})
        reject(host, "automation.set", {"trackId": audio, "param": "missing", "points": []}, "unavailable")
        host.edit("automation.set", {"trackId": audio, "param": "pan", "points": [{"beat": i / 100 + 1e-10, "value": i / 10000 + 1e-9} for i in range(10000)]})
        check(len(host.track(audio)["automation"][0]["points"]) == 10000, "automation accepts exactly 10000 points")
        host.edit("edit.undo")
        check(len(host.track(audio)["automation"][0]["points"]) == 2, "10000-point replacement undoes in one step")

        host.edit("project.new")
        synth = host.edit("track.add", {"name": "Synth", "kind": "instrument", "color": "#123abc"})["trackId"]
        instance = host.track(synth)["plugins"][0]["id"]
        synth_state = host.read("plugin.state", {"instanceId": instance})
        revision = host.read()["revision"]
        host.read("plugin.state", {"instanceId": instance})
        check(host.read()["revision"] == revision, "plugin.state is read-only without expectedRevision")
        check(synth_state["type"] == "4osc" and set(synth_state["properties"]) == FOUR_OSC_PROPERTIES, "4OSC exposes exactly 24 non-automatable ValueTree properties")
        check(synth_state["properties"]["waveShape1"] == 1 and synth_state["properties"]["delay"] == 1, "4OSC state includes unmodified CachedValue defaults and native delay key")
        for properties in ({"waveShape1": 3, "id": 5}, {"waveShape1": "3"}, {"waveShape1": 1.5}, {"reverbOn": 1},
                           {"filterFreq": 10}, {"enabled": False}, {"waveShape1": True}, {"delay": 0}):
            reject(host, "plugin.state_set", {"instanceId": instance, "properties": properties})
            check(host.read("plugin.state", {"instanceId": instance}) == synth_state, "invalid state batch preserves all properties")
        host.edit("plugin.state_set", {"instanceId": instance, "properties": {"waveShape1": 3, "reverbOn": True, "delay": 0.5}})
        changed = host.read("plugin.state", {"instanceId": instance})
        check(changed["properties"]["waveShape1"] == 3 and changed["properties"]["reverbOn"] is True, "plugin.state_set applies typed batch")
        host.edit("edit.undo")
        check(host.read("plugin.state", {"instanceId": instance}) == synth_state, "plugin.state_set single-step undo")
        host.edit("edit.redo")
        check(host.read("plugin.state", {"instanceId": instance}) == changed, "plugin.state_set redo")
        host.edit("edit.undo")
        midi = host.edit("midi.add", {"trackId": synth, "name": "A4", "startBeat": 0, "lengthBeats": 8,
                                      "notes": [{"pitch": 69, "startBeat": 0, "lengthBeats": 8, "velocity": 100}]})["clipId"]
        sine_result, (rate, sine) = host.render(8)
        host.edit("plugin.state_set", {"instanceId": instance, "properties": {"waveShape1": 3}})
        saw_result, (_, saw) = host.render(8)
        ratios = [harmonic_ratio(channel[0], rate) for channel in (sine, saw)]
        check(sine_result["rms"] > 0.001 and saw_result["rms"] > 0.001, "4OSC sine and saw both render non-silent audio")
        check(ratios[1] > 0.1 and ratios[1] > max(ratios[0], 1e-5) * 10, "4OSC waveShape1 sine-to-saw changes rendered harmonic spectrum")
        measurements["fourOscSineSawHarmonicRatios"] = ratios
        measurements["fourOscSineSawRms"] = [sine_result["rms"], saw_result["rms"]]
        parameters = host.read("plugin.parameters", {"instanceId": instance})
        key = next(p["id"] for p in parameters if p["id"] == "masterLevel")
        param = instance + ":" + key
        targets = host.read("automation.params", {"trackId": synth})
        check(any(p["param"] == param for p in targets), "user-plugin automation parameter IDs include instance and parameter IDs")
        for target in ("volume", param):
            host.edit("automation.set", {"trackId": synth, "param": target, "points": [{"beat": 0, "value": 0.4}, {"beat": 8, "value": 0.8}]})
        host.edit("track.pan", {"trackId": synth, "pan": -0.3})
        original = stable(host.track(synth))
        duplicate = host.edit("track.duplicate", {"trackId": synth})["trackId"]
        copied = host.track(duplicate)
        copy_instance = copied["plugins"][0]["id"]
        check([t["id"] for t in host.read()["tracks"]] == [synth, duplicate] and copied["name"] == "Synth 2", "track.duplicate inserts immediately below with suffix")
        check(copied["clips"][0]["id"] != midi and copy_instance != instance and duplicate != synth, "duplicate remaps track, clip and plugin IDs")
        check(stable(copied["clips"][0]["notes"]) == original["clips"][0]["notes"] and copied["pan"] == host.track(synth)["pan"], "duplicate copies notes and mix")
        check(host.read("plugin.state", {"instanceId": copy_instance}) == host.read("plugin.state", {"instanceId": instance}), "duplicate copies built-in plugin state")
        check({lane["param"] for lane in copied["automation"]} == {"volume", copy_instance + ":" + key}, "duplicate remaps plugin automation lane IDs")
        host.edit("edit.undo")
        check(len(host.read()["tracks"]) == 1 and stable(host.track(synth)) == original, "track.duplicate single-step undo preserves original")
        host.edit("edit.redo")
        check(host.track(duplicate)["clips"][0]["id"] == copied["clips"][0]["id"], "track.duplicate redo preserves new identities")
        host.edit("midi.set_notes", {"clipId": copied["clips"][0]["id"], "notes": []})
        host.edit("plugin.state_set", {"instanceId": copy_instance, "properties": {"waveShape1": 5}})
        host.edit("automation.set", {"trackId": duplicate, "param": "volume", "points": []})
        check(stable(host.track(synth)) == original and host.read("plugin.state", {"instanceId": instance})["properties"]["waveShape1"] == 3, "editing duplicate notes, state and automation leaves original independent")
        host.edit("project.save")
        saved = stable(host.read()["tracks"])
        host.edit("project.open", {"path": host.read()["projectPath"]})
        check(stable(host.read()["tracks"]) == saved, "automation and duplicate persist across project reopen")
        check(host.read("plugin.state", {"instanceId": copy_instance})["properties"]["waveShape1"] == 5, "built-in state persists across reopen")
        effects = {"eq": {"phaseInvert"}, "compressor": {"sidechainTrigger"}, "reverb": set(), "delay": {"length"},
                   "chorus": {"depthMs", "speedHz", "width", "mixProportion"}}
        for kind, expected in effects.items():
            effect = host.edit("plugin.builtin", {"trackId": duplicate, "type": kind})["instanceId"]
            props = host.read("plugin.state", {"instanceId": effect})["properties"]
            check(set(props) == expected, f"{kind} state excludes automatable controls and internal keys")
            updates = {k: not v if isinstance(v, bool) else 200 if k == "length" else 0.25 for k, v in props.items()}
            host.edit("plugin.state_set", {"instanceId": effect, "properties": updates})
            check(host.read("plugin.state", {"instanceId": effect})["properties"] == updates, f"{kind} state supports typed properties")
        for _ in range(5):
            host.edit("plugin.builtin", {"trackId": synth, "type": "4osc"})
        check(len(host.read("automation.params", {"trackId": synth})) == 400, "automation.params caps the total list at 400")
        if options.plugin:
            wait_for_job(host.client, host.edit("plugins.scan", {"path": str(options.plugin.resolve())})["jobId"])
            descriptor = next(p for p in host.read("plugins.list") if Path(p["path"]).resolve() == options.plugin.resolve())
            external = host.edit("plugin.load", {"trackId": duplicate, "pluginId": descriptor["id"]})["instanceId"]
            response = host.client.request("plugin.state", {"instanceId": external})
            check(not response["ok"] and "use plugin.parameter_set" in response["error"], "native plugin.state rejects external VST3 with parameter guidance")
            reject(host, "plugin.state_set", {"instanceId": external, "properties": {"waveShape1": 3}}, "use plugin.parameter_set")
            parameters = wait_until(lambda: host.read("plugin.parameters", {"instanceId": external}), "External parameters unavailable")
            parameter = next(p for p in parameters if "gain" in p["name"].lower())
            host.edit("plugin.parameter_set", {"instanceId": external, "parameterId": parameter["id"], "normalized": 0.234})
            external_copy = host.edit("track.duplicate", {"trackId": duplicate})["trackId"]
            copy_id = next(p["id"] for p in host.track(external_copy)["plugins"] if not p["builtin"])
            def normalized(instance_id):
                return next((p["normalized"] for p in host.read("plugin.parameters", {"instanceId": instance_id}) if p["id"] == parameter["id"]), None)
            wait_until(lambda: normalized(copy_id) is not None and abs(normalized(copy_id) - 0.234) < 1e-5, "Duplicate lost pending VST3 parameter edits")
            check(True, "track.duplicate restores VST3 native parameters alongside opaque processor state")
            host.edit("plugin.parameter_set", {"instanceId": copy_id, "parameterId": parameter["id"], "normalized": 0.789})
            check(abs(normalized(external) - 0.234) < 1e-5, "duplicated VST3 parameter edits are independent")
            host.edit("edit.undo")
            host.edit("edit.undo")
            check(all(t["id"] != external_copy for t in host.read()["tracks"]), "external track duplicate undo")
            host.edit("edit.redo")
            wait_until(lambda: normalized(copy_id) is not None and abs(normalized(copy_id) - 0.234) < 1e-5, "Duplicate redo lost native VST3 state")
            check(True, "external track duplicate redo restores native state")

        host.edit("project.new")
        missing = host.edit("track.add", {"name": "No input", "kind": "audio"})["trackId"]
        reject(host, "transport.record", {}, "No armed tracks")
        host.edit("track.arm", {"trackId": missing, "enabled": True})
        check(host.track(missing)["armed"], "arming remains available without hardware")
        reject(host, "transport.record", {}, "audio input device")
        check(not host.read()["recording"] and not host.read()["playing"], "missing input fails without starting transport")
        for payload in ({"trackId": missing, "inputId": "missing"}, {"trackId": missing, "inputId": 4}, {"trackId": missing}):
            reject(host, "track.input", payload)

    with native_host(options.exe, inputs=True) as host:
        wait_until(lambda: len(host.read()["inputs"]) >= 3, "Hosted input devices unavailable")
        inputs = host.read()["inputs"]
        check({p["type"] for p in inputs} == {"audio", "midi"} and len({p["id"] for p in inputs}) == len(inputs), "real hosted audio/MIDI devices listed with unique IDs")
        synth = host.edit("track.add", {"name": "Live synth", "kind": "instrument"})["trackId"]
        instance = host.track(synth)["plugins"][0]["id"]
        audio_id = next(p["id"] for p in inputs if p["type"] == "audio")
        midi_id = next(p["id"] for p in inputs if p["type"] == "midi")
        reject(host, "track.input", {"trackId": synth, "inputId": audio_id}, "require a MIDI input")
        host.edit("track.arm", {"trackId": synth, "enabled": True})
        check(host.track(synth)["input"] == midi_id, "arm auto-assigns first suitable MIDI input")
        route = lambda: next((r for r in host.metrics().get("routes", []) if r["trackId"] == synth), None)
        wait_until(lambda: route() and route()["recordEnabled"] and route()["live"], "MIDI destination is not armed and monitored")
        check(True, "arm wires real InputDeviceInstance recording and live monitoring")
        wait_until(lambda: host.metrics().get("peak", 0) > 0.001, "MIDI monitor produced silence")
        check(not host.read()["playing"], "MIDI input sounds through track instrument while transport is stopped")
        baseline_gain = host.track(synth)["gainDb"]
        host.edit("automation.set", {"trackId": synth, "param": "volume", "points": [{"beat": 0, "value": 0.25}, {"beat": 16, "value": 0.8}]})
        host.edit("transport.play")
        wait_until(lambda: host.read()["positionBeats"] > 2, "Automation playback clock stalled")
        host.edit("transport.stop")
        # Stop is issued on the message thread; let the in-flight audio block
        # finish before comparing a read with the subsequent write command.
        time.sleep(0.1)
        automated = stable(host.track(synth))
        value = host.read("automation.params", {"trackId": synth})[0]["value"]
        check(abs(automated["gainDb"] - baseline_gain) < 1e-5, "static snapshot mix remains stable as real-time automation runs")
        host.edit("automation.set", {"trackId": synth, "param": "volume", "points": []})
        held = host.read("automation.params", {"trackId": synth})[0]["value"]
        check(abs(held - value) < 0.002 and not host.track(synth)["automation"], "removing a played curve holds its actual current value within one audio block")
        time.sleep(0.12)
        check(abs(host.read("automation.params", {"trackId": synth})[0]["value"] - held) < 1e-5, "removed automation remains held after subsequent audio blocks")
        host.edit("edit.undo")
        check(stable(host.track(synth)) == automated, "curve removal undo restores curve and explicit snapshot mix")
        host.edit("edit.redo")
        check(abs(host.read("automation.params", {"trackId": synth})[0]["value"] - held) < 1e-5, "curve removal redo restores held parameter value")
        host.edit("track.gain", {"trackId": synth, "db": -12})
        host.edit("transport.seek", {"beat": 0})
        host.edit("plugin.state_set", {"instanceId": instance, "properties": {"waveShape1": 0}})
        wait_until(lambda: host.metrics().get("peak", 1) < 1e-5, "Running synth ignored oscillator disable")
        host.edit("plugin.state_set", {"instanceId": instance, "properties": {"waveShape1": 3}})
        wait_until(lambda: host.metrics().get("peak", 0) > 0.001, "Running synth ignored saw selection")
        check(True, "running FourOsc responds audibly to non-automatable state changes")
        host.edit("track.arm", {"trackId": synth, "enabled": False})
        wait_until(lambda: route() and not route()["recordEnabled"] and not route()["live"], "Disarm left MIDI monitoring enabled")
        host.edit("edit.undo")
        wait_until(lambda: route() and route()["recordEnabled"] and route()["live"], "Undo did not re-arm input")
        check(True, "arm undo restores engine input flags")
        host.edit("edit.redo")
        wait_until(lambda: route() and not route()["recordEnabled"] and not route()["live"], "Redo did not disarm input")
        host.edit("edit.undo")
        wait_until(lambda: route() and route()["recordEnabled"] and route()["live"], "Second undo did not re-arm input")
        check(True, "arm redo disables recording and live monitoring again")
        host.edit("track.input", {"trackId": synth, "inputId": None})
        check(host.track(synth)["input"] is None, "track.input null clears assignment")
        wait_until(lambda: not route(), "Old input target survived clear")
        reject(host, "transport.record", {}, "MIDI input device")
        host.edit("edit.undo")
        wait_until(lambda: route() and route()["recordEnabled"], "Input clear undo did not restore destination")
        check(host.track(synth)["input"] == midi_id, "track.input undo restores assigned device and routing")
        host.edit("transport.record")
        check(host.read()["recording"] and host.read()["playing"], "transport.record starts real recording and playback")
        wait_until(lambda: host.read()["positionBeats"] > 2, "Recording clock stalled")
        reject(host, "track.input", {"trackId": synth, "inputId": None}, "while recording")
        host.edit("transport.record")
        check(not host.read()["recording"] and not host.read()["playing"], "transport.record toggles off recording and playback")
        clips = host.track(synth)["clips"]
        check(any(c["type"] == "midi" and c["notes"] for c in clips), "recording hosted MIDI creates a real clip with notes")
        check(host.read()["undo"] == "Record", "recorded clips use one transaction named Record")
        host.edit("edit.undo")
        check(not host.track(synth)["clips"] and host.track(synth)["armed"], "Record undo removes clips while retaining arm")
        host.edit("edit.redo")
        check(stable(host.track(synth)["clips"]) == stable(clips), "Record redo restores MIDI notes")
        host.edit("project.new")
        audio = host.edit("track.add", {"name": "Record sine", "kind": "audio"})["trackId"]
        reject(host, "track.input", {"trackId": audio, "inputId": midi_id}, "require an audio input")
        host.edit("track.arm", {"trackId": audio, "enabled": True})
        check(host.track(audio)["input"] == audio_id, "audio arm assigns first audio input")
        silence = next(p["id"] for p in inputs if p["type"] == "audio" and p["id"] != audio_id)
        host.edit("track.input", {"trackId": audio, "inputId": silence})
        wait_until(lambda: any(r["trackId"] == audio and r["inputId"] == silence for r in host.metrics().get("routes", [])), "Input reassignment did not reach engine")
        check(not any(r["trackId"] == audio and r["inputId"] == audio_id for r in host.metrics()["routes"]), "track.input removes the previous engine destination")
        host.edit("edit.undo")
        check(host.track(audio)["input"] == audio_id, "track.input reassignment undo restores original input")
        host.edit("transport.play")
        host.edit("transport.record")
        check(host.read()["recording"] and host.read()["playing"], "record punches in while playback is already running")
        wait_until(lambda: host.read()["positionBeats"] > 2, "Audio recording clock stalled")
        host.edit("transport.stop")
        recorded = host.track(audio)["clips"]
        check(len(recorded) == 1 and recorded[0]["type"] == "audio" and Path(recorded[0]["file"]).is_file(), "transport.stop creates a recorded audio asset and clip")
        rate, channels = pcm(recorded[0]["file"])
        check(rms(channels[0]) > 0.05, "recorded virtual audio contains the actual input sine")
        host.edit("edit.undo")
        check(not host.track(audio)["clips"], "audio Record undo removes entire take")
        host.edit("edit.redo")
        check(len(host.track(audio)["clips"]) == 1, "audio Record redo restores take")
        measurements["recordedAudioRms"] = rms(channels[0])
        host.edit("project.save")
        host.edit("project.open", {"path": host.read()["projectPath"]})
        check(host.track(audio)["input"] == audio_id and host.track(audio)["armed"], "armed input assignment persists across reopen")
        wait_until(lambda: any(r["trackId"] == audio and r["recordEnabled"] for r in host.metrics().get("routes", [])), "Reopen lost armed engine routing")
        check(True, "reopen restores armed engine input routing")
        host.edit("project.new")
        audio = host.edit("track.add", {"name": "Simultaneous audio", "kind": "audio"})["trackId"]
        synth = host.edit("track.add", {"name": "Simultaneous MIDI", "kind": "instrument"})["trackId"]
        for track_id in (audio, synth):
            host.edit("track.arm", {"trackId": track_id, "enabled": True})
        host.edit("transport.record")
        wait_until(lambda: host.read()["positionBeats"] > 2, "Simultaneous recording stalled")
        host.edit("edit.undo")
        check(not host.read()["recording"] and all(not t["clips"] for t in host.read()["tracks"]), "undo during recording finalizes and removes the entire multi-track Record transaction")
        host.edit("edit.redo")
        check(all(len(t["clips"]) == 1 for t in host.read()["tracks"]), "multi-track Record redo restores audio and MIDI together")

    report = {"ok": True, "checksPassed": len(checks), "checks": checks, "measurements": measurements,
              "fourOscProperties": sorted(FOUR_OSC_PROPERTIES)}
    (ROOT / ".runtime/v3-verification.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
