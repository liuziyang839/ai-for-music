"""Check Beat This! replacement variants against the existing Smart Tempo acceptance grid."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from chord_beat import worker
from realtime_lock import RealtimeLock
from test_smart_tempo import KINDS, performance, write_audio
from test_v3 import ROOT


def filled_grid(beats):
    periods = np.diff(beats)
    result = []
    for i, period in enumerate(periods):
        context = sorted(periods[max(0, i-4):i+5])
        ratio = period / context[len(context)//2]
        count = round(ratio)
        result.append(beats[i])
        if 2 <= count <= 4 and abs(ratio-count) <= .19:
            result.extend(beats[i] + period * j / count for j in range(1, count))
    return np.array([*result, *beats[-1:]])


def policy_score(reference, estimate, downs):
    count = len(reference["times"])
    row = {"expectedCount": count, "detectedCount": len(estimate), "passed": False}
    if len(estimate) != count:
        return row
    error = abs(np.asarray(reference["times"]) - estimate) * 1000
    phase = [0, 0, 0, 0]
    for t in downs:
        phase[np.argmin(abs(estimate-t)) % 4] += 1
    correct_phase = bool(max(phase) and np.argmax(phase) == reference["downbeat"])
    row.update(medianMs=float(np.median(error)), p95Ms=float(np.percentile(error, 95)), downbeatCorrect=correct_phase)
    row["passed"] = row["medianMs"] <= 10 and row["p95Ms"] <= 25 and correct_phase
    return row


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=ROOT/"app/AIForMusic.exe")
    parser.add_argument("--directory", type=Path, default=ROOT/".runtime/chord-beat-eval/smart-tempo-candidate")
    args = parser.parse_args()
    directory = args.directory.resolve()
    directory.mkdir(parents=True, exist_ok=True)
    cases = []
    with RealtimeLock(lane="chord-beat"):
        for kind in KINDS:
            for phase in (0, 2):
                name = f"{kind}-piano-{phase}"
                fixture = performance(kind, "piano", {}, phase=phase)
                audio = directory / f"{name}.wav"
                write_audio(audio, fixture["audio"])
                incumbent = worker(args.exe.resolve(), audio, directory/f"{name}.smart-tempo.json", method="tempo.detect_curve")
                model = worker(args.exe.resolve(), audio, directory/f"{name}.beat-this.json", beat_model="beat-this-small0")
                exact = np.array([row["seconds"] for row in incumbent["beats"]])
                raw = np.array([row["t"] for row in model["beats"]])
                filled = filled_grid(raw)
                closest = np.array([exact[np.argmin(abs(exact-t))] for t in filled])
                snapped = np.where(abs(filled - closest) <= .060, closest, filled)
                row = dict(case=name,
                           incumbent=policy_score(fixture, exact, [p["seconds"] for p in incumbent["beats"] if p["downbeat"]]),
                           raw=policy_score(fixture, raw, model["downbeats"]),
                           interpolated=policy_score(fixture, filled, model["downbeats"]),
                           onsetSnapped=policy_score(fixture, snapped, model["downbeats"]))
                cases.append(row)
                print(name, {key: stats["passed"] for key, stats in row.items() if key != "case"}, flush=True)
    (directory/"qualification.json").write_text(json.dumps(cases, indent=2), encoding="utf8")


if __name__ == "__main__":
    main()
