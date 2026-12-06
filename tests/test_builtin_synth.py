"""Offline acceptance for the built-in synthesizer (afm_synth).

Renders the production SynthEngine through the AFMBuiltinDSPTest fixture (build
with scripts/build.ps1 -BuiltinTests). No audio or MIDI devices are opened.
Expected values come from music/DSP theory (equal temperament, Butterworth
responses, envelope definitions), not from the implementation's own output.

    python tests/test_builtin_synth.py              # all groups
    python tests/test_builtin_synth.py --only filter,voices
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
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
import numpy as np

FIXTURE = ROOT / 'build/AFMBuiltinDSPTest_artefacts/Release/AFMBuiltinDSPTest.exe'
RATE = 48000
SINE = {'a.position': 0, 'f1.on': 0}          # pure sine on oscillator A, no filter


class Synth:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-synth-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def call(self, request):
        self.index += 1
        prefix = self.directory / str(self.index)
        prefix.with_suffix('.json').write_text(json.dumps(request, ensure_ascii=False), encoding='utf8')
        result = subprocess.run([str(FIXTURE), str(prefix.with_suffix('.json'))], cwd=ROOT, capture_output=True,
                                text=True, encoding='utf8', timeout=300, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        assert result.returncode == 0, result.stderr
        return json.loads(result.stdout), prefix

    def render(self, parameters=None, events=None, seconds=1.0, preset=None, block=128, bpm=120, playing=False, rate=RATE, fx_order=None):
        request = dict(type='afm_synth', mode='render', sampleRate=rate, blockSize=block, frames=int(seconds * rate),
                       parameters=parameters or {}, events=events or [], bpm=bpm, playing=playing)
        if preset:
            request['preset'] = preset
        if fx_order:
            request['fxOrder'] = fx_order
        self.index += 1
        output = self.directory / f'{self.index}.f32'
        request['output'] = str(output)
        meta, _ = self.call(request)
        audio = np.fromfile(output, dtype='<f4').reshape(-1, 2).astype(np.float64)
        assert meta['finite'] and np.all(np.isfinite(audio)), 'non-finite output'
        return audio, meta

    def wav(self, audio, rate=RATE):
        """Write mono float audio as a 16-bit WAV in the scratch folder and return its path."""
        self.index += 1
        path = self.directory / f'{self.index}.wav'
        with wave.open(str(path), 'wb') as handle:
            handle.setnchannels(1); handle.setsampwidth(2); handle.setframerate(rate)
            handle.writeframes((np.clip(audio, -1, 1) * 32767).astype('<i2').tobytes())
        return str(path)

    def render_tables(self, tables, parameters=None, events=None, seconds=1.0):
        """Render with user wavetables; returns audio, meta and the stored 31x2048 frames of each table."""
        request = dict(type='afm_synth', mode='render', sampleRate=RATE, blockSize=128, frames=int(seconds * RATE),
                       parameters=parameters or {}, events=events or [], wavetables=[])
        outputs = []
        for table in tables:
            self.index += 1
            out = self.directory / f'{self.index}.table'
            request['wavetables'].append({**table, 'output': str(out)})
            outputs.append(out)
        self.index += 1
        output = self.directory / f'{self.index}.f32'
        request['output'] = str(output)
        meta, _ = self.call(request)
        audio = np.fromfile(output, dtype='<f4').reshape(-1, 2).astype(np.float64)
        frames = [np.fromfile(o, dtype='<f4').reshape(31, 2048) for o in outputs]
        return audio, meta, frames

    def curve(self, **spec):
        meta, _ = self.call(dict(type='afm_synth', mode='curve', **spec))
        return np.array(meta['values'])

    def render_shapes(self, shapes, parameters=None, events=None, seconds=1.0, bpm=120):
        request = dict(type='afm_synth', mode='render', sampleRate=RATE, blockSize=128, frames=int(seconds * RATE),
                       parameters=parameters or {}, events=events or [], lfoShapes=shapes, bpm=bpm)
        self.index += 1
        output = self.directory / f'{self.index}.f32'
        request['output'] = str(output)
        meta, _ = self.call(request)
        return np.fromfile(output, dtype='<f4').reshape(-1, 2).astype(np.float64), meta

    def render_tuned(self, tuning, parameters=None, events=None, seconds=1.0):
        request = dict(type='afm_synth', mode='render', sampleRate=RATE, blockSize=128, frames=int(seconds * RATE),
                       parameters=parameters or {}, events=events or [], tuning=tuning)
        self.index += 1
        output = self.directory / f'{self.index}.f32'
        request['output'] = str(output)
        self.call(request)
        return np.fromfile(output, dtype='<f4').reshape(-1, 2).astype(np.float64)

    def close(self):
        shutil.rmtree(self.directory, ignore_errors=True)


def on(note, frame=0, velocity=1.0):
    return dict(frame=int(frame), type='on', note=note, velocity=velocity)


def off(note, frame):
    return dict(frame=int(frame), type='off', note=note)


def at(seconds):
    return int(round(seconds * RATE))


def hz(note):
    return 440.0 * 2 ** ((note - 69) / 12)


def db(x):
    return 20 * np.log10(max(float(x), 1e-15))


def rms(x):
    return float(np.sqrt(np.mean(np.square(np.asarray(x, dtype=np.float64)))))


def check(condition, message, report, **values):
    report.append(dict(check=message, passed=bool(condition), **{k: (round(v, 4) if isinstance(v, float) else v) for k, v in values.items()}))
    assert condition, f'{message}: {values}'


def peak_frequency(signal, low=20, high=20000):
    """Frequency of the strongest spectral peak, parabolic interpolation on a Hann-windowed log spectrum."""
    window = np.hanning(len(signal))
    spectrum = np.abs(np.fft.rfft(signal * window))
    frequencies = np.fft.rfftfreq(len(signal), 1 / RATE)
    band = (frequencies >= low) & (frequencies <= high)
    index = np.flatnonzero(band)[np.argmax(spectrum[band])]
    a, b, c = np.log(spectrum[index - 1:index + 2] + 1e-30)
    offset = .5 * (a - c) / (a - 2 * b + c)
    return (index + offset) * RATE / len(signal)


def harmonic_db(signal, fundamental, harmonic):
    """Level of one harmonic relative to the fundamental (projection over a whole number of cycles)."""
    t = np.arange(len(signal)) / RATE
    level = lambda f: 2 * abs(np.mean(signal * np.exp(-2j * np.pi * f * t)))
    return db(level(fundamental * harmonic) / level(fundamental))


def zero_crossing_frequency(signal):
    """Instantaneous frequency per positive-going zero crossing (for pure tones)."""
    s = np.asarray(signal)
    idx = np.flatnonzero((s[:-1] <= 0) & (s[1:] > 0))
    times = idx + s[idx] / (s[idx] - s[idx + 1])
    return times[1:] / RATE, RATE / np.diff(times)


def envelope(signal, window=.005):
    n = int(window * RATE)
    frames = len(signal) // n
    return np.sqrt(np.mean(np.square(signal[:frames * n].reshape(frames, n)), axis=1)) * np.sqrt(2)


def band_power(signal, low, high):
    # Hann window: without it, edge discontinuities leak passband energy into the stopband (~-60 dB floor).
    spectrum = np.abs(np.fft.rfft(signal * np.hanning(len(signal)))) ** 2
    frequencies = np.fft.rfftfreq(len(signal), 1 / RATE)
    return float(np.sum(spectrum[(frequencies >= low) & (frequencies < high)]))


# ---------------------------------------------------------------- groups
def specs(synth, report):
    m, _ = synth.call(dict(type='afm_synth', mode='specs'))
    rows = m['specs']
    ids = [r['id'] for r in rows]
    check(len(rows) == m['parameterCount'] and len(set(ids)) == len(ids), 'parameter table is complete and unique', report,
          count=len(rows))
    check(all(r['minimum'] <= r['initial'] <= r['maximum'] for r in rows), 'every default lies inside its range', report)
    choice = [r for r in rows if r['choices']]
    check(all(len(r['choices']) == r['maximum'] + 1 and r['minimum'] == 0 and r['step'] == 1 for r in choice),
          'choice parameters map one index per option', report, choices=len(choice))
    by_id = {r['id']: r for r in rows}
    check(len(by_id['m1.target']['choices']) == 53 and len(by_id['m1.source']['choices']) == 26,
          'modulation matrix lists 53 targets and 26 sources', report)
    check(all(f'{p}.{k}' in by_id for p in 'abc' for k in ('table', 'position', 'warp', 'unison', 'detune', 'level'))
          and all(f'f{i}.{k}' in by_id for i in (1, 2) for k in ('type', 'cutoff', 'resonance', 'drive', 'envAmount'))
          and all(f'lfo{i}.rate' in by_id for i in range(1, 5)) and all(f'm{i}.amount' in by_id for i in range(1, 17)),
          'oscillator, filter, LFO and matrix parameters are addressable by id', report)


def presets(synth, report):
    m, _ = synth.call(dict(type='afm_synth', mode='presets'))
    check(not m['problems'] and len(m['presets']) >= 30, 'factory sounds use valid ids and values', report,
          count=len(m['presets']), problems=m['problems'])
    levels = []
    for preset in m['presets']:
        name, category = preset['name'], preset['category']
        notes = [36] if category == '贝斯' else [72] if category == '主音' and name != '超级锯齿' else [60, 64, 67]
        events = [on(n) for n in notes] + [off(n, at(1.5)) for n in notes]
        y, meta = synth.render(events=events, seconds=3.0, preset=name)
        levels.append(dict(name=name, notes=notes, peak_db=round(db(np.max(np.abs(y))), 1), rms_db=round(db(rms(y[: at(1.5)])), 1)))
    report.append(dict(levels=levels))
    for row in levels:
        check(row['peak_db'] < -1 and row['peak_db'] > -12 and row['rms_db'] > -30,
              f"preset {row['name']} peaks between -12 and -1 dBFS", report, peak_db=row['peak_db'], rms_db=row['rms_db'])


def oscillator(synth, report):
    y, _ = synth.render(SINE, [on(69)], 1.2)
    f = peak_frequency(y[at(.2):, 0])
    check(abs(f - 440) < .05, 'A4 renders 440 Hz', report, measured_hz=f)
    for parameters, expected, label in [({'a.semi': 7}, hz(76), 'semitone +7'), ({'a.fine': 50}, 440 * 2 ** (50 / 1200), 'fine +50 ct'),
                                        ({'a.octave': -2}, 110.0, 'octave -2'), ({'transpose': 12}, 880.0, 'transpose +12')]:
        y, _ = synth.render({**SINE, **parameters}, [on(69)], 1.2)
        f = peak_frequency(y[at(.2):, 0])
        check(abs(f / expected - 1) < 1e-4, f'{label} follows equal temperament', report, measured_hz=f, expected_hz=expected)

    # Band limiting: a C7 saw has no partials between harmonics below 17.5 kHz.
    y, _ = synth.render({'f1.on': 0}, [on(96)], 1.2)
    x = y[at(.2):at(1.2), 0]
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    freqs = np.fft.rfftfreq(len(x), 1 / RATE)
    f0 = hz(96)
    near = np.min(np.abs(freqs[:, None] - f0 * np.arange(1, 12)[None, :]), axis=1) < 6
    inband = freqs < 17500
    alias = db(np.sqrt(np.sum(spectrum[inband & ~near]) / np.sum(spectrum)))
    check(alias < -60, 'C7 saw aliasing below 17.5 kHz', report, alias_db=alias)

    # Wavetable morph of the basic table: sine -> triangle -> saw -> square.
    shapes = {0: ('sine', 3, -60, None), 1 / 3: ('triangle', 3, -19.08, 1.0), 1: ('square', 3, -9.54, 1.0)}
    for position, (name, harmonic, expected, tolerance) in shapes.items():
        y, _ = synth.render({'a.position': position, 'f1.on': 0}, [on(45)], 1.2)
        level = harmonic_db(y[at(.2):at(1.2), 0], hz(45), harmonic)
        ok = level < expected if tolerance is None else abs(level - expected) < tolerance
        check(ok, f'basic table at {position:.3f} is a {name}', report, h3_db=level, expected_db=expected)
    y, _ = synth.render({'a.position': 2 / 3, 'f1.on': 0}, [on(45)], 1.2)
    check(abs(harmonic_db(y[at(.2):at(1.2), 0], hz(45), 2) + 6.02) < 1, 'basic table at 2/3 is a saw (h2 = -6 dB)', report)

    # Unison: power-normalised loudness, detune spread, stereo width.
    one, _ = synth.render(SINE, [on(69)], 1.0)
    seven, _ = synth.render({**SINE, 'a.unison': 7, 'a.detune': .5}, [on(69)], 1.0)
    check(abs(db(rms(seven[at(.2):]) / rms(one[at(.2):]))) < 2.5, 'unison keeps loudness (power normalised)', report,
          change_db=db(rms(seven[at(.2):]) / rms(one[at(.2):])))
    corr = np.corrcoef(seven[at(.2):, 0], seven[at(.2):, 1])[0, 1]
    check(corr < .9, 'unison width spreads voices across the stereo field', report, correlation=float(corr))
    narrow, _ = synth.render({**SINE, 'a.unison': 7, 'a.detune': .5, 'a.width': 0}, [on(69)], .5)
    check(np.max(np.abs(narrow[:, 0] - narrow[:, 1])) < 1e-6, 'unison width 0 is mono', report)
    pair, _ = synth.render({**SINE, 'a.unison': 2, 'a.detune': 1, 'a.width': 0}, [on(69)], 2.2)
    x = pair[at(.2):, 0]
    low, high = peak_frequency(x, 380, 440), peak_frequency(x, 440, 500)
    check(abs(low - hz(68)) < .5 and abs(high - hz(70)) < .5, 'detune 1 spreads two voices by +/-100 cents', report,
          low_hz=low, high_hz=high)

    # Warp: FM adds sidebands, hard sync keeps the fundamental, sub sits an octave down.
    clean, _ = synth.render(SINE, [on(57)], 1.2)
    fm, _ = synth.render({**SINE, 'a.warp': 7, 'a.warpAmount': .3}, [on(57)], 1.2)
    check(harmonic_db(clean[at(.2):at(1.2), 0], 220, 2) < -60 and harmonic_db(fm[at(.2):at(1.2), 0], 220, 2) > -30,
          'FM warp (self sine at ratio 1) adds harmonics', report, fm_h2_db=harmonic_db(fm[at(.2):at(1.2), 0], 220, 2))
    sync, _ = synth.render({'a.warp': 1, 'a.warpAmount': .5, 'f1.on': 0}, [on(57)], 1.2)
    check(abs(peak_frequency(sync[at(.2):, 0], 100, 300) - 220) < .1, 'sync warp keeps the played pitch', report)
    sub, _ = synth.render({'a.on': 0, 'sub.on': 1, 'f1.on': 0}, [on(69)], 1.2)
    check(abs(peak_frequency(sub[at(.2):, 0]) - 220) < .05, 'sub oscillator plays one octave down', report)

    # Noise colours: white rises 3 dB per octave in octave bands, pink is flat.
    for kind, expected in [(0, 12.0), (1, 0.0)]:
        y, _ = synth.render({'a.on': 0, 'noise.on': 1, 'noise.type': kind, 'noise.level': .5, 'f1.on': 0}, [on(60)], 3.0)
        x = y[at(.2):, 0]
        tilt = 10 * np.log10(band_power(x, 3200, 6400) / band_power(x, 200, 400))
        check(abs(tilt - expected) < 2, f"{'white' if kind == 0 else 'pink'} noise octave-band tilt", report,
              tilt_db=float(tilt), expected_db=expected)


def response(synth, parameters, frequencies, note=60, seconds=3.0):
    """|H| in dB at given frequencies: identical white noise with and without the filter."""
    base = {'a.on': 0, 'noise.on': 1, 'noise.level': .1}
    dry, _ = synth.render({**base, 'f1.on': 0}, [on(note)], seconds)
    wet, _ = synth.render({**base, **parameters}, [on(note)], seconds)
    x, y = dry[at(.3):, 0], wet[at(.3):, 0]
    result = []
    for f in frequencies:
        lo, hi = f / 2 ** (1 / 12), f * 2 ** (1 / 12)
        result.append(10 * np.log10(band_power(y, lo, hi) / band_power(x, lo, hi)))
    return result


def filter_(synth, report):
    at_fc, two_oct = response(synth, {'f1.type': 0, 'f1.cutoff': 1000, 'f1.resonance': 0}, [1000, 4000])
    check(abs(at_fc + 3) < 1 and abs(two_oct + 24) < 2, 'low-pass 12: -3 dB at cutoff, -24 dB two octaves up', report,
          fc_db=float(at_fc), two_octaves_db=float(two_oct))
    at_fc, two_oct = response(synth, {'f1.type': 1, 'f1.cutoff': 1000, 'f1.resonance': 0}, [1000, 4000])
    check(abs(at_fc + 3) < 1 and abs(two_oct + 48) < 3, 'low-pass 24 (Butterworth): -3 dB at cutoff, -48 dB two octaves up', report,
          fc_db=float(at_fc), two_octaves_db=float(two_oct))
    at_fc, two_down = response(synth, {'f1.type': 2, 'f1.cutoff': 1000, 'f1.resonance': 0}, [1000, 250])
    check(abs(at_fc + 3) < 1 and abs(two_down + 24) < 2, 'high-pass 12: -3 dB at cutoff, -24 dB two octaves down', report,
          fc_db=float(at_fc), two_octaves_db=float(two_down))
    at_fc, two_down = response(synth, {'f1.type': 3, 'f1.cutoff': 1000, 'f1.resonance': 0}, [1000, 250])
    check(abs(at_fc + 3) < 1 and abs(two_down + 48) < 3, 'high-pass 24: -48 dB two octaves down', report, two_octaves_db=float(two_down))
    centre, side = response(synth, {'f1.type': 4, 'f1.cutoff': 1000, 'f1.resonance': .6}, [1000, 4000])
    check(abs(centre) < 1.5 and side < -10, 'band-pass peaks at the cutoff', report, centre_db=float(centre), side_db=float(side))
    centre, side = response(synth, {'f1.type': 5, 'f1.cutoff': 1000, 'f1.resonance': .5}, [1000, 4000])
    check(centre < -15 and abs(side) < 2, 'notch removes the cutoff band', report, centre_db=float(centre))
    centre, side = response(synth, {'f1.type': 6, 'f1.cutoff': 1000, 'f1.resonance': .5}, [1000, 8000])
    check(centre > 6 and abs(side) < 1.5, 'peak filter boosts around the cutoff', report, centre_db=float(centre))
    a, b = response(synth, {'f1.type': 7, 'f1.cutoff': 500, 'f1.resonance': 0}, [4000, 8000])
    check(abs((b - a) + 24) < 3, 'ladder rolls off 24 dB per octave', report, slope_db=float(b - a))
    r = response(synth, {'f1.type': 0, 'f1.cutoff': 1000, 'f1.resonance': .9}, [1000, 500])
    check(r[0] > 12, 'resonance raises the cutoff peak', report, peak_db=float(r[0]))
    # Envelope amount: env2 at sustain 1 opens 200 Hz by 48 semitones -> 3.2 kHz.
    fc = response(synth, {'f1.type': 0, 'f1.cutoff': 200, 'f1.resonance': 0, 'f1.envAmount': 48, 'env2.attack': 0, 'env2.sustain': 1},
                  [3200])[0]
    check(abs(fc + 3) < 1.2, 'envelope amount moves the cutoff by semitones', report, response_at_3200_db=float(fc))
    # Key tracking 100 %: note 72 doubles a 500 Hz cutoff.
    fc = response(synth, {'f1.type': 0, 'f1.cutoff': 500, 'f1.resonance': 0, 'f1.keytrack': 1}, [1000], note=72)[0]
    check(abs(fc + 3) < 1.2, 'key tracking follows the played note', report, response_at_1000_db=float(fc))
    # Matrix: macro 1 -> filter 1 cutoff, amount 0.2 = 2 octaves.
    fc = response(synth, {'f1.type': 0, 'f1.cutoff': 250, 'f1.resonance': 0, 'macro1': 1, 'm1.source': 14, 'm1.target': 25,
                          'm1.amount': .2}, [1000])[0]
    check(abs(fc + 3) < 1.2, 'matrix macro -> cutoff (0.2 = 2 octaves)', report, response_at_1000_db=float(fc))
    # Serial routing: two 12 dB low-passes in series give 24 dB per octave.
    a, b = response(synth, {'f1.type': 0, 'f1.cutoff': 500, 'f1.resonance': 0, 'f2.on': 1, 'f2.type': 0, 'f2.cutoff': 500,
                            'f2.resonance': 0, 'filterRouting': 1}, [4000, 8000])
    check(abs((b - a) + 24) < 3, 'serial routing cascades both filters', report, slope_db=float(b - a))
    # Comb tuned to 440 Hz rings at its harmonics.
    y, _ = synth.render({'a.on': 0, 'noise.on': 1, 'noise.level': .1, 'f1.type': 8, 'f1.cutoff': 440, 'f1.resonance': .9}, [on(60)], 2.0)
    x = y[at(.3):, 0]
    ratio = 10 * np.log10(band_power(x, 435, 445) / band_power(x, 655, 665))
    check(ratio > 10, 'comb filter resonates at the cutoff harmonics', report, peak_to_valley_db=float(ratio))
    # Drive adds harmonics to a sine.
    clean, _ = synth.render({'a.position': 0, 'f1.type': 0, 'f1.cutoff': 20000}, [on(57)], 1.2)
    driven, _ = synth.render({'a.position': 0, 'f1.type': 0, 'f1.cutoff': 20000, 'f1.drive': 24}, [on(57)], 1.2)
    check(harmonic_db(driven[at(.2):at(1.2), 0], 220, 3) > harmonic_db(clean[at(.2):at(1.2), 0], 220, 3) + 20,
          'filter drive saturates', report, driven_h3_db=harmonic_db(driven[at(.2):at(1.2), 0], 220, 3))


def envelopes(synth, report):
    # Linear curve: half way through a 100 ms attack the level is about one half.
    y, _ = synth.render({**SINE, 'env1.attack': 100, 'env1.curve': 0}, [on(69)], .5)
    e = envelope(y[:, 0], .002)
    t = lambda s: int(s / .002)
    check(abs(e[t(.05)] / e[t(.3)] - .5) < .08, 'linear attack is half way at 50 ms', report, ratio=float(e[t(.05)] / e[t(.3)]))
    y, _ = synth.render({**SINE, 'env1.attack': 0, 'env1.decay': 200, 'env1.sustain': .5}, [on(69)], 1.0)
    e = envelope(y[:, 0], .005)
    check(abs(e[int(.8 / .005)] / e[0] - .5) < .03, 'sustain holds the set level', report, ratio=float(e[int(.8 / .005)] / e[0]))
    y, _ = synth.render({**SINE, 'env1.attack': 0, 'env1.hold': 100, 'env1.decay': 50, 'env1.sustain': 0}, [on(69)], .5)
    e = envelope(y[:, 0], .005)
    check(e[int(.09 / .005)] / e[1] > .97 and e[int(.3 / .005)] / e[1] < .01, 'hold keeps the peak, then decays', report)
    y, _ = synth.render({**SINE, 'env1.release': 200, 'env1.curve': 0}, [on(69), off(69, at(.3))], 1.0)
    e = envelope(y[:, 0], .005)
    half = e[int(.4 / .005)] / e[int(.25 / .005)]
    check(abs(half - .5) < .1 and e[int(.55 / .005)] < 1e-4, 'linear release reaches zero after the release time', report,
          ratio_at_100ms=float(half))
    y, _ = synth.render({**SINE, 'env1.release': 200, 'env1.curve': 1}, [on(69), off(69, at(.3))], 1.0)
    e = envelope(y[:, 0], .005)
    check(e[int(.4 / .005)] / e[int(.25 / .005)] < .3, 'exponential curve drops faster early', report)


def voices(synth, report):
    # Polyphony 4: the first two of six notes are stolen within a few milliseconds.
    notes = [48, 52, 55, 60, 64, 67]
    y, meta = synth.render({**SINE, 'polyphony': 4}, [on(n, i * 16) for i, n in enumerate(notes)], 1.0)
    x = y[at(.2):, 0]
    gone = max(10 * np.log10(band_power(x, hz(n) - 3, hz(n) + 3) / band_power(x, hz(67) - 3, hz(67) + 3)) for n in notes[:2])
    check(meta['maxVoices'] <= 6 and gone < -40, 'polyphony limit steals the oldest voices', report,
          max_voices=meta['maxVoices'], stolen_db=float(gone))
    # Legato glide: 100 ms constant-time glide from A3 to A4 without retriggering the envelope.
    y, _ = synth.render({**SINE, 'voiceMode': 2, 'glide': 100, 'env1.attack': 50}, [on(57), on(69, at(.5))], 1.0)
    times, freq = zero_crossing_frequency(y[:, 0])
    mid = np.median(freq[(times > .548) & (times < .552)])
    end = np.median(freq[(times > .7) & (times < .9)])
    check(abs(12 * np.log2(mid / 220) - 6) < .7 and abs(end - 440) < .5, 'legato glide is constant-time in semitones', report,
          mid_hz=float(mid), end_hz=float(end))
    e = envelope(y[:, 0], .005)
    check(e[int(.51 / .005)] / e[int(.49 / .005)] > .95, 'legato does not retrigger the envelope', report)
    # Mono last-note priority: releasing the top key returns to the held one.
    y, _ = synth.render({**SINE, 'voiceMode': 1}, [on(57), on(69, at(.3)), off(69, at(.6))], 1.0)
    check(abs(peak_frequency(y[at(.7):, 0]) - 220) < .5, 'mono returns to the held key', report)
    # Sustain pedal.
    events = [dict(frame=0, type='pedal', value=1), on(69), off(69, at(.1)), dict(frame=at(.6), type='pedal', value=0)]
    y, _ = synth.render({**SINE, 'env1.release': 50}, events, 1.0)
    check(rms(y[at(.4):at(.55), 0]) > .1 and rms(y[at(.8):, 0]) < 1e-4, 'sustain pedal holds notes until lifted', report)
    # Pitch bend and velocity.
    y, _ = synth.render(SINE, [dict(frame=0, type='bend', value=1), on(69)], 1.2)
    check(abs(peak_frequency(y[at(.2):, 0]) - hz(71)) < .1, 'pitch bend +1 = bend range (2 semitones)', report)
    loud, _ = synth.render({**SINE, 'velocity': 1}, [on(69, 0, 1.0)], .5)
    soft, _ = synth.render({**SINE, 'velocity': 1}, [on(69, 0, .5)], .5)
    change = db(rms(soft[at(.1):]) / rms(loud[at(.1):]))
    check(abs(change - 20 * np.log10(.5 ** 1.6)) < .5, 'velocity sensitivity follows v^1.6', report, change_db=change)
    # Identical retrigger of the same key releases the previous voice instead of stacking.
    y, meta = synth.render({**SINE, 'env1.release': 5}, [on(69), on(69, at(.2)), on(69, at(.4))], .8)
    check(rms(y[at(.6):, 0]) < .8, 'retriggering a key does not stack copies', report, rms=rms(y[at(.6):, 0]))


def lfo(synth, report):
    # Vibrato: LFO1 5 Hz sine -> pitch, amount 1/24 = 1 semitone.
    y, _ = synth.render({**SINE, 'lfo1.rate': 5, 'm1.source': 4, 'm1.target': 1, 'm1.amount': 1 / 24}, [on(69)], 2.0)
    times, freq = zero_crossing_frequency(y[:, 0])
    sel = times > .3
    lo, hi = np.percentile(freq[sel], 1), np.percentile(freq[sel], 99)
    check(abs(lo - hz(68)) < 4 and abs(hi - hz(70)) < 4, 'LFO -> pitch swings +/- 1 semitone', report, low_hz=float(lo), high_hz=float(hi))
    spectrum = np.abs(np.fft.rfft(freq[sel] - np.mean(freq[sel])))
    rate = np.fft.rfftfreq(np.sum(sel), np.mean(np.diff(times[sel])))[np.argmax(spectrum)]
    check(abs(rate - 5) < .3, 'LFO rate in Hz', report, measured_hz=float(rate))
    # Tempo sync: 1/4 at 120 BPM = 2 Hz tremolo.
    y, _ = synth.render({**SINE, 'lfo1.sync': 1, 'lfo1.division': 6, 'm1.source': 4, 'm1.target': 44, 'm1.amount': .5},
                        [on(69)], 3.0, bpm=120)
    e = envelope(y[:, 0], .01)[30:]
    spectrum = np.abs(np.fft.rfft(e - np.mean(e)))
    rate = np.fft.rfftfreq(len(e), .01)[np.argmax(spectrum)]
    check(abs(rate - 2) < .15 and np.max(e) / np.min(e) > 2.5, 'synced LFO follows the tempo (1/4 at 120 BPM = 2 Hz)', report,
          measured_hz=float(rate), depth=float(np.max(e) / np.min(e)))
    # One-shot mode: one cycle of a falling saw, then holds.
    y, _ = synth.render({**SINE, 'lfo1.mode': 2, 'lfo1.shape': 3, 'lfo1.rate': 4, 'm1.source': 4, 'm1.target': 44, 'm1.amount': .5},
                        [on(69)], 1.0)
    e = envelope(y[:, 0], .01)
    check(np.std(e[40:]) / np.mean(e[40:]) < .01, 'one-shot LFO stops after one cycle', report)
    # Fade-in.
    y, _ = synth.render({**SINE, 'lfo1.rate': 6, 'lfo1.fade': 800, 'm1.source': 4, 'm1.target': 44, 'm1.amount': .5}, [on(69)], 1.5)
    e = envelope(y[:, 0], .01)
    early, late = np.ptp(e[2:20]), np.ptp(e[100:140])
    check(early < late * .4, 'LFO fade-in ramps the depth', report, early=float(early), late=float(late))
    # Via: LFO depth scaled by the mod wheel.
    params = {**SINE, 'lfo1.rate': 5, 'm1.source': 4, 'm1.target': 1, 'm1.amount': 1 / 24, 'm1.via': 11}
    y0, _ = synth.render(params, [on(69)], 1.0)
    y1, _ = synth.render(params, [dict(frame=0, type='wheel', value=1), on(69)], 1.0)
    f0 = zero_crossing_frequency(y0[:, 0])[1]
    f1 = zero_crossing_frequency(y1[:, 0])[1]
    check(np.ptp(f0[50:]) < 1 and np.ptp(f1[50:]) > 30, 'via source (mod wheel) scales the route', report)


def fx(synth, report):
    blip = {**SINE, 'env1.attack': 0, 'env1.decay': 10, 'env1.sustain': 0, 'env1.release': 5}
    y, _ = synth.render({**blip, 'delay.on': 1, 'delay.sync': 0, 'delay.time': 250, 'delay.feedback': .5, 'delay.mix': .5,
                         'delay.pingPong': 0, 'delay.tone': 20000}, [on(69)], 1.0)
    e = envelope(y[:, 0], .002)
    first = int(np.argmax(e[int(.2 / .002):int(.3 / .002)])) * .002 + .2
    a, b = np.max(e[int(.2 / .002):int(.3 / .002)]), np.max(e[int(.45 / .002):int(.55 / .002)])
    check(abs(first - .25) < .006 and abs(db(b / a) + 6.02) < 1.5, 'delay echoes at 250 ms with feedback 0.5', report,
          echo_s=first, second_echo_db=db(b / a))
    y, _ = synth.render({**blip, 'delay.on': 1, 'delay.division': 3, 'delay.mix': .5, 'delay.pingPong': 0}, [on(69)], 1.0, bpm=120)
    e = envelope(y[:, 0], .002)
    first = int(np.argmax(e[int(.4 / .002):int(.6 / .002)])) * .002 + .4
    check(abs(first - .5) < .006, 'synced delay: 1/4 at 120 BPM = 500 ms', report, echo_s=first)
    y, _ = synth.render({**blip, 'delay.on': 1, 'delay.sync': 0, 'delay.time': 200, 'delay.mix': 1, 'delay.pingPong': 1,
                         'delay.feedback': .5}, [on(69)], 1.0)
    l1, r1 = rms(y[at(.19):at(.23), 0]), rms(y[at(.19):at(.23), 1])
    l2, r2 = rms(y[at(.39):at(.43), 0]), rms(y[at(.39):at(.43), 1])
    check(l1 > 10 * r1 and r2 > 10 * l2, 'ping-pong alternates left and right', report)
    note = {**SINE, 'env1.attack': 0, 'env1.decay': 300, 'env1.sustain': 0}
    dry, _ = synth.render(note, [on(69)], 1.6)
    wet, _ = synth.render({**note, 'reverb.on': 1, 'reverb.decay': 2, 'reverb.mix': 1}, [on(69)], 1.6)
    early, late = db(rms(wet[at(.5):at(.6)])), db(rms(wet[at(1.1):at(1.2)]))
    rt60 = 60 / ((early - late) / .6)
    check(rms(dry[at(.5):]) < 1e-5 and early > -60 and abs(rt60 / 2 - 1) < .15, 'reverb tail decays with the set RT60', report,
          tail_db=early, rt60_s=rt60)
    clean, _ = synth.render(SINE, [on(57)], 1.2)
    for kind, name in enumerate(['soft clip', 'hard clip', 'fold', 'tube']):
        dist, _ = synth.render({**SINE, 'dist.on': 1, 'dist.type': kind, 'dist.drive': 24}, [on(57)], 1.2)
        h = max(harmonic_db(dist[at(.2):at(1.2), 0], 220, k) for k in (2, 3))
        check(h > -30, f'distortion {name} adds harmonics', report, strongest_db=h)
    # 2-bit crushing of a sine (the output DC blocker smooths the steps, so measure the distortion instead).
    crush, _ = synth.render({**SINE, 'dist.on': 1, 'dist.type': 4, 'dist.drive': 36}, [on(57)], 1.2)
    check(harmonic_db(crush[at(.2):at(1.2), 0], 220, 3) > -25, 'bit crusher quantises', report,
          h3_db=harmonic_db(crush[at(.2):at(1.2), 0], 220, 3))
    hold, _ = synth.render({**SINE, 'dist.on': 1, 'dist.type': 5, 'dist.drive': 36}, [on(57)], 1.2)
    image = 10 * np.log10(band_power(hold[at(.2):at(1.2), 0], 1200, 1800) / band_power(clean[at(.2):at(1.2), 0], 1200, 1800))
    check(image > 30, 'sample-rate reducer creates images', report, image_gain_db=float(image))
    chorus, _ = synth.render({**SINE, 'chorus.on': 1, 'chorus.mix': .5}, [on(69)], 1.0)
    corr = np.corrcoef(chorus[at(.2):, 0], chorus[at(.2):, 1])[0, 1]
    check(corr < .99, 'chorus widens a mono voice', report, correlation=float(corr))
    phaser, _ = synth.render({'a.on': 0, 'noise.on': 1, 'noise.level': .2, 'f1.on': 0, 'phaser.on': 1, 'phaser.mix': .5,
                              'phaser.rate': .02}, [on(60)], 2.0)
    noise, _ = synth.render({'a.on': 0, 'noise.on': 1, 'noise.level': .2, 'f1.on': 0}, [on(60)], 2.0)
    x, n = phaser[at(.3):at(1.0), 0], noise[at(.3):at(1.0), 0]
    ratios = [10 * np.log10(band_power(x, f, f * 1.06) / band_power(n, f, f * 1.06)) for f in np.geomspace(100, 8000, 60)]
    check(min(ratios) < -10, 'phaser cuts notches', report, deepest_db=float(min(ratios)))


def scope(synth, report):
    """The window's oscilloscope: pitch from the output, two cycles from a rising zero crossing, steady between calls."""
    def trace(**request):
        m, _ = synth.call(dict(type='afm_synth', mode='scope', **request))
        return m['hz'], np.array(m['values'], dtype=float)
    for shape, frequency, rate, tolerance in (('sine', 220.0, 48000, .01), ('saw', 110.0, 44100, .015), ('sine', 1000.0, 48000, .02),
                                              ('saw', 55.0, 96000, .02)):
        found, values = trace(shape=shape, hz=frequency, sampleRate=rate, count=4096)
        check(abs(found / frequency - 1) < tolerance, f'scope finds the pitch of a {frequency:g} Hz {shape} at {rate} Hz', report, found=found)
        rises = int(np.sum((values[:-1] < 0) & (values[1:] >= 0)))
        check(len(values) == 192 and 1 <= rises <= 3, f'scope shows about two cycles ({shape} {frequency:g} Hz)', report, rises=rises)
    _, first = trace(shape='sine', hz=220.0)
    check(abs(first[0]) < .03 and first[3] > first[0], 'scope starts on a rising zero crossing', report, start=float(first[0]))
    _, later = trace(shape='sine', hz=220.0, offset=37)
    check(float(np.max(np.abs(first - later))) < .03, 'a held note stands still (same view 37 samples later)', report,
          difference=float(np.max(np.abs(first - later))))
    found, values = trace(shape='silence')
    check(len(values) == 0 and found == 0, 'silence draws nothing', report, points=len(values))
    found, values = trace(shape='noise')
    check(len(values) == 192 and np.all(np.isfinite(values)), 'noise still draws a finite trace', report, hz=found)


def serum2(synth, report):
    """Serum 2-style additions: arpeggiator, second warp, LFO delay/smoothing, glide curve and mode, velocity curve,
    ENV 4 / LFO 6 / macros 5-8 as modulation sources."""
    def pitch(y, start, end):
        times, freq = zero_crossing_frequency(y[:, 0])
        window = freq[(times > start) & (times < end)]
        return float(np.median(window)) if len(window) else 0.0
    arp = {**SINE, 'arp.on': 1, 'arp.rate': 6, 'arp.gate': .5, 'env1.attack': 1, 'env1.release': 5}  # 1/16 at 120 BPM = 125 ms
    chord = [on(60), on(64), on(67)]
    y, _ = synth.render(arp, chord, 1.0)
    heard = [12 * np.log2(pitch(y, k * .125 + .012, k * .125 + .055) / 440) + 69 for k in range(6)]
    check(all(abs(h - n) < .3 for h, n in zip(heard, [60, 64, 67, 60, 64, 67])), 'arpeggiator plays the held chord upwards on 1/16 steps',
          report, notes=[round(h, 2) for h in heard])
    gap = max(rms(y[at(k * .125 + .085):at(k * .125 + .12), 0]) for k in range(6))
    check(gap < .02 * rms(y[at(.015):at(.055), 0]), 'arpeggiator gate 50 % leaves the second half of each step silent', report, gap_rms=gap)
    y, _ = synth.render({**arp, 'arp.mode': 2}, chord, 1.0)
    heard = [round(12 * np.log2(pitch(y, k * .125 + .012, k * .125 + .055) / 440) + 69) for k in range(6)]
    check(heard == [60, 64, 67, 64, 60, 64], 'up-down turns at the ends without repeating them', report, notes=heard)
    y, _ = synth.render({**arp, 'arp.octaves': 2}, chord, 1.0)
    heard = [round(12 * np.log2(pitch(y, k * .125 + .012, k * .125 + .055) / 440) + 69) for k in range(6)]
    check(heard == [60, 64, 67, 72, 76, 79], 'two arpeggiator octaves', report, notes=heard)
    y, _ = synth.render({**arp, 'arp.mode': 6}, chord, .5)
    x = y[at(.012):at(.055), 0]
    weakest = min(band_power(x, hz(n) - 25, hz(n) + 25) for n in (60, 64, 67)) / band_power(x, 20, 20000)
    check(weakest > .15, 'chord mode plays every held key on each step', report, weakest_share=weakest)
    released = chord + [off(60, at(.3)), off(64, at(.3)), off(67, at(.3))]
    latched, _ = synth.render({**arp, 'arp.latch': 1}, released, 1.0)
    unlatched, _ = synth.render(arp, released, 1.0)
    check(rms(latched[at(.5):at(1.0), 0]) > .05 and rms(unlatched[at(.4):at(1.0), 0]) < 1e-3, 'latch keeps the pattern after the keys are let go',
          report, latched=rms(latched[at(.5):, 0]), released=rms(unlatched[at(.4):, 0]))

    saw = {'f1.on': 0, 'a.position': 2 / 3}
    first, _ = synth.render({**saw, 'a.warp': 1, 'a.warpAmount': .5}, [on(57)], .4)
    second, _ = synth.render({**saw, 'a.warp2': 1, 'a.warp2Amount': .5}, [on(57)], .4)
    both, _ = synth.render({**saw, 'a.warp': 1, 'a.warpAmount': .5, 'a.warp2': 5, 'a.warp2Amount': .8}, [on(57)], .4)
    check(np.max(np.abs(first - second)) < 1e-5 and np.max(np.abs(both - first)) > .05, 'warp 2 alone equals warp 1; both stages chain', report,
          same=float(np.max(np.abs(first - second))), chained=float(np.max(np.abs(both - first))))

    vibrato = {**SINE, 'lfo1.rate': 5, 'm1.source': 4, 'm1.target': 1, 'm1.amount': 1 / 24}
    y, _ = synth.render({**vibrato, 'lfo1.delay': 500}, [on(69)], 1.2)
    times, freq = zero_crossing_frequency(y[:, 0])
    early = np.ptp(freq[(times > .1) & (times < .45)])
    late = np.ptp(freq[(times > .7) & (times < 1.1)])
    check(early < 1 and late > 20, 'LFO delay holds the vibrato back for 500 ms', report, early_spread_hz=float(early), late_spread_hz=float(late))
    tremolo = {**SINE, 'lfo1.shape': 4, 'lfo1.rate': 4, 'm1.source': 4, 'm1.target': 44, 'm1.amount': -.5}
    sharp, _ = synth.render(tremolo, [on(69)], 1.0)
    soft, _ = synth.render({**tremolo, 'lfo1.smooth': .6}, [on(69)], 1.0)
    steepest = lambda y: float(np.max(np.abs(np.diff(envelope(y[at(.1):, 0], .002)))))
    check(steepest(soft) < steepest(sharp) / 3, 'LFO smoothing rounds a square into gentle slopes', report, sharp=steepest(sharp), smooth=steepest(soft))

    def glide_offset(curve):
        y, _ = synth.render({**SINE, 'voiceMode': 2, 'glide': 200, 'glideCurve': curve}, [on(57), on(69, at(.5))], .9)
        return 12 * np.log2(pitch(y, .548, .553) / 220)
    late_start, early_rush, linear = glide_offset(1), glide_offset(-1), glide_offset(0)
    check(late_start < 1.5 and early_rush > 6 and abs(linear - 3) < .7, 'glide curve: + leaves slowly, - rushes towards the new key',
          report, plus=late_start, minus=early_rush, linear=linear)
    apart = [on(57), off(57, at(.3)), on(69, at(.5))]
    always, _ = synth.render({**SINE, 'glide': 200, 'env1.release': 5}, apart, .9)
    legato, _ = synth.render({**SINE, 'glide': 200, 'glideMode': 1, 'env1.release': 5}, apart, .9)
    check(pitch(always, .53, .56) < 400 and abs(pitch(legato, .53, .56) - 440) < 2, '仅连奏: no glide from a key already let go', report,
          always_hz=pitch(always, .53, .56), legato_hz=pitch(legato, .53, .56))

    loud, _ = synth.render({**SINE, 'velocity': 1, 'velocityCurve': 1}, [on(69, 0, 1.0)], .5)
    soft, _ = synth.render({**SINE, 'velocity': 1, 'velocityCurve': 1}, [on(69, 0, .5)], .5)
    change = db(rms(soft[at(.1):]) / rms(loud[at(.1):]))
    check(abs(change - 20 * np.log10(.5 ** (4 * 1.6))) < .8, 'velocity curve +1 bends v to v^4 before the level response', report, change_db=change)

    silent = lambda y: rms(y[at(.2):, 0]) < 1e-3
    y, _ = synth.render({**SINE, 'macro8': 1, 'm1.source': 25, 'm1.target': 8, 'm1.amount': -1}, [on(69)], .5)
    check(silent(y), 'macro 8 is a modulation source', report, rms=rms(y[at(.2):, 0]))
    y, _ = synth.render({**SINE, 'env4.attack': 1, 'env4.sustain': 1, 'm1.source': 19, 'm1.target': 8, 'm1.amount': -1}, [on(69)], .5)
    check(silent(y), 'envelope 4 is a modulation source', report, rms=rms(y[at(.2):, 0]))
    y, _ = synth.render({**SINE, 'lfo6.shape': 4, 'lfo6.rate': 4, 'm1.source': 21, 'm1.target': 8, 'm1.amount': -1}, [on(69)], 1.0)
    e = envelope(y[at(.1):, 0], .01)
    check(np.min(e) < .05 * np.max(e), 'LFO 6 is a modulation source', report, ratio=float(np.min(e) / np.max(e)))


def stability(synth, report):
    for kind in range(11):
        y, meta = synth.render({'a.unison': 4, 'noise.on': 1, 'noise.level': 1, 'f1.type': kind, 'f1.cutoff': 20000 if kind % 2 else 20,
                                'f1.resonance': 1, 'f1.drive': 36, 'a.level': 1}, [on(n) for n in (24, 60, 108)], 1.0)
        check(meta['peak'] < 16, f'filter type {kind} at full resonance and drive stays bounded', report, peak=meta['peak'])
    rng = np.random.default_rng(7)
    m, _ = synth.call(dict(type='afm_synth', mode='specs'))
    rows = [r for r in m['specs'] if r['id'] not in ('master', 'polyphony')]
    worst = 0.0
    for trial in range(25):
        parameters = {}
        for r in rows:
            if rng.random() < .35:
                value = rng.uniform(r['minimum'], r['maximum'])
                parameters[r['id']] = float(round(value) if r['step'] >= 1 else value)
        for key in ('reverb.decay',):
            parameters[key] = min(parameters.get(key, 2.5), 8.0)
        y, meta = synth.render(parameters, [on(48), on(60, 100), on(67, 200), off(60, at(.5)), on(84, at(.6))], 1.0)
        worst = max(worst, meta['peak'])
    check(worst < 64, 'random patches stay finite and bounded', report, worst_peak=worst)
    events = [on(60, 0), on(64, 1600), off(60, 24000), on(67, 32000)]
    a, _ = synth.render({'a.unison': 3, 'lfo1.rate': 3, 'm1.source': 4, 'm1.target': 25, 'm1.amount': .2, 'f1.cutoff': 2000,
                         'reverb.on': 1, 'delay.on': 1, 'chorus.on': 1}, events, 1.0, block=64)
    b, _ = synth.render({'a.unison': 3, 'lfo1.rate': 3, 'm1.source': 4, 'm1.target': 25, 'm1.amount': .2, 'f1.cutoff': 2000,
                         'reverb.on': 1, 'delay.on': 1, 'chorus.on': 1}, events, 1.0, block=512)
    check(np.max(np.abs(a - b)) < 1e-5, 'block-size independent (64 vs 512)', report, difference=float(np.max(np.abs(a - b))))
    c, _ = synth.render({'a.unison': 3, 'lfo1.rate': 3, 'm1.source': 4, 'm1.target': 25, 'm1.amount': .2, 'f1.cutoff': 2000,
                         'reverb.on': 1, 'delay.on': 1, 'chorus.on': 1}, events, 1.0, block=64)
    check(np.array_equal(a, c), 'deterministic renders', report)
    for rate in (44100, 96000):
        y, _ = synth.render({**SINE}, [on(69)], 1.2, rate=rate)
        x = y[int(.2 * rate):, 0]
        spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x))))
        k = int(np.argmax(spectrum))
        a1, b1, c1 = np.log(spectrum[k - 1:k + 2])
        f = (k + .5 * (a1 - c1) / (a1 - 2 * b1 + c1)) * rate / len(x)
        check(abs(f - 440) < .05, f'tuning holds at {rate} Hz', report, measured_hz=float(f))


def cpu(synth, report):
    heavy = {f'{o}.{k}': v for o in 'abc' for k, v in (('on', 1), ('unison', 8), ('detune', .3))}
    heavy.update({'f2.on': 1, 'f2.type': 7, 'f2.cutoff': 3000, 'polyphony': 16, 'm1.source': 4, 'm1.target': 25, 'm1.amount': .1,
                  'dist.on': 1, 'chorus.on': 1, 'phaser.on': 1, 'delay.on': 1, 'reverb.on': 1})
    notes = list(range(48, 64))
    _, meta = synth.render(heavy, [on(n) for n in notes], 3.0, block=128)
    share = meta['blockMicrosMedian'] / meta['blockMicrosBudget'] * 100
    check(share < 60, '16 voices x 3 oscillators x 8 unison, both filters, all FX: CPU share of one core', report,
          percent=float(share), median_us=meta['blockMicrosMedian'], budget_us=meta['blockMicrosBudget'])
    _, meta = synth.render({}, [on(n) for n in (48, 55, 60, 64, 67, 72, 76, 79)], 3.0, preset='超级锯齿')
    share = meta['blockMicrosMedian'] / meta['blockMicrosBudget'] * 100
    check(share < 20, 'supersaw preset, 8-note chord: CPU share of one core', report, percent=float(share))


def wavetables(synth, report):
    custom = {'a.table': 10, 'f1.on': 0}
    # A single sine cycle given as samples plays a pure tone at the played pitch.
    sine = np.sin(2 * np.pi * np.arange(2048) / 2048).tolist()
    y, _, frames = synth.render_tables([dict(oscillator=0, cycles=[sine])], custom, [on(69)], 1.2)
    x = y[at(.2):at(1.2), 0]
    check(abs(peak_frequency(x) - 440) < .05 and harmonic_db(x, 440, 2) < -60, 'a custom sine cycle plays a pure A4', report,
          h2_db=harmonic_db(x, 440, 2))
    check(np.max(np.abs(frames[0][0] - np.array(sine))) < 1e-3, 'stored frames keep the cycle (and survive the int16 round trip)', report)
    # A 100-sample square is resampled and band-limited: odd harmonics at 1/n, nothing aliased at C7.
    square = [1.0] * 50 + [-1.0] * 50
    y, _, _ = synth.render_tables([dict(oscillator=0, cycles=[square])], custom, [on(45)], 1.2)
    check(abs(harmonic_db(y[at(.2):at(1.2), 0], hz(45), 3) + 9.54) < 1, 'any cycle length is resampled (square h3 = -9.5 dB)', report)
    y, _, _ = synth.render_tables([dict(oscillator=0, cycles=[square])], custom, [on(96)], 1.2)
    x = y[at(.2):at(1.2), 0]
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    freqs = np.fft.rfftfreq(len(x), 1 / RATE)
    near = np.min(np.abs(freqs[:, None] - hz(96) * np.arange(1, 12)[None, :]), axis=1) < 6
    alias = db(np.sqrt(np.sum(spectrum[(freqs < 17500) & ~near]) / np.sum(spectrum)))
    check(alias < -60, 'custom tables are band-limited like the built-in ones', report, alias_db=alias)
    # Harmonic keyframes: an AI can write spectra directly.
    y, _, _ = synth.render_tables([dict(oscillator=0, harmonics=[[1, 0, .5]])], custom, [on(57)], 1.2)
    x = y[at(.2):at(1.2), 0]
    check(abs(harmonic_db(x, 220, 3) + 6.02) < .3 and harmonic_db(x, 220, 2) < -60, 'harmonic amplitudes set the spectrum', report,
          h3_db=harmonic_db(x, 220, 3))
    morph = [dict(oscillator=0, harmonics=[[1], [0, 1]])]
    low, _, _ = synth.render_tables(morph, {**custom, 'a.position': 0}, [on(57)], 1.2)
    high, _, _ = synth.render_tables(morph, {**custom, 'a.position': 1}, [on(57)], 1.2)
    middle, _, _ = synth.render_tables(morph, {**custom, 'a.position': .5}, [on(57)], 1.2)
    check(abs(peak_frequency(low[at(.2):, 0]) - 220) < .1 and abs(peak_frequency(high[at(.2):, 0]) - 440) < .1
          and abs(harmonic_db(middle[at(.2):at(1.2), 0], 220, 2)) < .5, 'keyframes morph across the position', report)
    # Pitched audio import: a 220 Hz saw that brightens over two seconds becomes a dull-to-bright table.
    t = np.arange(int(2.0 * RATE)) / RATE
    corner = 1.5 * 40 ** (t / t[-1])
    saw = sum(np.sin(2 * np.pi * 220 * h * t) / h / np.sqrt(1 + (h / corner) ** 4) for h in range(1, 60))
    path = synth.wav(.5 * saw / np.max(np.abs(saw)))
    table = [dict(oscillator=0, audio=path, mode='pitched')]
    dull, meta, frames = synth.render_tables(table, {**custom, 'a.position': 0}, [on(69)], 1.2)
    bright, _, _ = synth.render_tables(table, {**custom, 'a.position': 1}, [on(69)], 1.2)
    found = meta['wavetables'][0]
    centroid = lambda sig: np.sum(np.fft.rfftfreq(len(sig), 1 / RATE) * np.abs(np.fft.rfft(sig))) / np.sum(np.abs(np.fft.rfft(sig)))
    check(abs(found['frequency'] - 220) < 1 and not found['fellBack'], 'pitched import detects the source pitch', report,
          detected_hz=found['frequency'])
    check(abs(peak_frequency(dull[at(.2):, 0]) - 440) < .1, 'imported table plays at the keyboard pitch', report)
    check(centroid(bright[at(.2):at(1.2), 0]) > 2 * centroid(dull[at(.2):at(1.2), 0]), 'imported frames follow the timbre over time',
          report, dull_hz=float(centroid(dull[at(.2):at(1.2), 0])), bright_hz=float(centroid(bright[at(.2):at(1.2), 0])))
    corr = np.corrcoef(frames[0][10], frames[0][11])[0, 1]
    check(corr > .95, 'pitched frames are phase-aligned (neighbours correlate)', report, correlation=float(corr))
    # Window import (Serum style): 2048-sample windows of a 23.4375 Hz sine are each one sine cycle.
    tone = np.sin(2 * np.pi * np.arange(48000) / 2048)
    y, meta, _ = synth.render_tables([dict(oscillator=0, audio=synth.wav(.8 * tone), mode='windows', windowSamples=2048)],
                                     custom, [on(69)], 1.2)
    x = y[at(.2):at(1.2), 0]
    check(meta['wavetables'][0]['windowSamples'] == 2048 and harmonic_db(x, 440, 2) < -50, 'window import slices fixed cycles', report)
    # Invalid input is refused instead of producing noise.
    for spec, label in [(dict(oscillator=0, cycles=[[0.0] * 8]), 'too-short cycle'),
                        (dict(oscillator=0, harmonics=[[1.0] * 1100]), 'more than 1023 harmonics'),
                        (dict(oscillator=0, audio=synth.wav(np.zeros(4800))), 'silent audio')]:
        try:
            synth.render_tables([spec], custom, [on(69)], .1)
            refused = False
        except AssertionError as error:
            refused = 'Wavetable rejected' in str(error) or 'silent' in str(error)
        check(refused, f'{label} is refused', report)
    # Each oscillator holds its own table.
    y, _, _ = synth.render_tables([dict(oscillator=0, harmonics=[[1]]), dict(oscillator=1, harmonics=[[0, 0, 1]])],
                                  {**custom, 'b.on': 1, 'b.table': 10, 'a.level': .5, 'b.level': .5}, [on(57)], 1.2)
    x = y[at(.2):at(1.2), 0]
    check(abs(harmonic_db(x, 220, 3)) < .5 and harmonic_db(x, 220, 2) < -60, 'oscillators keep separate custom tables', report)


def lfoshapes(synth, report):
    # Curve maths: straight segments, bends, steps, glide.
    ramp = synth.curve(points=[[0, -1], [1, 1]], samples=101)
    check(np.max(np.abs(ramp - np.linspace(-1, 1, 101))) < 1e-6, 'two points draw a straight ramp', report)
    bent = synth.curve(points=[[0, -1, .5], [1, 1]], samples=101)
    check(abs(bent[50] - (-1 + 2 * .5 ** 3)) < 1e-3, 'bend +0.5 is t^3 (slow start)', report, midpoint=float(bent[50]))
    eased = synth.curve(points=[[0, -1, -.5], [1, 1]], samples=101)
    check(abs(eased[50] - (-1 + 2 * (1 - .5 ** 3))) < 1e-3, 'bend -0.5 mirrors it (fast start)', report, midpoint=float(eased[50]))
    steps = synth.curve(steps=[-1, 1, .5, 0], samples=401)
    check(abs(steps[50] + 1) < 1e-6 and abs(steps[150] - 1) < 1e-6 and abs(steps[250] - .5) < 1e-6 and abs(steps[350]) < 1e-6,
          'steps hold each value for its share of the cycle', report)
    edge = np.max(np.abs(np.diff(steps)))
    check(edge > 1.5, 'steps switch hard without glide', report, largest_jump=float(edge))
    glide = synth.curve(steps=[-1, 1], glide=.5, samples=401)
    check(abs(glide[150]) < .2 and abs(glide[50] + 1) < 1e-6, 'glide slides into the next step', report, mid_glide=float(glide[150]))
    for spec, label in [(dict(points=[[.5, 0], [.2, 1]]), 'falling x'), (dict(points=[[0, 2], [1, 0]]), 'y outside -1..1'),
                        (dict(points=[[0, 0]]), 'a single point'), (dict(steps=[]), 'no steps')]:
        try:
            synth.curve(**spec); refused = False
        except AssertionError as error:
            refused = 'Curve rejected' in str(error)
        check(refused, f'{label} is refused', report)
    # In the engine: a drawn up-ramp equals the built-in saw-up shape.
    base = {**SINE, 'lfo1.rate': 3, 'm1.source': 4, 'm1.target': 1, 'm1.amount': 1 / 24}
    drawn, _ = synth.render_shapes([dict(lfo=0, points=[[0, -1], [1, 1]])], {**base, 'lfo1.shape': 7}, [on(69)], 1.0)
    builtin, _ = synth.render({**base, 'lfo1.shape': 2}, [on(69)], 1.0)
    t1, f1 = zero_crossing_frequency(drawn[:, 0])
    t2, f2 = zero_crossing_frequency(builtin[:, 0])
    n = min(len(f1), len(f2))
    check(np.max(np.abs(f1[:n] - f2[:n])) < .5, 'a drawn ramp matches the built-in saw LFO', report, max_hz_difference=float(np.max(np.abs(f1[:n] - f2[:n]))))
    # Step sequencer on pitch: two steps per cycle at 2 Hz -> A4 +/- 1 semitone alternating every 250 ms.
    y, _ = synth.render_shapes([dict(lfo=0, steps=[-1, 1])], {**base, 'lfo1.rate': 2, 'lfo1.shape': 7}, [on(69)], 1.0)
    times, freq = zero_crossing_frequency(y[:, 0])
    low = np.median(freq[(times > .05) & (times < .2)]); high = np.median(freq[(times > .3) & (times < .45)])
    check(abs(low - hz(68)) < 1 and abs(high - hz(70)) < 1, 'stepped LFO sequences the pitch', report, low_hz=float(low), high_hz=float(high))
    # MSEG: one-shot mode plays the drawn shape once and holds its end (rise, fall, hold).
    y, _ = synth.render_shapes([dict(lfo=0, points=[[0, 0], [.5, 1], [1, .2]])],
                               {**SINE, 'lfo1.shape': 7, 'lfo1.mode': 2, 'lfo1.rate': 2, 'm1.source': 4, 'm1.target': 44, 'm1.amount': 1},
                               [on(69)], 1.5)
    e = envelope(y[:, 0], .01)
    # Gain = 1 + shape(phase); window k is centred at (k + .5) * 10 ms, phase = 2 Hz * t until the cycle ends at 0.5 s.
    shape = lambda t: np.interp(min(1, 2 * t), [0, .5, 1], [0, 1, .2])
    start, peak, hold = e[2], e[24], e[120]
    expected_rise, expected_hold = (1 + shape(.245)) / (1 + shape(.025)), (1 + .2) / (1 + shape(.025))
    check(abs(peak / start - expected_rise) < .05 and abs(hold / start - expected_hold) < .03 and np.std(e[60:140]) / np.mean(e[60:140]) < .01,
          'one-shot drawn shape is a multi-segment envelope', report, rise=float(peak / start), expected_rise=float(expected_rise),
          hold=float(hold / start), expected_hold=float(expected_hold))


def audiorate(synth, report):
    # FM source selection: A modulated by C at a sqrt(2) ratio (silent in the mix) gives inharmonic sidebands; the default
    # source for A is B, which is off, so A falls back to its own sine and stays harmonic.
    base = {**SINE, 'a.warp': 7, 'a.warpAmount': .3, 'c.on': 1, 'c.position': 0, 'c.semi': 6, 'c.level': 0}
    def inharmonic_db(signal, f0):
        spectrum = np.abs(np.fft.rfft(signal * np.hanning(len(signal)))) ** 2
        freqs = np.fft.rfftfreq(len(signal), 1 / RATE)
        near = np.min(np.abs(freqs[:, None] - f0 * np.arange(1, 60)[None, :]), axis=1) < 4
        return db(np.sqrt(np.sum(spectrum[~near & (freqs < 15000)]) / np.sum(spectrum)))
    default, _ = synth.render(base, [on(45)], 1.2)
    from_c, _ = synth.render({**base, 'a.fmSource': 3}, [on(45)], 1.2)
    h0, h1 = inharmonic_db(default[at(.2):at(1.2), 0], hz(45)), inharmonic_db(from_c[at(.2):at(1.2), 0], hz(45))
    check(h0 < -50 and h1 > -15, 'A can take its FM from C (inharmonic ratio gives inharmonic sidebands)', report,
          default_inharmonic_db=h0, from_c_inharmonic_db=h1)
    # Ring modulation by the sub (one octave down) moves energy to f +/- f/2.
    ring, _ = synth.render({**SINE, 'a.warp': 8, 'a.warpAmount': 1, 'a.fmSource': 4, 'sub.on': 1, 'sub.level': 0}, [on(69)], 1.2)
    x = ring[at(.2):at(1.2), 0]
    side = 10 * np.log10(band_power(x, 655, 665) / band_power(x, 435, 445))
    check(side > 10, 'ring modulation by the sub oscillator', report, sideband_over_carrier_db=float(side))
    # Filter FM: a 500 Hz low-pass swept by oscillator B at audio rate adds energy above the cutoff.
    noise = {'a.position': 2 / 3, 'f1.type': 0, 'f1.cutoff': 500, 'f1.resonance': .3}
    still, _ = synth.render(noise, [on(45)], 1.2)
    swept, _ = synth.render({**noise, 'b.on': 1, 'b.position': 0, 'b.semi': 7, 'b.level': 0, 'f1.fm': .6, 'f1.fmSource': 1}, [on(45)], 1.2)
    gain = 10 * np.log10(band_power(swept[at(.2):, 0], 2000, 8000) / band_power(still[at(.2):, 0], 2000, 8000))
    check(gain > 6 and np.all(np.isfinite(swept)) and np.max(np.abs(swept)) < 4, 'filter FM opens the cutoff at audio rate', report,
          high_band_gain_db=float(gain))
    off, _ = synth.render({**noise, 'b.on': 1, 'b.position': 0, 'b.semi': 7, 'b.level': 0, 'f1.fm': 0, 'f1.fmSource': 1}, [on(45)], 1.2)
    check(np.max(np.abs(off - still)) < 1e-6, 'filter FM amount 0 is transparent', report)
    worst = 0.0
    for kind in range(11):
        y, meta = synth.render({'noise.on': 1, 'noise.level': 1, 'f1.type': kind, 'f1.resonance': 1, 'f1.cutoff': 2000,
                                'f1.fm': 1, 'f1.fmSource': 4}, [on(60)], .5)
        worst = max(worst, meta['peak'])
    check(worst < 16, 'full filter FM from noise stays bounded on every filter type', report, worst_peak=worst)


def tuning(synth, report):
    root = 261.6255653
    for note, expected in [(61, root * 2 ** (1 / 19)), (79, root * 2), (59, root / 2 ** (1 / 19)), (60, root)]:
        y = synth.render_tuned(dict(edo=19, rootNote=60, rootFrequency=root), SINE, [on(note)], 1.2)
        f = peak_frequency(y[at(.2):, 0])
        check(abs(f / expected - 1) < 1e-4, f'19-EDO note {note}', report, measured_hz=f, expected_hz=expected)
    just = "! just.scl\nJust major\n 7\n 9/8\n 5/4\n 4/3\n 3/2\n 5/3\n 15/8\n 2/1\n"
    for note, ratio in [(62, 5 / 4), (64, 3 / 2), (67, 2), (53, 1 / 2), (55, 5 / 8)]:
        y = synth.render_tuned(dict(scala=just, rootNote=60, rootFrequency=root), SINE, [on(note)], 1.2)
        f = peak_frequency(y[at(.2):, 0])
        check(abs(f / (root * ratio) - 1) < 2e-4, f'just intonation note {note} = {ratio:g} x root', report, measured_hz=f)
    cents = "Fifths\n2\n 701.955\n 1200.0\n"
    y = synth.render_tuned(dict(scala=cents, rootNote=60, rootFrequency=root), SINE, [on(61)], 1.2)
    check(abs(peak_frequency(y[at(.2):, 0]) / (root * 1.5) - 1) < 1e-4, 'cents degrees (701.955 ct = 3/2)', report)
    y = synth.render_tuned(dict(edo=19, rootNote=60, rootFrequency=root), {**SINE, 'voiceMode': 2, 'glide': 100},
                           [on(60), on(65, at(.4))], 1.2)
    check(abs(peak_frequency(y[at(.7):, 0]) / (root * 2 ** (5 / 19)) - 1) < 1e-4, 'legato glide lands on the tuned pitch', report)
    for bad, label in [("x\n3\n 9/8\n", 'missing degrees'), ("x\n1\n -2/1\n", 'a negative ratio'), ("x\n1\n 1/2\n", 'a period below 1/1')]:
        try:
            synth.render_tuned(dict(scala=bad), SINE, [on(60)], .1); refused = False
        except AssertionError as error:
            refused = 'Tuning rejected' in str(error)
        check(refused, f'a Scala file with {label} is refused', report)


def mpe(synth, report):
    two = lambda y: (y[at(.3):at(1.3), 0])
    level = lambda x, f: 2 * abs(np.mean(x * np.exp(-2j * np.pi * f * np.arange(len(x)) / RATE)))
    base = {**SINE, 'mpe': 1, 'mpeBendRange': 2}
    events = [on(60, 0, .8) | dict(channel=2), on(67, 0, .8) | dict(channel=3), dict(frame=at(.1), type='bend', value=1, channel=2)]
    y, _ = synth.render(base, events, 1.4)
    x = two(y)
    check(level(x, hz(62)) > 10 * level(x, hz(60)) and level(x, hz(67)) > 10 * level(x, hz(69)),
          'per-note pitch bend moves only its own note', report)
    y, _ = synth.render({**SINE, 'mpe': 0}, events, 1.4)
    x = two(y)
    check(level(x, hz(62)) > 10 * level(x, hz(60)) and level(x, hz(69)) > 10 * level(x, hz(67)),
          'with MPE off the bend moves every note', report)
    loud = {**base, 'velocity': 0, 'm1.source': 12, 'm1.target': 44, 'm1.amount': 1}
    y, _ = synth.render(loud, events[:2] + [dict(frame=at(.1), type='pressure', value=1, channel=2)], 1.4)
    x = two(y)
    ratio = level(x, hz(60)) / level(x, hz(67))
    check(abs(ratio - 2) < .1, 'per-note pressure modulates only its note (x2 gain)', report, ratio=float(ratio))
    slid = {**base, 'm1.source': 18, 'm1.target': 1, 'm1.amount': 1 / 24}
    y, _ = synth.render(slid, events[:2] + [dict(frame=at(.1), type='slide', value=1, channel=3)], 1.4)
    x = two(y)
    check(level(x, hz(68)) > 10 * level(x, hz(67)) and level(x, hz(60)) > 10 * level(x, hz(61)), 'MPE slide (CC74) is a per-note source', report)
    y, _ = synth.render({**base, 'env1.release': 5}, [on(60) | dict(channel=2), on(60) | dict(channel=3), off(60, at(.3)) | dict(channel=2)], 1.0)
    check(rms(y[at(.5):, 0]) > .05, 'note-off on one MPE channel keeps the same pitch on another', report, tail_rms=rms(y[at(.5):, 0]))

def inharmonic_db(signal, f0, low=50, high=17500, tolerance=8):
    """Energy away from the harmonics of f0 (aliases), relative to the total, below `high`."""
    spectrum = np.abs(np.fft.rfft(signal * np.hanning(len(signal)))) ** 2
    freqs = np.fft.rfftfreq(len(signal), 1 / RATE)
    near = np.min(np.abs(freqs[:, None] - f0 * np.arange(1, int(high / f0) + 2)[None, :]), axis=1) < tolerance
    band = (freqs >= low) & (freqs < high)
    return db(np.sqrt(np.sum(spectrum[band & ~near]) / np.sum(spectrum)))


def quality(synth, report):
    """High-quality mode: voices at 2x, halfband decimation."""
    hq = {'quality': 1}
    y, _ = synth.render({**SINE, **hq}, [on(69)], 1.0)
    f = peak_frequency(y[at(.2):, 0])
    check(abs(f - 440) < .05, 'high quality keeps the pitch (A4 = 440 Hz)', report, hz=f)
    # Squeeze warp: the silent part of the cycle is a hard edge whose harmonics fold back; at 2x far fewer do.
    squeeze = {'a.position': 0, 'a.warp': 4, 'a.warpAmount': .9, 'f1.on': 0}
    a = inharmonic_db(synth.render(squeeze, [on(96)], 1.0)[0][at(.2):, 0], hz(96))
    b = inharmonic_db(synth.render({**squeeze, **hq}, [on(96)], 1.0)[0][at(.2):, 0], hz(96))
    check(b < a - 10, 'squeeze-warp aliasing drops by more than 10 dB in high quality', report, standard_db=a, high_quality_db=b)
    quant = {'a.position': 0, 'a.warp': 6, 'a.warpAmount': 1, 'f1.on': 0}
    a = inharmonic_db(synth.render(quant, [on(84)], 1.0)[0][at(.2):, 0], hz(84))
    b = inharmonic_db(synth.render({**quant, **hq}, [on(84)], 1.0)[0][at(.2):, 0], hz(84))
    check(b < a - 4, 'quantise-warp aliasing drops in high quality', report, standard_db=a, high_quality_db=b)
    # Mirror warp doubles the read speed: the mip level now accounts for it (no table aliasing in either mode).
    mirror = {'a.position': 2 / 3, 'a.warp': 5, 'a.warpAmount': 1, 'f1.on': 0}
    a = inharmonic_db(synth.render(mirror, [on(96)], 1.0)[0][at(.2):, 0], hz(96))
    check(a < -45, 'mirror warp at C7 keeps aliases below -45 dB', report, alias_db=a)
    # Driven ladder at a high note: the saturation harmonics alias less as well.
    drive = {'a.position': 2 / 3, 'f1.type': 7, 'f1.cutoff': 9000, 'f1.resonance': .6, 'f1.drive': 30}
    a = inharmonic_db(synth.render(drive, [on(88)], 1.0)[0][at(.2):, 0], hz(88))
    b = inharmonic_db(synth.render({**drive, **hq}, [on(88)], 1.0)[0][at(.2):, 0], hz(88))
    check(b < a - 4, 'driven ladder aliasing drops in high quality', report, standard_db=a, high_quality_db=b)
    # Pass band: a saw and white noise keep their level (decimator flat below ~20 kHz).
    saw = {'f1.on': 0}
    a = rms(synth.render(saw, [on(57)], 1.0)[0][at(.2):, 0]); b = rms(synth.render({**saw, **hq}, [on(57)], 1.0)[0][at(.2):, 0])
    check(abs(db(b / a)) < .3, 'saw level matches in high quality', report, difference_db=db(b / a))
    noise = {'a.on': 0, 'noise.on': 1, 'noise.level': .3, 'f1.on': 0}
    x = synth.render(noise, [on(60)], 2.0)[0][at(.2):, 0]
    y = synth.render({**noise, **hq}, [on(60)], 2.0)[0][at(.2):, 0]
    for lo, hi in ((200, 2000), (2000, 10000), (10000, 19000)):
        d = 10 * np.log10(band_power(y, lo, hi) / band_power(x, lo, hi))
        check(abs(d) < .6, f'white noise band {lo}-{hi} Hz keeps its density', report, difference_db=d)
    # Switching quality while a note sounds restarts cleanly.
    events = [on(60), dict(frame=at(.5), type='set', id='quality', value=1), on(64, at(.6))]
    y, meta = synth.render({}, events, 1.2)
    check(meta['finite'] and np.max(np.abs(y)) < 1.5 and rms(y[at(.8):, 0]) > 1e-3, 'switching quality mid-note stays finite and keeps playing', report)


def fxchain(synth, report):
    """Reorderable FX chain, 3-band EQ and the OTT-style compressor."""
    base = {'f1.on': 0, 'a.position': 0}
    # EQ: noise in, the measured response follows the bands.
    eq = {'eq.on': 1, 'eq.lowFreq': 120, 'eq.lowGain': 9, 'eq.midFreq': 1000, 'eq.midGain': 12, 'eq.midQ': 1.5,
          'eq.highFreq': 6000, 'eq.highGain': -12}
    r = response(synth, {'f1.on': 0, **eq}, [40, 1000, 16000, 300, 3000])
    check(abs(r[0] - 9) < 1, 'EQ low shelf +9 dB well below 120 Hz', report, db=r[0])
    check(abs(r[1] - 12) < .6, 'EQ mid peak +12 dB at 1 kHz', report, db=r[1])
    check(abs(r[2] + 12) < 1, 'EQ high shelf -12 dB well above 6 kHz', report, db=r[2])
    check(r[3] < 4.5 and r[4] > -4.5 and r[4] < 4.5, 'EQ bands stay local (300 Hz and 3 kHz moved less than the peaks)', report, db300=r[3], db3k=r[4])
    # Compressor with no up/down compression: the crossover sums flat.
    flat = {'comp.on': 1, 'comp.depth': 1, 'comp.upward': 0, 'comp.downward': 0, 'comp.gain': 0}
    r = response(synth, {'f1.on': 0, **flat}, [60, 120, 500, 2500, 8000])
    check(max(abs(v) for v in r) < .3, 'compressor crossover sums flat (LR4 + allpass)', report, response=[round(v, 3) for v in r])
    # Dynamic range: 30 dB between two inputs shrinks a lot with full up + down compression.
    loud = {**base, 'a.level': 1}
    quiet = {**base, 'a.level': 1 / 31.6}
    def level(p):
        return db(rms(synth.render(p, [on(57)], 1.5)[0][at(.5):, 0]))
    dry = level(loud) - level(quiet)
    ott = {'comp.on': 1, 'comp.depth': 1, 'comp.upward': 1, 'comp.downward': 1}
    wet = level({**loud, **ott}) - level({**quiet, **ott})
    check(abs(dry - 30) < .5 and wet < 15, 'OTT squeezes a 30 dB level difference to under half', report, dry_db=dry, wet_db=wet)
    up = {'comp.on': 1, 'comp.depth': 1, 'comp.upward': 1, 'comp.downward': 0}
    gain = level({**quiet, **up}) - level(quiet)
    check(gain > 6, 'upward compression lifts a quiet signal', report, lift_db=gain)
    half = level({**loud, **ott, 'comp.depth': 0}) - level(loud)
    check(abs(half) < .3, 'compressor depth 0 is transparent in level', report, difference_db=half)
    # Order matters: drive into reverb differs from reverb into drive.
    patch = {**base, 'dist.on': 1, 'dist.drive': 30, 'reverb.on': 1, 'reverb.mix': .5, 'reverb.decay': 2}
    events = [on(57), off(57, at(.3))]
    first, _ = synth.render(patch, events, 1.5)
    order = ['reverb', 'dist', 'comp', 'eq', 'chorus', 'phaser', 'delay']
    second, _ = synth.render(patch, events, 1.5, fx_order=order)
    tail = slice(at(.6), at(1.4))
    check(rms(second[tail, 0]) > 1.5 * rms(first[tail, 0]), 'reverb before distortion makes a louder, saturated tail', report,
          default_tail=rms(first[tail, 0]), reordered_tail=rms(second[tail, 0]))
    default, _ = synth.render(patch, events, 1.5, fx_order=['dist', 'comp', 'eq', 'chorus', 'phaser', 'delay', 'reverb'])
    check(np.max(np.abs(default - first)) < 1e-6, 'the default order is distortion, compressor, EQ, chorus, phaser, delay, reverb', report)
    for bad in (['dist'] * 7, ['dist', 'comp', 'eq', 'chorus', 'phaser', 'delay'], order[:-1] + ['flanger']):
        try:
            synth.render(patch, events, .1, fx_order=bad)
            refused = False
        except AssertionError:
            refused = True
        check(refused, f'invalid FX order {bad} is refused', report)
    y, meta = synth.render({'a.on': 0, 'noise.on': 1, 'noise.level': 1, **ott, 'eq.on': 1, 'eq.midGain': 18, 'eq.lowGain': 18, 'comp.gain': 12},
                           [on(60)], 1.0)
    check(meta['finite'] and np.max(np.abs(y)) < 8, 'extreme EQ + compressor settings stay finite', report, peak=float(np.max(np.abs(y))))


def design(synth, report):
    """Constrained randomisation and sound matching."""
    specs_rows = {r['id']: r for r in synth.call(dict(type='afm_synth', mode='specs'))[0]['specs']}
    def randomize(**options):
        meta, _ = synth.call(dict(type='afm_synth', mode='randomize', **options))
        return meta['parameters'], meta['peak']
    first, peak = randomize(seed=7)
    again, _ = randomize(seed=7)
    other, _ = randomize(seed=8)
    check(first == again and first != other, 'randomisation is deterministic per seed', report)
    check(all(specs_rows[k]['minimum'] <= v <= specs_rows[k]['maximum'] for k, v in first.items()), 'random values stay in range', report)
    peaks = [db(randomize(seed=s)[1]) for s in range(1, 9)]
    check(all(-7.5 < p < -4.5 for p in peaks), 'random patches are level-balanced to about -6 dBFS', report, peaks=[round(p, 2) for p in peaks])
    pad, _ = randomize(seed=3, style='pad')
    pluck, _ = randomize(seed=3, style='pluck')
    bass, _ = randomize(seed=3, style='bass')
    check(pad['env1.attack'] >= 200 and pad['env1.release'] >= 800, 'pad style: slow attack and long release', report,
          attack=pad['env1.attack'], release=pad['env1.release'])
    check(pluck['env1.sustain'] <= .1 and pluck['env1.attack'] <= 5, 'pluck style: fast attack, no sustain', report)
    check(bass['a.octave'] == -1, 'bass style plays an octave down', report)
    only_fx, _ = randomize(seed=5, groups=['fx'])
    defaults = {k: r['initial'] for k, r in specs_rows.items()}
    changed = [k for k in only_fx if only_fx[k] != defaults[k] and not k.split('.')[0] in ('dist', 'comp', 'chorus', 'phaser', 'delay', 'reverb', 'eq') and k != 'master']
    check(not changed, 'groups limit what changes (fx only)', report, changed=changed[:5])
    nudge, _ = randomize(seed=5, amount=.1, groups=['filter'])
    move = abs(np.log2(nudge['f1.cutoff'] / defaults['f1.cutoff']))
    check(move < 1.2, 'amount 0.1 only nudges (cutoff moves under ~1 octave from 20 kHz)', report, octaves=move)
    # Matching: a factory sound is found again from its own recording.
    def recording(parameters=None, preset=None, note=57, hold=1.0, seconds=2.0):
        audio, _ = synth.render(parameters or {}, [on(note, 0, .8), off(note, at(hold))], seconds, preset=preset)
        synth.index += 1
        path = synth.directory / f'{synth.index}.target.f32'
        audio.astype('<f4').tofile(path)
        return str(path)
    target = recording(parameters={'a.table': 2, 'a.position': .4, 'f1.type': 1, 'f1.cutoff': 1200,
                       'f1.resonance': .3, 'env1.attack': 2, 'env1.decay': 400, 'env1.sustain': .2, 'env1.release': 300})
    meta, _ = synth.call(dict(type='afm_synth', mode='match', audioRaw=target, audioRate=RATE, seed=1))
    check(meta['note'] == 57 and abs(meta['cents']) < 10, 'matching detects the played note', report, note=meta['note'], cents=meta['cents'])
    check(meta['distance'] < .45 * meta['startDistance'], 'search more than halves the distance of the closest factory sound', report, start=meta['startDistance'], result=meta['distance'],
          started_from=meta['startedFrom'], seconds=meta['seconds'])
    exact, _ = synth.call(dict(type='afm_synth', mode='distance', audioRaw=target, audioRate=RATE, note=57, holdSeconds=1.0,
                               parameters={'a.table': 2, 'a.position': .4, 'f1.type': 1, 'f1.cutoff': 1200, 'f1.resonance': .3,
                                           'env1.attack': 2, 'env1.decay': 400, 'env1.sustain': .2, 'env1.release': 300}))
    check(exact['distance'] < .6, 'the distance of the true patch to its own recording is near zero', report, distance=exact['distance'])
    init, _ = synth.call(dict(type='afm_synth', mode='distance', audioRaw=target, audioRate=RATE, note=57, holdSeconds=1.0))
    found, _ = synth.call(dict(type='afm_synth', mode='distance', audioRaw=target, audioRate=RATE, note=57,
                               holdSeconds=meta['holdSeconds'], parameters={k: v for k, v in meta['parameters'].items()}))
    check(found['distance'] < .3 * init['distance'], 'the matched patch is much closer than the init patch', report,
          init=init['distance'], matched=found['distance'])
    check(abs(meta['holdSeconds'] - 1.0) < .2, 'the match finds how long the key was held', report, hold=meta['holdSeconds'])
    # Perceptual check: the matched patch decays like the target (level 0.6-0.9 s against 0.05-0.2 s).
    def decay(audio):
        return db(rms(audio[at(.6):at(.9), 0]) / rms(audio[at(.05):at(.2), 0]))
    want = decay(np.fromfile(target, dtype='<f4').reshape(-1, 2).astype(np.float64))
    params = {k: v for k, v in meta['parameters'].items()}
    got = decay(synth.render(params, [on(57, 0, .8), off(57, at(meta['holdSeconds']))], 2.0)[0])
    check(abs(got - want) < 6, 'the matched patch decays like the target', report, target_db=want, matched_db=got)
    silent = synth.directory / 'silent.f32'
    np.zeros((RATE, 2), dtype='<f4').tofile(silent)
    try:
        synth.call(dict(type='afm_synth', mode='match', audioRaw=str(silent), audioRate=RATE, evaluations=16))
        refused = False
    except AssertionError:
        refused = True
    check(refused, 'silent audio is refused', report)


GROUPS = dict(specs=specs, presets=presets, oscillator=oscillator, wavetables=wavetables, lfoshapes=lfoshapes, audiorate=audiorate, tuning=tuning, mpe=mpe, filter=filter_, envelopes=envelopes, voices=voices, lfo=lfo,
              fx=fx, quality=quality, fxchain=fxchain, design=design, scope=scope, serum2=serum2, stability=stability, cpu=cpu)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-synth.json')
    args = parser.parse_args()
    synth, results, failed = Synth(), {}, []
    try:
        for name in args.only.split(','):
            report = []
            try:
                GROUPS[name](synth, report)
            except Exception:
                failed.append(name)
                report.append(dict(error=traceback.format_exc()))
            results[name] = report
            print(f"{'FAIL' if name in failed else 'ok  '} {name}: " + '; '.join(
                f"{r['check']}" + ('' if r.get('passed', True) else ' [FAILED]') for r in report if 'check' in r), flush=True)
    finally:
        synth.close()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failed:
        for name in failed:
            print(results[name][-1].get('error', ''))
        sys.exit(1)
    print('all synth checks passed')


if __name__ == '__main__':
    main()
