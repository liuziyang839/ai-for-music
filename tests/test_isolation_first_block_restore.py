"""Check first-block automation after restoring a different native parameter.

Every render uses the application's normal --render worker entry point. Fixtures,
media, settings, and worker outputs stay in a fresh DEV workspace. The hosted
device used for fixture preparation never opens physical audio hardware.
"""
from __future__ import annotations

import argparse
import copy
from datetime import datetime, timezone
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import traceback
import xml.etree.ElementTree as ET

from test_isolation_phase1 import add_effect, compare, parameter, scan
from test_isolation_real_plugins import juce_block, read_edit
from test_stems import float_wav
from test_v3 import ROOT, native_host


REPORT = ROOT / ".runtime/isolation-first-block-restore.json"
INITIAL_GAIN = 0.73


def utc_now():
    return datetime.now(timezone.utc).isoformat()


def sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def publish(report):
    REPORT.parent.mkdir(parents=True, exist_ok=True)
    temporary = REPORT.with_suffix(".tmp")
    temporary.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    temporary.replace(REPORT)


def fixture_plugin(tree, instance_id):
    return next(plugin for plugin in tree.iter("PLUGIN") if plugin.get("id") == instance_id)


def chunk_gain(plugin):
    state = juce_block(plugin.get("state", ""))
    if state.startswith(b"VC2!"):
        wrapper = ET.fromstring(state[8:].rstrip(b"\0"))
        state = juce_block(wrapper.findtext("IComponent"))
    # The JUCE VST3 wrapper appends its private bypass/state trailer.
    if len(state) < 24 or state[:8] != b"AFMCRSH1":
        raise AssertionError("Fixture does not contain a genuine AFM Crash Test state chunk")
    version, linear_gain, latency, checksum = struct.unpack("<ifii", state[8:24])
    if version != 1 or latency != 0 or checksum != 0x13572468:
        raise AssertionError("Unexpected AFM Crash Test state version or latency")
    return linear_gain / 2


def prepare_fixture(exe, fixture, report):
    with native_host(exe, inputs=True) as host:
        description = scan(host, fixture, "AFM Crash Test")
        track_id, instance_id = add_effect(host, description)
        gain = parameter(host, instance_id, "Gain", INITIAL_GAIN)
        host.edit("automation.set", {
            "trackId": track_id,
            "param": instance_id + ":" + gain["id"],
            "points": [{"beat": 0, "value": INITIAL_GAIN}, {"beat": 8, "value": 0.47}],
        })
        host.edit("project.save")
        manifest = Path(host.read()["projectPath"])
        if not manifest.resolve().is_relative_to(host.workspace.resolve()):
            raise AssertionError("Fixture project escaped its private workspace")
        metadata = json.loads(manifest.read_text(encoding="utf-8"))
        source = manifest.parent / metadata.get("editFile", "session.tracktionedit")
        tree = read_edit(source)
        plugin = fixture_plugin(tree, instance_id)
        native_parameters = plugin.find("AFM_NATIVE_PARAMETERS")
        if native_parameters is None:
            raise AssertionError("Saved fixture is missing AFM_NATIVE_PARAMETERS")
        gain_values = [value for value in native_parameters
                       if abs(float(value.get("normalized")) - INITIAL_GAIN) < 1e-6]
        if len(gain_values) != 1:
            raise AssertionError("Could not uniquely identify the fixture's saved Gain parameter")
        native_id = gain_values[0].get("nativeId")
        saved_gain = chunk_gain(plugin)
        if abs(saved_gain - INITIAL_GAIN) > 1e-6:
            raise AssertionError(f"Native chunk Gain was not fixed at {INITIAL_GAIN}: {saved_gain}")
        template = source.with_name("first-block-restore-template.tracktionedit")
        ET.ElementTree(tree).write(template, encoding="utf-8", xml_declaration=True)
        catalog = host.workspace / ".runtime/plugins.xml"
        private_catalog = source.with_name("first-block-restore-plugins.xml")
        shutil.copyfile(catalog, private_catalog)
        report.update(workspace=str(host.workspace), template=str(template),
                      templateSha256=sha256(template), catalog=str(private_catalog),
                      fixtureVersion=description["version"], instanceId=instance_id,
                      gainParameterId=gain["id"], nativeGainId=native_id,
                      nativeChunkGain=saved_gain, sourceEditSha256=sha256(source))
    return template, private_catalog, instance_id, native_id


def snapshot(template, instance_id, native_id, mode, restored_gain, name):
    tree = copy.deepcopy(read_edit(template))
    plugin = fixture_plugin(tree, instance_id)
    original_chunk = plugin.get("state")
    plugin.attrib.pop("AFM_ISOLATION_ROUTING_MODE", None)
    plugin.set("AFM_ISOLATION_MODE", mode)
    gain = next(value for value in plugin.find("AFM_NATIVE_PARAMETERS")
                if value.get("nativeId") == native_id)
    gain.set("normalized", repr(restored_gain))
    destination = template.with_name(name + ".tracktionedit")
    # Keep snapshots beside their template so project-relative audio paths retain
    # their original meaning. Only the saved native value and mode are changed.
    ET.ElementTree(tree).write(destination, encoding="utf-8", xml_declaration=True)
    if fixture_plugin(read_edit(destination), instance_id).get("state") != original_chunk:
        raise AssertionError("Snapshot modification changed the raw native state chunk")
    return destination


def render_worker(exe, edit, catalog, output_folder, name):
    output = output_folder / (name + ".wav")
    result_path = output_folder / (name + ".json")
    log_path = output_folder / (name + ".log")
    args = [str(exe.resolve()), "--render", str(edit), str(output), "4.0",
            str(result_path), str(catalog), "0", "mix_stems", "master", "48000", "32"]
    with log_path.open("wb") as log:
        completed = subprocess.run(args, cwd=ROOT, stdout=log, stderr=subprocess.STDOUT,
                                   creationflags=subprocess.CREATE_NO_WINDOW, timeout=180)
    if completed.returncode != 0:
        detail = result_path.read_text(encoding="utf-8") if result_path.exists() else "no worker result"
        raise AssertionError(f"Render worker exited {completed.returncode}: {detail}; log={log_path}")
    result = json.loads(result_path.read_text(encoding="utf-8"))
    if not result.get("ok") or result.get("missingPlugins"):
        raise AssertionError("Render failed or bypassed the fixture: " + json.dumps(result))
    audio = float_wav(output)
    if audio[0] != 48000 or len(audio[1]) != 384000:
        raise AssertionError(f"Unexpected render dimensions: {audio[0]}, {len(audio[1])}")
    if not all(math.isfinite(value) for value in audio[1]) or not any(audio[1][:256]):
        raise AssertionError("Render contains invalid samples or no first-block signal")
    return audio, {"path": str(output), "sha256": sha256(output),
                   "workerResult": str(result_path), "workerLog": str(log_path)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--fixture", type=Path)
    parser.add_argument("--repetitions", type=int, default=10)
    options = parser.parse_args()
    if options.repetitions < 1:
        parser.error("--repetitions must be positive")
    if options.fixture is None:
        options.fixture = next((ROOT / "build/AFMCrashTest_artefacts").glob("**/AFM Crash Test.vst3"))
    report = {"applicationSha256": sha256(options.exe), "startedAt": utc_now(),
              "executable": str(options.exe.resolve()), "fixture": str(options.fixture.resolve()),
              "repetitionsPerMode": options.repetitions, "physicalHardware": False,
              "desktopAutomation": False, "comparisons": [], "failures": [], "complete": False,
              "passed": False,
              "method": "Normal --render workers, identical raw state and Gain automation; copied AFM_NATIVE_PARAMETERS supplies a different saved Gain before each render"}
    try:
        publish(report)
        template, catalog, instance_id, native_id = prepare_fixture(options.exe, options.fixture, report)
        output_folder = template.parent / "FirstBlockRestore"
        output_folder.mkdir()
        golden_edit = snapshot(template, instance_id, native_id, "in_process", INITIAL_GAIN, "first-block-golden")
        golden, report["golden"] = render_worker(options.exe, golden_edit, catalog, output_folder, "golden")
        publish(report)
        for mode in ("in_process", "per_instance"):
            for repetition in range(options.repetitions):
                restored_gain = 0.2 + 0.4 * repetition / max(1, options.repetitions - 1)
                name = f"first-block-{mode}-{repetition + 1:02d}"
                edit = snapshot(template, instance_id, native_id, mode, restored_gain, name)
                audio, evidence = render_worker(options.exe, edit, catalog, output_folder, name)
                equality = compare(golden, audio)
                differences = [index for index, (expected, actual) in enumerate(zip(golden[1], audio[1]))
                               if expected != actual]
                row = {"mode": mode, "repetition": repetition + 1, "restoredGain": restored_gain,
                       "nativeChunkGain": report["nativeChunkGain"], "snapshot": str(edit),
                       "comparison": equality, "passed": equality["differentSamples"] == 0,
                       "firstDifferentSample": differences[0] if differences else None,
                       "lastDifferentSample": differences[-1] if differences else None, **evidence}
                report["comparisons"].append(row)
                if not row["passed"]:
                    report["failures"].append({"mode": mode, "repetition": repetition + 1, **equality})
                publish(report)
                print(mode, repetition + 1, equality, flush=True)
        report["complete"] = True
        report["passed"] = not report["failures"]
    except Exception as error:
        report["failures"].append({"error": f"{type(error).__name__}: {error}",
                                   "traceback": traceback.format_exc()})
        print(report["failures"][-1]["error"], flush=True)
    finally:
        report["finishedAt"] = utc_now()
        publish(report)
    print(REPORT, flush=True)
    return 0 if report["complete"] and report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
