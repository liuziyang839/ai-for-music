"""Numerical acceptance of the native streaming DSP and the Vocadito corpus."""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / '.tools/python'))
sys.path.insert(0, str(ROOT / 'tests'))
import numpy as np
import soundfile as sf
from realtime_lock import realtime_suite

RATE = 48000
DSP = ROOT / 'build/AFMPitchTuneTest.exe'
PYIN = ROOT / 'build/AFMPitchEngineBench_artefacts/Release/AFMPitchEngineBench.exe'
VOCADITO_URL = 'https://zenodo.org/records/5578807/files/vocadito.zip?download=1'
VOCADITO_MD5 = 'dea40fd18f14d899643c4ba221b33a46'
CORPUS = ROOT / '.runtime/pitch-tune-eval/vocadito.zip'


def fixture(directory, signal, *, block=128, trace=True, **parameters):
    raw, output, history = (directory / name for name in ('in.f32', 'out.f32', 'trace.csv'))
    np.asarray(signal, dtype='<f4').tofile(raw)
    command = [str(DSP), str(RATE), str(block), str(raw), str(output), str(history) if trace else '-']
    command.extend(f'{name}={value}' for name, value in parameters.items())
    result = subprocess.run(command, capture_output=True, text=True, timeout=120)
    if result.returncode:
        raise RuntimeError(result.stderr)
    output = np.fromfile(output, dtype='<f4')
    assert len(output) == len(signal) and np.all(np.isfinite(output))
    return output, np.loadtxt(history, delimiter=',', ndmin=2) if trace else None, json.loads(result.stdout)


def pyin(directory, signal):
    source, report, request = (directory / name for name in ('pyin.wav', 'pyin.json', 'pyin-request.json'))
    sf.write(source, signal, RATE, subtype='FLOAT')
    request.write_text(json.dumps(dict(operation='pyin_frames', input=str(source), report=str(report))), encoding='utf8')
    result = subprocess.run([str(PYIN), str(request)], capture_output=True, text=True, timeout=120)
    if result.returncode:
        raise RuntimeError(result.stderr)
    return np.asarray([[time, midi if midi is not None else -1, confidence]
                       for time, midi, confidence in json.loads(report.read_text(encoding='utf8'))])


def frequency(midi):
    return 440 * 2 ** ((np.asarray(midi) - 69) / 12)


def midi(hz):
    return 69 + 12 * np.log2(np.maximum(hz, 1.e-6) / 440)


def vowel(midi_curve, formants=(760, 1200, 2480), *, attack=.03):
    hz = frequency(midi_curve)
    phase = 2 * np.pi * np.cumsum(hz) / RATE
    time = np.arange(len(hz)) / RATE
    audio = np.zeros_like(hz)
    for harmonic in range(1, 42):
        band = harmonic * hz
        shape = .10 + sum(height * np.exp(-.5 * ((band - f) / width) ** 2)
                          for f, width, height in zip(formants, (90, 118, 190), (1.5, 1, .62)))
        audio += np.sin(harmonic * phase + harmonic * .03) * shape / harmonic ** .72
    return (.4 * audio * np.clip(time / attack, 0, 1) * np.clip((time[-1] - time) / attack, 0, 1)).astype('f4')


def synthetic():
    rng = np.random.default_rng(361)
    time = np.arange(RATE) / RATE
    segments = []
    for index, (target, cents) in enumerate([(45, 30), (57, -80), (69, 58), (57, -30), (69, 80), (45, -62)]):
        bend = np.clip((.15 - time) * 4, 0, 1) * (-1 if index % 2 else 1)
        vibrato = (.13 if index % 2 else .08) * np.sin(2 * np.pi * 5.3 * time)
        formants = (760, 1200, 2480) if index % 2 else (370, 1950, 2870)
        segments.append((target, vowel(target + cents / 100 + bend + vibrato, formants)))
    audio, stable, boundaries = [], [], []
    at = 0
    for target, signal in segments:
        breath = rng.normal(0, .0015, RATE // 8).astype('f4') * np.sin(np.linspace(0, np.pi, RATE // 8)) ** 2
        audio.extend((breath, signal, breath[::-1], np.zeros(RATE // 8, 'f4')))
        begin = at + len(breath)
        stable.append((begin / RATE + .24, (begin + len(signal)) / RATE - .10, target))
        boundaries += [begin, begin + len(signal)]
        at += len(signal) + len(breath) * 3
    return np.concatenate(audio), stable, boundaries


def accuracy(frames, targets):
    voiced = np.isfinite(targets)
    errors = np.abs(frames[voiced, 1] - targets[voiced]) * 100
    guessed = frames[voiced, 1] >= 0
    return dict(frames=int(len(errors)), within10=int(np.count_nonzero(guessed & (errors <= 10))),
                unvoiced=int((~guessed).sum()), otherNote=int((guessed & (errors > 50)).sum()),
                medianCents=float(np.median(errors)) if len(errors) else None)


def stable_reference(times, truth):
    annotated = midi(truth[:, 1])
    interp = lambda delta: np.interp(times + delta, truth[:, 0], annotated, left=-1, right=-1)
    reference = interp(0)
    neighbors = np.stack([interp(delta) for delta in np.arange(-.06, .061, .01)])
    # A stable note stays within a 25-cent range over 120 ms and on the same
    # side of a chromatic boundary as its center.
    stable = (neighbors.min(axis=0) > 0) & (np.ptp(neighbors, axis=0) <= .25)
    stable &= np.all(np.rint(neighbors) == np.rint(reference), axis=0)
    return np.where(stable, np.rint(reference), np.nan)


def corpus_track(archive, name):
    audio, rate = sf.read(io.BytesIO(archive.read(f'Audio/{name}.wav')), always_2d=True, dtype='float32')
    audio = audio.mean(axis=1)
    if rate != RATE:
        audio = np.interp(np.arange(int(len(audio) * RATE / rate)) / RATE, np.arange(len(audio)) / rate, audio)
    truth = np.loadtxt(io.BytesIO(archive.read(f'Annotations/F0/{name}_f0.csv')), delimiter=',')
    return audio, truth


def synthetic_accuracy(directory):
    audio, stable, boundaries = synthetic()
    result = {}
    for mode in (0, 1):
        corrected, trace, info = fixture(directory, audio, latencyMode=mode, retuneMs=0, scale=12,
                                         **{f'custom.{pc}': int(pc == 9) for pc in range(12)})
        delay = info['latencySamples']
        corrected = corrected[delay:]
        frames = pyin(directory, corrected)
        reference = np.full(len(frames), np.nan)
        for start, end, target in stable:
            reference[(start <= frames[:, 0]) & (frames[:, 0] < end)] = target
        measure = accuracy(frames, reference)
        measure['fraction'] = measure['within10'] / max(1, measure['frames'])
        measure['latencySamples'] = delay
        measure['voicedFrames'] = int(np.count_nonzero(trace[:, 2] >= 0))
        jumps = np.abs(np.diff(corrected))
        before = np.abs(np.diff(audio[:len(corrected)]))
        measure['maxJump'] = [float(before.max()), float(jumps.max())]
        measure['transitions'] = [[float(before[a-960:a+960].max()), float(jumps[a-960:a+960].max())] for a in boundaries]
        result['quality' if mode else 'low'] = measure
    return result


def controls(directory):
    time = np.arange(2 * RATE) / RATE
    steady = vowel(np.full(len(time), 57.30))
    kept = dict(retuneMs=0, formant=0)
    plain, hard, info = fixture(directory, steady, **kept)
    delay = info['latencySamples']
    flex, _, _ = fixture(directory, steady, **kept, flexCents=50)
    excluded, _, _ = fixture(directory, steady, **kept, **{'bypass.9': 1})
    bypass = np.array_equal(excluded[delay:], steady[:-delay])
    tolerance = np.array_equal(flex[delay:], steady[:-delay])
    # A late bend keeps the same note, exposing the speed difference on held notes.
    bent = vowel(57.30 + .16 * np.clip((time - 1) * 120, 0, 1))
    _, fast, _ = fixture(directory, bent, formant=0, retuneMs=7)
    _, slow, _ = fixture(directory, bent, formant=0, retuneMs=7, humanize=100)
    at = (fast[:, 1] > 1.055) & (fast[:, 1] < 1.17)
    humanized = [float(np.mean(np.abs(rows[at, 5]))) for rows in (fast, slow)]
    vibrato_input = vowel(57.20 + .18 * np.sin(2 * np.pi * 5.3 * time))
    vibrato_spread = []
    for amount in (0, 100, 200):
        output, _, _ = fixture(directory, vibrato_input, **kept, vibrato=amount)
        estimate = pyin(directory, output[delay:])
        pitched = estimate[(estimate[:, 0] > .4) & (estimate[:, 0] < 1.8) & (estimate[:, 1] > 0), 1]
        vibrato_spread.append(float(np.std(pitched) * 100) if len(pitched) else None)
    shifted = []
    for preserve in (0, 1):
        output, _, _ = fixture(directory, steady, retuneMs=0, transpose=5, formant=preserve)
        shifted.append(output[delay:])
    def spectrum(signal):
        size = 4096
        offset = RATE // 2
        log_spec = np.mean([np.log(np.maximum(1.e-6, np.abs(np.fft.rfft(signal[i:i+size] * np.hanning(size)))))
                            for i in range(offset, offset + 16384, 1024)], axis=0)
        cepstrum = np.fft.irfft(log_spec)
        cepstrum[128:-127] = 0
        envelope = np.fft.rfft(cepstrum).real[25:300]
        return (envelope - envelope.mean()) * 20 / np.log(10)
    reference = spectrum(steady)
    distances = [float(np.sqrt(np.mean((spectrum(output) - reference) ** 2))) for output in shifted]
    return dict(flexExact=tolerance, bypassExact=bypass, hardChangesAudio=not np.array_equal(plain[delay:], steady[:-delay]),
                hardCorrectionCents=float(np.median(hard[40:100, 5])), humanizeCorrectionCents=humanized,
                vibratoStdCents=vibrato_spread, envelopeDistanceDb=distances)


def cpu(directory):
    audio = vowel(57.42 + .19 * np.sin(2 * np.pi * 5 * np.arange(2 * RATE) / RATE))
    cases = [(mode, shift, 5, f'{mode}/{shift}') for mode in (0, 1) for shift in (0, 5)]
    cases.extend((mode, 0, 0, f'{mode}/correction') for mode in (0, 1))
    return {name: fixture(directory, audio, trace=False, retuneMs=0, latencyMode=mode,
                          transpose=transpose, formantShift=shift, repeat=35)[2]
            for mode, shift, transpose, name in cases}


def checked_archive(path, download):
    if not path.is_file() and download:
        path.parent.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(VOCADITO_URL, timeout=90) as response:
            content = response.read()
        if hashlib.md5(content).hexdigest() != VOCADITO_MD5:
            raise ValueError('Vocadito checksum mismatch')
        path.write_bytes(content)
    with path.open('rb') as stream:
        if hashlib.file_digest(stream, 'md5').hexdigest() != VOCADITO_MD5:
            raise ValueError('Vocadito checksum mismatch')
    return zipfile.ZipFile(path)


def vocadito(directory, path, *, download=False, corrected=True):
    tracks = []
    with checked_archive(path, download) as archive:
        for index in range(1, 41):
            name = f'vocadito_{index}'
            audio, truth = corpus_track(archive, name)
            modes = {}
            for mode in (0, 1):
                output, trace, info = fixture(directory, audio, retuneMs=0, latencyMode=mode)
                # The fixed delay of the analysis window is independent of audio PDC.
                observed = trace[:, 1] - (.012 if mode == 0 else .031)
                indices = np.searchsorted(truth[:, 0], observed).clip(1, len(truth) - 1)
                previous = indices - 1
                indices = np.where(observed - truth[previous, 0] < truth[indices, 0] - observed, previous, indices)
                annotated = truth[indices, 1] > 0
                detected = trace[:, 2] >= 0
                error = np.abs(trace[:, 2] - midi(truth[indices, 1])) * 100
                data = dict(referenceVoiced=int(annotated.sum()), foundVoiced=int((annotated & detected).sum()),
                            correct50=int((annotated & detected & (error <= 50)).sum()),
                            falseVoiced=int((~annotated & detected).sum()), referenceUnvoiced=int((~annotated).sum()))
                if corrected:
                    frames = pyin(directory, output[info['latencySamples']:])
                    data['correction'] = accuracy(frames, stable_reference(frames[:, 0], truth))
                modes['quality' if mode else 'low'] = data
            tracks.append(dict(name=name, modes=modes))
    aggregate = {}
    for mode in ('low', 'quality'):
        rows = [track['modes'][mode] for track in tracks]
        totals = {name: sum(row[name] for row in rows) for name in rows[0] if name != 'correction'}
        totals.update(rpa50=totals['correct50'] / totals['referenceVoiced'], recall=totals['foundVoiced'] / totals['referenceVoiced'])
        if corrected:
            totals['correctedFrames'] = sum(row['correction']['frames'] for row in rows)
            totals['correctedWithin10'] = sum(row['correction']['within10'] for row in rows)
            totals['correctedFraction'] = totals['correctedWithin10'] / max(1, totals['correctedFrames'])
        aggregate[mode] = totals
    return dict(archiveMD5=VOCADITO_MD5, tracks=tracks, modes=aggregate)


@realtime_suite('cpu')
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--only', default='synthetic,controls,cpu,vocadito')
    parser.add_argument('--corpus', type=Path, default=CORPUS)
    parser.add_argument('--download', action='store_true')
    parser.add_argument('--detector-only', action='store_true')
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/pitch-tune-eval.json')
    args = parser.parse_args()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    report = {}
    with tempfile.TemporaryDirectory(prefix='pitch-tune-', dir=args.report.parent) as tmp:
        directory = Path(tmp).resolve()
        cases = {'synthetic': synthetic_accuracy, 'controls': controls, 'cpu': cpu,
                 'vocadito': lambda d: vocadito(d, args.corpus, download=args.download, corrected=not args.detector_only)}
        for case in args.only.split(','):
            report[case] = cases[case](directory)
            args.report.write_text(json.dumps(report, indent=2, allow_nan=False), encoding='utf8')
            details = report[case]['modes'] if case == 'vocadito' else report[case]
            print(case, json.dumps(details), flush=True)


if __name__ == '__main__':
    os.environ.setdefault('AFM_LANE', 'pitch-tune')
    main()
