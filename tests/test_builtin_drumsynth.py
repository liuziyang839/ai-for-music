"""Acceptance tests for the drum synthesiser (afm_drumsynth).

Renders the production DrumEngine through the AFMBuiltinDSPTest fixture and checks each model against its stated law
(src/DrumSynthDSP.h): the exponential pitch sweep f(t) = f0 * 2^(sweep/12 * exp(-t/tau)), T60 decay, the velocity law
(v/127)^(2 s), constant-power pan, filter responses at the tone frequency, odd-only harmonics of the tanh drive with
unity small-signal gain, TR-808 hat ratios, clap burst timing, choke, re-hit fades, MIDI mapping, repeatability.

    python tests/test_builtin_drumsynth.py [--only group,group]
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
FLAT = {'gain': 0}   # unity master gain (default -3 dB)
RATIOS = [1.0, 1.482708, 1.800292, 2.546030, 2.630297, 3.896736]


class Player:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-drumsynth-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def call(self, request, expect_ok=True):
        self.index += 1
        path = self.directory / f'request-{self.index}.json'
        path.write_text(json.dumps(dict(type='afm_drumsynth', **request), ensure_ascii=False), encoding='utf8')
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


def hit(drum, seconds=0.0, velocity=1.0):
    return dict(frame=at(seconds), type='on', drum=drum, velocity=velocity)


def note(number, seconds=0.0, velocity=1.0):
    return dict(frame=at(seconds), type='on', note=number, velocity=velocity)


def at(seconds):
    return int(round(seconds * RATE))


def db(x):
    return 20 * np.log10(max(float(x), 1e-15))


def rms(x):
    return float(np.sqrt(np.mean(np.square(x)))) if len(x) else 0.0


def check(condition, message, report, **values):
    report.append(dict(check=message, passed=bool(condition), **{k: (round(v, 4) if isinstance(v, float) else v) for k, v in values.items()}))
    assert condition, f'{message}: {values}'


def analytic(x):
    n = len(x)
    h = np.zeros(n); h[0] = 1; h[1:(n + 1) // 2] = 2
    if n % 2 == 0: h[n // 2] = 1
    return np.fft.ifft(np.fft.fft(x) * h)


def inst_freq(x, smooth=48):
    phase = np.unwrap(np.angle(analytic(x)))
    return np.convolve(np.diff(phase) * RATE / (2 * np.pi), np.ones(smooth) / smooth, mode='same')


def envelope_db(x, smooth=48):
    return 20 * np.log10(np.convolve(np.abs(analytic(x)), np.ones(smooth) / smooth, mode='same') + 1e-15)


def spectrum(x, pad=8):
    """Hann-windowed amplitude spectrum, zero-padded so peak amplitudes carry < 0.1 dB scalloping error."""
    w = np.hanning(len(x))
    s = np.abs(np.fft.rfft(x * w, pad * len(x))) / (np.sum(w) / 2)
    return np.fft.rfftfreq(pad * len(x), 1 / RATE), s


def peak_near(x, f, width=.03):
    freqs, s = spectrum(x)
    band = (freqs > f * (1 - width)) & (freqs < f * (1 + width))
    k = np.flatnonzero(band)[np.argmax(s[band])]
    if 0 < k < len(s) - 1:
        a, b, c = np.log(s[k - 1:k + 2] + 1e-30)
        delta = .5 * (a - c) / (a - 2 * b + c)
    else:
        delta = 0
    return float(freqs[k] + delta * (freqs[1] - freqs[0])), float(s[k])


def band_power(x, low, high, segment=4096):
    """Welch power in [low, high] Hz (noise spectra)."""
    total, count = None, 0
    for start in range(0, len(x) - segment + 1, segment // 2):
        seg = x[start:start + segment] * np.hanning(segment)
        p = np.abs(np.fft.rfft(seg)) ** 2
        total = p if total is None else total + p
        count += 1
    freqs = np.fft.rfftfreq(segment, 1 / RATE)
    return float(np.mean(total[(freqs >= low) & (freqs <= high)] / count))


# ---------------- groups ----------------
def specs(p, report):
    s = p.call(dict(mode='specs'))
    ids = [row['id'] for row in s['specs']]
    check(s['parameterCount'] == 76 and len(set(ids)) == 76, '76 parameters (4 global + 8 drums x 9), unique ids', report, count=len(ids))
    check(all(r['minimum'] <= r['initial'] <= r['maximum'] for r in s['specs']), 'every default is inside its range', report)
    check(all(len(r['choices']) == r['maximum'] - r['minimum'] + 1 for r in s['specs'] if r['choices']), 'choice counts match ranges', report)
    notes = {d['id']: d['note'] for d in s['drums']}
    check(notes == {'kick': 36, 'snare': 38, 'clap': 39, 'hatClosed': 42, 'hatOpen': 46, 'tomLow': 41, 'tomMid': 45, 'tomHigh': 48},
          'General MIDI note per drum', report, notes=notes)
    presets = p.call(dict(mode='presets'))
    check(len(presets['presets']) == 11 and not presets['problems'], '11 factory kits, every value valid', report,
          kits=[x['name'] for x in presets['presets']], problems=presets['problems'])


def pitch(p, report):
    # Kick, noise off, sweep 24 st over tau = 35 ms, f0 = 52 Hz, long decay: instantaneous frequency follows the law.
    params = {'kickNoise': 0, 'kickDecay': 4000, 'kickSweep': 24, 'kickSweepTime': 35, 'kickPitch': 52}
    y, _ = p.render([hit('kick')], 1.0, params)
    f = inst_freq(y[:, 0], smooth=24)
    law = lambda t: 52 * 2 ** (24 / 12 * np.exp(-t / .035))
    errors = {t: float(f[at(t)] / law(t) - 1) for t in (.01, .02, .04, .08)}
    check(all(abs(e) < .02 for e in errors.values()), 'kick pitch sweep: f(t) = f0 * 2^(sweep/12 * exp(-t/tau)) within 2 %', report,
          errors={str(k): round(v, 4) for k, v in errors.items()})
    settled, _ = peak_near(y[at(.4):at(.9), 0], 52)
    check(abs(1200 * np.log2(settled / 52)) < 2, 'the sweep settles on the kick pitch (52 Hz)', report, measured=settled)
    y, _ = p.render([hit('kick')], 1.0, {**params, 'tune': 12})
    settled, _ = peak_near(y[at(.4):at(.9), 0], 104)
    check(abs(1200 * np.log2(settled / 104)) < 2, 'global tune +12 st doubles the pitch', report, measured=settled)
    # Snare body: modes at f0 and 1.84 f0, the second 6.02 dB down.
    y, _ = p.render([hit('snare')], 1.0, {'snareNoise': 0, 'snareSweep': 0, 'snareDecay': 4000, 'snarePitch': 200})
    f1, a1 = peak_near(y[at(.1):at(.9), 0], 200)
    f2, a2 = peak_near(y[at(.1):at(.9), 0], 368)
    check(abs(f1 - 200) < .5 and abs(f2 - 368) < .8 and abs(db(a2 / a1) + 6.02) < .3, 'snare modes at f0 and 1.84 f0, second at -6 dB', report,
          f1=f1, f2=f2, ratio_db=db(a2 / a1))
    # Toms share the kick law.
    y, _ = p.render([hit('tomMid')], 1.0, {'tomMidNoise': 0, 'tomMidSweep': 12, 'tomMidSweepTime': 50, 'tomMidDecay': 4000, 'tomMidPitch': 130})
    f = inst_freq(y[:, 0], smooth=24)
    check(abs(f[at(.05)] / (130 * 2 ** np.exp(-1)) - 1) < .02, 'tom pitch one sweep-time after the hit: f0 * 2^(sweep/12 * e^-1)', report,
          measured=float(f[at(.05)]), expected=float(130 * 2 ** np.exp(-1)))


def envelope(p, report):
    y, _ = p.render([hit('kick')], 1.0, {'kickNoise': 0, 'kickSweep': 0, 'kickDecay': 500, 'kickPitch': 100})
    peak = lambda t: float(np.max(np.abs(y[at(t):at(t + .01), 0])))   # one period of 100 Hz per window
    slope = (db(peak(.3)) - db(peak(.1))) / .2
    check(abs(slope + 120) < .2, 'decay 500 ms is a T60: -60 dB per 0.5 s (-120 dB/s)', report, slope_db_per_s=float(slope))
    _, meta = p.render([hit('kick')], 3.0, {'kickDecay': 500})
    check(meta['activeVoicesAtEnd'] == 0, 'a hit ends once it falls below -100 dB', report)
    # Velocity law (v/127)^(2 s).
    levels = {}
    for sens in (0, 1, 2):
        a, _ = p.render([hit('kick', velocity=1.0)], .3, {'velocity': sens, 'kickNoise': 0})
        b, _ = p.render([hit('kick', velocity=.5)], .3, {'velocity': sens, 'kickNoise': 0})
        levels[sens] = db(rms(b[:, 0]) / rms(a[:, 0]))
    check(abs(levels[0]) < .01 and abs(levels[1] + 12.04) < .05 and abs(levels[2] + 24.08) < .05,
          'velocity 0.5 vs 1: 0 / -12.04 / -24.08 dB at sensitivity 0 / 1 / 2', report, levels={str(k): round(v, 3) for k, v in levels.items()})
    a, _ = p.render([hit('kick')], .3, {'kickNoise': 0})
    b, _ = p.render([hit('kick')], .3, {'kickNoise': 0, 'kickLevel': -6, 'gain': -3})
    check(abs(db(rms(b[:, 0]) / rms(a[:, 0])) + 9) < .02, 'drum level -6 dB and master -3 dB add to -9 dB', report,
          change=db(rms(b[:, 0]) / rms(a[:, 0])))
    c, _ = p.render([hit('kick')], .3, {'kickNoise': 0, 'kickPan': .5})
    d, _ = p.render([hit('kick')], .3, {'kickNoise': 0, 'kickPan': -1})
    check(abs(db(rms(c[:, 0]) / rms(a[:, 0])) + 3.01) < .02 and abs(db(rms(c[:, 1]) / rms(a[:, 1]))) < .02
          and rms(d[:, 1]) < 1e-9 and abs(db(rms(d[:, 0]) / rms(a[:, 0]))) < .02,
          'pan law: +0.5 -> left -3.01 dB, right 0 dB; hard left -> right silent', report)


def filters(p, report):
    # Snare noise only, high-pass at the tone frequency (Q 0.707): -3.01 dB at tone, -12.3 dB an octave below.
    # Each hit's noise is repeatable, so the filter is the ratio of the same hit with and without it (100 Hz high-pass ~ open).
    params = {'snareNoise': 100, 'snareDecay': 4000}
    y, _ = p.render([hit('snare')], 2.0, {**params, 'snareTone': 1000})
    r, _ = p.render([hit('snare')], 2.0, {**params, 'snareTone': 100})
    x, xr = y[at(.05):at(1.5), 0], r[at(.05):at(1.5), 0]
    response = lambda f: 10 * np.log10(band_power(x, f * .98, f * 1.02) / band_power(xr, f * .98, f * 1.02))
    at_tone, below = response(1000), response(500)
    expected_below = 20 * np.log10(.25 / np.hypot(1 - .25, .5 / .70710678))
    check(abs(at_tone + 3.01) < .3 and abs(below - expected_below) < .4, 'snare noise high-pass: -3 dB at the tone frequency, -12.3 dB an octave below',
          report, at_tone=float(at_tone), octave_below=float(below), expected=float(expected_below))
    # Tom skin noise is low-passed at the tone frequency.
    y, _ = p.render([hit('tomLow')], 2.0, {'tomLowNoise': 100, 'tomLowDecay': 4000, 'tomLowTone': 2000})
    r, _ = p.render([hit('tomLow')], 2.0, {'tomLowNoise': 100, 'tomLowDecay': 4000, 'tomLowTone': 16000})
    x, xr = y[at(.05):at(1.5), 0], r[at(.05):at(1.5), 0]
    ratio = lambda f: 10 * np.log10(band_power(x, f * .98, f * 1.02) / band_power(xr, f * .98, f * 1.02))
    # the 16 kHz reference is itself slightly down at 2 kHz (x = 1/8): add its own response back
    open_db = 20 * np.log10(1 / np.hypot(1 - (2000 / 16000) ** 2, (2000 / 16000) / .70710678))
    at_tone = ratio(2000) + open_db
    check(abs(at_tone + 3.01) < .3, 'tom noise low-pass: -3 dB at the tone frequency', report, at_tone=float(at_tone))
    # Noise 0: the snare is tonal (no broadband energy above 3 kHz).
    y, _ = p.render([hit('snare')], 1.0, {'snareNoise': 0, 'snareDecay': 4000})
    x = y[at(.05):at(.9), 0]
    check(band_power(x, 3000, 20000) / band_power(x, 150, 450) < 1e-6, 'noise 0 leaves only the tonal body', report)


def drive(p, report):
    base = {'kickNoise': 0, 'kickSweep': 0, 'kickDecay': 4000, 'kickPitch': 100}
    clean, _ = p.render([hit('kick')], 1.0, base)
    hot, _ = p.render([hit('kick')], 1.0, {**base, 'kickDrive': 18})
    x, y = clean[at(.1):at(.6), 0], hot[at(.1):at(.6), 0]
    _, h1 = peak_near(y, 100); _, h2 = peak_near(y, 200); _, h3 = peak_near(y, 300)
    _, c3 = peak_near(x, 300)
    check(db(h3 / h1) > -20 and db(h2 / h1) < -60 and db(c3 / peak_near(x, 100)[1]) < -80,
          'drive 18 dB: tanh adds odd harmonics only (3rd > -20 dB, 2nd < -60 dB); drive 0 is clean', report,
          h3_db=db(h3 / h1), h2_db=db(h2 / h1), clean_h3_db=db(c3 / peak_near(x, 100)[1]))
    peak_clean, peak_hot = float(np.max(np.abs(clean[:, 0]))), float(np.max(np.abs(hot[:, 0])))
    check(abs(db(peak_hot / peak_clean)) < .05 and rms(y) > rms(x),
          'drive tanh(g x)/tanh(g): the full-scale peak stays put, the level below it is lifted', report,
          peak_change_db=db(peak_hot / peak_clean), rms_change_db=db(rms(y) / rms(x)))


def hats(p, report):
    y, _ = p.render([hit('hatClosed')], 1.0, {'hatClosedNoise': 0, 'hatClosedTone': 100, 'hatClosedDecay': 4000, 'hatClosedPitch': 205})
    x = y[at(.02):at(.9), 0]
    found = [peak_near(x, 205 * r, .01)[0] for r in RATIOS]
    errors = [abs(f / (205 * r) - 1) for f, r in zip(found, RATIOS)]
    check(max(errors) < .003, 'hat oscillators at the TR-808 ratios of the pitch (205 Hz base)', report, peaks=[round(f, 1) for f in found])
    y, _ = p.render([hit('hatClosed')], 1.0, {'hatClosedNoise': 50, 'hatClosedTone': 6000, 'hatClosedDecay': 4000})
    x = y[at(.02):at(.9), 0]
    check(band_power(x, 300, 1500) / band_power(x, 9000, 14000) < .05, 'hat high-pass at the tone frequency removes the low partials', report)
    # Choke: a closed hat silences a ringing open hat within ~5 ms; with choke off it keeps ringing.
    open_only, _ = p.render([hit('hatOpen')], .4, {'hatOpenDecay': 2000, 'hatClosedLevel': -48})
    choked, _ = p.render([hit('hatOpen'), hit('hatClosed', .1)], .4, {'hatOpenDecay': 2000, 'hatClosedLevel': -48})
    free, _ = p.render([hit('hatOpen'), hit('hatClosed', .1)], .4, {'hatOpenDecay': 2000, 'hatClosedLevel': -48, 'choke': 0})
    after = slice(at(.107), at(.3))
    check(db(rms(choked[after, 0]) / rms(open_only[after, 0])) < -30 and abs(db(rms(free[after, 0]) / rms(open_only[after, 0]))) < .5,
          'closed hat chokes the open hat (5 ms fade); choke off lets it ring', report,
          choked_db=db(rms(choked[after, 0]) / rms(open_only[after, 0])))


def clap(p, report):
    y, _ = p.render([hit('clap')], .3, {'clapNoise': 0, 'clapTone': 16000})
    env = envelope_db(y[:, 0], smooth=24)
    peaks = []
    for start in (0, .011, .022):
        window = env[at(start):at(start + .006)]
        peaks.append(start + float(np.argmax(window)) / RATE)
    raw = lambda t0, t1: float(np.max(np.abs(y[at(t0):at(t1), 0])))
    check(all(abs(t - s) < .003 for t, s in zip(peaks, (0, .011, .022))) and raw(.045, .3) < 1e-6 * raw(.022, .03),
          'clap: three bursts 11 ms apart, nothing after them with the tail off', report, peaks_ms=[round(t * 1000, 2) for t in peaks])
    y, _ = p.render([hit('clap')], 1.0, {'clapNoise': 100, 'clapDecay': 500, 'clapTone': 16000})
    r, _ = p.render([hit('clap')], 1.0, {'clapNoise': 100, 'clapDecay': 4000, 'clapTone': 16000})
    # Same noise, two decays: the level ratio grows at the difference of the two T60 rates (-120 - (-15) = -105 dB/s).
    level = lambda z, t: rms(z[at(t):at(t + .02), 0])
    slope = (db(level(y, .35) / level(r, .35)) - db(level(y, .15) / level(r, .15))) / .2
    check(abs(slope + 105) < 1.5, 'clap tail decays at its T60 rate (500 ms vs 4000 ms: -105 dB/s apart)', report, slope_db_per_s=float(slope))


def behaviour(p, report):
    one, _ = p.render([hit('kick'), hit('kick', .2)], .4, {'kickDecay': 2000})
    lone, _ = p.render([hit('kick')], .4, {'kickDecay': 2000})
    fresh = lone[:at(.2) - 0]
    # After a re-hit the old hit is gone within 3 ms: the signal 5 ms later equals a fresh hit (second noise sequence aside).
    tail_one = one[at(.2) + at(.005):at(.2) + at(.1), 0]
    tail_fresh = lone[at(.005):at(.1), 0]
    _, meta = p.render([hit('kick'), hit('kick', .2)], .4, {'kickDecay': 2000})
    check(meta['maxVoices'] <= 2 and np.max(np.abs(tail_one - tail_fresh)) < .05, 're-hitting a drum fades the previous hit out (3 ms)', report,
          max_voices=meta['maxVoices'], difference=float(np.max(np.abs(tail_one - tail_fresh))))
    for drum_id, notes in (('kick', (35, 36)), ('snare', (38, 40)), ('hatClosed', (42, 44)), ('tomHigh', (48, 50))):
        ref, _ = p.render([hit(drum_id)], .2)
        for n in notes:
            y, _ = p.render([note(n)], .2)
            assert np.array_equal(y, ref), f'note {n} should play {drum_id}'
    y, _ = p.render([note(60)], .2)
    check(not np.any(y), 'General MIDI notes map to the drums; unmapped notes are silent', report)
    a, _ = p.render([hit('snare'), hit('hatClosed', .1), hit('clap', .2)], .5)
    b, _ = p.render([hit('snare'), hit('hatClosed', .1), hit('clap', .2)], .5)
    c, _ = p.render([hit('snare'), hit('snare', .25)], .5, {'snareDecay': 100})
    check(np.array_equal(a, b) and not np.allclose(c[:at(.1), 0], c[at(.25):at(.35), 0]),
          'renders repeat sample for sample; each hit draws fresh noise', report)


def kits(p, report):
    names = [x['name'] for x in p.call(dict(mode='presets'))['presets']]
    pattern = [hit(d, i * .25) for i, d in enumerate(['kick', 'snare', 'clap', 'hatClosed', 'hatOpen', 'tomLow', 'tomMid', 'tomHigh'])]
    peaks = {}
    for name in names:
        y, meta = p.render(pattern, 2.5, None, flat=False, preset=name)   # each kit with its own master gain
        peaks[name] = round(db(meta['peak']), 1)
    check(all(-24 < v < 0 for v in peaks.values()), 'every factory kit plays all eight drums below full scale', report, peaks_dbfs=peaks)
    many = [hit(['kick', 'snare', 'hatOpen', 'clap', 'tomLow', 'tomHigh'][i % 6], i * .01) for i in range(32)]
    _, meta = p.render(many, 1.0, {'hatOpenDecay': 4000, 'kickDecay': 4000, 'tomLowDecay': 4000, 'tomHighDecay': 4000})
    check(meta['blockMicrosMedian'] < .25 * meta['blockMicrosBudget'], 'busy pattern: median block under 25 % of the real-time budget', report,
          median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'])


GROUPS = dict(specs=specs, pitch=pitch, envelope=envelope, filters=filters, drive=drive, hats=hats, clap=clap, behaviour=behaviour, kits=kits)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-drumsynth.json')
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
    print('all drum synth checks passed')


if __name__ == '__main__':
    main()
