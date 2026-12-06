"""Acceptance tests for the tonewheel organ (afm_organ).

Renders the production OrganEngine through the AFMBuiltinDSPTest fixture and checks it against the laws stated in
src/OrganDSP.h, each recomputed here independently: the Hammond gear-ratio wheel frequencies and the B-3 foldback, the
3 dB drawbar steps and the busbar level, coinciding wheels adding, single-trigger percussion (harmonic, level, T60,
the 1' cancellation), key click, the 7 Hz scanner's pitch swing and the chorus mix, the Leslie's rotor rates, Doppler
and beam depth, microphone spacing and speed ramps, the drive law, leakage, note folding, repeatability and every
factory registration.

    python tests/test_builtin_organ.py [--only group,group]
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
# A clean organ for measurements: unity gain, no Leslie, no scanner, no leakage, no click ramp stagger.
FLAT = {'gain': 0, 'leslie': 0, 'vibrato': 0, 'leakage': -100, 'click': 0}
GEARS = [(85, 104), (71, 82), (67, 73), (105, 108), (103, 100), (84, 77), (74, 64), (98, 80), (96, 74), (88, 64), (67, 46), (108, 70)]
FOOTAGE = [-12, 7, 0, 12, 19, 24, 28, 31, 36]
BARS = ['db16', 'db513', 'db8', 'db4', 'db223', 'db2', 'db135', 'db113', 'db1']
BUSBAR = .25


class Player:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-organ-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def call(self, request, expect_ok=True):
        self.index += 1
        path = self.directory / f'request-{self.index}.json'
        path.write_text(json.dumps(dict(type='afm_organ', **request), ensure_ascii=False), encoding='utf8')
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


def on(number, seconds=0.0):
    return dict(frame=at(seconds), type='on', note=number)


def off(number, seconds):
    return dict(frame=at(seconds), type='off', note=number)


def bars(text):
    return {b: int(c) for b, c in zip(BARS, text)}


def db(x):
    return 20 * np.log10(max(float(x), 1e-15))


def check(ok, name, report, **values):
    report.append(dict(check=name, passed=bool(ok), **{k: (round(v, 4) if isinstance(v, float) else v) for k, v in values.items()}))
    assert ok, f'{name}: {values}'


def wheel_hz(n):
    """Wheel 1..91: 20 rev/s x teeth x gear ratio (192-tooth wheels on the F..B gears)."""
    if n <= 84:
        a, b = GEARS[(n - 1) % 12]
        return 20 * 2 ** ((n - 1) // 12 + 1) * a / b
    a, b = GEARS[5 + n - 85]
    return 20 * 192 * a / b


def wheel_for(key, bar):
    n = 13 + key + FOOTAGE[bar]
    if n < 13:
        n += 12
    while n > 91:
        n -= 12
    return n


def amplitude(x, f, start, stop):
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


def analytic(x):
    spectrum = np.fft.fft(x)
    h = np.zeros(len(x))
    h[0] = 1
    h[1:(len(x) + 1) // 2] = 2
    if len(x) % 2 == 0:
        h[len(x) // 2] = 1
    return np.fft.ifft(spectrum * h)


def instantaneous_hz(x):
    phase = np.unwrap(np.angle(analytic(x)))
    return np.diff(phase) * RATE / (2 * np.pi)


def modulation_hz(envelope, low, high):
    e = envelope - envelope.mean()
    size = 8 * len(e)
    spectrum = np.abs(np.fft.rfft(e * np.hanning(len(e)), size))
    f = np.fft.rfftfreq(size, 1 / RATE)
    band = np.flatnonzero((f >= low) & (f <= high))
    return float(f[band[np.argmax(spectrum[band])]])


def specs(p, report):
    meta = p.call(dict(mode='specs'))
    rows = {r['id']: r for r in meta['specs']}
    check(meta['parameterCount'] == 23 == len(rows) and all(rows[b]['step'] == 1 and rows[b]['maximum'] == 8 for b in BARS)
          and [rows[b]['initial'] for b in BARS] == [8, 8, 8, 0, 0, 0, 0, 0, 0]
          and rows['vibrato']['choices'] == ['关', 'V1', 'V2', 'V3', 'C1', 'C2', 'C3'] and rows['leslie']['choices'] == ['关', '慢', '快'],
          '23 parameters: nine drawbars 0-8 (default 888 000 000), V1-C3 scanner, Leslie off/slow/fast', report)
    wheels = meta['wheels']
    error = max(abs(wheels[n - 1] - wheel_hz(n)) for n in range(1, 92))
    check(len(wheels) == 91 and error < 1e-9 and wheels[45] == 440.0 and abs(wheels[90] - 5924.571) < 1e-3,
          '91 wheels at 20 rev/s x teeth x gear ratio (A = 440 Hz, top F#8 = 5924.6 Hz)', report, max_error_hz=error)
    table = meta['keyWheels']
    check(all(table[k][b] == wheel_for(k, b) for k in range(61) for b in range(9)) and table[0][0] == 13 and table[60] == [61, 80, 73, 85, 80, 85, 89, 80, 85],
          'key x drawbar wheels follow the B-3 foldback (16\' bottom octave up, everything above wheel 91 down)', report, top_key=table[60])
    presets = p.call(dict(mode='presets'))
    check(len(presets['presets']) == 10 and not presets['problems'], 'ten factory registrations, all values valid', report,
          registrations={x['name']: x['drawbars'] for x in presets['presets']})
    bad = p.call(dict(mode='render', frames=100, parameters={'db8': 9}), expect_ok=False)
    check(bad.returncode != 0 and 'out of range' in (bad.stdout + bad.stderr), 'out-of-range values are refused', report)


def tonewheels(p, report):
    measured, cents = {}, {}
    for note in [36, 45, 57, 60, 69, 81, 96]:
        y, _ = p.render([on(note)], 1.0, bars('008000000'))
        f = peak_hz(y[:, 0], wheel_hz(13 + note - 36) * .97, wheel_hz(13 + note - 36) * 1.03, at(.1), at(1.0))
        measured[note] = (round(f, 3), round(wheel_hz(13 + note - 36), 3))
        cents[note] = round(1200 * np.log2(wheel_hz(13 + note - 36) / (440 * 2 ** ((note - 69) / 12))), 2)
    check(all(abs(a - b) < .01 * max(1, b / 1000) for a, b in measured.values()), "an 8' key plays its gear-ratio wheel exactly", report,
          measured_hz=measured, cents_from_equal_temperament=cents)
    y, _ = p.render([on(69)], 1.0, {**bars('008000000'), 'tune': 30})
    f = peak_hz(y[:, 0], 420, 460, at(.1), at(1.0))
    check(abs(f / (440 * 2 ** (30 / 1200)) - 1) < 2e-5, 'tune changes the motor speed: +30 cents moves every wheel', report, measured_hz=f)


def drawbars(p, report):
    key = 24   # C4: its nine wheels are all different
    setting = '345678123'
    y, _ = p.render([on(36 + key)], .6, bars(setting))
    levels = {}
    for b, n in enumerate(setting):
        expected = BUSBAR * 10 ** (-3 * (8 - int(n)) / 20)
        got = amplitude(y[:, 0], wheel_hz(wheel_for(key, b)), at(.1), at(.6))
        levels[BARS[b]] = (round(db(got), 3), round(db(expected), 3))
    check(all(abs(a - b) < .1 for a, b in levels.values()), 'each drawbar plays its wheel at 0.25 x 10^(-3 (8 - n) / 20)', report, levels_db=levels)
    y, _ = p.render([on(36)], .6, bars('808000000'))
    both = amplitude(y[:, 0], wheel_hz(13), at(.1), at(.6))
    check(abs(db(both) - db(2 * BUSBAR)) < .1, "lowest C: the 16' folds onto the 8' wheel and the two add (+6 dB)", report, level_db=db(both))
    y, _ = p.render([on(96)], .6, bars('000000008'))
    top = peak_hz(y[:, 0], 3000, 6000, at(.1), at(.6))
    check(abs(top - wheel_hz(85)) < .05, "top C: the 1' folds down to wheel 85 (C8, 4189 Hz)", report, measured_hz=top)
    y, _ = p.render([on(60)], .3, bars('000000000'))
    check(np.max(np.abs(y)) == 0, 'all drawbars in: silence', report)


def percussion(p, report):
    key, decay = 24, 600
    third = wheel_hz(wheel_for(key, 4))
    starts = np.arange(at(.02), at(.4), at(.02))
    times = (starts + at(.02) / 2) / RATE
    y, _ = p.render([on(36 + key)], .5, {**bars('888000000'), 'perc': 1, 'percHarmonic': 1, 'percDecay': decay, 'percLevel': -6})
    levels = np.array([db(amplitude(y[:, 0], third, s, s + at(.02))) for s in starts])
    slope, start = np.polyfit(times, levels, 1)
    check(abs(-60 / slope / (decay / 1000) - 1) < .03 and abs(start - db(BUSBAR * 10 ** (-6 / 20))) < .3,
          "percussion: third harmonic (2 2/3' wheel) starts at percLevel against a drawbar at 8 and falls with its T60", report,
          t60_s=float(-60 / slope), start_db=float(start))
    y, _ = p.render([on(36 + key)], .5, {**bars('888000000'), 'perc': 1, 'percHarmonic': 0, 'percDecay': decay})
    second, third_level = amplitude(y[:, 0], wheel_hz(wheel_for(key, 3)), at(.01), at(.05)), amplitude(y[:, 0], third, at(.01), at(.05))
    check(db(second) - db(third_level) > 40, 'the second-harmonic switch moves it to the 4\' wheel', report, second_db=db(second), third_db=db(third_level))
    legato = [on(60), on(64, .5)]
    y, _ = p.render(legato, 1.0, {**bars('888000000'), 'perc': 1, 'percDecay': 300})
    new_key = amplitude(y[:, 0], wheel_hz(wheel_for(28, 4)), at(.52), at(.6))
    y2, _ = p.render([on(60), off(60, .3), on(64, .5)], 1.0, {**bars('888000000'), 'perc': 1, 'percDecay': 300})
    again = amplitude(y2[:, 0], wheel_hz(wheel_for(28, 4)), at(.52), at(.6))
    check(db(new_key) < -90 and db(again) > -30, 'single trigger: a key added while another is held gets no percussion; after all keys are up it retriggers',
          report, legato_db=db(new_key), detached_db=db(again))
    with_perc, _ = p.render([on(60)], .4, {**bars('000000008'), 'perc': 1})
    without, _ = p.render([on(60)], .4, bars('000000008'))
    one_foot = wheel_hz(wheel_for(24, 8))
    check(db(amplitude(with_perc[:, 0], one_foot, at(.1), at(.4))) < -90 < db(amplitude(without[:, 0], one_foot, at(.1), at(.4))),
          "with percussion on the 1' drawbar is silent", report)


def click(p, report):
    def high_band(y):
        seg = y[:at(.012), 0]
        spectrum = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), 8192)) ** 2
        f = np.fft.rfftfreq(8192, 1 / RATE)
        return 10 * np.log10(spectrum[f > 8000].sum() + 1e-30)
    soft, _ = p.render([on(60, .0005)], .1, {**bars('888000000'), 'click': 0})
    hard, _ = p.render([on(60, .0005)], .1, {**bars('888000000'), 'click': 100})
    check(high_band(hard) - high_band(soft) > 25, 'key click: abrupt contacts put broadband energy above 8 kHz, a 5 ms ramp does not', report,
          click_db=high_band(hard) - high_band(soft))
    y, _ = p.render([on(69)], .05, {**bars('008000000'), 'click': 0})
    envelope = np.abs(analytic(y[:at(.05), 0]))
    rise = (np.argmax(envelope > .9 * BUSBAR) - np.argmax(envelope > .1 * BUSBAR)) / RATE
    check(abs(rise - .004) < .0006, 'click 0: each contact ramps in over 5 ms (10-90 % in 4 ms)', report, rise_ms=rise * 1000)


def vibrato(p, report):
    swings = {1: .0003, 2: .0006, 3: .001}
    deviation = {}
    for mode, swing in swings.items():
        y, _ = p.render([on(84)], 1.0, {**bars('008000000'), 'vibrato': mode})
        f0 = wheel_hz(wheel_for(48, 2))
        inst = instantaneous_hz(y[at(.2):at(1.0), 0])[200:-200]
        dev = (np.percentile(inst, 75) - np.percentile(inst, 25)) / 2 / f0   # a triangle sweep moves the pitch in two flat steps
        rate = modulation_hz(inst, 3, 12)
        deviation[f'V{mode}'] = (round(dev, 5), round(2 * swing * 7, 5), round(rate, 2))
    check(all(abs(a / b - 1) < .06 and abs(r - 7) < .1 for a, b, r in deviation.values()), 'scanner vibrato: 7 Hz, pitch swing +/- 2 x swing x 7 Hz (V1 0.3, V2 0.6, V3 1 ms)',
          report, deviation=deviation)
    dry, _ = p.render([on(60), on(67)], .5, bars('888000000'))
    wet, _ = p.render([on(60), on(67)], .5, {**bars('888000000'), 'vibrato': 3})
    chorus, _ = p.render([on(60), on(67)], .5, {**bars('888000000'), 'vibrato': 6})
    error = float(np.max(np.abs(chorus - .5 * (dry + wet))))
    check(error < 1e-5, 'chorus C3 = half direct + half vibrato V3, sample for sample', report, max_error=error)


def leslie(p, report):
    def am_rate(y, low, high):
        envelope = np.abs(analytic(y))
        return modulation_hz(envelope, low, high)
    results = {}
    for speed, (horn, drum) in {1: (48 / 60, 40 / 60), 2: (400 / 60, 340 / 60)}.items():
        seconds = 6.0 if speed == 1 else 2.0
        treble, _ = p.render([on(96)], seconds, {**bars('008000000'), 'leslie': speed})
        bass, _ = p.render([on(36)], seconds, {**bars('008000000'), 'leslie': speed})
        h = am_rate(treble[at(.2):, 0], horn * .5, horn * 1.6)
        d = am_rate(bass[at(.2):, 0], drum * .5, drum * 1.6)
        results['slow' if speed == 1 else 'fast'] = dict(horn=(round(h, 3), round(horn, 3)), drum=(round(d, 3), round(drum, 3)))
    check(all(abs(a / b - 1) < .03 for v in results.values() for a, b in v.values()), 'rotor rates: horn 48 / 400 rpm, drum 40 / 340 rpm', report,
          measured_hz=results)
    treble, _ = p.render([on(96)], 2.0, {**bars('008000000'), 'leslie': 2, 'width': 0})
    inst = instantaneous_hz(treble[at(.3):at(2.0), 0])[400:-400]
    f0 = wheel_hz(73)
    doppler = (np.percentile(inst, 99.5) - np.percentile(inst, .5)) / 2 / f0
    expected = .15 * 2 * np.pi * (400 / 60) / 343
    envelope = np.abs(analytic(treble[at(.3):at(2.0), 0]))[400:-400]
    beam = db(np.percentile(envelope, 99.5) / np.percentile(envelope, .5))
    check(abs(doppler / expected - 1) < .08 and abs(beam - db(1 / (1 - .6))) < .6, 'horn: Doppler +/- r w / c (r 0.15 m) and beam depth 0.6', report,
          doppler=float(doppler), expected=float(expected), beam_db=float(beam), expected_beam_db=db(1 / .4))
    stereo, _ = p.render([on(96)], 2.0, {**bars('008000000'), 'leslie': 2, 'width': 120})
    l, r = np.abs(analytic(stereo[at(.3):, 0])), np.abs(analytic(stereo[at(.3):, 1]))
    lag = np.argmax(np.correlate(l - l.mean(), np.roll(r - r.mean(), 0)[:len(l)], 'full')[len(l) - 1:len(l) - 1 + at(.15)])
    phase = (lag / RATE * 400 / 60 * 360) % 360
    check(abs(min(phase, 360 - phase) - 120) < 8, 'microphones 120 degrees apart hear the horn beam 120 degrees apart', report, phase_deg=float(phase))
    _, meta = p.render([on(60), dict(frame=at(.5), type='set', id='leslie', value=2)], 8.0, {**bars('888000000'), 'leslie': 1}, trace=True)
    trace = np.array(meta['trace'])
    def ninety(column, slow, fast):
        reached = trace[np.argmax(trace[:, column] >= slow + .9 * (fast - slow)), 0]
        return reached - .5
    horn_t, drum_t = ninety(1, 48 / 60, 400 / 60), ninety(2, 40 / 60, 340 / 60)
    check(abs(horn_t - .9) < .02 and abs(drum_t - 5.5) < .05, 'speed change: the horn reaches 90 % in its ramp time (0.9 s), the drum in 5.5 s', report,
          horn_s=float(horn_t), drum_s=float(drum_t))
    _, meta = p.render([on(60), dict(frame=at(.1), type='cc', number=1, value=127)], 3.0, {'leslie': 1}, trace=True)
    check(abs(meta['hornHz'] - 400 / 60) < .05, 'mod wheel (CC 1) at 127 switches the Leslie to fast', report, horn_hz=meta['hornHz'])
    y, _ = p.render([on(60), on(64)], .5, {**bars('888000000'), 'leslie': 0})
    check(np.array_equal(y[:, 0], y[:, 1]), 'Leslie off: the same direct signal on both sides', report)


def drive(p, report):
    chord = [on(n) for n in [48, 55, 60, 64, 67]]
    clean, _ = p.render(chord, .5, bars('888800000'))
    driven, _ = p.render(chord, .5, {**bars('888800000'), 'drive': 12})
    k = 10 ** (12 / 20) - 1
    error = float(np.max(np.abs(driven - np.tanh(k * clean) / np.tanh(k))))
    check(error < 2e-5, 'drive is y = tanh(k x) / tanh(k), k = 10^(dB/20) - 1, sample for sample', report, max_error=error)


def leakage(p, report):
    idle, _ = p.render([], .3, {'leakage': -50})
    y, _ = p.render([on(60)], .6, {**bars('008000000'), 'leakage': -60})
    far = amplitude(y[:, 0], wheel_hz(91), at(.1), at(.6))
    check(np.max(np.abs(idle)) == 0 and abs(db(far) - db(BUSBAR * 1e-3)) < .2, 'leakage: every wheel at -60 dB against a drawbar while a key is held; silent with no key',
          report, wheel91_db=db(far))


def behaviour(p, report):
    a, _ = p.render([on(24)], .3, bars('888000000'))
    b, _ = p.render([on(36)], .3, bars('888000000'))
    c, _ = p.render([on(108)], .3, bars('888000000'))
    d, _ = p.render([on(96)], .3, bars('888000000'))
    check(np.array_equal(a, b) and np.array_equal(c, d), 'notes below C2 or above C7 fold into the manual by octaves', report)
    x, _ = p.render([on(60), on(64, .1), off(60, .3)], .5, {**bars('888000000'), 'leslie': 2, 'vibrato': 6, 'click': 60, 'leakage': -60}, flat=False)
    z, _ = p.render([on(60), on(64, .1), off(60, .3)], .5, {**bars('888000000'), 'leslie': 2, 'vibrato': 6, 'click': 60, 'leakage': -60}, flat=False)
    check(np.array_equal(x, z), 'renders repeat sample for sample (wheels, click stagger, rotors)', report)
    y, meta = p.render([on(60), off(60, .2)], .4)
    check(np.max(np.abs(y[at(.21):, :])) == 0 and meta['keysDown'] == [], 'key up: the contacts open within 5 ms', report)
    y, meta = p.render([on(n) for n in range(36, 97)], .5, bars('888888888'))
    check(meta['maxKeys'] == 61 and meta['peak'] > 0, 'all 61 keys can be held at once', report, keys=meta['maxKeys'])
    _, meta = p.render([on(n, i * .001) for i, n in enumerate(range(36, 97, 2))], 1.0, {**bars('888888888'), 'leslie': 2, 'vibrato': 6, 'leakage': -60, 'drive': 12})
    check(meta['blockMicrosMedian'] < .25 * meta['blockMicrosBudget'], '31 keys, every drawbar, scanner, Leslie: median block under 25 % of real time', report,
          median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'])


def kits(p, report):
    names = [x['name'] for x in p.call(dict(mode='presets'))['presets']]
    phrase = [on(n) for n in [48, 55, 60, 64, 67]] + [on(n, .6 + i * .15) for i, n in enumerate([72, 74, 76, 79])]
    peaks = {}
    for name in names:
        _, meta = p.render(phrase, 2.0, None, flat=False, preset=name)
        peaks[name] = round(db(meta['peak']), 1)
    check(all(-30 < v < -1 for v in peaks.values()), 'every registration plays a chord and a line with headroom (peak below -1 dBFS)', report, peaks_dbfs=peaks)


GROUPS = dict(specs=specs, tonewheels=tonewheels, drawbars=drawbars, percussion=percussion, click=click, vibrato=vibrato, leslie=leslie,
              drive=drive, leakage=leakage, behaviour=behaviour, kits=kits)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-organ.json')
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
    print('all tonewheel organ checks passed')


if __name__ == '__main__':
    main()
