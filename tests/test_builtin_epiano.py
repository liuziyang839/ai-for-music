"""Acceptance tests for the electric piano (afm_epiano).

Renders the production EPianoEngine through the AFMBuiltinDSPTest fixture and checks it against the laws stated in
src/EPianoDSP.h, each recomputed here independently with numpy: equal-tempered pitch with the cent tune, the pickup
laws (tine: Lorentzian field phi = 1/(1+y^2); reed: capacitive phi = 1/(1-y), soft-limited near the plate) harmonic by
harmonic, the bell partial at 6.267 f0 and its level and T60, T60 decay scaling with pitch, the damper and the sustain
pedal, the velocity law v^s, the first-order shelves, the tanh drive, both tremolo modes sample by sample, polyphony,
re-strikes, aliasing, repeatability and every factory sound.

    python tests/test_builtin_epiano.py [--only group,group]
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
FLAT = {'gain': 0}   # unity output gain (default -15 dB)
BELL_RATIO = 6.267
LORENTZ_MAX = 3 * np.sqrt(3) / 8


class Player:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-epiano-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def call(self, request, expect_ok=True):
        self.index += 1
        path = self.directory / f'request-{self.index}.json'
        path.write_text(json.dumps(dict(type='afm_epiano', **request), ensure_ascii=False), encoding='utf8')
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
    a, b, c = np.log(spectrum[i - 1:i + 2] + 1e-30)   # parabolic interpolation on the log spectrum
    return float(f[i] + .5 * (a - c) / (a - 2 * b + c) * (f[1] - f[0]))


def envelope_db(x, f, starts, length):
    """Amplitude of the f component (dB) in windows of `length` samples starting at each of `starts`."""
    return np.array([db(amplitude(x, f, s, s + length)) for s in starts])


def t60_from(times, levels_db):
    slope = np.polyfit(times, levels_db, 1)[0]
    return -60.0 / slope


def law(model, note, voicing, bark, velocity, sensitivity, decay, start, stop):
    """The pickup output the header states, for the fundamental alone (the bell gone), sample times start..stop."""
    t = np.arange(start, stop) / RATE
    e1 = 10 ** (-3 * t / (decay * 2 ** (-(note - 60) / 24)))
    theta = 2 * np.pi * hz(note) * t
    x, xd = e1 * np.sin(theta), e1 * np.cos(theta)
    h = velocity ** sensitivity if sensitivity > 0 else 1.0
    v, b = voicing / 100, bark / 100
    if model == 'tine':
        rest, swing_max = 1.2 * v, .02 + 1.48 * b
        y = rest + swing_max * h * x
        return 2 * y / (1 + y * y) ** 2 * swing_max * h * xd / (swing_max * LORENTZ_MAX)
    rest, swing_max = .4 * v, .02 + .78 * b
    y = rest + swing_max * h * x
    limited, slope = y.copy(), np.ones_like(y)
    over = y > .8
    tt = np.tanh((y[over] - .8) / .15)
    limited[over], slope[over] = .8 + .15 * tt, 1 - tt * tt
    return slope / (1 - limited) ** 2 * swing_max * h * xd * (1 - rest) ** 2 / swing_max


def specs(p, report):
    meta = p.call(dict(mode='specs'))
    rows = {r['id']: r for r in meta['specs']}
    check(meta['parameterCount'] == 16 == len(rows) and all(r['minimum'] <= r['initial'] <= r['maximum'] for r in rows.values())
          and rows['model']['choices'] == ['音叉', '簧片'] and rows['tremMode']['choices'] == ['声像', '音量']
          and rows['decay']['unit'] == 's' and rows['bellDecay']['unit'] == 'ms' and rows['tune']['unit'] == 'cent',
          '16 parameters in physical units, defaults in range, model and tremolo choices', report, count=meta['parameterCount'])
    models = meta['models']
    check([(m['low'], m['high']) for m in models] == [(28, 100), (33, 96)] and abs(meta['bellRatio'] - BELL_RATIO) < 1e-9 and meta['polyphony'] == 32,
          'keyboards: tine E1-E7 (73 keys), reed A1-C7 (64 keys); bell at 6.267 f0; 32 keys', report)
    presets = p.call(dict(mode='presets'))
    check(len(presets['presets']) == 10 and not presets['problems'] and {x['category'] for x in presets['presets']} == {'音叉', '簧片'},
          'ten factory sounds, all values valid', report, count=len(presets['presets']))
    bad = p.call(dict(mode='render', frames=100, parameters={'bark': 101}), expect_ok=False)
    check(bad.returncode != 0 and 'out of range' in (bad.stdout + bad.stderr), 'out-of-range values are refused', report)


def pitch(p, report):
    measured = {}
    for n in [28, 45, 69, 88, 100]:
        y, _ = p.render([on(n)], .8, {'bell': -60, 'bark': 0})
        f = peak_hz(y[:, 0], hz(n) * .9, hz(n) * 1.1, at(.2), at(.8))
        measured[n] = (round(f, 3), round(hz(n), 3))
    check(all(abs(f / ref - 1) < 2e-4 for f, ref in measured.values()), 'notes play at 440 * 2^((n - 69) / 12)', report, measured=measured)
    y, _ = p.render([on(69)], .8, {'tune': 50, 'bell': -60, 'bark': 0})
    f = peak_hz(y[:, 0], 400, 500, at(.2), at(.8))
    check(abs(f / hz(69, 50) - 1) < 2e-4, 'tune +50 cents raises every note by 2^(50/1200)', report, measured_hz=f, expected_hz=hz(69, 50))


def pickup(p, report):
    cases = [('tine', 40, 0, 1.0), ('tine', 40, 30, 1.0), ('tine', 40, 80, 1.0), ('tine', 40, 80, .5), ('tine', 15, 50, 1.0),
             ('reed', 0, 40, 1.0), ('reed', 35, 40, 1.0), ('reed', 55, 85, 1.0), ('reed', 35, 85, .6)]
    note, decay, start, stop = 69, 30.0, at(.25), at(.5)
    worst = {}
    for model, voicing, bark, velocity in cases:
        params = {'model': 1 if model == 'reed' else 0, 'voicing': voicing, 'bark': bark, 'bell': -60, 'bellDecay': 20, 'decay': decay}
        y, _ = p.render([on(note, 0, velocity)], .5, params)
        ref = law(model, note, voicing, bark, velocity, 1.5, decay, 0, at(.5))
        h1 = amplitude(ref, hz(note), start, stop)
        errors = []
        for k in range(1, 7):
            expected, got = amplitude(ref, k * hz(note), start, stop), amplitude(y[:, 0], k * hz(note), start, stop)
            if expected > h1 * 10 ** (-50 / 20):
                errors.append(abs(db(got) - db(expected)))
        worst[f'{model} v{voicing} b{bark} vel{velocity}'] = round(max(errors), 3)
    check(all(e < .3 for e in worst.values()), 'harmonics 1-6 follow the pickup law (tine Lorentzian, reed 1/(1-y)) within 0.3 dB', report,
          worst_db=worst)
    y, _ = p.render([on(note)], .5, {'voicing': 0, 'bark': 30, 'bell': -60, 'bellDecay': 20})
    h1, h2 = amplitude(y[:, 0], hz(note), start, stop), amplitude(y[:, 0], 2 * hz(note), start, stop)
    check(db(h2) - db(h1) > 20, 'a centred tine (voicing 0) loses its fundamental: the octave dominates', report, h2_over_h1_db=db(h2) - db(h1))
    ratios = []
    for velocity in [.25, .5, .75, 1.0]:
        y, _ = p.render([on(note, 0, velocity)], .5, {'bark': 60, 'bell': -60, 'bellDecay': 20})
        ratios.append(round(db(amplitude(y[:, 0], 2 * hz(note), start, stop)) - db(amplitude(y[:, 0], hz(note), start, stop)), 2))
    check(all(b > a for a, b in zip(ratios, ratios[1:])), 'harder strikes bark more: the 2nd harmonic rises against the 1st', report,
          h2_over_h1_db=ratios)


def bell(p, report):
    note = 60
    starts = np.arange(at(.01), at(.12), at(.005))
    length = at(.01)
    times = (starts + length / 2) / RATE
    y, meta = p.render([on(note)], .2, {'bark': 0, 'bell': -12, 'bellDecay': 400, 'decay': 30})
    fund = envelope_db(y[:, 0], hz(note), starts, length)
    partial = envelope_db(y[:, 0], BELL_RATIO * hz(note), starts, length)
    ratio_line = np.polyfit(times, partial - fund, 1)
    start_ratio = np.polyval(ratio_line, meta['latencySamples'] / RATE)
    bell_t60 = t60_from(times, partial)
    check(abs(start_ratio - (-12)) < .5, 'the bell partial starts at "bell" dB against the fundamental', report, start_db=float(start_ratio))
    check(abs(bell_t60 / .4 - 1) < .05, 'the bell decays with its own T60 (400 ms at middle C)', report, t60_s=float(bell_t60))
    y, _ = p.render([on(note, 0, .5)], .2, {'bark': 0, 'bell': -12, 'bellDecay': 400, 'decay': 30, 'velocity': 1})
    ratio_half = np.polyval(np.polyfit(times, envelope_db(y[:, 0], BELL_RATIO * hz(note), starts, length) - envelope_db(y[:, 0], hz(note), starts, length), 1),
                            meta['latencySamples'] / RATE)
    check(abs(ratio_half - (-12 + db(.5))) < .5, 'softer strikes ring less bell (bell level scales with the hammer)', report, start_db=float(ratio_half))
    y, _ = p.render([on(106)], .3, {'bark': 0, 'bell': 0, 'bellDecay': 1000})
    high = amplitude(y[:, 0], BELL_RATIO * hz(106), at(.02), at(.3))
    check(db(high) < -90, 'a bell above the output band is left out (no alias)', report, level_db=db(high))


def decay(p, report):
    measured = {}
    for n in [48, 60, 72]:
        y, _ = p.render([on(n)], 2.2, {'bark': 0, 'bell': -60, 'bellDecay': 20, 'decay': 4})
        starts = np.arange(at(.3), at(2.0), at(.1))
        measured[n] = t60_from((starts + at(.1) / 2) / RATE, envelope_db(y[:, 0], hz(n), starts, at(.1)))
    expected = {n: 4 * 2 ** (-(n - 60) / 24) for n in measured}
    check(all(abs(measured[n] / expected[n] - 1) < .05 for n in measured), 'T60 = decay at middle C, halving every two octaves', report,
          measured_s={n: round(v, 3) for n, v in measured.items()}, expected_s={n: round(v, 3) for n, v in expected.items()})
    starts = np.arange(at(.55), at(.75), at(.02))
    times = (starts + at(.02) / 2) / RATE
    y, _ = p.render([on(69), off(69, .5)], .8, {'bark': 0, 'bell': -60, 'bellDecay': 20, 'release': 300})
    released = t60_from(times, envelope_db(y[:, 0], hz(69), starts, at(.02)))
    check(abs(released / .3 - 1) < .05, 'releasing the key damps the note with the release T60 (300 ms)', report, t60_s=float(released))
    y, _ = p.render([pedal(True, 0), on(69, .01), off(69, .1), pedal(False, .5)], .8, {'bark': 0, 'bell': -60, 'bellDecay': 20, 'release': 300, 'decay': 6})
    held = t60_from(((np.arange(at(.2), at(.45), at(.025)) + at(.0125)) / RATE), envelope_db(y[:, 0], hz(69), np.arange(at(.2), at(.45), at(.025)), at(.025)))
    after = t60_from(times, envelope_db(y[:, 0], hz(69), starts, at(.02)))
    check(abs(held / (6 * 2 ** (-9 / 24)) - 1) < .08 and abs(after / .3 - 1) < .05,
          'the sustain pedal holds released keys; lifting it damps them', report, held_t60_s=float(held), after_lift_t60_s=float(after))
    _, meta = p.render([pedal(True, 0), on(60, .01), on(64, .01), dict(frame=at(.1), type='allOff')], .6, {'release': 50})
    check(meta['activeVoicesAtEnd'] == 0 and not meta['pedal'], 'all notes off releases every key and lifts the pedal', report)


def velocity(p, report):
    note, start, stop = 69, at(.2), at(.4)
    base, _ = p.render([on(note)], .4, {'bark': 0, 'bell': -60, 'bellDecay': 20})
    reference = db(amplitude(base[:, 0], hz(note), start, stop))
    levels = {}
    for v, s in [(.5, 1.5), (.25, 1.5), (.5, 1.0), (.5, 0.0), (.5, 3.0)]:
        y, _ = p.render([on(note, 0, v)], .4, {'bark': 0, 'bell': -60, 'bellDecay': 20, 'velocity': s})
        levels[f'v{v} s{s}'] = (round(db(amplitude(y[:, 0], hz(note), start, stop)) - reference, 3), round(db(v ** s if s > 0 else 1), 3))
    check(all(abs(a - b) < .1 for a, b in levels.values()), 'level follows h = v^sensitivity (sensitivity 0: every strike full)', report, levels_db=levels)


def amp(p, report):
    def shelf(f, corner, gain_db, high):
        ratio = np.tan(np.pi * f / RATE) / np.tan(np.pi * corner / RATE)
        lp = 1 / (1 + 1j * ratio)
        return db(abs(1 + (10 ** (gain_db / 20) - 1) * ((1 - lp) if high else lp)))
    results = {}
    for name, note, params, corner, high in [('bass +12 at 55 Hz', 33, {'bass': 12}, 200, False), ('bass -9 at 220 Hz', 57, {'bass': -9}, 200, False),
                                              ('treble +9 at 2637 Hz', 100, {'treble': 9}, 2000, True), ('treble -6 at 1047 Hz', 84, {'treble': -6}, 2000, True)]:
        base, _ = p.render([on(note)], .5, {'bark': 0, 'bell': -60, 'bellDecay': 20})
        y, _ = p.render([on(note)], .5, {'bark': 0, 'bell': -60, 'bellDecay': 20, **params})
        got = db(amplitude(y[:, 0], hz(note), at(.2), at(.5))) - db(amplitude(base[:, 0], hz(note), at(.2), at(.5)))
        gain = list(params.values())[0]
        results[name] = (round(got, 3), round(shelf(hz(note), corner, gain, high), 3))
    check(all(abs(a - b) < .05 for a, b in results.values()), 'bass and treble follow first-order shelves (200 Hz, 2 kHz)', report, gains_db=results)
    chord = [on(n, 0, 1.0) for n in [48, 55, 60, 64, 67, 72]]
    clean, _ = p.render(chord, .6, {'bark': 50})
    driven, _ = p.render(chord, .6, {'bark': 50, 'drive': 12})
    k = 10 ** (12 / 20) - 1
    error = float(np.max(np.abs(driven - np.tanh(k * clean) / np.tanh(k))))
    check(error < 2e-5, 'drive is y = tanh(k x) / tanh(k), k = 10^(dB/20) - 1, sample for sample', report, max_error=error)
    quiet, _ = p.render(chord, .6, {'bark': 50, 'gain': -12})
    check(np.allclose(quiet, clean * 10 ** (-12 / 20), atol=1e-6), 'output gain scales the signal exactly', report)


def tremolo(p, report):
    chord = [on(n) for n in [57, 64, 69]]
    dry, _ = p.render(chord, 1.0, {'bark': 20})
    x = dry[:, 0]
    n = np.arange(len(x))
    lfo = np.sin(2 * np.pi * 2.0 * n / RATE)
    y, _ = p.render(chord, 1.0, {'bark': 20, 'tremDepth': 60, 'tremRate': 2, 'tremMode': 0})
    angle = (.6 * lfo + 1) * np.pi / 4
    pan_error = float(np.max(np.abs(y[:, 0] - x * np.cos(angle) * np.sqrt(2))) + np.max(np.abs(y[:, 1] - x * np.sin(angle) * np.sqrt(2))))
    power_error = float(np.max(np.abs(y[:, 0] ** 2 + y[:, 1] ** 2 - 2 * x * x)))
    check(pan_error < 1e-4 and power_error < 1e-4, 'stereo tremolo: constant-power pan by depth * sin(2 pi rate t)', report,
          max_error=pan_error, power_error=power_error)
    y, _ = p.render(chord, 1.0, {'bark': 20, 'tremDepth': 50, 'tremRate': 2, 'tremMode': 1})
    gain = 1 - .5 * (1 - lfo) / 2
    level_error = float(np.max(np.abs(y[:, 0] - x * gain)) + np.max(np.abs(y[:, 1] - x * gain)))
    check(level_error < 1e-4, 'level tremolo: gain 1 - depth (1 - sin) / 2 on both sides', report, max_error=level_error)


def behaviour(p, report):
    many = [on(36 + i, i * .005) for i in range(40)]
    _, meta = p.render(many, .6, {'decay': 20})
    check(len(meta['sounding']) == 32 and meta['maxVoices'] <= 48, '40 held keys: the oldest 8 fade, 32 keep sounding', report,
          sounding=len(meta['sounding']), max_voices=meta['maxVoices'])
    y, _ = p.render([on(60), on(60, .3)], .5, {'bark': 40})
    attack = np.abs(np.diff(y[:at(.02), 0])).max()          # a fresh strike from silence
    typical = np.abs(np.diff(y[at(.2):at(.29), 0])).max()   # the sounding key's own slope
    jumps = np.abs(np.diff(y[at(.29):at(.32), 0]))
    check(jumps.max() <= attack + typical, 're-striking a sounding key crossfades: no jump beyond a fresh strike plus the old tone (a hard cut would jump ~1)',
          report, max_step=float(jumps.max()), attack_step=float(attack), typical_step=float(typical))
    a, _ = p.render([on(60), on(64, .1, .7), off(60, .3)], .5)
    b, _ = p.render([on(60), on(64, .1, .7), off(60, .3)], .5)
    check(np.array_equal(a, b), 'renders repeat sample for sample', report)
    y, meta = p.render([on(60), dict(frame=at(.2), type='panic')], .4)
    check(np.max(np.abs(y[at(.21):, :])) == 0 and meta['activeVoicesAtEnd'] == 0, 'panic silences everything at once', report)
    y, meta = p.render([on(60), on(60, .1, 0.0)], .6, {'release': 50})
    check(meta['activeVoicesAtEnd'] == 0, 'a note-on with velocity 0 releases the key', report)
    _, meta = p.render([on(60, 0, 1.0), on(67, 0, .5)], .3, {'velocity': 1})
    levels = dict((n, l) for n, l in meta['sounding'])
    check(set(levels) == {60, 67} and levels[67] < levels[60] <= 1, 'key lights report each sounding key with its level', report, sounding=meta['sounding'])
    y, _ = p.render([on(69)], .3, {'bark': 0, 'bell': -60, 'bellDecay': 20})
    onset = int(np.flatnonzero(np.abs(y[:, 0]) > 1e-4)[0])
    check(onset <= 30, 'latency of the oversampling filter stays under 1 ms', report, onset_samples=onset)


def aliasing(p, report):
    results = {}
    for model, voicing, bark in [('tine', 40, 100), ('reed', 55, 100)]:
        note = 96
        y, _ = p.render([on(note)], .6, {'model': 1 if model == 'reed' else 0, 'voicing': voicing, 'bark': bark, 'bell': -60, 'bellDecay': 20})
        seg = y[at(.1):at(.6), 0] * np.hanning(at(.5))
        spectrum = np.abs(np.fft.rfft(seg)) ** 2
        f = np.fft.rfftfreq(len(seg), 1 / RATE)
        harmonic = np.zeros_like(f, dtype=bool)
        for k in range(1, int(RATE / 2 / hz(note)) + 1):
            harmonic |= np.abs(f - k * hz(note)) < 30
        results[model] = round(10 * np.log10(spectrum[~harmonic].sum() / spectrum[harmonic].sum()), 1)
    check(all(v < -60 for v in results.values()), 'C7 at full bark: aliased energy below -60 dB of the harmonics', report, alias_db=results)


def kits(p, report):
    names = [x['name'] for x in p.call(dict(mode='presets'))['presets']]
    phrase = [on(n, 0, .9) for n in [48, 55, 60, 64]] + [on(n, .5 + i * .15, .7) for i, n in enumerate([72, 74, 76, 79])]
    peaks = {}
    for name in names:
        _, meta = p.render(phrase, 2.0, None, flat=False, preset=name)   # each sound with its own output gain
        peaks[name] = round(db(meta['peak']), 1)
    check(all(-30 < v < -2 for v in peaks.values()), 'every factory sound plays a chord and a line with headroom (peak below -2 dBFS)', report, peaks_dbfs=peaks)
    held = [pedal(True, 0)] + [on(28 + 2 * i, i * .01) for i in range(32)]
    _, meta = p.render(held, 1.0, {'bark': 70, 'bell': -10, 'decay': 20})
    check(meta['blockMicrosMedian'] < .25 * meta['blockMicrosBudget'], '32 sounding keys: median block under 25 % of the real-time budget', report,
          median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'])


GROUPS = dict(specs=specs, pitch=pitch, pickup=pickup, bell=bell, decay=decay, velocity=velocity, amp=amp, tremolo=tremolo,
              behaviour=behaviour, aliasing=aliasing, kits=kits)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-epiano.json')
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
    print('all electric piano checks passed')


if __name__ == '__main__':
    main()
