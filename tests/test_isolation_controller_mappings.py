"""Import one real Tracktion controller mapping and verify hosting continuity.

No physical MIDI/audio devices or desktop automation. A saved mapping target name
also verifies the engine's runtime AP reference: a retired/disconnected AP would
serialize an Unnamed target instead of the live replacement's Gain parameter.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import time
import traceback
import xml.etree.ElementTree as ET

from test_v3 import ROOT, native_host, wait_until
from test_isolation_phase1 import scan, add_effect, parameter, mode, isolation
from test_isolation_real_plugins import read_edit


def mappings(host):
    project = Path(host.read()["projectPath"])
    root = read_edit(project.parent / "session.tracktionedit")
    node = root.find("CONTROLLERMAPPINGS")
    return [] if node is None else [dict(row.attrib) for row in node.findall("MAP")]


def run(exe: Path, fixture: Path):
    with native_host(exe, inputs=True) as host:
        description = scan(host, fixture, "AFM Crash Test")
        track, instance = add_effect(host, description)
        gain = parameter(host, instance, "Gain")
        source_project = Path(host.read()["projectPath"])
        host.edit("project.save")
        imported = host.workspace / "ImportedControllerProject"
        shutil.copytree(source_project.parent, imported, ignore=shutil.ignore_patterns(".autosave", "Exports"))
        session_file = imported / "session.tracktionedit"
        root = read_edit(session_file)
        for previous in root.findall("CONTROLLERMAPPINGS"):
            root.remove(previous)
        row = {"id": str(0x10000 + 71), "channel": "2", "pluginID": instance,
               "param": host.track(track)["name"] + " >> " + description["name"] + " >> " + gain["name"]}
        ET.SubElement(ET.SubElement(root, "CONTROLLERMAPPINGS"), "MAP", row)
        ET.ElementTree(root).write(session_file, encoding="utf-8", xml_declaration=True)
        host.edit("project.open", {"path": str(imported / source_project.name)})
        wait_until(lambda: parameter(host, instance, "Gain"), "Imported target did not load", timeout=30)
        host.edit("project.save")
        assert mappings(host) == [row], ("Imported mapping did not resolve", mappings(host), row)
        observations = []
        for desired in ("per_instance", "in_process", "per_instance", "in_process"):
            previous = isolation(host, instance)["mode"]
            mode(host, instance, desired)
            host.edit("edit.undo")
            wait_until(lambda: isolation(host, instance)["mode"] == previous, "Mode undo did not restore backend", timeout=30)
            host.edit("edit.redo")
            wait_until(lambda: isolation(host, instance)["mode"] == desired, "Mode redo did not restore backend", timeout=30)
            assert parameter(host, instance, "Gain")["id"] == gain["id"]
            host.edit("project.save")
            actual = mappings(host)
            assert actual == [row], ("Controller mapping target changed after mode recreation", desired, actual, row)
            observations.append({"mode": desired, "undoRedo": True, "mapping": actual[0]})
        host.edit("plugin.remove", {"instanceId": instance})
        host.edit("edit.undo")
        wait_until(lambda: isolation(host, instance)["mode"] == "in_process", "Delete undo did not restore mapped plugin", timeout=30)
        host.edit("project.save")
        assert mappings(host) == [row], ("Controller mapping changed after delete/undo", mappings(host))
        return {"workspace": str(host.workspace), "importedMapping": row, "observations": observations,
                "mappingTargetReferencePreserved": True, "controllerAndChannelPreserved": True,
                "deleteUndoPreserved": True, "liveMidiControllerDispatchTested": False}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--fixture", type=Path, default=ROOT / "build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3")
    args = parser.parse_args()
    report = {"schemaVersion": 1, "executable": str(args.exe.resolve()), "fixture": str(args.fixture.resolve()), "passed": False}
    started = time.monotonic()
    try:
        report["executableSha256"] = hashlib.sha256(args.exe.read_bytes()).hexdigest()
        report.update(run(args.exe, args.fixture))
        report["passed"] = True
    except Exception as error:
        report["error"] = str(error)
        report["traceback"] = traceback.format_exc()
    finally:
        report["elapsedSeconds"] = round(time.monotonic() - started, 3)
        destination = ROOT / ".runtime/isolation-controller-mappings-verification.json"
        destination.parent.mkdir(parents=True, exist_ok=True)
        temporary = destination.with_suffix(".tmp")
        temporary.write_text(json.dumps(report, indent=2), encoding="utf-8")
        temporary.replace(destination)
        print(json.dumps(report, indent=2))
    if not report["passed"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
