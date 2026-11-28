"""Attribute Vocadito gate errors without changing its stable-frame mask."""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import urllib.request
import zipfile

import pitch_tune as evaluation
from pitch_tune import RATE, ROOT, np
from realtime_lock import realtime_suite

MODEL_URL = ('https://files.pythonhosted.org/packages/07/21/ac6c76119a776e4281da61e22828f992bb2e34b74edfcd3987dca97a6180/'
             'swift_f0-0.3.0-py3-none-any.whl')
WHEEL_SHA256 = 'd7240c7c94b1d3e8f0e0cd2701b79be89a0f23a19cd5f944895a6518ecad72f3'
MODEL_SHA256 = '6385e8c2ebc3872e82c9ff5946228de44cd3be77a750ea53698b7dbfe94b0a22'


def model_path(directory):
    directory.mkdir(parents=True, exist_ok=True)
    model = directory / 'swift-f0-0.3.0.onnx'
    if not model.exists():
        wheel = directory / 'swift_f0-0.3.0-py3-none-any.whl'
        if not wheel.exists():
            with urllib.request.urlopen(MODEL_URL, timeout=90) as response:
                wheel.write_bytes(response.read())
        if hashlib.sha256(wheel.read_bytes()).hexdigest() != WHEEL_SHA256:
            raise ValueError('SwiftF0 wheel SHA-256 mismatch')
        with zipfile.ZipFile(wheel) as archive:
            data = archive.read('swift_f0/model.onnx')
            (directory / 'SwiftF0-LICENSE.txt').write_bytes(archive.read('swift_f0-0.3.0.dist-info/licenses/LICENSE'))
        if hashlib.sha256(data).hexdigest() != MODEL_SHA256:
            raise ValueError('SwiftF0 model SHA-256 mismatch')
        model.write_bytes(data)
    if hashlib.sha256(model.read_bytes()).hexdigest() != MODEL_SHA256:
        raise ValueError('SwiftF0 model SHA-256 mismatch')
    return model.resolve()


def nearest(times, grid):
    after = np.searchsorted(grid, times).clip(1, len(grid) - 1)
    return after - (times - grid[after - 1] < grid[after] - times).astype(int)


def positions(seconds, truth):
    """Classify against note boundaries and local annotation contour only."""
    labels = evaluation.midi(truth[:, 1])
    pitch = np.rint(labels)
    pitch[truth[:, 1] <= 0] = -1
    breaks = np.flatnonzero(np.r_[True, pitch[1:] != pitch[:-1], True])
    index = nearest(seconds, truth[:, 0])
    note = (np.searchsorted(breaks, index, side='right') - 1).clip(0, len(breaks) - 2)
    start = truth[breaks[note], 0]
    end = truth[np.minimum(breaks[note + 1], len(pitch) - 1), 0]
    elapsed = seconds - start
    remaining = end - seconds
    contour = np.column_stack([np.interp(np.clip(seconds + step, start, end - 1.e-8), truth[:, 0], labels)
                               for step in np.linspace(-.12, .12, 25)])
    motion = np.diff(contour, axis=1)
    activity = np.abs(motion).sum(axis=1)
    drift = np.abs(contour[:, -1] - contour[:, 0])
    category = np.full(len(seconds), 'steady', dtype='U12')
    category[(drift >= .12) & (drift >= activity * .70)] = 'glide'
    category[(activity > .22) & (drift < activity * .55)] = 'vibrato'
    category[(remaining < .15) & (remaining < elapsed)] = 'tail'
    category[(elapsed < .15) & (elapsed <= remaining)] = 'onset'
    return category


def wrong_cause(raw, target, expected):
    if raw < 0 or target < 0:
        return 'trackingMissing'
    if abs(target - expected) <= .1:
        return 'outputOrMeasurement'
    if abs(raw - expected) <= .5:
        return 'targetSelection'
    fold = abs(raw - expected)
    if abs(fold - 12) < 1 or abs(fold - 24) < 1:
        return 'detectorOctave'
    if any(abs(fold - 12 * np.log2(harmonic)) < 1 for harmonic in (3, 5, 6)):
        return 'detectorHarmonic'
    return 'detectorOther'


def swift(directory, model, signal, mode='offline', repeat=1):
    # The ratio is integral at 48 kHz. A windowed-sinc lowpass avoids aliasing
    # the shifted harmonics into SwiftF0's 16 kHz spectra.
    x = np.arange(-24, 25)
    kernel = np.sinc(x / 3.2) * np.hanning(len(x))
    kernel /= kernel.sum()
    resampled = np.convolve(signal, kernel, mode='same' if mode == 'offline' else 'full')
    audio = resampled[:len(signal):3].astype('<f4')
    source, destination = directory / 'swift.f32', directory / 'swift.csv'
    audio.tofile(source)
    exe = ROOT / 'build/AFMPitchTuneNeuralTest.exe'
    runtime = ROOT / '.deps/onnxruntime-win-x64-1.23.2/lib/onnxruntime.dll'
    run = subprocess.run([str(exe), str(runtime), str(model), str(source), str(destination), mode, str(repeat)],
                         capture_output=True, text=True, timeout=600)
    if run.returncode:
        raise RuntimeError(f'SwiftF0 native probe failed ({run.returncode}): {run.stderr}')
    rows = np.loadtxt(destination, delimiter=',', ndmin=2)
    return rows, json.loads(run.stdout)


def compare(directory, corpus, model, params, tracks, cache=None):
    totals = {mode: Counter() for mode in ('low', 'quality')}
    details = []
    with evaluation.checked_archive(corpus, False) as archive:
        for index in tracks:
            name = f'vocadito_{index}'
            audio, truth = evaluation.corpus_track(archive, name)
            original = evaluation.pyin(directory, audio)
            result = {'track': name, 'modes': {}}
            for mode_id, mode in enumerate(totals):
                path = cache / f'{name}-{mode}.npz' if cache else None
                if path is not None and path.exists():
                    with np.load(path) as evidence:
                        output, trace, frames = (evidence[key] for key in ('audio', 'trace', 'frames'))
                    delay = (480,1440)[mode_id]
                else:
                    output, trace, info = evaluation.fixture(directory, audio, latencyMode=mode_id, retuneMs=0, **params)
                    delay = info['latencySamples']
                    output = output[delay:]
                    frames = evaluation.pyin(directory, output)
                    if path is not None:
                        np.savez(path, audio=output, trace=trace, frames=frames)
                expected = evaluation.stable_reference(frames[:, 0], truth)
                stable = np.isfinite(expected)
                old = original[nearest(frames[:, 0], original[:, 0]), 1]
                tele = trace[nearest(frames[:, 0] + delay / RATE, trace[:, 1])]
                unvoiced = stable & (frames[:, 1] < 0)
                only_output = unvoiced & (old >= 0)
                wrong = stable & (frames[:, 1] >= 0) & (np.abs(frames[:, 1] - expected) > .5)
                where = positions(frames[only_output, 0], truth)
                causes = [wrong_cause(row[2], row[4], pitch) for row, pitch in zip(tele[wrong], expected[wrong])]
                counts = Counter(stable=int(stable.sum()), pyinWithin10=evaluation.accuracy(frames, expected)['within10'],
                                 bothUnvoiced=int((unvoiced & (old < 0)).sum()), outputOnlyUnvoiced=int(only_output.sum()),
                                 pyinInputUnvoiced=int((stable & (old < 0)).sum()), otherNote=int(wrong.sum()))
                counts.update({f'outputOnly/{key}': value for key, value in Counter(where).items()})
                counts.update({f'otherNote/{key}': value for key, value in Counter(causes).items()})
                entry = dict(counts=counts, outputOnlyFrames=[dict(seconds=float(time), position=position)
                                                             for time, position in zip(frames[only_output, 0], where)],
                             wrongFrames=[dict(seconds=float(time), cause=cause, expected=int(pitch), measured=float(measured),
                                               tracked=float(row[2]), target=float(row[4]))
                                          for (time, measured, _), cause, pitch, row in zip(frames[wrong], causes, expected[wrong], tele[wrong])])
                if model:
                    neural, _ = swift(directory, model, output)
                    estimate = neural[nearest(frames[:, 0], neural[:, 0])]
                    voiced = estimate[:, 2] >= .5
                    cents = 100 * np.abs(evaluation.midi(estimate[:, 1]) - expected)
                    counts.update(swiftWithin10=int((voiced & (cents <= 10)).sum()), swiftUnvoiced=int((stable & ~voiced).sum()),
                                  swiftVoicedOnPyinMiss=int((unvoiced & voiced).sum()),
                                  swiftInTuneOnPyinMiss=int((unvoiced & voiced & (cents <= 10)).sum()),
                                  swiftInTuneOnPyinWrongNote=int((wrong & voiced & (cents <= 10)).sum()),
                                  swiftWrongNoteOnPyinWrongNote=int((wrong & voiced & (cents > 50)).sum()))
                totals[mode].update(counts)
                result['modes'][mode] = entry
            details.append(result)
            print(name, *(dict(row['counts']) for row in result['modes'].values()), flush=True)
    return dict(modelSha256=MODEL_SHA256 if model else None, modes=totals, tracks=details)


@realtime_suite()
def probe(directory, corpus, model, tracks):
    modes = 'offline', 'low', 'quality'
    counts = {mode: Counter() for mode in modes}
    costs = {mode: [] for mode in modes}
    with evaluation.checked_archive(corpus, False) as archive:
        for index in tracks:
            audio, truth = evaluation.corpus_track(archive, f'vocadito_{index}')
            _, yin_low, _ = evaluation.fixture(directory, audio, latencyMode=0, retuneMs=0)
            _, yin_quality, _ = evaluation.fixture(directory, audio, latencyMode=1, retuneMs=0)
            for mode in modes:
                frames, runtime = swift(directory, model, audio, mode, repeat=2)
                nearest_truth = truth[nearest(frames[:, 0], truth[:, 0]), 1]
                expected = evaluation.midi(nearest_truth)
                voiced = frames[:, 2] >= .5
                annotated = nearest_truth > 0
                neural_pitch = evaluation.midi(frames[:, 1])
                cents = 100 * np.abs(neural_pitch - expected)
                yin = yin_quality if mode == 'quality' else yin_low
                aligned = yin[nearest(frames[:, 0] + (.031 if mode == 'quality' else .012), yin[:, 1]), 2]
                # Only trust a confident model when it identifies a plausible
                # octave discrepancy. All other frames use the causal YIN estimate.
                octave = np.abs(np.abs(neural_pitch - aligned) - 12) < .65
                fused = np.where(voiced & octave, neural_pitch, aligned)
                counts[mode].update(referenceVoiced=int(annotated.sum()), neuralVoiced=int((annotated & voiced).sum()),
                                    neuralCorrect50=int((annotated & voiced & (cents <= 50)).sum()),
                                    yinCorrect50=int((annotated & (np.abs(aligned - expected) <= .5)).sum()),
                                    fusedCorrect50=int((annotated & (np.abs(fused - expected) <= .5)).sum()))
                costs[mode].append(dict(track=index, **runtime))
            print(f'Native SwiftF0 replay {index}', flush=True)
    results = {}
    for mode in modes:
        row = dict(counts[mode])
        row.update(neuralRpa50=row['neuralCorrect50'] / row['referenceVoiced'], recall=row['neuralVoiced'] / row['referenceVoiced'],
                   yinRpa50=row['yinCorrect50'] / row['referenceVoiced'], fusedRpa50=row['fusedCorrect50'] / row['referenceVoiced'],
                   medianThreadCpuPercent=float(np.median([item['cpuPercent'] for item in costs[mode]])),
                   maximumP95InferenceMs=max(item['p95InferenceMs'] for item in costs[mode]), runs=costs[mode])
        results[mode] = row
    return dict(modelSha256=MODEL_SHA256, tracks=tracks, modes=results)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--corpus', type=Path, default=evaluation.CORPUS)
    parser.add_argument('--model-cache', type=Path)
    parser.add_argument('--evidence', type=Path, help='Cache rendered audio, telemetry and output pYIN for this exact variant')
    parser.add_argument('--tracks', default=','.join(str(i) for i in range(1, 41)))
    parser.add_argument('--parameter', action='append', default=[], metavar='ID=VALUE')
    parser.add_argument('--dsp', type=Path, default=evaluation.DSP)
    parser.add_argument('--neural-probe', action='store_true', help='Time bounded native replay and compare detection and fusion')
    args = parser.parse_args()
    evaluation.DSP = args.dsp.resolve()
    params = {key: float(value) for key, value in (item.split('=', 1) for item in args.parameter)}
    args.report.parent.mkdir(parents=True, exist_ok=True)
    if args.evidence:
        args.evidence.mkdir(parents=True, exist_ok=True)
    model = model_path(args.model_cache) if args.model_cache else None
    if args.neural_probe and model is None:
        parser.error('--neural-probe requires --model-cache')
    tracks = [int(i) for i in args.tracks.split(',')]
    with tempfile.TemporaryDirectory(prefix='diagnose-', dir=args.report.parent) as work:
        directory = Path(work).resolve()
        result = probe(directory, args.corpus, model, tracks) if args.neural_probe else compare(
            directory, args.corpus, model, params, tracks, args.evidence)
    args.report.write_text(json.dumps(result, indent=2), encoding='utf8')
    print(json.dumps(result['modes']), flush=True)


if __name__ == '__main__':
    os.environ.setdefault('AFM_LANE', 'pitch-tune')
    main()
