"""Acceptance tests for the granular texture instrument (afm_granular).

Renders the production GranularEngine through the AFMBuiltinDSPTest fixture and checks it against the laws stated in
src/GranularDSP.h, each recomputed here independently with numpy: the built-in sources (a sine at C4, the 130.81 * 8^u
sweep), grain timing (every 1 / density, jitter within +-jitter/2 of it), the Tukey window, the read position (position,
scan, spray), the playback rate (note, pitch, detune within +-detune/2 cents), constant-power pan spread, overlap
normalisation 1 / sqrt(density * size), the note envelope, velocity, the shelf and gain sample by sample, imported audio
resampled to the engine rate, polyphony, the grain cap, repeatability and every factory sound.

    python tests/test_builtin_granular.py [--only group,group]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import traceback
import uuid

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
import numpy as np

FIXTURE = ROOT / 'build/AFMBuiltinDSPTest_artefacts/Release/AFMBuiltinDSPTest.exe'
RATE = 48000
FLAT = {'gain': 0, 'spread': 0, 'jitter': 0, 'spray': 0, 'detune': 0, 'attack': 1, 'scan': 0}   # a plain, centred, regular cloud
ROOT_HZ = 261.6255653005986
SWEEP_LOW, SWEEP_RATIO, SOURCE_SECONDS = 130.8127826502993, 8.0, 4.0
SOURCES = ['正弦', '扫频', '弦乐', '人声', '钟', '风', '导入']


class Player:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-granular-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def call(self, request, expect_ok=True):
        self.index += 1
        path = self.directory / f'request-{self.index}.json'
        path.write_text(json.dumps(dict(type='afm_granular', **request), ensure_ascii=False), encoding='utf8')
        result = subprocess.run([str(FIXTURE), str(path)], cwd=ROOT, capture_output=True, text=True, encoding='utf8', timeout=600,
                                creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if not expect_ok:
            return result
        assert result.returncode == 0, result.stdout + result.stderr
        return json.loads(result.stdout)

    def render(self, events, seconds=1.0, parameters=None, block=128, flat=True, **options):
        self.index += 1
        output = self.directory / f'{self.index}.f32'
        meta = self.call(dict(mode='render', sampleRate=RATE, blockSize=block, frames=int(seconds * RATE),
                              parameters={**(FLAT if flat else {}), **(parameters or {})}, events=events, output=str(output), **options))
        audio = np.fromfile(output, dtype='<f4').reshape(-1, 2).astype(np.float64)
        output.unlink()
        assert meta['finite'] and np.all(np.isfinite(audio)), 'non-finite output'
        return audio, meta

    def close(self):
        shutil.rmtree(self.directory, ignore_errors=True)


def at(seconds):
    return int(round(seconds * RATE))


def on(number, seconds=0.0, velocity=1.0):
    return dict(frame=at(seconds), type='on', note=number, velocity=velocity)


def off(number, seconds):
    return dict(frame=at(seconds), type='off', note=number)


def pedal(down, seconds):
    return dict(frame=at(seconds), type='pedal', down=down)


def db(x):
    return 20 * np.log10(max(float(x), 1e-15))


def hz(note, cents=0.0):
    return 440.0 * 2 ** ((note - 69) / 12 + cents / 1200)


def check(ok, name, report, **values):
    report.append(dict(check=name, passed=bool(ok), **{k: (round(v, 4) if isinstance(v, float) else v) for k, v in values.items()}))
    assert ok, f'{name}: {values}'


def amplitude(x, f, start, stop):
    """Amplitude of the component at f Hz in x[start:stop] (Hann-windowed projection)."""
    seg = x[start:stop]
    n = np.arange(start, stop)
    w = np.hanning(len(seg))
    return float(2 * abs(np.sum(seg * w * np.exp(-2j * np.pi * f * n / RATE))) / np.sum(w))


def peak_hz(x, low, high, start, stop):
    seg = x[start:stop] * np.hanning(stop - start)
    size = 16 * len(seg)
    spectrum = np.abs(np.fft.rfft(seg, size))
    f = np.fft.rfftfreq(size, 1 / RATE)
    band = np.flatnonzero((f >= low) & (f <= high))
    i = band[np.argmax(spectrum[band])]
    a, b, c = np.log(spectrum[i - 1:i + 2] + 1e-30)
    return float(f[i] + .5 * (a - c) / (a - 2 * b + c) * (f[1] - f[0]))


def envelope_db(x, f, starts, length):
    return np.array([db(amplitude(x, f, s, s + length)) for s in starts])


def t60_from(times, levels_db):
    return -60.0 / np.polyfit(times, levels_db, 1)[0]


def tukey(x, alpha):
    x = np.asarray(x, dtype=float)
    out = np.where((x > 0) & (x < 1), 1.0, 0.0)
    if alpha <= 1e-9:
        return out
    edge = alpha / 2
    rise = (x > 0) & (x < edge)
    fall = (x > 1 - edge) & (x < 1)
    out[rise] = .5 * (1 - np.cos(np.pi * x[rise] / edge))
    out[fall] = .5 * (1 - np.cos(np.pi * (1 - x[fall]) / edge))
    return out


def grain_spans(y, threshold=1e-6, hold=240):
    """(start, stop) sample spans where isolated grains sound (silence between them): the envelope is |y| held over 5 ms
    so a grain is not split at its waveform's zero crossings."""
    a = np.abs(y)
    held = np.copy(a)
    for k in range(1, hold):
        held[k:] = np.maximum(held[k:], a[:-k])
    loud = held > threshold
    edges = np.flatnonzero(np.diff(loud.astype(int)))
    starts, stops = edges[::2] + 1, edges[1::2] + 1
    if loud[0]:
        starts = np.r_[0, starts]
    return list(zip(starts[:len(stops)], stops))


def source(p, which):
    path = p.directory / f'source-{which}.f32'
    meta = p.call(dict(mode='source', source=which, sampleRate=RATE, output=str(path)))
    data = np.fromfile(path, dtype='<f4').astype(np.float64)
    path.unlink()
    return data, meta


def specs(p, report):
    meta = p.call(dict(mode='specs'))
    rows = {r['id']: r for r in meta['specs']}
    check(meta['parameterCount'] == 16 == len(rows) and all(r['minimum'] <= r['initial'] <= r['maximum'] for r in rows.values())
          and rows['source']['choices'] == SOURCES and rows['size']['unit'] == 'ms' and rows['density']['unit'] == '/s'
          and rows['detune']['unit'] == 'cent' and meta['sources'] == SOURCES and meta['polyphony'] == 16 and meta['maxGrains'] == 768,
          '16 parameters in physical units, seven sources, 16 notes, at most 768 grains', report, count=meta['parameterCount'])
    presets = p.call(dict(mode='presets'))
    check(len(presets['presets']) == 10 and not presets['problems'], 'ten factory sounds, all values valid', report, count=len(presets['presets']))
    bad = p.call(dict(mode='render', frames=100, parameters={'density': 500}), expect_ok=False)
    check(bad.returncode != 0 and 'out of range' in (bad.stdout + bad.stderr), 'out-of-range values are refused', report)


def sources(p, report):
    sine, meta = source(p, 0)
    f = peak_hz(sine, 250, 270, 0, at(2))
    check(meta['length'] == at(SOURCE_SECONDS) and abs(f / ROOT_HZ - 1) < 1e-5 and abs(np.max(np.abs(sine)) - .5) < 1e-6,
          'the sine source is C4 (261.63 Hz), 4 s long, peak 0.5', report, measured_hz=f)
    sweep, _ = source(p, 1)
    measured = {}
    for u in [.1, .25, .5, .75, .9]:
        c = at(u * SOURCE_SECONDS)
        expected = SWEEP_LOW * SWEEP_RATIO ** u
        measured[u] = (round(peak_hz(sweep, expected * .9, expected * 1.1, c - 1024, c + 1024), 2), round(expected, 2))
    check(all(abs(a / b - 1) < .003 for a, b in measured.values()), 'the sweep is at 130.81 * 8^u Hz at position u', report, hz=measured)
    peaks = {SOURCES[i]: round(float(np.max(np.abs(source(p, i)[0]))), 4) for i in range(6)}
    check(all(abs(v - .5) < 1e-4 for v in peaks.values()), 'every built-in source peaks at 0.5', report, peaks=peaks)


def timing(p, report):
    y, _ = p.render([on(60)], 1.3, {'source': 0, 'density': 4, 'size': 100, 'shape': 100})
    spans = grain_spans(y[:, 0])
    starts = np.array([a for a, _ in spans])
    lengths = np.array([b - a for a, b in spans]) - 240   # the 5 ms hold of the detector
    check(len(spans) >= 5 and np.all(np.abs(np.diff(starts[1:]) - RATE / 4) <= 1) and np.all(starts[1:] % (RATE // 4) <= 1)
          and np.all(np.abs(lengths - at(.1)) <= 60),
          'grains start every 1 / density (4 per second) and last size ms (100)', report, starts=starts[:6].tolist(), lengths=lengths[:6].tolist())
    seg = y[starts[1]:starts[1] + at(.1), 0]
    expected = tukey((np.arange(len(seg)) + .5) / at(.1), 1.0)
    env = np.abs(seg) / np.max(np.abs(seg))
    carrier = np.abs(np.sin(2 * np.pi * ROOT_HZ * np.arange(len(seg)) / RATE + np.angle(np.sum(seg * np.exp(-2j * np.pi * ROOT_HZ * np.arange(len(seg)) / RATE))) + np.pi / 2))
    shape_error = float(np.max(np.abs(np.abs(seg) / (np.max(np.abs(seg)) + 1e-12) - expected * carrier / np.max(expected * carrier))))
    check(shape_error < .03 and env.max() > 0, 'a grain is the source under a Hann window (shape 100 %)', report, max_error=shape_error)
    y, _ = p.render([on(60)], 1.3, {'source': 0, 'density': 4, 'size': 100, 'shape': 40})
    a, b = grain_spans(y[:, 0])[1]
    seg = np.abs(y[a:b, 0])
    middle = seg[int(.3 * len(seg)):int(.7 * len(seg))]
    check(abs(np.max(middle) / np.max(seg) - 1) < .01 and np.max(seg[:int(.05 * len(seg))]) < .6 * np.max(seg),
          'shape 40 %: a Tukey window, flat in the middle, tapered over the outer 20 % each side', report)
    y, _ = p.render([on(60)], 4.2, {'source': 0, 'density': 4, 'size': 60, 'jitter': 100})
    gaps = np.diff([a for a, _ in grain_spans(y[:, 0])]) / (RATE / 4)
    check(len(gaps) >= 10 and gaps.min() >= .5 - 1e-3 and gaps.max() <= 1.5 + 1e-3 and gaps.std() > .15,
          'jitter 100 %: each interval is 1 / density * (1 + (u - 0.5)), between 0.5x and 1.5x', report, gaps=np.round(gaps, 3).tolist())


def reading(p, report):
    measured = {}
    for position in [10, 30, 60, 85]:
        y, _ = p.render([on(60)], 1.0, {'source': 1, 'position': position, 'size': 80, 'density': 5})
        a, b = grain_spans(y[:, 0])[1]
        expected = SWEEP_LOW * SWEEP_RATIO ** (position / 100)
        measured[position] = (round(peak_hz(y[:, 0], expected * .8, expected * 1.25, a, b), 1), round(expected, 1))
    check(all(abs(a / b - 1) < .02 for a, b in measured.values()), 'a grain reads the source around position (the sweep at 130.81 * 8^p)', report, hz=measured)
    y, _ = p.render([on(60)], 2.2, {'source': 1, 'position': 0, 'scan': 25, 'size': 80, 'density': 5})
    spans = grain_spans(y[:, 0])
    got = []
    for a, b in spans[1:9]:
        t = a / RATE   # the grain was spawned at its first sample
        expected = SWEEP_LOW * SWEEP_RATIO ** (.25 * t)
        got.append(peak_hz(y[:, 0], expected * .8, expected * 1.25, a, b) / expected)
    check(len(got) >= 6 and max(abs(g - 1) for g in got) < .02, 'scan 25 %/s moves the read centre by a quarter of the source per second', report,
          ratios=[round(g, 4) for g in got])
    spread_hz = {}
    for spray in [0, 100]:
        y, _ = p.render([on(60)], 4.0, {'source': 1, 'position': 50, 'spray': spray, 'size': 80, 'density': 5})
        fs = [peak_hz(y[:, 0], 100, 1200, a, b) for a, b in grain_spans(y[:, 0])[1:15]]
        spread_hz[spray] = (round(float(np.std(np.log2(fs))), 3), round(float(min(fs)), 1), round(float(max(fs)), 1))
    check(spread_hz[0][0] < .01 and spread_hz[100][0] > .4 and spread_hz[100][1] >= SWEEP_LOW * .97 and spread_hz[100][2] <= SWEEP_LOW * 8 * 1.03,
          'spray 100 % scatters the read centre over the whole source (one note, many pitches of the sweep)', report, octave_std_min_max=spread_hz)


def playback(p, report):
    # measured inside single grains: regular overlapping grains of one segment make a comb at the grain rate (the
    # spectrum's peak then sits on the nearest multiple of the density), which is the cloud's sound, not the grain's pitch
    measured = {}
    for note, pitch in [(69, 0), (60, 7), (48, 0), (72, -12)]:
        y, _ = p.render([on(note)], 1.2, {'source': 0, 'size': 200, 'density': 4, 'pitch': pitch, 'shape': 40})
        expected = ROOT_HZ * 2 ** ((note - 60 + pitch) / 12)
        a, b = grain_spans(y[:, 0])[1]
        measured[f'{note}{pitch:+d}'] = round(1200 * np.log2(peak_hz(y[:, 0], expected * .95, expected * 1.05, a, b) / expected), 3)
    check(all(abs(c) < 1 for c in measured.values()), 'grains play at 2^((note - 60 + pitch) / 12): C4 is the source pitch', report, cents_off=measured)
    cents = {}
    for detune in [0, 100]:
        y, _ = p.render([on(60)], 4.0, {'source': 0, 'size': 150, 'density': 5, 'detune': detune})
        values = [1200 * np.log2(peak_hz(y[:, 0], 240, 285, a, b) / ROOT_HZ) for a, b in grain_spans(y[:, 0])[1:18]]
        cents[detune] = (round(float(min(values)), 2), round(float(max(values)), 2), round(float(np.std(values)), 2))
    check(abs(cents[0][0]) < .5 and abs(cents[0][1]) < .5 and cents[100][0] >= -51 and cents[100][1] <= 51 and cents[100][2] > 15,
          'detune 100 cents: each grain within +-50 cents (uniform); detune 0: all exact', report, cents_min_max_std=cents)
    y, _ = p.render([on(60)], 2.0, {'source': 0, 'size': 100, 'density': 4, 'spread': 0})
    z, _ = p.render([on(60)], 2.0, {'source': 0, 'size': 100, 'density': 4, 'spread': 100})
    power = float(np.max(np.abs(z[:, 0] ** 2 + z[:, 1] ** 2 - 2 * y[:, 0] ** 2)))
    pans = [np.sum(z[a:b, 1] ** 2) / (np.sum(z[a:b, 0] ** 2) + np.sum(z[a:b, 1] ** 2)) for a, b in grain_spans(z[:, 0] + z[:, 1])]
    check(power < 1e-5 and np.allclose(y[:, 0], y[:, 1]) and np.std(pans) > .15,
          'spread pans each grain at constant power (spread 0: centred)', report, power_error=power, right_share=[round(v, 2) for v in pans[:8]])


def level(p, report):
    rms = {}
    for density, size in [(10, 100), (100, 100), (50, 400), (200, 100)]:
        y, _ = p.render([on(60)], 3.0, {'source': 5, 'size': size, 'density': density, 'jitter': 50, 'spray': 100})
        rms[f'{density}/s x {size} ms'] = round(db(np.sqrt(np.mean(y[at(1):at(3), 0] ** 2))), 2)
    values = list(rms.values())
    check(max(values) - min(values) < 2.0, 'overlap normalisation 1 / sqrt(density * size): the cloud keeps its loudness', report, rms_db=rms)
    base, _ = p.render([on(60), on(64, .1, .7)], 1.0, {'source': 2})
    for v, s in [(.5, 1.0), (.5, 2.0), (.25, 1.0)]:
        y, _ = p.render([on(60, 0, v)], 1.0, {'source': 2, 'velocity': s})
        ref, _ = p.render([on(60)], 1.0, {'source': 2, 'velocity': s})
        ratio = float(np.max(np.abs(y)) / np.max(np.abs(ref)))
        assert abs(ratio - v ** s) < 1e-4, (v, s, ratio)
    check(True, 'level follows h = v^sensitivity exactly (the same grains, scaled)', report)
    y, _ = p.render([on(60), off(60, 1.0)], 2.4, {'source': 5, 'size': 60, 'density': 120, 'spray': 100, 'jitter': 50, 'release': 500})
    starts = np.arange(at(1.05), at(1.4), at(.05))
    levels = np.array([db(np.sqrt(np.mean(y[s:s + at(.05), 0] ** 2))) for s in starts])
    t60 = t60_from((starts + at(.025)) / RATE, levels)
    check(abs(t60 / .5 - 1) < .12, 'the release falls 60 dB in release ms', report, t60_s=float(t60))
    y, _ = p.render([on(60)], 1.6, {'source': 0, 'size': 50, 'density': 8, 'attack': 1000})
    peaks, expected = [], []
    for a, b in grain_spans(y[:, 0])[1:8]:
        peaks.append(np.max(np.abs(y[a:b, 0])))
        expected.append(min(1.0, (a + at(.025)) / RATE / 1.0))   # the envelope at the grain's middle (the window peak)
    ratios = np.array(peaks) / np.array(expected)
    check(np.std(ratios) / np.mean(ratios) < .03, 'the attack rises linearly over attack ms (isolated grains scale with it)', report,
          ratios=[round(float(r), 4) for r in ratios])
    chord = [on(n) for n in [48, 55, 64]]
    plain, _ = p.render(chord, .8, {'source': 2})
    toned, _ = p.render(chord, .8, {'source': 2, 'tone': 6})
    g = np.tan(np.pi * 2000 / RATE); g = g / (1 + g)
    amount, out = 10 ** (6 / 20) - 1, np.zeros_like(plain)
    for c in range(2):
        state = 0.0
        for i, x in enumerate(plain[:, c]):
            v = (x - state) * g; low = v + state; state = low + v
            out[i, c] = x + amount * (x - low)
    check(np.max(np.abs(out - toned)) < 2e-6, 'tone: a 2 kHz first-order treble shelf, sample for sample', report, max_error=float(np.max(np.abs(out - toned))))
    quiet, _ = p.render(chord, .8, {'source': 2, 'gain': -12})
    check(np.allclose(quiet, plain * 10 ** (-12 / 20), atol=1e-6), 'output gain scales the signal exactly', report)


def imported(p, report):
    y, meta = p.render([on(60)], 1.0, {'source': 6, 'size': 200, 'density': 20}, loaded={'hz': 1000, 'seconds': 2, 'rate': 44100})
    f = peak_hz(y[:, 0], 900, 1100, at(.2), at(1.0))
    check(abs(f / 1000 - 1) < 2e-4 and abs(meta['sourceSeconds'] - 2) < 1e-3,
          'imported audio is resampled to the engine rate: a 1 kHz file at 44.1 kHz plays 1 kHz on C4', report, measured_hz=f, seconds=meta['sourceSeconds'])
    y, _ = p.render([on(60)], .5, {'source': 6})
    check(np.max(np.abs(y)) == 0, 'the imported source without a file is silent', report)


def behaviour(p, report):
    many = [on(36 + i, i * .005) for i in range(20)]
    _, meta = p.render(many, .6, {'source': 2, 'release': 2000})
    check(len(meta['sounding']) == 16 and meta['maxVoices'] <= 16, '20 notes: the oldest are replaced, 16 sound', report, sounding=len(meta['sounding']))
    _, meta = p.render([on(36 + i) for i in range(16)], 1.5, {'source': 2, 'density': 200, 'size': 1000})
    check(meta['maxGrains'] <= 768, 'the cloud never exceeds 768 grains', report, max_grains=meta['maxGrains'])
    a, _ = p.render([on(60), on(64, .1, .7), off(60, .3)], .8, {'jitter': 80, 'spray': 50, 'detune': 40, 'spread': 100})
    b, _ = p.render([on(60), on(64, .1, .7), off(60, .3)], .8, {'jitter': 80, 'spray': 50, 'detune': 40, 'spread': 100})
    check(np.array_equal(a, b), 'renders repeat sample for sample (seeded randomness)', report)
    y, meta = p.render([on(60), dict(frame=at(.2), type='panic')], .4)
    check(np.max(np.abs(y[at(.21):, :])) == 0 and meta['activeVoicesAtEnd'] == 0, 'panic silences everything at once', report)
    _, meta = p.render([on(60), on(60, .1, 0.0)], .9, {'release': 50, 'size': 30})
    check(meta['activeVoicesAtEnd'] == 0, 'a note-on with velocity 0 releases the note', report)
    _, meta = p.render([pedal(True, 0), on(60, .01), off(60, .05), dict(frame=at(.2), type='allOff')], .9, {'release': 50, 'size': 30})
    check(meta['activeVoicesAtEnd'] == 0 and not meta['pedal'], 'all notes off releases every key and lifts the pedal', report)
    _, meta = p.render([on(60, 0, 1.0), on(67, 0, .5)], .5)
    levels = dict((n, l) for n, l in meta['sounding'])
    check(set(levels) == {60, 67} and levels[67] < levels[60] <= 1, 'key lights report each sounding note with its level', report, sounding=meta['sounding'])


def kits(p, report):
    names = [x['name'] for x in p.call(dict(mode='presets'))['presets']]
    phrase = [on(n, 0, .9) for n in [48, 55, 60, 64]] + [on(n, .5 + i * .3, .7) for i, n in enumerate([72, 74, 76])]
    peaks = {}
    for name in names:
        _, meta = p.render(phrase, 3.0, None, flat=False, preset=name)
        peaks[name] = round(db(meta['peak']), 1)
    check(all(-30 < v < -2 for v in peaks.values()), 'every factory sound plays a chord and a line with headroom (peak below -2 dBFS)', report, peaks_dbfs=peaks)
    _, meta = p.render([on(36 + 2 * i, i * .01) for i in range(16)], 1.5, {'source': 2, 'density': 40, 'size': 250})
    check(meta['blockMicrosMedian'] < .25 * meta['blockMicrosBudget'], '16 notes of a dense cloud take under 25 % of the real-time budget', report,
          median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'], grains=meta['maxGrains'])


GROUPS = dict(specs=specs, sources=sources, timing=timing, reading=reading, playback=playback, level=level, imported=imported,
              behaviour=behaviour, kits=kits)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-granular.json')
    args = parser.parse_args()
    player, results, failed = Player(), {}, []
    try:
        for name in args.only.split(','):
            report = []
            try:
                GROUPS[name](player, report)
            except Exception:
                failed.append(name)
                report.append(dict(error=traceback.format_exc()))
            results[name] = report
            print(f"{'FAIL' if name in failed else 'ok  '} {name}: " + '; '.join(
                f"{r['check']}" + ('' if r.get('passed', True) else ' [FAILED]') for r in report if 'check' in r), flush=True)
    finally:
        player.close()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failed:
        for name in failed:
            print(results[name][-1].get('error', ''))
        sys.exit(1)
    print('all granular checks passed')


if __name__ == '__main__':
    main()
