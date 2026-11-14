"""Compare three native engines on locally synthesized vowel-like signals.

Pitch and envelope observers operate on the returned audio, independently of
either engine and of pYIN. Ideal resynthesis validates the envelope observer;
deliberately moved formants must be detected. No downloaded recordings.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import site
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
site.addsitedir(str(ROOT / '.tools/python'))
import numpy as np

BENCH = ROOT / 'build/AFMPitchEngineBench_artefacts/Release/AFMPitchEngineBench.exe'
VOWELS = {'a': (700., 1250., 2600.), 'e': (450., 1900., 2800.), 'u': (350., 900., 2200.)}


def synth_vowel(rate, fundamental, vowel='a', seconds=2.4, vibrato=0., drift=0., formant_factor=1.):
    t = np.arange(round(rate * seconds)) / rate
    cents = vibrato * np.sin(2 * np.pi * 5.3 * t) + drift * (t / seconds - .5)
    phase = 2 * np.pi * np.cumsum(fundamental * 2 ** (cents / 1200)) / rate
    audio = np.zeros(len(t))
    centres = np.array(VOWELS[vowel]) * formant_factor
    widths = np.array([130., 180., 240.]) * formant_factor
    for harmonic in range(1, min(100, int(min(8000, rate * .45) / fundamental)) + 1):
        hz = harmonic * fundamental
        envelope = .025 + sum(a * np.exp(-.5 * ((hz - c) / w) ** 2)
                              for a, c, w in zip([1., .7, .4], centres, widths))
        audio += envelope / harmonic ** .7 * np.sin(harmonic * phase + harmonic * .17)
    fade = np.minimum(1, t / .02) * np.minimum(1, (seconds - t) / .02)
    audio *= fade * .25 / max(np.max(np.abs(audio)), 1e-12)
    return audio.astype(np.float32)


def read_audio(path):
    raw = Path(path).read_bytes()
    assert raw[:4] == b'RIFF' and raw[8:12] == b'WAVE', 'Expected WAV data'
    at, fmt, data = 12, None, None
    while at + 8 <= len(raw):
        name, size = struct.unpack_from('<4sI', raw, at)
        chunk = raw[at + 8:at + 8 + size]
        if name == b'fmt ': fmt = struct.unpack_from('<HHIIHH', chunk)
        if name == b'data': data = chunk
        at += 8 + size + (size & 1)
    assert fmt is not None and data is not None
    kind, channels, rate, _, _, bits = fmt
    if kind == 3 and bits == 32:
        audio = np.frombuffer(data, dtype='<f4').astype(float)
    elif kind == 1 and bits == 16:
        audio = np.frombuffer(data, dtype='<i2').astype(float) / 32768
    else:
        raise AssertionError(f'Unsupported benchmark WAV encoding {kind}/{bits}')
    return rate, np.mean(audio.reshape(-1, channels), axis=1)


def write_audio(path, rate, audio):
    samples = np.asarray(audio, dtype='<f4').tobytes()
    header = struct.pack('<4sI4s4sIHHIIHH4sI', b'RIFF', 36 + len(samples), b'WAVE', b'fmt ',
                         16, 3, 1, rate, rate * 4, 4, 32, b'data', len(samples))
    Path(path).write_bytes(header + samples)


def spectrum(audio, rate):
    # Ignore only fixed start/end settling margins, never condition the window
    # on expected engine output or move it to hide an observed boundary.
    first, last = round(.35 * rate), len(audio) - round(.35 * rate)
    signal = np.asarray(audio[first:last], dtype=float)
    if len(signal) < rate // 4 or not np.all(np.isfinite(signal)):
        raise AssertionError('Invalid/too-short pitch observation window')
    size = 1 << int(np.ceil(np.log2(len(signal) * 4)))
    bins = np.fft.rfftfreq(size, 1 / rate)
    window = .5 - .5 * np.cos(2 * np.pi * np.arange(len(signal)) / len(signal))
    power = abs(np.fft.rfft(signal * window, size)) ** 2
    return bins, power


def pitch_frequency(audio, rate, expected):
    bins, power = spectrum(audio, rate)
    band = (bins > expected * .8) & (bins < expected * 1.2)
    if power[band].sum() < power.sum() * 1e-7:
        raise AssertionError('Fundamental band has no measurable energy')
    return float(np.sum(bins[band] * power[band]) / power[band].sum())


def envelope_observation(audio, rate, fundamental, vowel):
    bins, power = spectrum(audio, rate)
    frequencies, amplitudes = [], []
    for harmonic in range(1, int(5000 / fundamental) + 1):
        hz = harmonic * fundamental
        radius = min(fundamental * .45, max(fundamental * .20, hz * .018))
        band = (bins > hz - radius) & (bins < hz + radius)
        frequencies.append(hz)
        amplitudes.append(np.sqrt(power[band].sum()))
    frequencies = np.array(frequencies)
    log_amplitudes = np.log(np.maximum(amplitudes, 1e-20))
    # Interpolate the harmonic log magnitudes before applying a low-quefrency
    # lifter. The comb sampling is removed before estimating the smooth envelope.
    # Its bandwidth is fixed for every engine, pitch, vowel and calibration.
    size = 16384
    grid = np.fft.rfftfreq(size, 1 / rate)
    sampled = np.interp(grid, frequencies, log_amplitudes)
    cepstrum = np.fft.irfft(sampled, size)
    quefrency = np.minimum(np.arange(size), size - np.arange(size)) / rate
    cutoff = .006
    lifter = np.where(quefrency < cutoff, .5 + .5 * np.cos(np.pi * quefrency / cutoff), 0.)
    smoothed = np.fft.rfft(cepstrum * lifter).real
    peaks = []
    centres = VOWELS[vowel]
    for index, centre in enumerate(centres):
        # Adjacent formants must not compete for the same envelope maximum.
        # The broad bands still include a deliberate +2-semitone envelope shift.
        low = max(centre * .65, (centres[index - 1] + centre) / 2 if index else 0)
        high = min(centre * 1.40, (centre + centres[index + 1]) / 2 if index + 1 < len(centres) else 5000)
        choices = np.flatnonzero((grid > low) & (grid < high))
        choices = choices[(choices > 0) & (choices + 1 < len(grid))]
        choices = choices[(smoothed[choices] > smoothed[choices - 1]) &
                          (smoothed[choices] >= smoothed[choices + 1])]
        if not len(choices):
            raise AssertionError(f'F{index + 1} smoothed envelope has no interior maximum in {low:.1f}..{high:.1f} Hz')
        middle = int(choices[np.argmax(smoothed[choices])])
        if middle == 0 or middle + 1 == len(grid):
            raise AssertionError('Insufficient harmonic samples for an envelope peak')
        x = grid[middle - 1:middle + 2]
        coefficients = np.polyfit(x, smoothed[middle - 1:middle + 2], 2)
        if coefficients[0] >= 0:
            raise AssertionError('Envelope maximum has no concave neighbourhood')
        peak = float(-coefficients[1] / (2 * coefficients[0]))
        if not x[0] <= peak <= x[-1]:
            raise AssertionError('Unbounded envelope peak interpolation')
        peaks.append(peak)
    return np.array(peaks), grid, smoothed


def envelope_distance(observed, ideal):
    # Compare smooth harmonic-envelope samples on a common physical frequency
    # grid, normalising only global gain. This is not a perceptual score.
    _, of, oa = observed
    _, rf, ra = ideal
    grid = np.linspace(250, 4500, 256)
    delta = np.interp(grid, of, oa) - np.interp(grid, rf, ra)
    delta -= np.mean(delta)
    return float(np.sqrt(np.mean((delta * 20 / np.log(10)) ** 2)))


def cases():
    definitions = [dict(name=f'{vowel}-{f0}-48000', rate=48000, f0=f0, vowel=vowel, vibrato=0., drift=0.)
                   for vowel in VOWELS for f0 in [90., 110., 147.]]
    definitions += [dict(name=f'a-110-{rate}', rate=rate, f0=110., vowel='a', vibrato=0., drift=0.)
                    for rate in [44100, 96000]]
    definitions.append(dict(name='a-110-vibrato-drift', rate=48000, f0=110., vowel='a', vibrato=18., drift=20.))
    # Preserve the original failures as diagnostics and add measurable equivalents.
    # In these three Signalsmith outputs a smoothed formant maximum disappears.
    # A 115-Hz excitation retains the same envelope, duration, levels and rates.
    for vowel, rate, original in [('a', 48000, 'a-110.0-48000'), ('u', 48000, 'u-110.0-48000'),
                                   ('a', 96000, 'a-110-96000')]:
        definitions.append(dict(name=f'{vowel}-115-equivalent-{rate}', rate=rate, f0=115., vowel=vowel,
                                vibrato=0., drift=0., equivalentFor=original))
    return definitions


def calibrate(folder, definitions=None):
    rows = []
    for spec in cases() if definitions is None else definitions:
        fields = dict(rate=spec['rate'], fundamental=spec['f0'], vowel=spec['vowel'], vibrato=spec['vibrato'], drift=spec['drift'])
        audio = synth_vowel(**fields)
        path = folder / (spec['name'] + '.wav')
        write_audio(path, spec['rate'], audio)
        row = dict(spec=spec, input=str(path), inputSha256=hashlib.sha256(path.read_bytes()).hexdigest(), passed=False)
        rows.append(row)
        try:
            original = envelope_observation(audio, spec['rate'], pitch_frequency(audio, spec['rate'], spec['f0']), spec['vowel'])
            ideal_audio = synth_vowel(**{**fields, 'fundamental': spec['f0'] * 2 ** (2 / 12)})
            ideal = envelope_observation(ideal_audio, spec['rate'], pitch_frequency(ideal_audio, spec['rate'], spec['f0'] * 2 ** (2 / 12)), spec['vowel'])
            unchanged = envelope_observation(audio.copy(), spec['rate'], pitch_frequency(audio, spec['rate'], spec['f0']), spec['vowel'])
            shifted = synth_vowel(**fields, formant_factor=1.1)
            bad = envelope_observation(shifted, spec['rate'], pitch_frequency(shifted, spec['rate'], spec['f0']), spec['vowel'])
            error = np.abs(ideal[0] / original[0] - 1)
            negative = np.abs(bad[0] / original[0] - 1)
            identity = np.abs(unchanged[0] / original[0] - 1)
            row.update(
                         referencePeaksHz=original[0].tolist(), idealPeaksHz=ideal[0].tolist(),
                         idealMaximumPeakChange=float(max(error)), shiftedFormantMinimumChange=float(min(negative)),
                         identityMaximumPeakChange=float(max(identity)),
                         knownFormantFactor=1.1, shiftedPeaksHz=bad[0].tolist(),
                         measuredKnownChanges=negative.tolist(),
                         knownShiftMaximumAbsoluteError=float(max(abs(negative - .1))),
                         passed=bool(max(error) < .05 and max(identity) < 1e-10 and max(abs(negative - .1)) < .015))
        except Exception as error:
            row['error'] = str(error)
    return rows


def render_case(folder, spec, engine, preserve):
    name = f"{spec['name']}-{engine}-{'preserved' if preserve else 'shifted'}"
    request = dict(input=str(folder / (spec['name'] + '.wav')), output=str(folder / (name + '.wav')),
                   report=str(folder / (name + '.json')), engine=engine, semitones=2,
                   preserveFormants=preserve, formantSemitones=0, timeRatio=1)
    request_path = folder / (name + '-request.json')
    request_path.write_text(json.dumps(request), encoding='utf8')
    ran = subprocess.run([str(BENCH), str(request_path)], cwd=ROOT, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, timeout=90)
    (folder / (name + '.log')).write_bytes(ran.stdout)
    if ran.returncode:
        raise AssertionError(f"{name}: native renderer failed: {ran.stdout.decode(errors='replace')}")
    metadata = json.loads(Path(request['report']).read_text(encoding='utf8'))
    rate, audio = read_audio(request['output'])
    source_rate, source = read_audio(request['input'])
    expected = spec['f0'] * 2 ** (2 / 12)
    actual = pitch_frequency(audio, rate, expected)
    cents = float(1200 * np.log2(actual / expected))
    row = dict(spec=spec, engine=engine, preserveFormants=preserve, pitchCentsError=cents,
               metadata=metadata, inputSha256=hashlib.sha256(Path(request['input']).read_bytes()).hexdigest(),
               outputSha256=hashlib.sha256(Path(request['output']).read_bytes()).hexdigest(),
               finite=bool(np.all(np.isfinite(audio))), lengthMatches=len(audio) == len(source), passed=False)
    try:
        before = envelope_observation(source, source_rate, pitch_frequency(source, rate, spec['f0']), spec['vowel'])
        after = envelope_observation(audio, rate, actual, spec['vowel'])
    except AssertionError as error:
        row.update(error=str(error), formantMeasurable=False)
        return row
    ideal_audio = synth_vowel(rate, expected, spec['vowel'], vibrato=spec['vibrato'], drift=spec['drift'])
    ideal = envelope_observation(ideal_audio, rate, pitch_frequency(ideal_audio, rate, expected), spec['vowel'])
    changes = np.abs(after[0] / before[0] - 1)
    row.update(formantMeasurable=True,
                referencePeaksHz=before[0].tolist(), outputPeaksHz=after[0].tolist(),
                formantPeakChanges=changes.tolist(), maximumPeakChange=float(max(changes)),
                envelopeRmseDb=envelope_distance(after, ideal), metadata=metadata,
                passed=bool(abs(cents) <= 5 and (not preserve or max(changes) < .05) and len(audio) == len(source) and row['finite']))
    return row


from realtime_lock import realtime_suite


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/pitch-engine-comparison.json')
    parser.add_argument('--calibrate-only', action='store_true')
    parser.add_argument('--only', help='Comma-separated corpus names, all three engines still run')
    args = parser.parse_args()
    definitions = cases()
    if args.only:
        chosen = set(args.only.split(','))
        if not chosen or not chosen <= {spec['name'] for spec in definitions}:
            parser.error('Unknown pitch-engine corpus name')
        definitions = [spec for spec in definitions if spec['name'] in chosen]
    folder = ROOT / '.runtime/pitch-engine-corpus'
    folder.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    report = dict(observer=calibrate(folder, definitions), cases=[], engines={}, selectedEngine=None, passed=False,
                  observerScriptSha256=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
                  benchSha256=hashlib.sha256(BENCH.read_bytes()).hexdigest() if BENCH.exists() else None,
                  corpus='Program-synthesized harmonic vowels, fixed drift/vibrato, no recordings',
                  unverified=['Human listening preference', 'Real recorded vocals', 'Consonants/breaths in this comparison'])
    save = lambda: args.report.write_text(json.dumps(report, indent=2) + '\n', encoding='utf8')
    report['observerPassed'] = all(r['passed'] for r in report['observer'])
    save()
    print('OBSERVER', report['observerPassed'], max(r.get('idealMaximumPeakChange', 1e9) for r in report['observer']), flush=True)
    if not report['observerPassed'] or args.calibrate_only:
        return 0 if report['observerPassed'] else 1
    for engine in ['psola', 'rubberband', 'signalsmith']:
        for spec in definitions:
            for preserve in [True, False]:
                print('RENDER', engine, spec['name'], preserve, flush=True)
                try:
                    row = render_case(folder, spec, engine, preserve)
                except Exception as error:
                    row = dict(spec=spec, engine=engine, preserveFormants=preserve, passed=False, error=str(error))
                report['cases'].append(row)
                save()
        rows = [r for r in report['cases'] if r['engine'] == engine and r['preserveFormants']]
        report['engines'][engine] = dict(passed=all(r['passed'] for r in rows),
            cases=len(rows), passedCases=sum(r['passed'] for r in rows),
            measurableFormantCases=sum('maximumPeakChange' in r for r in rows),
            maximumPitchErrorCents=max(abs(r['pitchCentsError']) for r in rows if 'pitchCentsError' in r),
            maximumFormantPeakChange=max(r['maximumPeakChange'] for r in rows if 'maximumPeakChange' in r),
            meanEnvelopeRmseDb=float(np.mean([r['envelopeRmseDb'] for r in rows if 'envelopeRmseDb' in r])),
            meanProcessingSeconds=float(np.mean([r['metadata']['processingSeconds'] for r in rows if 'metadata' in r])))
    passing = [name for name, row in report['engines'].items() if row['passed']]
    if passing:
        report['selectedEngine'] = min(passing, key=lambda name: (report['engines'][name]['meanEnvelopeRmseDb'],
                    report['engines'][name]['maximumFormantPeakChange'], report['engines'][name]['meanProcessingSeconds']))
    report.update(passed=bool(passing), seconds=time.monotonic() - started)
    save()
    print(json.dumps(dict(passed=report['passed'], selectedEngine=report['selectedEngine'], engines=report['engines'])), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
