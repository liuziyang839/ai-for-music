"""No-device, paired beat and chord evaluation with per-excerpt JSON evidence."""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time
import zipfile

os.environ["OPENBLAS_NUM_THREADS"] = "1"
os.environ["OMP_NUM_THREADS"] = "1"
os.environ["AFM_DISABLE_HARDWARE_MIDI"] = "1"
import mir_eval
import numpy as np
import soundfile as sf

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from realtime_lock import RealtimeLock

ROOT = Path(__file__).resolve().parents[2]
PITCHES = ("C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B")
QUALITY = dict(major="maj", minor="min", diminished="dim", augmented="aug", sus2="sus2", sus4="sus4",
               power="5", sixth="maj6", minor6="min6", dominant7="7", major7="maj7", minor7="min7",
               half_diminished7="hdim7", diminished7="dim7", minor_major7="minmaj7", add9="maj(9)",
               dominant9="9", major9="maj9", minor9="min9")
INTERVAL = ("1", "b2", "2", "b3", "3", "4", "b5", "5", "b6", "6", "b7", "7")


def label(chord):
    quality = QUALITY[chord["quality"]]
    bass = chord.get("bass")
    root = chord["root"]
    return f"{PITCHES[root]}:{quality}" + (f"/{INTERVAL[(bass-root)%12]}" if bass is not None else "")


def align_chords(reference, estimate, duration):
    def adjusted(rows):
        return mir_eval.util.adjust_intervals(np.asarray([row[:2] for row in rows]).reshape(-1, 2),
                                              [row[2] for row in rows], 0, duration,
                                              start_label="N", end_label="N")
    def fill_gaps(intervals, labels):
        complete, names = [], []
        end = 0.
        for (left, right), name in zip(intervals, labels):
            if left > end + 1e-7:
                complete.append([end, left])
                names.append("N")
            left = max(end, left)
            if right > left:
                complete.append([left, right])
                names.append(name)
                end = right
        return np.array(complete), names
    ri, rl = fill_gaps(*adjusted(reference))
    ei, el = fill_gaps(*adjusted(estimate))
    intervals, r, e = mir_eval.util.merge_labeled_intervals(ri, rl, ei, el)
    weights = mir_eval.util.intervals_to_durations(intervals)
    result = {}
    for measure in ("root", "majmin", "mirex", "sevenths", "tetrads"):
        scores = getattr(mir_eval.chord, measure)(r, e)
        result[measure] = float(mir_eval.chord.weighted_accuracy(scores, weights))
        result[measure + "Seconds"] = float(weights[scores >= 0].sum())
    result["segmentation"] = float(mir_eval.chord.seg(ri, ei))
    return result


def beat_metrics(reference, estimate, down_reference, down_estimate):
    reference, estimate, down_reference, down_estimate = list(map(np.asarray,
        (reference, estimate, down_reference, down_estimate)))
    f = lambda r, e: float(mir_eval.beat.f_measure(r, e, f_measure_threshold=.070))
    cmlt, _, amlt, _ = mir_eval.beat.continuity(reference, estimate)
    return dict(beatF=f(reference, estimate), downbeatF=f(down_reference, down_estimate),
                CMLt=float(cmlt), AMLt=float(amlt))


def guitarset(directory):
    target = directory / "guitarset"
    target.mkdir(exist_ok=True)
    with zipfile.ZipFile(directory / "annotation.zip") as annotations, zipfile.ZipFile(directory / "audio_mono-mic.zip") as audio:
        groups = {}
        for name in sorted(annotations.namelist()):
            guitarist, excerpt, part = Path(name).stem.split("_")
            # Upstream issue #5 reports a recording-wide timing offset in these two takes.
            if Path(name).stem in {"04_BN3-154-E_comp", "04_Jazz1-200-B_comp"}:
                continue
            groups.setdefault((guitarist, excerpt.rstrip("0123456789").split("-")[0][:2], part), []).append(name)
        # One excerpt for every player, style and role with a stable pre-scoring sample.
        for group in sorted(groups):
            name = min(groups[group], key=lambda name: hashlib.sha256(name.encode()).hexdigest())
            stem = Path(name).stem
            datum = json.loads(annotations.read(name))
            items = datum["annotations"]
            positions = next(a["data"] for a in items if a["namespace"] == "beat_position")
            transitions = [a for a in items if a["namespace"] == "chord"]
            chords = transitions[-1]["data"]
            path = target / f"{stem}_mic.wav"
            if not path.exists():
                path.write_bytes(audio.read(path.name))
            yield dict(dataset="GuitarSet", id=stem, path=path, meter=positions[0]["value"]["num_beats"],
                       beats=[x["time"] for x in positions],
                       downbeats=[x["time"] for x in positions if x["value"]["position"] == 1],
                       chords=[(x["time"], x["time"] + x["duration"], x["value"]) for x in chords])


class References:
    def __init__(self, directory):
        import torch
        import yaml
        from beat_this.inference import Audio2Beats
        from madmom.audio.chroma import DeepChromaProcessor
        from madmom.features.chords import DeepChromaChordRecognitionProcessor
        from madmom.features.downbeats import DBNDownBeatTrackingProcessor, RNNDownBeatProcessor

        torch.set_num_threads(2)
        self.beat_this = Audio2Beats(str(directory / "small0.ckpt"))
        self.rnn = RNNDownBeatProcessor()
        self.dbn = DBNDownBeatTrackingProcessor(beats_per_bar=[3, 4], fps=100)
        self.chroma = DeepChromaProcessor()
        self.crf = DeepChromaChordRecognitionProcessor()
        self.sonic = directory / "sonic/sonic-annotator-win64/sonic-annotator.exe"
        self.vamp = directory / "vamp"
        btc = directory / "btc"
        sys.path.insert(0, str(btc))
        from btc_model import BTC_model
        from utils.mir_eval_modules import idx2voca_chord
        cfg = yaml.safe_load((btc / "run_config.yaml").read_text(encoding="utf8"))["model"]
        cfg["num_chords"] = 170
        # BTC's timing table uses the deprecated NumPy alias with builtin-float semantics.
        if hasattr(np, "float"):
            self.btc = BTC_model(cfg).eval()
        else:
            np.float = float
            try:
                self.btc = BTC_model(cfg).eval()
            finally:
                del np.float
        weights = torch.load(btc / "test/btc_model_large_voca.pt", weights_only=False, map_location="cpu")
        self.btc.load_state_dict(weights["model"])
        self.btc_labels = idx2voca_chord()
        self.btc_mean, self.btc_std = weights["mean"], weights["std"]

    def chordino(self, path, duration):
        return reference_chordino(self.sonic, self.vamp, path, duration)

    def btc_chords(self, audio, rate):
        import librosa
        import soxr
        import torch

        if rate != 22050:
            audio = soxr.resample(audio, rate, 22050)
        # Match the checkpoint's 10 s, 108-frame evaluation windows.
        blocks = []
        for first in range(0, len(audio), 220500):
            piece = audio[first:first + 220500]
            cqt = librosa.cqt(piece, sr=22050, n_bins=144, bins_per_octave=24, hop_length=2048)
            features = (np.log(np.abs(cqt.T) + 1e-6) - self.btc_mean) / self.btc_std
            count = min(108, len(features))
            batch = np.zeros((1, 108, 144), np.float32)
            batch[0, :count] = features[:count]
            with torch.inference_mode():
                hidden, _ = self.btc.self_attn_layers(torch.from_numpy(batch))
                output, _ = self.btc.output_layer(hidden)
            blocks.extend(self.btc_labels[int(x)] for x in output.reshape(-1)[:count])
        segments = []
        start = 0
        for i in range(1, len(blocks) + 1):
            if i == len(blocks) or blocks[i] != blocks[start]:
                segments.append((start * 10 / 108, i * 10 / 108, blocks[start]))
                start = i
        return segments

    def predict(self, path):
        y, sr = sf.read(path, dtype="float32")
        duration = len(y) / sr
        if y.ndim == 2:
            y = y.mean(axis=1)
        # Convert to mono 44.1 kHz in memory instead of requiring a system ffmpeg.
        import soxr
        from madmom.audio.signal import Signal
        mm = Signal(soxr.resample(y, sr, 44100) if sr != 44100 else y, sample_rate=44100)
        predictions = {}
        start = time.perf_counter()
        beats, downs = self.beat_this(y, sr)
        predictions["Beat This! small0 (Python)"] = dict(beats=beats.tolist(), downbeats=downs.tolist(),
                                                        seconds=time.perf_counter() - start)
        start = time.perf_counter()
        beats = self.dbn(self.rnn(mm))
        predictions["madmom RNN+DBN"] = dict(beats=beats[:, 0].tolist(), downbeats=beats[beats[:, 1] == 1, 0].tolist(),
                                            seconds=time.perf_counter() - start)
        for name, run in [("Chordino", lambda: self.chordino(path, duration)),
                          ("madmom DeepChroma+CRF", lambda: [(float(a), float(b), c) for a, b, c in self.crf(self.chroma(mm))]),
                          ("BTC large vocabulary", lambda: self.btc_chords(y, sr))]:
            start = time.perf_counter()
            predictions[name] = dict(chords=run(), seconds=time.perf_counter() - start)
        return predictions


def reference_chordino(sonic, vamp, path, duration):
    result = subprocess.run([str(sonic), "-d", "vamp:nnls-chroma:chordino:simplechord",
                             "-w", "csv", "--csv-stdout", "--csv-omit-filename", str(path)],
                            env=dict(os.environ, VAMP_PATH=str(vamp)), text=True,
                            capture_output=True, check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    points = [(max(0., float(row[0])), chordino_label(row[-1])) for row in csv.reader(result.stdout.splitlines()) if row]
    if not points:
        return []
    return [(left, right, chord) for (left, chord), right in zip(points, [t for t, _ in points[1:]] + [duration])
            if left < right]


def chordino_label(raw):
    if raw == "N":
        return raw
    if ":" in raw:
        return raw
    root = raw[:2] if len(raw) >= 2 and raw[1] in ("b", "#") else raw[:1]
    quality = raw[len(root):].split("/", 1)[0]
    quality = {"": "maj", "m": "min", "m7": "min7", "M7": "maj7", "maj": "maj",
               "min": "min", "6": "maj6", "m6": "min6", "m7b5": "hdim7", "dim": "dim",
               "dim7": "dim7", "aug": "aug", "sus": "sus4", "+": "aug"}.get(quality, quality)
    slash = raw.split("/", 1)
    bass = ""
    if len(slash) == 2:
        offset = mir_eval.chord.pitch_class_to_semitone(slash[1]) - mir_eval.chord.pitch_class_to_semitone(root)
        bass = "/" + INTERVAL[offset % 12]
    return root + ":" + quality + bass


def worker(exe, path, destination, *, method="analysis.song", beat_model="smart-tempo",
           chord_model="spectral-chroma", meter=4):
    config = destination.with_suffix(".config.json")
    destination.unlink(missing_ok=True)
    config.write_text(json.dumps(dict(method=method, path=str(path.resolve()), beatModel=beat_model, chordModel=chord_model,
        progressFile=str(destination.with_suffix(".progress.json")), cancelFile=str(destination.with_suffix(".cancel")),
        beatsPerBar=meter, beatUnit=1, numerator=meter, denominator=4)), encoding="utf8")
    try:
        subprocess.run([str(exe), "--analysis-worker", str(config), str(destination)], check=True,
                       creationflags=subprocess.CREATE_NO_WINDOW, timeout=180)
        result = json.loads(destination.read_text(encoding="utf-8-sig"))
        if not result["ok"]:
            raise RuntimeError(result)
        return result
    finally:
        config.unlink(missing_ok=True)
        destination.with_suffix(".progress.json").unlink(missing_ok=True)


def score(reference, predictions, duration):
    result = {}
    for name, prediction in predictions.items():
        metrics = dict(seconds=prediction["seconds"])
        if "beats" in prediction:
            metrics.update(beat_metrics(reference["beats"], prediction["beats"], reference["downbeats"], prediction["downbeats"]))
        if "chords" in prediction:
            metrics.update(align_chords(reference["chords"], prediction["chords"], duration))
        result[name] = metrics
    return result


def aggregate(rows):
    table = {}
    for dataset in sorted({r["dataset"] for r in rows}):
        for row in (r for r in rows if r["dataset"] == dataset):
            for name, metrics in row["metrics"].items():
                model = table.setdefault(dataset, {}).setdefault(name, {})
                for metric, value in metrics.items():
                    if metric.endswith("Seconds"):
                        continue
                    weight = metrics.get(metric + "Seconds", 1.)
                    entry = model.setdefault(metric, [0., 0.])
                    entry[0] += value * weight
                    entry[1] += weight
    return {dataset: {name: {key: sum_ / weight if weight else 0. for key, (sum_, weight) in data.items()}
                      for name, data in models.items()} for dataset, models in table.items()}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--directory", type=Path, default=ROOT / ".runtime/chord-beat-eval")
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--native-beat-model", action="append", choices=("smart-tempo", "beat-this-small0"))
    parser.add_argument("--limit", type=int)
    parser.add_argument("--dataset", action="append", help="Score only the named dataset; repeat for multiple datasets")
    parser.add_argument("--excerpt", action="append", help="Filter by excerpt ID; repeat for multiple excerpts")
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    directory = args.directory.resolve()
    items = list(guitarset(directory))
    if (directory / "pop909-fixtures.json").is_file():
        for row in json.loads((directory / "pop909-fixtures.json").read_text(encoding="utf8")):
            items.append({**row, "path": directory / row["path"]})
    if args.dataset:
        items = [item for item in items if item["dataset"] in args.dataset]
    if args.excerpt:
        items = [item for item in items if item["id"] in args.excerpt]
    if not items:
        parser.error("No matching audio and annotation pairs")
    report = args.report or directory / ("ab-native.json" if args.exe else "ab-references.json")
    rows = []
    with RealtimeLock(lane="chord-beat"):
        references = None
        for item in items[:args.limit]:
            path = item["path"]
            cache = directory / f'{item["id"]}.predictions.json'
            if cache.exists():
                predictions = json.loads(cache.read_text(encoding="utf8"))
            else:
                references = references or References(directory)
                predictions = references.predict(path)
                cache.write_text(json.dumps(predictions), encoding="utf8")
            if args.exe:
                for model in args.native_beat_model or ("smart-tempo", "beat-this-small0"):
                    result = worker(args.exe.resolve(), path, directory / f'{item["id"]}.{model}.json',
                                    beat_model=model, meter=item["meter"])
                    if model == "smart-tempo":
                        incumbent = worker(args.exe.resolve(), path, directory / f'{item["id"]}.incumbent.json',
                                           method="tempo.detect_curve", meter=item["meter"])
                        pulse = [row["seconds"] for row in incumbent["beats"]]
                        down = [row["seconds"] for row in incumbent["beats"] if row["downbeat"]]
                        predictions["Spectral chroma"] = dict(chords=[(row["start"], row["end"], label(row))
                                                                        for row in result["chords"]],
                                                              seconds=result["elapsedSeconds"])
                    else:
                        pulse, down = [row["t"] for row in result["beats"]], result["downbeats"]
                    predictions[model] = dict(beats=pulse, downbeats=down, seconds=result["elapsedSeconds"])
            info = sf.info(path)
            rows.append(dict(dataset=item["dataset"], id=item["id"], duration=info.duration,
                             metrics=score(item, predictions, info.duration)))
            result = dict(rows=rows, aggregate=aggregate(rows))
            report.write_text(json.dumps(result, indent=2), encoding="utf8")
            print(item["dataset"], item["id"], flush=True)


if __name__ == "__main__":
    main()
