"""Inspect installed VST3 factories through the standalone native ABI probe."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
PROBE = ROOT / "build/AFMAraFactoryProbe.exe"
REFERENCE = ROOT / "build/AFMAraTest_artefacts/Release/VST3/AFM ARA Test.vst3"


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            result.update(chunk)
    return result.hexdigest()


def binary_path(plugin):
    if plugin.is_file():
        return plugin
    candidates = sorted((plugin / "Contents/x86_64-win").glob("*.vst3"))
    if len(candidates) != 1:
        raise ValueError(f"Expected one x64 Windows VST3 binary in {plugin}")
    return candidates[0]


def module_info(plugin):
    paths = [plugin / "Contents/Resources/moduleinfo.json"] if plugin.is_dir() else [
        plugin.with_suffix(".moduleinfo.json"), plugin.parent / "moduleinfo.json"]
    records = []
    for path in paths:
        record = {"path": str(path), "exists": path.is_file()}
        if path.is_file():
            raw = path.read_text(encoding="utf-8-sig")
            record.update(sha256=digest(path), araLines=[line for line in raw.splitlines() if "ara" in line.lower()])
            try:
                record["content"] = json.loads(raw)
            except ValueError as error:
                record["parseError"] = str(error)
        records.append(record)
    return records


def ara_factories(value):
    factories = []
    if isinstance(value, dict):
        if "supportsARA2" in value:
            factories.append(value)
        for child in value.values():
            factories.extend(ara_factories(child))
    elif isinstance(value, list):
        for child in value:
            factories.extend(ara_factories(child))
    return factories


def inspect(plugin, directory, index, components):
    binary = binary_path(plugin)
    output = directory / f"factory-{index}.json"
    command = [str(PROBE), str(binary), str(output)]
    if components:
        command.append("--components")
    process = subprocess.Popen(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                               creationflags=subprocess.CREATE_NO_WINDOW)
    timed_out = False
    try:
        stdout, stderr = process.communicate(timeout=45)
    except subprocess.TimeoutExpired:
        timed_out = True
        process.kill()
        stdout, stderr = process.communicate()
    native = json.loads(output.read_text(encoding="utf-8")) if output.is_file() else {}
    classes = native.get("classes", [])
    factories = ara_factories(native)
    return {"pluginPath": str(plugin), "binaryPath": str(binary), "binaryBytes": binary.stat().st_size,
            "binarySha256": digest(binary), "probePid": process.pid, "exitCode": process.returncode,
            "timedOut": timed_out, "stdout": stdout.decode("utf-8", errors="replace"),
            "stderr": stderr.decode("utf-8", errors="replace"), "moduleInfo": module_info(plugin),
            "native": native, "araMainFactoryClassCount": sum(row["isARAMainFactoryClass"] for row in classes),
            "reportedAraFactories": factories, "supportsARA2": any(row["supportsARA2"] for row in factories),
            "probeComplete": process.returncode == 0 and native.get("stage") == "complete"}


def installed_candidates():
    antares = Path("C:/Program Files/Common Files/VST3/Antares")
    candidates = [antares / name for name in ["Auto-Tune.vst3", "Auto-Tune Artist.vst3",
                                             "Auto-Tune Access.vst3", "Auto-Tune EFX.vst3"]]
    vst3 = Path("C:/Program Files/Common Files/VST3")
    candidates.extend(path for path in vst3.glob("**/*Melodyne*.vst3")
                      if not any(parent.suffix.lower() == '.vst3' for parent in path.parents))
    return sorted({path.resolve() for path in candidates if path.exists()})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--plugin", type=Path, action="append")
    parser.add_argument("--components", action="store_true")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/ara-factory-verification.json")
    args = parser.parse_args()
    directory = Path(tempfile.mkdtemp(prefix="ara-factory-", dir=ROOT / ".runtime")).resolve()
    report = {"timestampUtc": datetime.now(timezone.utc).isoformat(), "method": "Win32 GetPluginFactory with SDK interfaces, no JUCE detection",
              "probeSha256": digest(PROBE), "componentsRequested": args.components,
              "componentInitialization": False, "audioProcessing": False, "editorOpened": False,
              "authorizationState": "unverified", "plugins": [], "passed": False}
    try:
        for index, path in enumerate([REFERENCE] + (args.plugin or installed_candidates())):
            measured = inspect(path.resolve(), directory, index, args.components)
            report["plugins"].append(measured)
            args.report.write_text(json.dumps(report, indent=2), encoding="utf-8")
        reference = report["plugins"][0]
        report["positiveControlPassed"] = reference["probeComplete"] and reference["araMainFactoryClassCount"] > 0 and reference["supportsARA2"]
        if args.components:
            reference_interfaces = [entry for row in reference["native"]["classes"]
                                    for entry in (row.get("componentInstance") or {}).get("interfaces", [])]
            report["positiveControlPassed"] = report["positiveControlPassed"] and any(
                row["interface"] == "IPlugInEntryPoint2" and row["supported"] for row in reference_interfaces)
        report["passed"] = report["positiveControlPassed"] and all(row["probeComplete"] for row in report["plugins"])
    finally:
        assert directory.is_relative_to((ROOT / ".runtime").resolve())
        shutil.rmtree(directory)
        report["cleanup"] = {"ownedDirectory": str(directory), "removed": not directory.exists()}
        args.report.write_text(json.dumps(report, indent=2), encoding="utf-8")
    for row in report["plugins"]:
        print(row["pluginPath"], "ARA classes", row["araMainFactoryClassCount"], "ARA2", row["supportsARA2"], "complete", row["probeComplete"])
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
