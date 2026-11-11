"""Build an instrumented pre-gesture Session while restoring current artifacts.

Run after all native tests have exited. Uses the original request/refresh code
against the current pinned engine, so DSP and compiler configuration stay equal.
All temporary files and resulting executable remain inside this checkout.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--revision", default="15cedd2")
    args = parser.parse_args()
    source = ROOT / "src/Session.cpp"
    paths = [source, ROOT / "app/AIForMusic.exe",
             ROOT / "build/AIForMusic_artefacts/Release/AIForMusic.exe",
             ROOT / "build/CMakeFiles/AIForMusic.dir/src/Session.cpp.obj"]
    for path in paths:
        with path.open("r+b"):
            pass
    saved = [(path, path.read_bytes(), path.stat()) for path in paths]
    original = subprocess.check_output(["git", "show", f"{args.revision}:src/Session.cpp"], cwd=ROOT).decode("utf-8")
    original = original.replace("void beginParameterEdit(te::Edit& edit, std::function<void()> afterRefresh)",
                                "void beginParameterEdit(te::Edit& edit, std::function<void()> afterRefresh, te::Plugin*)")
    original = original.replace("void endParameterEdit(te::Edit& edit, std::function<void()> afterRefresh)",
                                "void endParameterEdit(te::Edit& edit, std::function<void()> afterRefresh, te::Plugin*)")
    original = original.replace("var Session::request(const var& envelope, Source source) {",
                                "var Session::request(const var& envelope, Source source) {\n    const auto requestStarted = Time::getMillisecondCounterHiRes();")
    marker = "        responses.emplace_back(id, std::make_pair(fingerprint, response));"
    assert marker in original
    original = original.replace(marker,
        '        response.getDynamicObject()->setProperty("elapsedMicros", (Time::getMillisecondCounterHiRes() - requestStarted) * 1000.0);\n' + marker)
    original += '\nnamespace afm { var Session::executeLiveParameter(const var&) { throw std::runtime_error("Baseline has no live gestures"); } }\n'
    output = ROOT / ".runtime/fader-instrumented-baseline.exe"
    try:
        source.write_text(original, encoding="utf-8", newline="\n")
        subprocess.run(["powershell", "-ExecutionPolicy", "Bypass", "-File", "scripts/build.ps1", "-SkipUI"],
                       cwd=ROOT, check=True)
        output.write_bytes((ROOT / "app/AIForMusic.exe").read_bytes())
    finally:
        for path, data, stat in saved:
            path.write_bytes(data)
            os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    assert all(path.read_bytes() == data for path, data, _ in saved), "Current build restoration failed"
    metadata = {"sourceRevision": args.revision, "sha256": hashlib.sha256(output.read_bytes()).hexdigest(),
                "currentExecutableSha256": hashlib.sha256(paths[1].read_bytes()).hexdigest(),
                "instrumentation": "Original Session request and global ParameterRefreshAction; current pinned engine and other sources; whole native request timing"}
    output.with_suffix(".json").write_text(json.dumps(metadata, indent=2), encoding="utf-8")
    print(json.dumps(metadata))


if __name__ == "__main__":
    main()
