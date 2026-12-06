"""Acceptance tests for the physical-model instrument (afm_physmod).

Renders the production PhysModEngine through the AFMBuiltinDSPTest fixture and checks it against the laws stated in
src/PhysModDSP.h, each recomputed here independently with numpy: exact string tuning (loss filter + allpass phase
delays), the fundamental's T60 and each harmonic's loss through H(z) = (1 - S) + S z^-1, the ideal pluck
(harmonic k ~ sin(k pi beta) / k^2, the k beta whole harmonics missing) and the pick's low-pass, the struck materials'
mode ratios and levels with the half-sine mallet spectrum and the strike-position weights, mode T60 ~ r^-alpha, the
release, the body resonances, the treble shelf, constant-power spread, the velocity law, polyphony, re-strikes,
repeatability, stability and every factory sound.

    python tests/test_builtin_physmod.py [--only group,group]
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
FLAT = {'gain': 0, 'body': 0, 'spread': 0}   # unity gain, no body, centred
MATERIALS = {
    0: [(1, 1), (4, .45), (10, .2)],
    1: [(1, 1), (2.756, .7), (5.404, .5), (8.933, .35), (13.344, .25)],
    2: [(.5, .45), (1, 1), (1.2, .7), (1.5, .5), (2, .8), (2.5, .35), (3, .25)],
    3: [(1, 1), (1.594, .8), (2.136, .65), (2.296, .55), (2.653, .45), (2.918, .4), (3.156, .35)],
}
BODY = [(98, 12, 2), (204, 10, 1.5), (412, 8, 1)]


class Player:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-physmod-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def call(self, request, expect_ok=True):
        self.index += 1
        path = self.directory / f'request-{self.index}.json'
        path.write_text(json.dumps(dict(type='afm_physmod', **request), ensure_ascii=False), encoding='utf8')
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


def loss(S, w):
    return np.sqrt((1 - S) ** 2 + S ** 2 + 2 * S * (1 - S) * np.cos(w))


def loop_gain(note, decay, damping):
    """The string's loop gain g and loss-filter coefficient S for a note (law in PhysModDSP.h)."""
    f0, S = hz(note), damping / 200
    t60 = decay * 2 ** (-(note - 60) / 24)
    rho = 10 ** (-3 / (t60 * f0))
    return min(.99999, rho / loss(S, 2 * np.pi * f0 / RATE)), S


def string_t60(note, k, decay, damping):
    f0 = hz(note)
    g, S = loop_gain(note, decay, damping)
    return -3 / (f0 * np.log10(g * loss(S, 2 * np.pi * k * f0 / RATE)))


def pulse_spectrum(hardness, velocity, f):
    """|F(f)| / F(0) of the mallet's discrete half-sine force (contact 0.5 + 7.5 (1 - he) ms)."""
    he = hardness / 100 * (.6 + .4 * velocity)
    n = max(1, int(round((.5 + 7.5 * (1 - he)) * .001 * RATE)))
    m = np.arange(n)
    force = np.sin(np.pi * (m + .5) / n)
    return abs(np.sum(force * np.exp(-2j * np.pi * f * m / RATE))) / np.sum(force)


def body_gain(f, amount):
    total = 1 + 0j
    for fc, q, weight in BODY:
        k, g = 1 / q, np.tan(np.pi * fc / RATE)
        s = 1j * np.tan(np.pi * f / RATE) / g   # bilinear transform with prewarping: the TPT band-pass exactly
        total += amount * weight * k * s / (s * s + k * s + 1)
    return abs(total)


def specs(p, report):
    meta = p.call(dict(mode='specs'))
    rows = {r['id']: r for r in meta['specs']}
    check(meta['parameterCount'] == 13 == len(rows) and all(r['minimum'] <= r['initial'] <= r['maximum'] for r in rows.values())
          and rows['model']['choices'] == ['拨弦', '敲击'] and rows['material']['choices'] == ['木琴', '金属条', '钟', '鼓膜']
          and rows['decay']['unit'] == 's' and rows['release']['unit'] == 'ms' and rows['tune']['unit'] == 'cent',
          '13 parameters in physical units, defaults in range, model and material choices', report, count=meta['parameterCount'])
    tables = {i: [tuple(m) for m in row['modes']] for i, row in enumerate(meta['materials'])}
    check(tables == MATERIALS and [tuple(b) for b in meta['body']] == BODY and meta['polyphony'] == 32,
          'mode tables (tuned bar 1:4:10, free bar, Hemony bell, membrane Bessel zeros) and body resonances as documented', report)
    presets = p.call(dict(mode='presets'))
    check(len(presets['presets']) == 10 and not presets['problems'] and {x['category'] for x in presets['presets']} == {'拨弦', '敲击'},
          'ten factory sounds, all values valid', report, count=len(presets['presets']))
    bad = p.call(dict(mode='render', frames=100, parameters={'position': 60}), expect_ok=False)
    check(bad.returncode != 0 and 'out of range' in (bad.stdout + bad.stderr), 'out-of-range values are refused', report)


def pitch(p, report):
    measured = {}
    for n in [40, 52, 64, 76, 88, 96]:
        for damping in [0, 100]:
            y, _ = p.render([on(n)], .7, {'decay': 20, 'damping': damping, 'hardness': 20})
            f = peak_hz(y[:, 0], hz(n) * .97, hz(n) * 1.03, at(.1), at(.7))
            measured[f'{n} d{damping}'] = round(1200 * np.log2(f / hz(n)), 3)
    check(all(abs(c) < .5 for c in measured.values()), 'the string is in tune within half a cent at any damping (allpass phase delay exact)',
          report, cents_off=measured)
    y, _ = p.render([on(69)], .7, {'tune': 50, 'decay': 20})
    f = peak_hz(y[:, 0], 440, 470, at(.1), at(.7))
    check(abs(1200 * np.log2(f / hz(69, 50))) < .5, 'tune +50 cents', report, measured_hz=f, expected_hz=hz(69, 50))


def string_decay(p, report):
    results = {}
    for note, damping, k in [(48, 0, 1), (60, 40, 1), (72, 80, 1), (48, 60, 3), (60, 60, 4), (55, 100, 2)]:
        y, _ = p.render([on(note)], 2.5, {'decay': 3, 'damping': damping, 'hardness': 100, 'position': 13})
        expected = string_t60(note, k, 3, damping)
        span = min(2.3, max(.3, expected * .6))
        starts = np.arange(at(.15), at(.15 + span), at(span / 12))
        got = t60_from((starts + at(.05) / 2) / RATE, envelope_db(y[:, 0], k * hz(note), starts, at(.05)))
        results[f'{note} d{damping} h{k}'] = (round(float(got), 3), round(float(expected), 3))
    check(all(abs(a / b - 1) < .06 for a, b in results.values()),
          'harmonic k falls 60 dB in -3 / (f0 log10(g |H(k w0)|)); the fundamental in decay * 2^-((n-60)/24)', report, t60_s=results)
    y, _ = p.render([on(57), off(57, .4)], .8, {'decay': 8, 'release': 200, 'hardness': 30})
    starts = np.arange(at(.45), at(.7), at(.025))
    got = t60_from((starts + at(.0125)) / RATE, envelope_db(y[:, 0], hz(57), starts, at(.025)))
    check(abs(got / .2 - 1) < .06, 'releasing the key damps the string with the release T60', report, t60_s=float(got))


def pluck(p, report):
    note, beta = 60, .25
    f0 = hz(note)
    y, _ = p.render([on(note)], .4, {'decay': 20, 'damping': 0, 'hardness': 100, 'position': beta * 100})
    window = (at(.02), at(.12))
    level = {k: amplitude(y[:, 0], k * f0, *window) for k in range(1, 9)}
    law = {k: abs(np.sin(k * np.pi * beta)) / k ** 2 for k in level}
    rel = {k: round(db(level[k] / level[1]) - db(law[k] / law[1]), 2) for k in level if law[k] > 1e-9}
    notched = db(level[4] / level[3])
    check(all(abs(v) < .5 for v in rel.values()) and notched < -40,
          'pluck at beta: harmonic k ~ sin(k pi beta) / k^2 (the 4th and 8th missing at 25 %)', report, deviation_db=rel, h4_vs_h3_db=float(notched))
    centroid = {}
    for hardness in [0, 50, 100]:
        y, _ = p.render([on(48)], .3, {'decay': 20, 'damping': 0, 'hardness': hardness, 'position': 13})
        amps = np.array([amplitude(y[:, 0], k * hz(48), at(.02), at(.12)) for k in range(1, 13)])
        centroid[hardness] = round(float(np.sum(np.arange(1, 13) * amps) / np.sum(amps)), 3)
    check(centroid[0] < centroid[50] < centroid[100], 'a harder pick is brighter (spectral centroid in harmonics)', report, centroid=centroid)
    he, fc = .3 * (.6 + .4), hz(48) * 2 ** (8 * .3)
    a = np.exp(-2 * np.pi * fc / RATE)
    lp = lambda f: (1 - a) ** 2 / abs(1 - a * np.exp(-2j * np.pi * f / RATE)) ** 2   # zero-phase: forward and backward
    y, _ = p.render([on(48)], .3, {'decay': 20, 'damping': 0, 'hardness': 30, 'position': 13})
    k2 = db(amplitude(y[:, 0], 2 * hz(48), at(.02), at(.12)) / amplitude(y[:, 0], hz(48), at(.02), at(.12)))
    law2 = db(abs(np.sin(2 * np.pi * .13)) / 4 / abs(np.sin(np.pi * .13)) * lp(2 * hz(48)) / lp(hz(48)))
    check(abs(k2 - law2) < 1.5 and he > 0, 'the pick rounds the pluck: a zero-phase one-pole at f0 * 2^(8 he)', report, h2_db=float(k2), law_db=float(law2))


def strike(p, report):
    results = {}
    for material, table in MATERIALS.items():
        for hardness in [100, 25]:
            note, position = 48, 13
            y, _ = p.render([on(note)], .6, {'model': 1, 'material': material, 'decay': 20, 'damping': 0, 'hardness': hardness, 'position': position})
            f0 = hz(note)
            expected, measured, freqs = [], [], []
            for k, (ratio, level) in enumerate(table):
                f = ratio * f0
                weight = abs(np.sin(np.pi * (k + 1) * position / 100))
                expected.append(level * weight * pulse_spectrum(hardness, 1, f))
                measured.append(amplitude(y[:, 0], f, at(.05), at(.55)))
                freqs.append(peak_hz(y[:, 0], f * .985, f * 1.015, at(.05), at(.55)) / f - 1 if expected[-1] > .05 else 0.0)
            ref = int(np.argmax(expected))
            dev = [round(db(m / measured[ref]) - db(e / expected[ref]), 2) for m, e in zip(measured, expected) if e / expected[ref] > .03]
            results[f'm{material} h{hardness}'] = dev
            assert max(abs(x) for x in freqs) < 1e-3, ('mode frequency', material, freqs)
    check(all(abs(x) < 1.2 for dev in results.values() for x in dev),
          'struck modes ring at r_k f0 with a_k |sin(pi k p)| |F(f_k)| / F(0) (half-sine mallet)', report, deviation_db=results)
    y, _ = p.render([on(48)], .6, {'model': 1, 'material': 0, 'decay': 20, 'damping': 0, 'hardness': 100, 'position': 50})
    second = db(amplitude(y[:, 0], 4 * hz(48), at(.05), at(.55)) / amplitude(y[:, 0], hz(48), at(.05), at(.55)))
    check(second < -40, 'a centre strike (50 %) leaves out the even modes', report, mode2_db=float(second))
    t60 = {}
    for k, ratio in [(0, 1), (1, 4)]:
        y, _ = p.render([on(48)], 2.0, {'model': 1, 'material': 0, 'decay': 6, 'damping': 50, 'hardness': 100, 'position': 13})
        expected = 6 * 2 ** (12 / 24) * ratio ** -1.0
        span = min(1.6, expected * .5)
        starts = np.arange(at(.1), at(.1 + span), at(span / 10))
        got = t60_from((starts + at(.04) / 2) / RATE, envelope_db(y[:, 0], ratio * hz(48), starts, at(.04)))
        t60[ratio] = (round(float(got), 3), round(float(expected), 3))
    check(all(abs(a / b - 1) < .06 for a, b in t60.values()), 'mode T60 = T60 * r^-alpha, alpha = 2 * damping', report, t60_s=t60)
    y, _ = p.render([on(57), off(57, .3)], .7, {'model': 1, 'decay': 8, 'release': 150, 'hardness': 100})
    starts = np.arange(at(.33), at(.5), at(.02))
    got = t60_from((starts + at(.01)) / RATE, envelope_db(y[:, 0], hz(57), starts, at(.02)))
    check(abs(got / .15 - 1) < .06, 'releasing a struck note damps it with the release T60', report, t60_s=float(got))


def output(p, report):
    results = {}
    for note in [43, 55, 67]:
        base, _ = p.render([on(note)], .5, {'decay': 10, 'hardness': 30})
        y, _ = p.render([on(note)], .5, {'decay': 10, 'hardness': 30, 'body': 100})
        got = db(amplitude(y[:, 0], hz(note), at(.2), at(.5))) - db(amplitude(base[:, 0], hz(note), at(.2), at(.5)))
        results[note] = (round(got, 3), round(db(body_gain(hz(note), 1)), 3))
    check(all(abs(a - b) < .1 for a, b in results.values()), 'body: y = x + body * sum(w_i BP_i(x)) at 98, 204, 412 Hz', report, gain_db=results)
    def shelf(f, gain_db):
        ratio = np.tan(np.pi * f / RATE) / np.tan(np.pi * 2000 / RATE)
        return db(abs(1 + (10 ** (gain_db / 20) - 1) * (1 - 1 / (1 + 1j * ratio))))
    results = {}
    for note, gain in [(84, 9), (96, -6), (60, 6)]:
        base, _ = p.render([on(note)], .5, {'decay': 10, 'hardness': 20})
        y, _ = p.render([on(note)], .5, {'decay': 10, 'hardness': 20, 'tone': gain})
        got = db(amplitude(y[:, 0], hz(note), at(.2), at(.5))) - db(amplitude(base[:, 0], hz(note), at(.2), at(.5)))
        results[f'{note} {gain:+d} dB'] = (round(got, 3), round(shelf(hz(note), gain), 3))
    check(all(abs(a - b) < .05 for a, b in results.values()), 'tone: a first-order treble shelf at 2 kHz', report, gain_db=results)
    results = {}
    for note in [60, 72, 96, 30]:
        y, _ = p.render([on(note)], .4, {'decay': 10, 'spread': 100})
        l, r = amplitude(y[:, 0], hz(note), at(.1), at(.4)), amplitude(y[:, 1], hz(note), at(.1), at(.4))
        angle = (np.clip((note - 60) / 36, -1, 1) + 1) * np.pi / 4
        results[note] = (round(float(np.hypot(l, r)), 5), round(float(np.arctan2(r, l)), 4), round(float(angle), 4))
    mono, _ = p.render([on(72)], .4, {'decay': 10})
    power = float(np.hypot(amplitude(mono[:, 0], hz(72), at(.1), at(.4)), amplitude(mono[:, 1], hz(72), at(.1), at(.4))))
    check(all(abs(a - b) < 2e-3 for _, a, b in results.values()) and abs(results[72][0] / power - 1) < 1e-3,
          'spread pans each note at constant power by (note - 60) / 36', report, pan=results)
    chord = [on(n) for n in [48, 55, 64]]
    loud, _ = p.render(chord, .4)
    quiet, _ = p.render(chord, .4, {'gain': -12})
    check(np.allclose(quiet, loud * 10 ** (-12 / 20), atol=1e-6), 'output gain scales the signal exactly', report)


def velocity(p, report):
    levels = {}
    for model in [0, 1]:
        base, _ = p.render([on(69)], .3, {'model': model, 'decay': 10, 'hardness': 100})
        reference = db(amplitude(base[:, 0], hz(69), at(.05), at(.3)))
        for v, s in [(.5, 1.0), (.5, 2.0), (.25, 1.0), (.5, 0.0)]:
            # hardness 100 still depends on velocity (he = hardness (0.6 + 0.4 v)): compare the fundamental only
            y, _ = p.render([on(69, 0, v)], .3, {'model': model, 'decay': 10, 'hardness': 100, 'velocity': s})
            got = db(amplitude(y[:, 0], hz(69), at(.05), at(.3))) - reference
            if model == 1:
                got -= db(pulse_spectrum(100, v, hz(69)) / pulse_spectrum(100, 1, hz(69)))
            levels[f'{"pluck" if model == 0 else "strike"} v{v} s{s}'] = (round(got, 3), round(db(v ** s if s > 0 else 1), 3))
    check(all(abs(a - b) < .25 for a, b in levels.values()), 'level follows h = v^sensitivity', report, levels_db=levels)


def behaviour(p, report):
    many = [on(36 + i, i * .005) for i in range(40)]
    _, meta = p.render(many, .6, {'decay': 20})
    check(len(meta['sounding']) == 32 and meta['maxVoices'] <= 48, '40 held notes: the oldest 8 fade, 32 keep sounding', report,
          sounding=len(meta['sounding']), max_voices=meta['maxVoices'])
    for model in [0, 1]:
        y, _ = p.render([on(60), on(60, .3)], .5, {'model': model, 'decay': 10})
        attack = np.abs(np.diff(y[:at(.02), 0])).max()
        typical = np.abs(np.diff(y[at(.2):at(.29), 0])).max()
        jumps = np.abs(np.diff(y[at(.29):at(.32), 0]))
        check(jumps.max() <= attack + typical, f'model {model}: re-striking crossfades (no jump beyond a fresh strike plus the old tone)',
              report, max_step=float(jumps.max()), attack_step=float(attack), typical_step=float(typical))
    a, _ = p.render([on(60), on(64, .1, .7), off(60, .3)], .5)
    b, _ = p.render([on(60), on(64, .1, .7), off(60, .3)], .5)
    check(np.array_equal(a, b), 'renders repeat sample for sample', report)
    y, meta = p.render([on(60), dict(frame=at(.2), type='panic')], .4)
    check(np.max(np.abs(y[at(.21):, :])) == 0 and meta['activeVoicesAtEnd'] == 0, 'panic silences everything at once', report)
    _, meta = p.render([on(60), on(60, .1, 0.0)], .6, {'release': 50})
    check(meta['activeVoicesAtEnd'] == 0, 'a note-on with velocity 0 releases the note', report)
    _, meta = p.render([pedal(True, 0), on(60, .01), on(64, .01), dict(frame=at(.1), type='allOff')], .6, {'release': 50})
    check(meta['activeVoicesAtEnd'] == 0 and not meta['pedal'], 'all notes off releases every key and lifts the pedal', report)
    _, meta = p.render([on(60, 0, 1.0), on(67, 0, .5)], .3, {'velocity': 1})
    levels = dict((n, l) for n, l in meta['sounding'])
    check(set(levels) == {60, 67} and levels[67] < levels[60] <= 1, 'key lights report each sounding note with its level', report, sounding=meta['sounding'])
    for damping in [0, 100]:
        y, _ = p.render([on(36), on(100)], 8.0, {'decay': 30, 'damping': damping, 'hardness': 100})
        first, last = float(np.sqrt(np.mean(y[at(.5):at(1.5), 0] ** 2))), float(np.sqrt(np.mean(y[at(7):at(8), 0] ** 2)))
        check(last < first, f'long strings stay stable (damping {damping}: no growth over 8 s)', report, first_rms=first, last_rms=last)


def kits(p, report):
    names = [x['name'] for x in p.call(dict(mode='presets'))['presets']]
    phrase = [on(n, 0, .9) for n in [48, 55, 60, 64]] + [on(n, .5 + i * .15, .7) for i, n in enumerate([72, 74, 76, 79])]
    peaks = {}
    for name in names:
        _, meta = p.render(phrase, 2.0, None, flat=False, preset=name)
        peaks[name] = round(db(meta['peak']), 1)
    check(all(-30 < v < -2 for v in peaks.values()), 'every factory sound plays a chord and a line with headroom (peak below -2 dBFS)', report, peaks_dbfs=peaks)
    for model in [0, 1]:
        held = [pedal(True, 0)] + [on(36 + 2 * i, i * .01) for i in range(32)]
        _, meta = p.render(held, 1.0, {'model': model, 'material': 2, 'decay': 20})
        check(meta['blockMicrosMedian'] < .25 * meta['blockMicrosBudget'], f'model {model}: 32 sounding notes take under 25 % of the real-time budget',
              report, median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'])


GROUPS = dict(specs=specs, pitch=pitch, string_decay=string_decay, pluck=pluck, strike=strike, output=output, velocity=velocity,
              behaviour=behaviour, kits=kits)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-physmod.json')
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
    print('all physical-model checks passed')


if __name__ == '__main__':
    main()
