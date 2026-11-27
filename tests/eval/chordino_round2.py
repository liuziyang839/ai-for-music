"""Evaluate the native Chordino port, confidence, latency and default-selection gates."""
from __future__ import annotations

import argparse
from functools import lru_cache
import hashlib
import json
from pathlib import Path

from chord_beat import ROOT, aggregate, align_chords, guitarset, label, reference_chordino, worker
import mir_eval
import soundfile as sf
from realtime_lock import RealtimeLock


def timeline(segments, duration):
    """Pad gaps with N and clamp both references to the decoded audio."""
    previous = 0.
    for left, right, value in sorted(segments, key=lambda row: row[0]):
        left, right = max(previous, left), min(duration, right)
        if right <= left:
            continue
        if left > previous:
            yield previous, left, "N"
        yield left, right, value
        previous = right
    if previous < duration:
        yield previous, duration, "N"


def overlaps(left, right):
    reference = iter(left)
    estimate = iter(right)
    a, b = next(reference, None), next(estimate, None)
    while a is not None and b is not None:
        end = min(a[1], b[1])
        seconds = end - max(a[0], b[0])
        if seconds > 0:
            yield seconds, a[2], b[2]
        if a[1] <= end:
            a = next(reference, None)
        if b[1] <= end:
            b = next(estimate, None)


@lru_cache(maxsize=None)
def canonical(chord):
    root, bitmap, bass = mir_eval.chord.encode(chord, reduce_extended_chords=True)
    return root, tuple(bitmap), bass


def parity(reference, estimate, duration):
    paired = overlaps(timeline(reference, duration), timeline(estimate, duration))
    return sum(seconds for seconds, a, b in paired if canonical(a) == canonical(b))


def confidence_groups(reference, chords, duration):
    segments = [(row["start"], row["end"], (label(row), row["confidence"])) for row in chords]
    paired = list(overlaps(timeline(reference, duration), segments))
    bucket = {name: {"segments": 0, "duration": 0., "comparableSeconds": 0., "correctSeconds": 0.}
              for name in ("high", "low")}
    for _, _, (_, confidence) in segments:
        bucket["high" if confidence >= .5 else "low"]["segments"] += 1
    if not paired:
        return bucket
    scores = mir_eval.chord.majmin([a for _, a, _ in paired], [value[0] for _, _, value in paired])
    for (seconds, _, (_, confidence)), match in zip(paired, scores):
        group = bucket["high" if confidence >= .5 else "low"]
        group["duration"] += seconds
        if match >= 0:
            group["comparableSeconds"] += seconds
            group["correctSeconds"] += seconds * float(match)
    return bucket


def cnn_reference():
    import soxr
    from madmom.audio.signal import Signal
    from madmom.features.chords import CNNChordFeatureProcessor, CRFChordRecognitionProcessor

    features, decoder = CNNChordFeatureProcessor(), CRFChordRecognitionProcessor()

    def predict(path):
        audio, rate = sf.read(path, dtype="float32")
        if audio.ndim == 2:
            audio = audio.mean(axis=1)
        if rate != 44100:
            audio = soxr.resample(audio, rate, 44100)
        rows = decoder(features(Signal(audio, sample_rate=44100)))
        return [(float(a), float(b), chord) for a, b, chord in rows]

    return predict


def summarize(rows, digest):
    tables = aggregate(rows)
    real = tables.get("GuitarSet", {})
    synthetic = [scores for name, scores in tables.items() if name.startswith("POP909")]
    groups = {}
    for name in ("high", "low"):
        totals = {key: sum(row["confidence"][name][key] for row in rows if row["dataset"] == "GuitarSet")
                  for key in ("segments", "duration", "comparableSeconds", "correctSeconds")}
        denominator = totals["comparableSeconds"]
        groups[name] = {**totals, "majmin": totals["correctSeconds"] / denominator if denominator else None}
    agreement = sum(row["matchingSeconds"] for row in rows) / sum(row["duration"] for row in rows)
    comparison = {name: sum(r["matchingSeconds"] for r in rows if r["dataset"] == name)
                  / sum(r["duration"] for r in rows if r["dataset"] == name) for name in tables}
    runtime = next((r["metrics"]["Native Chordino"]["seconds"] for r in rows if r["id"] == "pop909-001-original"), None)
    counts = {name: sum(r["dataset"] == name for r in rows) for name in tables}
    complete = counts == {"GuitarSet": 60, "POP909 controlled renders": 3, "POP909 original MIDI render": 1}
    gate = dict(exactAgreement=agreement >= .98,
                guitarset=bool(real) and real["Native Chordino"]["majmin"] > real["Spectral chroma"]["majmin"],
                pop909Retention=len(synthetic) == 2 and all(
                    s["Native Chordino"]["majmin"] >= s["Spectral chroma"]["majmin"] - .03 for s in synthetic),
                runtime=runtime is not None and runtime <= 30.,
                confidenceOrdering=all(groups[g]["majmin"] is not None for g in groups)
                    and groups["high"]["majmin"] > groups["low"]["majmin"])
    return dict(executableSha256=digest, counts=counts, aggregate=tables, exactAgreement=agreement,
                agreementByDataset=comparison, confidence=groups, secondsFor180=runtime, gates=gate,
                complete=complete, promote=complete and all(gate.values()), rows=rows)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--directory", type=Path, default=ROOT / ".runtime/chord-beat-eval")
    parser.add_argument("--exe", type=Path, default=ROOT / "app/AIForMusic.exe")
    parser.add_argument("--report", type=Path)
    parser.add_argument("--limit", type=int)
    parser.add_argument("--cnn", action="store_true")
    parser.add_argument("--resume", action="store_true", help="Continue an interrupted report with the same executable and models")
    args = parser.parse_args()
    directory, exe = args.directory.resolve(), args.exe.resolve()
    output = directory / "round2"
    output.mkdir(exist_ok=True)
    report = args.report or output / "ab.json"
    items = list(guitarset(directory))
    render_index = directory / "pop909-fixtures.json"
    for row in json.loads(render_index.read_text(encoding="utf8")):
        items.append({**row, "path": directory / row["path"]})
    sonic = directory / "sonic/sonic-annotator-win64/sonic-annotator.exe"
    digest = hashlib.sha256(exe.read_bytes()).hexdigest()
    rows = []
    if args.resume:
        checkpoint = json.loads(report.read_text(encoding="utf8"))
        rows = checkpoint["rows"]
        if (checkpoint["executableSha256"] != digest
                or [row["id"] for row in rows] != [item["id"] for item in items[:len(rows)]]
                or any(("madmom CNN + CRF" in row["metrics"]) != args.cnn for row in rows)):
            parser.error("Cannot resume a report from a different executable, corpus order, or model set")
    with RealtimeLock(lane="chord-beat"):
        cnn = cnn_reference() if args.cnn else None
        for item in items[len(rows):args.limit]:
            path, id_ = item["path"], item["id"]
            duration = sf.info(path).duration
            beat = "beat-this-small0" if id_ == "pop909-001-original" else "smart-tempo"
            spectral = worker(exe, path, output / f"{id_}.spectral.json", beat_model=beat,
                              chord_model="spectral-chroma", meter=item["meter"])
            native = worker(exe, path, output / f"{id_}.chordino.json", beat_model=beat,
                            chord_model="chordino", meter=item["meter"])
            chordino = reference_chordino(sonic, directory / "vamp", path, duration)
            estimated = [(row["start"], row["end"], label(row)) for row in native["chords"]]
            matching = parity(chordino, estimated, duration)
            confidence = confidence_groups(item["chords"], native["chords"], duration)
            metrics = {"Reference Chordino": align_chords(item["chords"], chordino, duration),
                       "Native Chordino": align_chords(item["chords"], estimated, duration),
                       "Spectral chroma": align_chords(item["chords"],
                           [(row["start"], row["end"], label(row)) for row in spectral["chords"]], duration)}
            metrics["Native Chordino"]["seconds"] = native["elapsedSeconds"]
            metrics["Spectral chroma"]["seconds"] = spectral["elapsedSeconds"]
            if cnn:
                metrics["madmom CNN + CRF"] = align_chords(item["chords"], cnn(path), duration)
            rows.append(dict(dataset=item["dataset"], id=id_, duration=duration, matchingSeconds=matching,
                             confidence=confidence, metrics=metrics))
            report.write_text(json.dumps(summarize(rows, digest), indent=2), encoding="utf8")
            print(f"{id_}: {matching/duration:.4%} label agreement, "
                  f"majmin {metrics['Native Chordino']['majmin']:.4f}, {native['elapsedSeconds']:.3f}s", flush=True)


if __name__ == "__main__":
    main()
