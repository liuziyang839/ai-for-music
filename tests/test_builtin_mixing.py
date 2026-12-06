"""Offline acceptance for the built-in mixing processors added next to the dynamics set:
afm_compressor, afm_deesser, afm_transient, afm_imager, afm_reverb.

Runs the production JUCE DSP through the AFMBuiltinDSPTest fixture (build with
scripts/build.ps1 -BuiltinTests). All audio is generated here; no audio or MIDI
devices are opened. Expected values are derived from the documented formulas,
not from the implementation's own output.

    python tests/test_builtin_mixing.py            # all groups
    python tests/test_builtin_mixing.py --only reverb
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


class DSP:
    def __init__(self):
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'
        self.directory = ROOT / '.runtime' / ('builtin-mixing-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0

    def run(self, kind, audio, parameters=None, sidechain=None, block=128, changes=None):
        self.index += 1
        prefix = self.directory / str(self.index)
        audio = np.asarray(audio, dtype=np.float32)
        if audio.ndim == 1:
            audio = np.column_stack([audio, audio])
        key = audio if sidechain is None else np.asarray(sidechain, dtype=np.float32)
        if key.ndim == 1:
            key = np.column_stack([key, key])
        np.column_stack([audio, key]).astype('<f4').tofile(prefix.with_suffix('.input'))
        request = dict(type=kind, parameters=parameters or {}, sampleRate=RATE, blockSize=block,
                       input=str(prefix.with_suffix('.input')), output=str(prefix.with_suffix('.output')))
        if changes:
            request['changes'] = [dict(frame=int(frame), parameters=values) for frame, values in changes]
        prefix.with_suffix('.json').write_text(json.dumps(request), encoding='utf8')
        result = subprocess.run([str(FIXTURE), str(prefix.with_suffix('.json'))], cwd=ROOT, capture_output=True,
                                text=True, timeout=120, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        assert result.returncode == 0, result.stderr
        output = np.fromfile(prefix.with_suffix('.output'), dtype='<f4').reshape(-1, 2).astype(np.float64)
        assert output.shape == audio.shape and np.all(np.isfinite(output))
        return output, json.loads(result.stdout)

    def close(self):
        shutil.rmtree(self.directory, ignore_errors=True)


def db(x):
    return 20 * np.log10(np.maximum(np.abs(x), 1e-15))


def rms(x):
    return float(np.sqrt(np.mean(np.square(np.asarray(x, dtype=np.float64)))))


def tone(frequency, seconds, amplitude=1.0, phase=0.0):
    t = np.arange(int(seconds * RATE)) / RATE
    return amplitude * np.sin(2 * np.pi * frequency * t + phase)


def level_at(signal, frequency):
    """Amplitude of one sinusoid by projection (window length is a whole number of cycles in the tests)."""
    t = np.arange(len(signal)) / RATE
    return 2 * abs(np.mean(signal * np.exp(-2j * np.pi * frequency * t)))


def check(condition, message, report, **values):
    report.append(dict(check=message, passed=bool(condition), **{k: (round(v, 4) if isinstance(v, float) else v) for k, v in values.items()}))
    assert condition, f'{message}: {values}'


def compressor(dsp, report):
    x = tone(1000, 1.0, .5012)                                   # -6 dBFS peak
    y, _ = dsp.run('afm_compressor', x, dict(ratio=1))
    check(np.array_equal(y, np.column_stack([x, x]).astype(np.float32)), 'ratio 1 is bit-transparent', report)
    y, _ = dsp.run('afm_compressor', x, dict(mix=0, threshold=-40, ratio=10))
    check(np.max(np.abs(y[:, 0] - x.astype(np.float32))) == 0, 'mix 0 is bit-transparent', report)

    # Peak detector, hard knee: 12 dB over at 4:1 -> 9 dB reduction (ripple from 1 ms attack / 50 ms release).
    y, m = dsp.run('afm_compressor', x, dict(threshold=-18, ratio=4, knee=0, attack=1, release=50))
    change = 20 * np.log10(np.max(np.abs(y[RATE // 2:, 0])) / np.max(np.abs(x[RATE // 2:])))
    check(abs(change + 9) < 1.0, 'peak 4:1 static reduction', report, measured_db=float(change), expected_db=-9.0)
    # The meter is the largest smoothed gain actually applied, so it must match the measured peak reduction.
    check(abs(m['gainReductionDb'][0] + change) < .3, 'telemetry matches the applied reduction', report,
          telemetry=float(m['gainReductionDb'][0]), measured_db=float(change))

    # RMS detector: a -6 dBFS-peak sine is -9.03 dBFS RMS -> (18 - 9.03) * 0.75 = 6.73 dB.
    y, _ = dsp.run('afm_compressor', x, dict(threshold=-18, ratio=4, knee=0, detector=1, attack=5, release=200))
    change = 20 * np.log10(rms(y[RATE // 2:, 0]) / rms(x[RATE // 2:]))
    check(abs(change + 6.73) < .6, 'RMS 4:1 static reduction', report, measured_db=float(change), expected_db=-6.73)

    # Attack: a DC step to -6.02 dBFS; the dB gain is a one-pole, so after one attack time it is 63.2 % there.
    step = np.zeros(RATE // 2); step[RATE // 10:] = .5
    y, _ = dsp.run('afm_compressor', step, dict(threshold=-18, ratio=4, knee=0, attack=10, release=100))
    at = RATE // 10 + int(.010 * RATE)
    target = (-6.0206 + 18) * .75
    measured = -20 * np.log10(y[at, 0] / .5)
    check(abs(measured - target * (1 - np.exp(-1))) < .3, 'attack time constant', report,
          measured_db=float(measured), expected_db=float(target * (1 - np.exp(-1))))

    # External key: the programme only ducks while the key is loud.
    programme = tone(220, 1.0, .1)
    key = np.zeros_like(programme); key[RATE // 2:] = tone(1000, .5, 1.0)
    y, _ = dsp.run('afm_compressor', programme, dict(threshold=-18, ratio=4, knee=0, attack=1, release=20), sidechain=key)
    quiet = 20 * np.log10(rms(y[RATE // 4:RATE // 2 - 100, 0]) / rms(programme[RATE // 4:RATE // 2 - 100]))
    loud = 20 * np.log10(rms(y[3 * RATE // 4:, 0]) / rms(programme[3 * RATE // 4:]))
    check(abs(quiet) < .05 and abs(loud + 13.5) < 1.5, 'external sidechain', report, quiet_db=float(quiet), loud_db=float(loud))
    y, _ = dsp.run('afm_compressor', programme, dict(listen=1), sidechain=key)
    check(np.max(np.abs(y[:, 0] - key.astype(np.float32))) == 0, 'listen outputs the key', report)

    # Auto makeup = half the reduction at 0 dBFS: T -18, R 4, W 6 -> +6.75 dB on a signal below the knee.
    quiet_signal = tone(1000, .5, .01)
    y, m = dsp.run('afm_compressor', quiet_signal, dict(threshold=-18, ratio=4, knee=6, autoMakeup=1))
    gain = 20 * np.log10(rms(y[:, 0]) / rms(quiet_signal))
    check(abs(gain - 6.75) < .01, 'auto makeup', report, measured_db=float(gain))

    music = np.column_stack([tone(110, 1, .4) * (1 + np.sin(np.arange(RATE) / RATE * 13)), tone(330, 1, .3)])
    a, _ = dsp.run('afm_compressor', music, dict(threshold=-24, ratio=6, autoRelease=1, detector=1, highpass=80), block=128)
    b, _ = dsp.run('afm_compressor', music, dict(threshold=-24, ratio=6, autoRelease=1, detector=1, highpass=80), block=37)
    check(np.max(np.abs(a - b)) < 1e-6, 'block-size independent', report, max_difference=float(np.max(np.abs(a - b))))


def deesser(dsp, report):
    settings = dict(frequency=4000, threshold=-30, range=8, release=60)
    hiss = tone(9000, 1.0, .316)                                  # -10 dBFS, 20 dB over threshold
    y, m = dsp.run('afm_deesser', hiss, settings)
    change = 20 * np.log10(rms(y[RATE // 2:, 0]) / rms(hiss[RATE // 2:]))
    check(abs(change + 8) < .6, 'reduction is capped at range', report, measured_db=float(change), telemetry=float(m['gainReductionDb'][0]))
    low = tone(300, 1.0, .316)
    y, m = dsp.run('afm_deesser', low, settings)
    change = 20 * np.log10(rms(y[RATE // 2:, 0]) / rms(low[RATE // 2:]))
    check(abs(change) < .05 and m['gainReductionDb'][0] < .01, 'low tones do not trigger it', report, measured_db=float(change))
    # Split mode leaves the 300 Hz part alone while the 9 kHz part is reduced; wideband turns both down.
    both = hiss + low
    window = slice(RATE // 2, RATE // 2 + RATE // 10)            # 0.1 s: whole cycles of both tones
    split, _ = dsp.run('afm_deesser', both, settings)
    wide, _ = dsp.run('afm_deesser', both, dict(settings, mode=1))
    split_low = 20 * np.log10(level_at(split[window, 0], 300) / .316)
    wide_low = 20 * np.log10(level_at(wide[window, 0], 300) / .316)
    check(abs(split_low) < .1 and wide_low < -6, 'split mode only touches the highs', report,
          split_low_db=float(split_low), wide_low_db=float(wide_low))
    y, m = dsp.run('afm_deesser', tone(9000, .5, .003), settings)   # -50 dBFS: below threshold
    check(m['gainReductionDb'][0] == 0, 'quiet sibilance is untouched', report)


def hits(seconds=2.0, period=.4, tau=.08, seed=5):
    rng = np.random.default_rng(seed)
    n = int(seconds * RATE)
    out = np.zeros(n)
    onsets = list(range(int(.1 * RATE), n - int(.35 * RATE), int(period * RATE)))
    for start in onsets:
        length = int(.35 * RATE)
        envelope = np.exp(-np.arange(length) / (tau * RATE))
        out[start:start + length] += .5 * rng.normal(size=length) * envelope
    return out, onsets


def transient(dsp, report):
    x = tone(1000, 1.5, .3)
    y, _ = dsp.run('afm_transient', x, dict(attack=100, sustain=100))
    segments = [20 * np.log10(rms(y[i:i + 2400, 0]) / rms(x[i:i + 2400])) for i in range(RATE // 2, len(x) - 2400, 2400)]
    check(max(abs(s) for s in segments) < .5, 'steady tones are left alone', report, worst_db=float(max(abs(s) for s in segments)))

    drums, onsets = hits()
    def energy(signal, start_ms, end_ms):
        return sum(np.sum(signal[o + int(start_ms * RATE / 1000):o + int(end_ms * RATE / 1000)] ** 2) for o in onsets)
    def change(processed, start_ms, end_ms):
        return 10 * np.log10(energy(processed[:, 0], start_ms, end_ms) / energy(drums, start_ms, end_ms))
    punch, m = dsp.run('afm_transient', drums, dict(attack=100))
    check(change(punch, 0, 10) > 3 and 3 < m['upwardGainDb'][0] <= 15.001, 'attack +100 % lifts onsets (max +15 dB)', report,
          onset_db=float(change(punch, 0, 10)), tail_db=float(change(punch, 150, 330)))
    tight, m = dsp.run('afm_transient', drums, dict(sustain=-100))
    check(change(tight, 150, 330) < -3 and abs(change(tight, 0, 5)) < 1.5 and m['gainReductionDb'][0] > 3,
          'sustain -100 % shortens tails, not onsets', report,
          onset_db=float(change(tight, 0, 5)), tail_db=float(change(tight, 150, 330)))
    a, _ = dsp.run('afm_transient', drums, dict(attack=60, sustain=-40), block=128)
    b, _ = dsp.run('afm_transient', drums, dict(attack=60, sustain=-40), block=37)
    check(np.max(np.abs(a - b)) < 1e-6, 'block-size independent', report)


def imager(dsp, report):
    rng = np.random.default_rng(3)
    stereo = np.column_stack([rng.normal(size=RATE) * .2, rng.normal(size=RATE) * .2])
    y, _ = dsp.run('afm_imager', stereo)
    check(np.max(np.abs(y - stereo.astype(np.float32))) < 1e-6, 'width 100 % is transparent', report)
    y, m = dsp.run('afm_imager', stereo, dict(width=0))
    check(np.max(np.abs(y[:, 0] - y[:, 1])) < 1e-7 and m['correlation'] > .99, 'width 0 % is mono', report,
          correlation=float(m['correlation']))
    y, _ = dsp.run('afm_imager', stereo, dict(width=200))
    s32 = stereo.astype(np.float32).astype(np.float64)
    check(np.max(np.abs((y[:, 0] - y[:, 1]) - 2 * (s32[:, 0] - s32[:, 1]))) < 1e-5, 'width 200 % doubles side', report)
    side = tone(40, 1, .3) + tone(2000, 1, .3)
    y, m = dsp.run('afm_imager', np.column_stack([side, -side]), dict(monoBelow=120))
    out_side = (y[RATE // 2:, 0] - y[RATE // 2:, 1]) / 2
    low = 20 * np.log10(level_at(out_side, 40) / .3)
    high = 20 * np.log10(level_at(out_side, 2000) / .3)
    check(low < -20 and abs(high) < .5, 'mono bass removes low side only', report, side_40hz_db=float(low), side_2khz_db=float(high))
    y, m = dsp.run('afm_imager', np.column_stack([side, -side]))
    check(m['correlation'] < -.99, 'correlation meter reads out-of-phase', report, correlation=float(m['correlation']))


def band_rt60(signal, low, high, frame=2048, hop=512):
    """RT60 of one band from short-time frame energies (-5..-35 dB below the peak frame), avoiding
    the whole-buffer smearing a brick-wall FFT filter causes on a decaying signal."""
    window = np.hanning(frame)
    frequency = np.fft.rfftfreq(frame, 1 / RATE)
    keep = (frequency >= low) & (frequency <= high)
    energy = np.array([np.sum(np.abs(np.fft.rfft(signal[i:i + frame] * window))[keep] ** 2)
                       for i in range(0, len(signal) - frame, hop)])
    level = 10 * np.log10(energy / energy.max())
    t = np.arange(len(level)) * hop / RATE
    peak = int(np.argmax(level))
    after = np.arange(len(level)) > peak
    fit = after & (level <= -5) & (level >= -35)
    fit &= np.cumsum(~fit & after & (level < -35)) == 0       # stop at the first frame below -35 dB
    return -60 / np.polyfit(t[fit], level[fit], 1)[0]


def schroeder_rt60(energy):
    """T30 from the backward-integrated energy decay (ISO 3382), extrapolated to 60 dB."""
    edc = np.cumsum(energy[::-1])[::-1]
    edc_db = 10 * np.log10(edc / edc[0])
    t = np.arange(len(edc_db)) / RATE
    fit = (edc_db <= -5) & (edc_db >= -35)
    slope = np.polyfit(t[fit], edc_db[fit], 1)[0]
    return -60 / slope


def reverb(dsp, report):
    flat = dict(mix=1, predelay=0, lowCut=20, highCut=20000, damping=0, modulation=0)
    music = np.column_stack([tone(220, 1, .3), tone(330, 1, .3)])
    y, _ = dsp.run('afm_reverb', music, dict(mix=0))
    check(np.array_equal(y, music.astype(np.float32)), 'mix 0 is bit-transparent', report)
    for decay in (.5, 2.0, 5.0):
        impulse = np.zeros(int((decay * 1.6 + .5) * RATE)); impulse[0] = 1
        y, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=decay))
        measured = schroeder_rt60(y[:, 0] ** 2 + y[:, 1] ** 2)
        check(abs(measured / decay - 1) < .2, f'RT60 follows decay {decay} s', report, measured_s=float(measured))
    impulse = np.zeros(4 * RATE); impulse[0] = 1
    y, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=2, modulation=.3))
    measured = schroeder_rt60(y[:, 0] ** 2 + y[:, 1] ** 2)
    check(abs(measured / 2 - 1) < .2, 'RT60 holds with default modulation', report, measured_s=float(measured))
    # The decay parameter is the low/mid RT60. Broadband T30 of a full-band impulse reads a few
    # percent shorter because delay interpolation damps the top octave slightly on every pass.
    mid = band_rt60(y[:, 0] + y[:, 1], 100, 1000)
    check(abs(mid / 2 - 1) < .05, 'decay is the 100-1000 Hz RT60', report, measured_s=float(mid))
    y, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=2, damping=.8))
    wet = y[:, 0] + y[:, 1]
    low_rt, high_rt = band_rt60(wet, 100, 1000), band_rt60(wet, 4000, 12000)
    # Damping .8 sets the Nyquist decay to 2 * (1 - .92 * .8) = 0.53 s. The one-pole absorption filter then
    # gives 1.61 s at 4 kHz (shortest line) down to 0.70 s at 12 kHz (longest line), so the band lies inside.
    check(abs(low_rt / 2 - 1) < .05 and .70 <= high_rt <= 1.61, 'damping shortens the high-frequency decay', report,
          low_s=float(low_rt), high_s=float(high_rt))

    impulse = np.zeros(RATE); impulse[0] = 1
    y, _ = dsp.run('afm_reverb', impulse, dict(flat, predelay=100))
    first = int(np.argmax(np.abs(y[:, 0]) + np.abs(y[:, 1]) > 1e-6))
    check(first >= int(.1 * RATE), 'pre-delay holds the wet signal back', report, first_ms=float(first / RATE * 1000))
    y, _ = dsp.run('afm_reverb', music, dict(flat, width=0))
    check(np.max(np.abs(y[:, 0] - y[:, 1])) < 1e-6, 'width 0 gives a mono tail', report)

    rng = np.random.default_rng(9)
    burst = np.zeros(12 * RATE); burst[:RATE // 5] = rng.normal(size=RATE // 5) * .5
    y, _ = dsp.run('afm_reverb', burst, dict(mix=1, decay=20, size=1, modulation=1, damping=0))
    early, late = rms(y[RATE:2 * RATE]), rms(y[11 * RATE:])
    check(np.max(np.abs(y)) < 4 and late < early, 'stable at the longest decay', report, peak=float(np.max(np.abs(y))),
          early_rms=float(early), late_rms=float(late))
    a, _ = dsp.run('afm_reverb', music, dict(decay=3, modulation=.7), block=128)
    b, _ = dsp.run('afm_reverb', music, dict(decay=3, modulation=.7), block=37)
    check(np.max(np.abs(a - b)) < 1e-5, 'block-size independent', report, max_difference=float(np.max(np.abs(a - b))))
    reverb_extended(dsp, report, flat)


def reverb_extended(dsp, report, flat):
    """Room types, early reflections, diffusion, bass decay, freeze and ducking (added 2026-12-06)."""
    # Every type keeps the decay time (the absorption follows each line's length).
    for kind, name in enumerate(['hall', 'room', 'chamber', 'plate']):
        impulse = np.zeros(int(3.7 * RATE)); impulse[0] = 1
        y, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=2, type=kind))
        mid = band_rt60(y[:, 0] + y[:, 1], 100, 1000)
        check(abs(mid / 2 - 1) < .08, f'{name}: decay is still the 100-1000 Hz RT60', report, measured_s=float(mid))
    # Early reflections: discrete taps at the hall pattern (7.1 ms left, 8.3 ms right at size .5), ahead of the tail.
    impulse = np.zeros(RATE // 2); impulse[0] = 1
    plain, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=.3))
    early, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=.3, early=1))
    reflections = early - plain
    first_left = int(np.argmax(np.abs(reflections[:, 0]) > 1e-3)); first_right = int(np.argmax(np.abs(reflections[:, 1]) > 1e-3))
    check(abs(first_left - round(.0071 * RATE)) <= 1 and abs(first_right - round(.0083 * RATE)) <= 1,
          'early reflections arrive at the tap times', report, left_ms=first_left / RATE * 1000, right_ms=first_right / RATE * 1000)
    check(float(np.max(np.abs(reflections))) > .3 and rms(reflections[int(.12 * RATE):]) < 1e-6,
          'early reflections are discrete and end after the pattern', report, peak=float(np.max(np.abs(reflections))))
    room, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=.3, early=1, type=1))
    first_room = int(np.argmax(np.abs((room - plain)[:, 0]) > 1e-3))
    check(first_room < first_left, 'a room brings the reflections closer than a hall', report, room_ms=first_room / RATE * 1000)
    # Diffusion: more allpass diffusion smears the onset (lower crest factor of the first 150 ms).
    sparse, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=1, diffusion=0))
    dense, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=1, diffusion=1))
    crest = lambda x: float(np.max(np.abs(x)) / max(rms(x), 1e-12))
    head = slice(0, int(.15 * RATE))
    check(crest(dense[head, 0]) < crest(sparse[head, 0]) * .8, 'diffusion smears the onset', report,
          sparse_crest=crest(sparse[head, 0]), dense_crest=crest(dense[head, 0]))
    # Bass multiplier 2 with a 400 Hz crossover doubles the decay well below it and leaves the top alone
    # (a first-order shelf: at 4-8 kHz it still adds under 1 % per pass).
    impulse = np.zeros(int(5.5 * RATE)); impulse[0] = 1
    base, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=1.5))
    bassy, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=1.5, bassMultiplier=2, crossover=400))
    low_base, low_bassy = band_rt60(base[:, 0] + base[:, 1], 40, 120), band_rt60(bassy[:, 0] + bassy[:, 1], 40, 120)
    high_base, high_bassy = band_rt60(base[:, 0] + base[:, 1], 4000, 8000), band_rt60(bassy[:, 0] + bassy[:, 1], 4000, 8000)
    check(1.6 < low_bassy / low_base < 2.2 and abs(high_bassy / high_base - 1) < .1, 'bass multiplier stretches the low decay only',
          report, low_s=[float(low_base), float(low_bassy)], high_s=[float(high_base), float(high_bassy)])
    short, _ = dsp.run('afm_reverb', impulse, dict(flat, decay=1.5, bassMultiplier=.5, crossover=400))
    low_short = band_rt60(short[:, 0] + short[:, 1], 40, 120)
    check(.4 < low_short / low_base < .65, 'a bass multiplier below 1 shortens the low decay', report, low_s=float(low_short))
    # Freeze: the tail holds (lines at RT60 100 s, ~40 s with the modulated read) and new input does not enter;
    # unfreezing lets it decay again. Unfrozen, a 0.8 s decay would fall ~190 dB over these 2.5 s.
    rng = np.random.default_rng(4)
    signal = np.zeros(4 * RATE); signal[:RATE // 4] = rng.normal(size=RATE // 4) * .3
    signal[2 * RATE:2 * RATE + RATE // 4] = rng.normal(size=RATE // 4) * .9   # louder burst while frozen
    y, _ = dsp.run('afm_reverb', signal, dict(flat, decay=.8), changes=[(RATE // 2, dict(freeze=1))])
    held_a, held_b = rms(y[RATE:int(1.5 * RATE)]), rms(y[int(3.5 * RATE):])
    check(held_b > held_a * .7 and held_b < held_a * 1.05, 'freeze holds the tail and ignores new input', report,
          one_second=held_a, three_and_half_seconds=held_b)
    single = signal[:2 * RATE].copy(); single[RATE:] = 0   # first burst only
    y, _ = dsp.run('afm_reverb', single, dict(flat, decay=.8), changes=[(RATE // 2, dict(freeze=1)), (RATE, dict(freeze=0))])
    frozen_level, released_level = rms(y[int(.7 * RATE):int(.9 * RATE)]), rms(y[int(1.8 * RATE):])
    check(released_level < frozen_level * .01, 'unfreezing lets the tail decay', report, frozen=frozen_level, released=released_level)
    frozen, _ = dsp.run('afm_reverb', signal[:RATE], dict(flat, freeze=1))
    check(float(np.max(np.abs(frozen))) < 1e-6, 'a space frozen from the start stays silent', report)
    # Ducking: the tail is held down while the dry signal plays and comes back in the gap.
    music = np.zeros(3 * RATE); music[:RATE] = tone(440, 1, .5)
    open_tail, _ = dsp.run('afm_reverb', music, dict(flat, decay=2, mix=.5))
    ducked, meters = dsp.run('afm_reverb', music, dict(flat, decay=2, mix=.5, duck=12))
    during = slice(int(.5 * RATE), RATE)
    wet_open, wet_ducked = open_tail[during, 0] - .5 * music[during], ducked[during, 0] - .5 * music[during]
    after = slice(int(2.2 * RATE), int(2.4 * RATE))
    check(db(rms(wet_ducked) / rms(wet_open)) < -9 and abs(db(rms(ducked[after, 0]) / rms(open_tail[after, 0]))) < 1.5,
          'ducking holds the tail down under the dry signal and releases it in the gap', report,
          during_db=float(db(rms(wet_ducked) / rms(wet_open))), after_db=float(db(rms(ducked[after, 0]) / rms(open_tail[after, 0]))),
          meter_db=meters['gainReductionDb'][0])
    check(meters['gainReductionDb'][0] > 9, 'the ducking depth is reported for the meter', report)
    # Callers that fill only the classic nine values (the synth's FX reverb) are unchanged: the defaults are neutral.
    y_default, _ = dsp.run('afm_reverb', music, dict(decay=2.5))
    y_neutral, _ = dsp.run('afm_reverb', music, dict(decay=2.5, type=0, early=0, diffusion=.8, bassMultiplier=1, freeze=0, duck=0))
    check(np.array_equal(y_default, y_neutral), 'the new parameters are neutral at their defaults', report)


def cpu(dsp, report):
    rng = np.random.default_rng(1)
    noise = rng.normal(size=(5 * RATE, 2)) * .2
    budget = 128 / RATE * 1e6
    for kind, parameters in [('afm_compressor', dict(detector=1, autoRelease=1, highpass=100)), ('afm_deesser', {}),
                             ('afm_transient', dict(attack=50)), ('afm_imager', dict(monoBelow=120, width=150)),
                             ('afm_reverb', dict(decay=4, modulation=.5))]:
        _, m = dsp.run(kind, noise, parameters)
        share = m['medianMicros'] / budget * 100
        check(share < 10, f'{kind} CPU per 128-frame block', report, median_us=float(m['medianMicros']),
              percent_of_realtime=float(share))


GROUPS = dict(compressor=compressor, deesser=deesser, transient=transient, imager=imager, reverb=reverb, cpu=cpu)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-mixing.json')
    args = parser.parse_args()
    dsp, results, failed = DSP(), {}, []
    try:
        for name in args.only.split(','):
            report = []
            try:
                GROUPS[name](dsp, report)
            except Exception:
                failed.append(name)
                report.append(dict(error=traceback.format_exc()))
            results[name] = report
            print(f"{'FAIL' if name in failed else 'ok  '} {name}: " + '; '.join(
                f"{r['check']}" + ('' if r.get('passed', True) else ' [FAILED]') for r in report if 'check' in r))
    finally:
        dsp.close()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failed:
        for name in failed:
            print(results[name][-1].get('error', ''))
        sys.exit(1)
    print('all mixing processor checks passed')


if __name__ == '__main__':
    main()
