"""Acceptance against the shared native player engine and the real host."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import math
from pathlib import Path
import random
import statistics
import subprocess
import sys
import time
import traceback

ROOT = Path(__file__).resolve().parents[1]
STYLES = ("pop", "rock", "rnb", "lofi", "electronic", "jazz", "funk", "bossa")
KINDS = ("drummer", "bass", "keyboard")
PIECES = ("kick", "snare", "closedHat", "openHat", "toms", "crash", "percussion", "clap")
QUALITIES = {"major": (0, 4, 7), "minor": (0, 3, 7), "diminished": (0, 3, 6),
             "augmented": (0, 4, 8), "sus2": (0, 2, 7), "sus4": (0, 5, 7),
             "dominant7": (0, 4, 7, 10), "major7": (0, 4, 7, 11), "minor7": (0, 3, 7, 10)}


def write_report(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf8")


def fingerprint(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


@contextmanager
def engine_fixture(executable):
    process = subprocess.Popen([str(executable)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, text=True, encoding="utf8",
                               creationflags=subprocess.CREATE_NO_WINDOW)

    def call(**params):
        process.stdin.write(json.dumps(params) + "\n")
        process.stdin.flush()
        line = process.stdout.readline()
        assert line, (process.poll(), process.stderr.read() if process.poll() is not None else "no response")
        return json.loads(line)

    try:
        yield call
    finally:
        process.stdin.close()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.terminate()
            process.wait(timeout=10)
        process.stdout.close()
        process.stderr.close()


def progression(rng, count=8, bar_length=4):
    chords = []
    for i in range(count):
        root = rng.randrange(12)
        quality = rng.choice(tuple(QUALITIES))
        chords.append({"startBeat": i * bar_length, "endBeat": (i + 1) * bar_length,
                       "root": root, "pitchClasses": [(root + step) % 12 for step in QUALITIES[quality]]})
    return chords


def generated(call, **params):
    response = call(**params)
    assert response["ok"], response
    return response


def engine_checks(call, check):
    def determinism():
        rng = random.Random(20261113)
        durations = []
        for index in range(100):
            params = dict(kind=KINDS[index % 3], style=rng.choice(STYLES), complexity=rng.random(),
                          energy=rng.random(), fill=rng.random(), swing=rng.uniform(.5, .75),
                          humanize=rng.random(), seed=rng.randrange(2**32), chords=progression(rng),
                          texture=rng.choice(("block", "arpeggio", "syncopated")))
            a, b = generated(call, **params), generated(call, **params)
            assert a["notes"] == b["notes"], index
            c = generated(call, **{**params, "seed": (params["seed"] + 1) % 2**32})
            assert a["notes"] != c["notes"], index
            assert a["workerThread"]
            durations.extend((a["milliseconds"], b["milliseconds"], c["milliseconds"]))
        return {"parameterSets": 100, "generations": 300, "maximumMs": max(durations)}

    check("determinism", determinism)

    def drums():
        metrics = {}
        for style in STYLES:
            counts = [[] for _ in range(8)]
            maximum_grid_error = 0
            for complexity in (0, .1, .2, .3, .4, .5, .6, .7, .8, .9, 1):
                notes = generated(call, style=style, complexity=complexity, humanize=0,
                                  swing=.63, seed=928341, fill=1)["notes"]
                for bar in range(8):
                    counts[bar].append(sum(bar * 4 <= n["gridBeat"] < (bar + 1) * 4 for n in notes))
                for n in notes:
                    step = round(n["gridBeat"] * 4)
                    target = step * .25 + (.25 * (2 * .63 - 1) if step % 2 else 0)
                    maximum_grid_error = max(maximum_grid_error, abs(n["startBeat"] - target) * 960)
            assert all(row == sorted(row) for row in counts), (style, counts)
            assert maximum_grid_error <= 1, (style, maximum_grid_error)
            soft = generated(call, style=style, energy=.1, humanize=0, seed=583)["notes"]
            loud = generated(call, style=style, energy=.9, humanize=0, seed=583)["notes"]
            assert statistics.mean(n["velocity"] for n in loud) > statistics.mean(n["velocity"] for n in soft)
            backbeats = [n for n in loud if n["pitch"] in (38, 39)]
            ratio = sum(abs(n["gridBeat"] % 4 - 1) < 1e-8 or abs(n["gridBeat"] % 4 - 3) < 1e-8
                        for n in backbeats) / len(backbeats)
            assert ratio >= .95, (style, ratio)
            for piece in range(8):
                enabled = [False] * 8
                enabled[piece] = True
                isolated = generated(call, style=style, complexity=1, fill=1, energyLift=.15,
                                     pieces=enabled, humanize=0)["notes"]
                allowed = ({36}, {38}, {42}, {46}, {45, 47, 50}, {49}, {37}, {39})[piece]
                assert isolated and all(n["pitch"] in allowed for n in isolated), (style, piece)
            metrics[style] = {"countsPerBar": counts, "gridErrorTicks": maximum_grid_error,
                              "backbeatRatio": ratio,
                              "softVelocity": statistics.mean(n["velocity"] for n in soft),
                              "loudVelocity": statistics.mean(n["velocity"] for n in loud)}
        return metrics

    check("drummer", drums)

    def fills():
        occurrences = 0
        for seed in range(200):
            notes = generated(call, seed=seed, fill=.25, humanize=0)["notes"]
            filled_bars = {int(n["gridBeat"] // 4) for n in notes if n["fill"]}
            assert filled_bars <= {3, 7}
            occurrences += len(filled_bars)
        fraction = occurrences / 400
        assert .20 <= fraction <= .30, fraction
        none = generated(call, fill=0)["notes"]
        always = generated(call, fill=1)["notes"]
        assert not any(n["fill"] for n in none)
        assert {int(n["gridBeat"] // 4) for n in always if n["fill"]} == {3, 7}
        low = generated(call, energy=.4, energyLift=0)["notes"]
        chorus = generated(call, energy=.4, energyLift=.14)["notes"]
        assert statistics.mean(n["velocity"] for n in chorus) > statistics.mean(n["velocity"] for n in low)
        return {"sectionEnds": 400, "fills": occurrences, "frequency": fraction}

    check("fills_and_sections", fills)

    def bass():
        rng = random.Random(290384)
        metrics = {}
        for style in STYLES:
            chords = progression(rng)
            notes = generated(call, kind="bass", style=style, chords=chords, complexity=1,
                              low=28, high=52, humanize=0)["notes"]
            strong = [n for n in notes if abs(n["gridBeat"] - round(n["gridBeat"])) < 1e-8]
            ratio = sum(n["pitch"] % 12 in chords[min(7, int(n["gridBeat"] // 4))]["pitchClasses"]
                        for n in strong) / len(strong)
            assert ratio >= .95, (style, ratio)
            assert all(28 <= n["pitch"] <= 52 for n in notes)
            for chord in chords:
                first = next(n for n in notes if abs(n["gridBeat"] - chord["startBeat"]) < 1e-8)
                assert first["pitch"] % 12 in chord["pitchClasses"], (style, chord, first)
            drum_notes = generated(call, kind="drummer", style=style, complexity=.7, swing=.61,
                                   seed=87413, humanize=.4)["notes"]
            kicks = [n["startBeat"] for n in drum_notes if n["pitch"] == 36]
            followed = generated(call, kind="bass", style=style, followKick=True, kicks=kicks,
                                 chords=chords, humanize=.4, swing=.61)["notes"]
            follow_ratio = sum(any(abs(n["startBeat"] - at) < 1 / 960 for at in kicks)
                               for n in followed) / len(followed)
            assert follow_ratio >= .8, (style, follow_ratio)
            metrics[style] = {"strongChordRatio": ratio, "kickOnsetRatio": follow_ratio}
        return metrics

    check("bass", bass)

    def keyboard():
        rng = random.Random(503981)
        metrics = {}
        for style in STYLES:
            chords = progression(rng, count=32)
            for texture in ("block", "arpeggio", "syncopated"):
                notes = generated(call, kind="keyboard", style=style, chords=chords, bars=32,
                                  texture=texture, low=48, high=84, humanize=0)["notes"]
                assert all(48 <= n["pitch"] <= 84 for n in notes)
                assert all(n["pitch"] % 12 in chords[int(n["gridBeat"] // 4)]["pitchClasses"] for n in notes)
                if texture == "block":
                    voices = [sorted(n["pitch"] for n in notes if abs(n["gridBeat"] - chord["startBeat"]) < 1e-8)
                              for chord in chords]
                    movements = [statistics.mean(abs(a - b) for a, b in zip(before, after))
                                 for before, after in zip(voices, voices[1:])]
                    assert all(len(v) == 3 for v in voices)
                    assert statistics.mean(movements) <= 3, (style, movements)
                    metrics[style] = {"meanVoiceMovementSemitones": statistics.mean(movements),
                                      "maximumTransitionMean": max(movements)}
        return metrics

    check("keyboard", keyboard)

    def groove():
        offsets = [0, .085, -.025, .07, .02, .095, -.02, .06] * 2
        rng = random.Random(82376)
        metrics = {}
        for kind in ("drummer", "bass"):
            notes = generated(call, kind=kind, complexity=1, humanize=.2, groove=offsets)["notes"]
            errors, baseline = [], []
            for n in notes:
                index = round(n["gridBeat"] * 4)
                target = n["gridBeat"] + offsets[index % len(offsets)]
                target = max(math.floor(n["gridBeat"] / 4) * 4, min(math.floor(n["gridBeat"] / 4) * 4 + 4 - 1/960, target))
                errors.append(abs(n["startBeat"] - target))
                baseline.append(abs(n["gridBeat"] + rng.uniform(-.125, .125) - target))
            error, random_error = statistics.mean(errors), statistics.mean(baseline)
            assert error < .5 * random_error, (kind, error, random_error)
            metrics[kind] = {"meanDeviationBeats": error, "randomBaselineBeats": random_error,
                             "ratio": error / random_error}
        return metrics

    check("groove_follow", groove)

    def boundaries():
        cases = 0
        for length in (1.5, 3, 3.5, 4, 5, 7):
            for kind in KINDS:
                params = dict(kind=kind, barLength=length, humanize=1, complexity=1,
                              chords=progression(random.Random(4421), bar_length=length))
                notes = generated(call, **params)["notes"]
                assert all(n["startBeat"] >= 0 and n["lengthBeats"] > 0
                           and n["startBeat"] + n["lengthBeats"] <= 8 * length + 1e-8 for n in notes)
                cases += 1
        for params in ({"complexity": -1}, {"energy": 1.01}, {"fill": -1}, {"swing": .49},
                       {"humanize": 2}, {"style": "missing"}, {"low": 70, "high": 50},
                       {"kind": "keyboard", "low": 60, "high": 72}):
            assert not call(**params)["ok"], params
        assert generated(call, pieces=[False] * 8)["notes"] == []
        return {"meterCases": cases, "invalidCases": 8, "silentPieces": True}

    check("boundaries_and_validation", boundaries)

    def performance():
        metrics = {}
        for kind in KINDS:
            times = [generated(call, kind=kind, complexity=1, humanize=1, iterations=40)["milliseconds"]
                     for _ in range(5)]
            assert max(times) <= 50, (kind, times)
            metrics[kind] = {"medianMs": statistics.median(times), "maximumMs": max(times),
                             "bars": 8, "iterationsPerSample": 40, "workerThread": True}
        return metrics

    check("performance", performance)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--stage", choices=("A", "B", "C"), default="A")
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--engine-exe", type=Path, default=ROOT / "build/AFMAiPlayersTest_artefacts/Release/AFMAiPlayersTest.exe")
    parser.add_argument("--report", type=Path, default=ROOT / ".runtime/ai-players.json")
    args = parser.parse_args()
    report = json.loads(args.report.read_text(encoding="utf8")) if args.report.exists() else {}
    phase = {"started": time.time(), "cases": {}, "engineSha256": fingerprint(args.engine_exe),
             "model": {"neuralNetwork": False, "license": "project rule-based implementation"}}
    report["stage" + args.stage] = phase

    def check(name, test):
        started = time.perf_counter()
        try:
            details = test()
            phase["cases"][name] = {"passed": True, "seconds": time.perf_counter() - started, "metrics": details}
            print(f"PASS {name}", flush=True)
        except Exception as error:
            phase["cases"][name] = {"passed": False, "seconds": time.perf_counter() - started,
                                     "error": repr(error), "traceback": traceback.format_exc()}
            raise
        finally:
            write_report(args.report, report)

    try:
        with engine_fixture(args.engine_exe) as call:
            engine_checks(call, check)
        if args.stage in ("B", "C"):
            host_checks(args, check)
        if args.stage == "C":
            demo_checks(args, check)
        phase["passed"] = True
    except Exception:
        phase["passed"] = False
        traceback.print_exc()
    finally:
        phase["finished"] = time.time()
        phase["passedCases"] = sum(case["passed"] for case in phase["cases"].values())
        phase["failedCases"] = sum(not case["passed"] for case in phase["cases"].values())
        write_report(args.report, report)
    return 0 if phase["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
