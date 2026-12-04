"""Offline acceptance for afm_delay, afm_modulation, afm_utility and afm_dynamic_eq, run through
ai/afm_fx.py (which drives the AFMBuiltinDSPTest fixture built by scripts/build.ps1 -BuiltinTests).
All audio is generated here; expected values come from the documented formulas.

    python tests/test_builtin_effects.py [--only delay,modulation,utility,dynamic_eq,cpu]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys
import traceback

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
sys.path.insert(0, str(ROOT / 'ai'))
import numpy as np  # noqa: E402
import afm_fx  # noqa: E402

RATE = 48000


def tone(frequency, seconds, amplitude=1.0):
    return amplitude * np.sin(2 * np.pi * frequency * np.arange(int(seconds * RATE)) / RATE)


def level_at(signal, frequency):
    t = np.arange(len(signal)) / RATE
    return 2 * abs(np.mean(signal * np.exp(-2j * np.pi * frequency * t)))


def gain_db(processed, original, frequency):
    return 20 * np.log10(level_at(processed, frequency) / level_at(original, frequency))


def band_power_db(signal, low, high, segment=4096):
    """Averaged power spectrum of a long noise response, summed over [low, high)."""
    frames = len(signal) // segment
    spectrum = np.mean([np.abs(np.fft.rfft(signal[i * segment:(i + 1) * segment] * np.hanning(segment))) ** 2
                        for i in range(frames)], axis=0)
    frequency = np.fft.rfftfreq(segment, 1 / RATE)
    return 10 * np.log10(np.mean(spectrum[(frequency >= low) & (frequency < high)]))


def run(kind, audio, parameters=None, **options):
    return afm_fx.render(audio, RATE, [(kind, parameters or {})], return_metrics=True, **options)


def check(condition, message, report, **values):
    report.append(dict(check=message, passed=bool(condition),
                       **{k: (round(v, 4) if isinstance(v, float) else v) for k, v in values.items()}))
    assert condition, f'{message}: {values}'


def delay(report):
    music = np.column_stack([tone(220, 1, .3), tone(330, 1, .3)])
    y, _ = run('afm_delay', music, dict(mix=0))
    check(np.array_equal(y, music.astype(np.float32)), 'mix 0 is bit-transparent', report)

    clean = dict(sync=0, time=250, feedback=50, lowCut=20, highCut=20000, modDepth=0, mix=1)
    impulse = np.zeros(RATE); impulse[0] = 1
    y, _ = run('afm_delay', impulse, clean)
    at = [int(.25 * RATE * k) for k in (1, 2, 3)]
    peaks = [float(y[a, 0]) for a in at]
    check(np.allclose(peaks, [1, .5, .25], atol=1e-4) and np.max(np.abs(y[:at[0] - 2])) < 1e-6,
          'echoes at 250/500/750 ms with 50 % feedback', report, peaks=[round(p, 5) for p in peaks])

    # Sync: 1/4 at the fixture's 120 bpm is 500 ms; afm_fx converts 1/4 at 90 bpm to 666.7 ms.
    y, _ = run('afm_delay', impulse, dict(clean, sync=1, division=8, feedback=0))
    y90, _ = run('afm_delay', impulse, dict(clean, sync=1, division=8, feedback=0), bpm=90)
    first, first90 = int(np.argmax(np.abs(y[:, 0]))), int(np.argmax(np.abs(y90[:, 0])))
    check(first == RATE // 2 and abs(first90 - RATE * 2 / 3) <= 1, 'tempo-synced quarter note', report,
          ms_120bpm=first / RATE * 1000, ms_90bpm=first90 / RATE * 1000)

    y, _ = run('afm_delay', impulse, dict(clean, pingPong=1))
    a, b = int(.25 * RATE), int(.5 * RATE)
    # Both channels carry the impulse, so the mono sum (1 + 1) / 2 = 1 enters the left line; repeats then alternate.
    check(abs(y[a, 0] - 1) < 1e-4 and abs(y[a, 1]) < 1e-6 and abs(y[b, 1] - .5) < 1e-4 and abs(y[b, 0]) < 1e-6,
          'ping-pong alternates sides (mono sum in, then feedback)', report,
          first=[float(y[a, 0]), float(y[a, 1])], second=[float(y[b, 0]), float(y[b, 1])])

    noise = np.random.default_rng(4).normal(size=4 * RATE) * .1
    open_, _ = run('afm_delay', noise, dict(clean, feedback=0))
    dark, _ = run('afm_delay', noise, dict(clean, feedback=0, highCut=2000))
    drop = (band_power_db(dark[:, 0], 7500, 8500) - band_power_db(open_[:, 0], 7500, 8500))
    keep = (band_power_db(dark[:, 0], 400, 600) - band_power_db(open_[:, 0], 400, 600))
    # 2nd-order Butterworth low-pass at 2 kHz: -24 dB at 8 kHz, ~0 dB at 500 Hz.
    check(abs(drop + 24) < 2 and abs(keep) < .3, 'high cut filters the echoes', report, at_8k_db=float(drop), at_500_db=float(keep))

    steady = tone(1000, 2, .5)
    loud, _ = run('afm_delay', steady, dict(clean, feedback=0, duck=12))
    plain, _ = run('afm_delay', steady, dict(clean, feedback=0))
    ducked = 20 * np.log10(level_at(loud[RATE:, 0], 1000) / level_at(plain[RATE:, 0], 1000))
    check(abs(ducked + 12) < .3, 'ducking takes the full amount above -10 dBFS', report, measured_db=float(ducked))

    burst = np.zeros(10 * RATE); burst[:RATE // 10] = np.random.default_rng(1).normal(size=RATE // 10) * .5
    y, _ = run('afm_delay', burst, dict(sync=0, time=40, feedback=95, modDepth=1, modRate=3, mix=1))
    early, late = np.sqrt(np.mean(y[RATE // 2:RATE, 0] ** 2)), np.sqrt(np.mean(y[9 * RATE:, 0] ** 2))
    check(np.max(np.abs(y)) < 4 and late < early, 'stable at 95 % feedback with modulation', report,
          peak=float(np.max(np.abs(y))), early=float(early), late=float(late))
    a, _ = run('afm_delay', music, dict(feedback=60, modDepth=.5, pingPong=1, duck=6), block=128)
    b, _ = run('afm_delay', music, dict(feedback=60, modDepth=.5, pingPong=1, duck=6), block=37)
    check(np.max(np.abs(a - b)) < 1e-5, 'block-size independent', report, max_difference=float(np.max(np.abs(a - b))))


def modulation(report):
    noise = np.random.default_rng(2).normal(size=(4 * RATE, 2)) * .1
    y, _ = run('afm_modulation', noise, dict(mix=0))
    check(np.array_equal(y, noise.astype(np.float32)), 'mix 0 is bit-transparent', report)
    y, _ = run('afm_modulation', noise, dict(mode=0, voices=3, mix=1))
    change = 20 * np.log10(np.std(y) / np.std(noise))
    check(abs(change) < 1.5 and np.max(np.abs(y - noise)) > .01, 'chorus keeps the level of decorrelated input', report,
          level_db=float(change))
    # Flanger with depth 0 is a fixed 0.1 ms delay; 50 % mix gives a comb notch at 1 / (2 * 0.1 ms) = 5 kHz.
    y, _ = run('afm_modulation', noise, dict(mode=1, depth=0, feedback=0, mix=.5))
    notch = band_power_db(y[:, 0], 4900, 5100) - band_power_db(y[:, 0], 900, 1100)
    check(notch < -15, 'flanger comb notch at 5 kHz', report, notch_db=float(notch))
    # Phaser with depth 0 parks at 200 Hz; four first-order allpasses reach -540 degrees at 200 * tan(3 pi / 8) = 483 Hz.
    y, _ = run('afm_modulation', noise, dict(mode=2, depth=0, stages=1, feedback=0, mix=.5))
    notch = band_power_db(y[:, 0], 470, 496) - band_power_db(y[:, 0], 1900, 2100)
    check(notch < -12, 'phaser notch at 483 Hz', report, notch_db=float(notch))
    y, _ = run('afm_modulation', noise, dict(mode=1, depth=1, rate=2, feedback=95, mix=1))
    check(np.max(np.abs(y)) < 10, 'flanger stable at 95 % feedback', report, peak=float(np.max(np.abs(y))))
    y, _ = run('afm_modulation', noise, dict(mode=2, stages=4, feedback=-95, mix=1))
    check(np.max(np.abs(y)) < 10, 'phaser stable at -95 % feedback', report, peak=float(np.max(np.abs(y))))
    a, _ = run('afm_modulation', noise, dict(mode=0, voices=4, rate=1.3), block=128)
    b, _ = run('afm_modulation', noise, dict(mode=0, voices=4, rate=1.3), block=37)
    check(np.max(np.abs(a - b)) < 1e-6, 'block-size independent', report)


def utility(report):
    rng = np.random.default_rng(3)
    x = (rng.normal(size=(RATE, 2)) * .2).astype(np.float32)
    y, _ = run('afm_utility', x)
    check(np.array_equal(y, x), 'defaults are bit-transparent', report)
    y, _ = run('afm_utility', x, dict(gain=-6))
    check(np.max(np.abs(y - x * 10 ** (-6 / 20))) < 1e-7, 'gain -6 dB', report)
    y, _ = run('afm_utility', x, dict(invertLeft=1))
    check(np.array_equal(y[:, 0], -x[:, 0]) and np.array_equal(y[:, 1], x[:, 1]), 'left polarity flip', report)
    y, _ = run('afm_utility', x, dict(channels=3))
    check(np.array_equal(y[:, 0], x[:, 1]) and np.array_equal(y[:, 1], x[:, 0]), 'swap channels', report)
    y, _ = run('afm_utility', x, dict(channels=4))
    check(np.max(np.abs(y[:, 0] - (x[:, 0] + x[:, 1]) / 2)) < 1e-7 and np.array_equal(y[:, 0], y[:, 1]), 'mono sum', report)
    y, _ = run('afm_utility', x, dict(pan=50))
    check(np.max(np.abs(y[:, 0] - x[:, 0] * np.cos(np.pi / 4))) < 1e-6 and np.array_equal(y[:, 1], x[:, 1]),
          'balance right 50 %: left x cos(pi/4), right untouched', report)
    signal = tone(1000, 2, .3) + .5
    y, _ = run('afm_utility', signal, dict(dcBlock=1))
    tail = y[RATE:, 0]
    check(abs(np.mean(tail)) < 1e-3 and abs(gain_db(tail, signal[RATE:], 1000)) < .01, 'DC blocker removes offset only',
          report, residual_dc=float(np.mean(tail)), gain_1k_db=float(gain_db(tail, signal[RATE:], 1000)))


def band(n, **values):
    return {f'b{n}.{k}': v for k, v in values.items()}


def dynamic_eq(report):
    music = np.column_stack([tone(220, 1, .3), tone(3000, 1, .3)])
    y, _ = run('afm_dynamic_eq', music)
    check(np.array_equal(y, music.astype(np.float32)), 'all bands off is bit-transparent', report)
    probe = tone(1000, 1, .1) + tone(100, 1, .1) + tone(10000, 1, .1)
    window = slice(RATE // 2, RATE)                      # 0.5 s: whole cycles of every probe tone
    def response(**settings):
        y, _ = run('afm_dynamic_eq', probe, settings)
        return {f: float(gain_db(y[window, 0], probe[window], f)) for f in (100, 1000, 10000)}
    bell = response(**band(1, enabled=1, type=0, frequency=1000, q=1, gain=6, range=0))
    check(abs(bell[1000] - 6) < .05 and abs(bell[10000]) < .5, 'static bell +6 dB at 1 kHz', report, **{f'{k}Hz': v for k, v in bell.items()})
    low = response(**band(1, enabled=1, type=1, frequency=1000, q=.7071, gain=6, range=0))
    check(abs(low[100] - 6) < .1 and abs(low[10000]) < .1, 'low shelf +6 dB below 1 kHz', report, **{f'{k}Hz': v for k, v in low.items()})
    high = response(**band(1, enabled=1, type=2, frequency=1000, q=.7071, gain=-6, range=0))
    check(abs(high[10000] + 6) < .1 and abs(high[100]) < .1, 'high shelf -6 dB above 1 kHz', report, **{f'{k}Hz': v for k, v in high.items()})

    harsh = dict(**band(1, enabled=1, type=0, frequency=3000, q=1, threshold=-30, ratio=20, range=-6), attack=1, release=50)
    loud = tone(3000, 1, .316)                           # band level -10 dB: 20 dB over, (1 - 1/20) * 20 = 19 -> capped at -6
    y, m = run('afm_dynamic_eq', loud, harsh)
    cut = gain_db(y[window, 0], loud[window], 3000)
    check(abs(cut + 6) < .3 and abs(m[0]['gainReductionDb'][0] - 6) < .05, 'loud 3 kHz is cut by the range', report,
          measured_db=float(cut), telemetry=float(m[0]['gainReductionDb'][0]))
    y, m = run('afm_dynamic_eq', tone(3000, 1, .003), harsh)
    check(m[0]['gainReductionDb'][0] == 0, 'quiet 3 kHz is untouched', report)
    other = tone(300, 1, .316)
    y, _ = run('afm_dynamic_eq', other, harsh)
    check(abs(gain_db(y[window, 0], other[window], 300)) < .05, 'a loud 300 Hz tone does not trigger the 3 kHz band', report)
    quiet = tone(3000, 1, .03)
    y, _ = run('afm_dynamic_eq', quiet, harsh, sidechain=tone(3000, 1, .5))
    keyed = gain_db(y[window, 0], quiet[window], 3000)
    check(abs(keyed + 6) < .3, 'external key drives the cut', report, measured_db=float(keyed))
    boost = dict(**band(2, enabled=1, type=0, frequency=3000, q=1, threshold=-30, ratio=2, range=6), attack=1, release=50)
    y, m = run('afm_dynamic_eq', loud, boost)
    lift = gain_db(y[window, 0], loud[window], 3000)
    check(abs(lift - 6) < .3 and m[0]['upwardGainDb'][1] > 5.9, 'positive range boosts when loud (band 2 telemetry)', report,
          measured_db=float(lift))
    a, _ = run('afm_dynamic_eq', music, harsh, block=128)
    b, _ = run('afm_dynamic_eq', music, harsh, block=37)
    check(np.max(np.abs(a - b)) < 1e-6, 'block-size independent', report)


def schroeder_rt60(energy, low=-5, high=-35):
    edc = np.cumsum(energy[::-1])[::-1]
    level = 10 * np.log10(edc / edc[0] + 1e-30)
    t = np.arange(len(level)) / RATE
    fit = (level <= low) & (level >= high)
    return -60 / np.polyfit(t[fit], level[fit], 1)[0]


def band_rt60(signal, low, high, frame=1024, hop=256):
    """RT60 of one band from short-time frame energies (-5..-35 dB below the loudest frame)."""
    window = np.hanning(frame)
    frequency = np.fft.rfftfreq(frame, 1 / RATE)
    keep = (frequency >= low) & (frequency <= high)
    energy = np.array([np.sum(np.abs(np.fft.rfft(signal[i:i + frame] * window))[keep] ** 2) + 1e-30
                       for i in range(0, len(signal) - frame, hop)])
    level = 10 * np.log10(energy / energy.max())
    t = np.arange(len(level)) * hop / RATE
    after = np.arange(len(level)) > int(np.argmax(level))
    fit = after & (level <= -5) & (level >= -35)
    fit &= np.cumsum(after & (level < -35)) == 0
    return -60 / np.polyfit(t[fit], level[fit], 1)[0]


def convolution(report):
    wet = dict(mix=1, lowCut=20, highCut=20000, predelay=0)
    impulse = np.zeros(4 * RATE); impulse[0] = 1
    # The impulse response the device applies (unit energy, two channels), measured through the device itself...
    h, _ = run('afm_convolution', impulse, dict(wet, source=2))
    noise = np.random.default_rng(6).normal(size=(2 * RATE, 2)) * .1
    y, m = run('afm_convolution', noise, dict(wet, source=2))
    # ...must equal a direct numpy convolution of the input with it: checks the partitioned overlap-save engine.
    direct = np.column_stack([np.convolve(noise[:, c], h[:, c])[:len(noise)] for c in (0, 1)])
    error = np.max(np.abs(y - direct)) / np.max(np.abs(direct))
    check(error < 1e-4 and m[0]['latencySamples'] == 256, 'partitioned FFT convolution equals direct convolution', report,
          relative_error=float(error), latency=m[0]['latencySamples'])
    energy = float(np.mean(np.sum(h[:, :2] ** 2, axis=0)))
    check(abs(energy - 1) < .01, 'impulse normalised to unit energy per side', report, energy=energy)
    level = 20 * np.log10(np.std(y) / np.std(noise))
    check(abs(level) < 1, 'white noise keeps its level at 0 dB wet gain', report, level_db=float(level))
    for source, rt in ((1, .45), (3, 2.8)):
        h, _ = run('afm_convolution', impulse, dict(wet, source=source))
        measured = band_rt60(h[:, 0], 100, 1000)
        check(abs(measured / rt - 1) < .2, f'built-in room {source} decays in its RT60 ({rt} s, below 1 kHz)', report, measured_s=float(measured))
    # The small room is 0.45 x 1.5 + 0.1 = 0.775 s long; at 50 % it must end at 0.3875 s.
    half, _ = run('afm_convolution', impulse, dict(wet, source=1, length=50))
    end = int(.3875 * RATE)
    check(np.max(np.abs(half[end + 1:, 0])) < 1e-6 and np.max(np.abs(half[end - RATE // 10:end - RATE // 20, 0])) > 1e-4,
          'length 50 % ends the response half way', report)
    back, _ = run('afm_convolution', impulse, dict(wet, source=1, reverse=1))
    forward, _ = run('afm_convolution', impulse, dict(wet, source=1))
    peak_back, peak_forward = int(np.argmax(np.abs(back[:, 0]))), int(np.argmax(np.abs(forward[:, 0])))
    check(peak_back > 10 * max(1, peak_forward), 'reverse moves the energy to the end', report,
          forward_peak_ms=peak_forward / RATE * 1000, reversed_peak_ms=peak_back / RATE * 1000)
    late, _ = run('afm_convolution', impulse, dict(wet, source=4, predelay=100))
    first = int(np.argmax(np.abs(late[:, 0]) > 1e-6))
    check(abs(first - .1 * RATE) <= 1, 'pre-delay of 100 ms (plate has no early gap)', report, first_ms=first / RATE * 1000)
    y, _ = run('afm_convolution', noise, dict(wet, source=3, width=0))
    check(np.max(np.abs(y[:, 0] - y[:, 1])) < 1e-6, 'width 0 gives a mono tail', report)
    y, _ = run('afm_convolution', noise, dict(source=0, mix=1))
    check(np.max(np.abs(y)) == 0, 'no file loaded: silent wet signal', report)
    # A two-tap impulse file (1 at 0 ms, 0.5 at 100 ms, 44.1 kHz) is resampled and normalised as in the host.
    import wave
    taps = np.zeros(int(.2 * 44100)); taps[0] = 1; taps[int(.1 * 44100)] = .5
    path = ROOT / '.runtime/two-taps-44k.wav'
    with wave.open(str(path), 'wb') as handle:
        handle.setnchannels(1); handle.setsampwidth(2); handle.setframerate(44100)
        handle.writeframes((taps * 32767).astype('<i2').tobytes())
    click = np.zeros(RATE); click[1000] = 1
    y, _ = run('afm_convolution', click, dict(wet, source=0, impulse=str(path)))
    # Both taps land on whole 48 kHz samples (0 and 4800), so after band-limited resampling they stay exact
    # and in place; the 0.5 ratio survives the unit-energy scaling.
    first, echo = y[1000, 0], y[1000 + int(.1 * RATE), 0]
    check(int(np.argmax(np.abs(y[:, 0]))) == 1000 and abs(echo / first - .5) < .01,
          'impulse file: resampled 44.1 to 48 kHz in place, taps keep their ratio', report,
          first=float(first), echo_ratio=float(echo / first))
    a, _ = run('afm_convolution', noise, dict(source=3, mix=.4, predelay=12), block=128)
    b, _ = run('afm_convolution', noise, dict(source=3, mix=.4, predelay=12), block=37)
    check(np.max(np.abs(a - b)) < 1e-6, 'block-size independent', report, max_difference=float(np.max(np.abs(a - b))))


def thd(signal, fundamental, harmonics=8):
    """Total harmonic distortion (amplitude ratio) of a steady tone."""
    base = level_at(signal, fundamental)
    return float(np.sqrt(sum(level_at(signal, fundamental * k) ** 2 for k in range(2, harmonics + 2))) / base)


def amp(report):
    clean = dict(model=0, gain=0, bass=0, mid=0, treble=0, presence=0, cabinet=0, output=0, mix=1)
    x = np.random.default_rng(8).normal(size=(RATE, 2)) * .1
    y, m = run('afm_amp', x, dict(mix=0))
    check(np.array_equal(y, x.astype(np.float32)) and m[0]['latencySamples'] > 0, 'mix 0 is the latency-aligned dry signal',
          report, latency=m[0]['latencySamples'])
    window = slice(RATE // 2, RATE)
    quiet = tone(1000, 1, .01)
    y, _ = run('afm_amp', quiet, clean)
    check(abs(gain_db(y[window, 0], quiet[window], 1000)) < .5, 'clean, no gain, flat tone stack: unity at -40 dBFS', report,
          gain_db=float(gain_db(y[window, 0], quiet[window], 1000)))
    riff = tone(200, 1, .3)
    distortion = {name: thd(run('afm_amp', riff, dict(clean, model=model, gain=gain))[0][window, 0], 200)
                  for name, model, gain in (('clean', 0, 0), ('crunch', 1, 18), ('high', 2, 36))}
    check(distortion['clean'] < .02 < distortion['crunch'] < distortion['high'] and distortion['high'] > .1,
          'distortion grows from clean to crunch to high gain', report, **{k: round(v, 4) for k, v in distortion.items()})
    probe = tone(80, 1, .01) + tone(5000, 1, .01)
    flat, _ = run('afm_amp', probe, clean)
    boosted, _ = run('afm_amp', probe, dict(clean, bass=12))
    low = gain_db(boosted[window, 0], flat[window, 0], 80); top = gain_db(boosted[window, 0], flat[window, 0], 5000)
    check(low > 8 and abs(top) < 1, 'bass +12 dB lifts 80 Hz, not 5 kHz', report, at_80_db=float(low), at_5k_db=float(top))
    probe = tone(1000, 1, .01) + tone(8000, 1, .01)
    open_, _ = run('afm_amp', probe, clean)
    cab, _ = run('afm_amp', probe, dict(clean, cabinet=3))
    top = gain_db(cab[window, 0], open_[window, 0], 8000); body = gain_db(cab[window, 0], open_[window, 0], 1000)
    check(top < -15 and abs(body) < 6, '4x12 cabinet rolls off 8 kHz', report, at_8k_db=float(top), at_1k_db=float(body))
    a, _ = run('afm_amp', x, dict(model=2, gain=40, cabinet=2), block=128)
    b, _ = run('afm_amp', x, dict(model=2, gain=40, cabinet=2), block=37)
    check(np.all(np.isfinite(a)) and np.max(np.abs(a - b)) < 1e-5, 'block-size independent at high gain', report,
          max_difference=float(np.max(np.abs(a - b))))


def inst_frequency(signal):
    n = len(signal)
    weights = np.zeros(n); weights[0] = 1; weights[1:(n + 1) // 2] = 2
    if n % 2 == 0:
        weights[n // 2] = 1
    analytic = np.fft.ifft(np.fft.fft(signal) * weights)
    return np.diff(np.unwrap(np.angle(analytic))) * RATE / (2 * np.pi)


def tape(report):
    quiet = dict(mode=0, drive=0, speed=2, wow=0, flutter=0, noise=-96, wear=0, mix=1)
    x = tone(1000, 2, .1)
    window = slice(RATE // 2, RATE + RATE // 2)
    y, m = run('afm_tape', x, quiet)
    check(abs(gain_db(y[window, 0], x[window], 1000)) < .5 and m[0]['latencySamples'] == int(.003 * RATE),
          'tape at 30 ips, no drive or noise: transparent 1 kHz, 3 ms latency', report,
          gain_db=float(gain_db(y[window, 0], x[window], 1000)), latency=m[0]['latencySamples'])
    soft = thd(run('afm_tape', tone(200, 2, .5), dict(quiet, drive=0))[0][window, 0], 200)
    hot = thd(run('afm_tape', tone(200, 2, .5), dict(quiet, drive=18))[0][window, 0], 200)
    check(hot > 5 * soft and hot > .02, 'drive adds harmonics', report, thd_0db=soft, thd_18db=hot)
    probe = tone(1000, 2, .05) + tone(10000, 2, .05)
    fast, _ = run('afm_tape', probe, quiet)
    slow, _ = run('afm_tape', probe, dict(quiet, speed=0))
    check(gain_db(slow[window, 0], fast[window, 0], 10000) < -6, '7.5 ips loses the top end', report,
          at_10k_db=float(gain_db(slow[window, 0], fast[window, 0], 10000)))
    steady, _ = run('afm_tape', x, quiet)
    wobbly, _ = run('afm_tape', x, dict(quiet, wow=1, flutter=1))
    # Average the instantaneous frequency over 10 ms (removes harmonic ripple), drop the window edges.
    deviation = lambda y: float(np.std(np.convolve(inst_frequency(y[window, 0]), np.ones(480) / 480, 'valid')[2000:-2000]))
    check(deviation(wobbly) > 1 and deviation(steady) < .05, 'wow and flutter modulate pitch', report,
          hz_std_on=deviation(wobbly), hz_std_off=deviation(steady))
    silence = np.zeros((2 * RATE, 2))
    hiss, _ = run('afm_tape', silence, dict(quiet, noise=-60))
    level = 20 * np.log10(np.std(hiss[RATE // 4:, 0]))
    check(-68 < level < -56, 'hiss sits near the noise setting', report, level_db=float(level))
    again, _ = run('afm_tape', silence, dict(quiet, noise=-60))
    other, _ = run('afm_tape', silence, dict(quiet, noise=-60, seed=7))
    check(np.array_equal(hiss, again) and not np.array_equal(hiss, other), 'noise is reproducible per seed', report)
    # Clicks are generated at crackle x 40 per second with u^3-distributed sizes; count those above -50 dBFS.
    def clicks(amount):
        y, _ = run('afm_tape', np.zeros((8 * RATE, 2)), dict(mode=1, crackle=amount, noise=-70, wow=0, flutter=0))
        return np.sum(np.diff((np.abs(y[:, 0]) > 10 ** (-50 / 20)).astype(int)) == 1) / 8
    full, halfway, none = clicks(1), clicks(.5), clicks(0)
    check(none == 0 and full > 5 and abs(full / max(halfway, 1e-9) - 2) < .6, 'crackle density scales with the setting', report,
          per_second_at_1=float(full), per_second_at_half=float(halfway))
    probe = tone(1000, 2, .05) + tone(12000, 2, .05)
    new, _ = run('afm_tape', probe, dict(mode=1, wear=0, noise=-96, crackle=0, wow=0, flutter=0))
    worn, _ = run('afm_tape', probe, dict(mode=1, wear=1, noise=-96, crackle=0, wow=0, flutter=0))
    check(gain_db(worn[window, 0], new[window, 0], 12000) < -12, 'worn vinyl loses the top end', report,
          at_12k_db=float(gain_db(worn[window, 0], new[window, 0], 12000)))
    a, _ = run('afm_tape', probe, dict(mode=1, crackle=.6, wow=.5, flutter=.5), block=128)
    b, _ = run('afm_tape', probe, dict(mode=1, crackle=.6, wow=.5, flutter=.5), block=37)
    check(np.max(np.abs(a - b)) < 1e-6, 'block-size independent (seeded noise included)', report)


def lfo_frequency(signal, frame=480):
    """Dominant modulation frequency of a signal's 10 ms frame energy (Hz)."""
    energy = np.array([np.mean(signal[i:i + frame] ** 2) for i in range(0, len(signal) - frame, frame)])
    spectrum = np.abs(np.fft.rfft(energy - energy.mean()))
    return float(np.fft.rfftfreq(len(energy), frame / RATE)[np.argmax(spectrum)])


def auto_filter(report):
    still = dict(depth=0, envelope=0, drive=0, mix=1, resonance=.7071, cutoff=1000)
    window = slice(RATE // 2, RATE)
    probe = tone(1000, 1, .05) + tone(4000, 1, .05) + tone(250, 1, .05)
    def response(**settings):
        y, _ = run('afm_auto_filter', probe, dict(still, **settings))
        return {f: float(gain_db(y[window, 0], probe[window], f)) for f in (250, 1000, 4000)}
    low = response(type=0); high = response(type=1); band = response(type=2, resonance=4); notch = response(type=3, resonance=2)
    check(abs(low[1000] + 3.01) < .1 and low[4000] < -20 and abs(low[250]) < .3, 'low-pass: -3 dB at the cutoff, -24 dB two octaves up',
          report, **{f'lp_{k}': v for k, v in low.items()})
    check(abs(high[1000] + 3.01) < .1 and high[250] < -20 and abs(high[4000]) < .3, 'high-pass mirrors it', report,
          **{f'hp_{k}': v for k, v in high.items()})
    check(abs(band[1000]) < .05 and band[4000] < -15, 'band-pass is unity at the centre', report, **{f'bp_{k}': v for k, v in band.items()})
    check(notch[1000] < -30 and abs(notch[4000]) < 1, 'notch removes the centre', report, **{f'notch_{k}': v for k, v in notch.items()})
    noise = np.random.default_rng(10).normal(size=4 * RATE) * .1
    moving, _ = run('afm_auto_filter', noise, dict(still, cutoff=500, depth=2, rate=2))
    synced, _ = run('afm_auto_filter', noise, dict(still, cutoff=500, depth=2, sync=1, division=8), bpm=90)
    check(abs(lfo_frequency(moving[:, 0]) - 2) < .3 and abs(lfo_frequency(synced[:, 0]) - 1.5) < .3,
          'LFO sweeps at 2 Hz; synced quarter notes at 90 BPM sweep at 1.5 Hz', report,
          free_hz=lfo_frequency(moving[:, 0]), synced_hz=lfo_frequency(synced[:, 0]))
    loud_in, quiet_in = noise * 5, noise / 50
    loud, _ = run('afm_auto_filter', loud_in, dict(still, cutoff=300, envelope=3, attack=1, release=50))
    quiet, _ = run('afm_auto_filter', quiet_in, dict(still, cutoff=300, envelope=3, attack=1, release=50))
    brightness = lambda y, x: band_power_db(y[:, 0], 1500, 3000) - band_power_db(x, 1500, 3000)
    check(brightness(loud, loud_in) - brightness(quiet, quiet_in) > 10, 'envelope opens the filter on loud input', report,
          loud_db=float(brightness(loud, loud_in)), quiet_db=float(brightness(quiet, quiet_in)))
    a, _ = run('afm_auto_filter', noise, dict(depth=2, rate=3, shape=3, envelope=1, drive=6, spread=90), block=128)
    b, _ = run('afm_auto_filter', noise, dict(depth=2, rate=3, shape=3, envelope=1, drive=6, spread=90), block=37)
    check(np.max(np.abs(a - b)) < 1e-6, 'block-size independent', report)


def tremolo(report):
    music = np.column_stack([tone(220, 1, .3), tone(330, 1, .3)])
    y, _ = run('afm_tremolo', music, dict(depth=0))
    check(np.array_equal(y, music.astype(np.float32)), 'depth 0 is bit-transparent', report)
    dc = np.full(2 * RATE, .5)
    y, _ = run('afm_tremolo', dc, dict(depth=1, rate=4, shape=0))
    check(abs(np.min(y[:, 0])) < 1e-4 and abs(np.max(y[:, 0]) - .5) < 1e-4 and abs(lfo_frequency(y[:, 0]) - 4) < .3,
          'tremolo dips to silence at depth 1, 4 Hz', report, low=float(np.min(y[:, 0])), high=float(np.max(y[:, 0])))
    y, _ = run('afm_tremolo', dc, dict(mode=1, depth=1, rate=2))
    check(np.min(y[:, 0]) < 1e-4 and np.min(y[:, 1]) < 1e-4 and np.corrcoef(y[:, 0], y[:, 1])[0, 1] < -.5 and np.max(y) <= .5 + 1e-6,
          'auto-pan swings fully left and right, never louder than the input', report,
          correlation=float(np.corrcoef(y[:, 0], y[:, 1])[0, 1]))
    y, _ = run('afm_tremolo', dc, dict(depth=1, sync=1, division=5))
    check(abs(lfo_frequency(y[:, 0]) - 4) < .3, 'synced 1/8 at 120 BPM is 4 Hz', report, hz=lfo_frequency(y[:, 0]))


def lofi(report):
    x = np.random.default_rng(11).normal(size=(RATE, 2)) * .2
    y, _ = run('afm_lofi', x, dict(bits=24, rate=48000, drive=0))
    check(np.array_equal(y, x.astype(np.float32)), '24 bit at 48 kHz is bit-transparent', report)
    y, _ = run('afm_lofi', x, dict(bits=4, rate=48000))
    levels = len(np.unique(y[:, 0]))
    check(levels <= 17, '4 bits leave at most 17 levels', report, levels=levels)
    y, _ = run('afm_lofi', x, dict(bits=24, rate=8000))
    runs = np.diff(np.flatnonzero(np.diff(y[:, 0]) != 0))
    check(np.all(runs == 6), '8 kHz holds every value for 6 samples', report, run_lengths=sorted(set(runs.tolist()))[:5])
    high = tone(15000, 1, .3)
    plain, _ = run('afm_lofi', high, dict(bits=24, rate=8000, antiAlias=0))
    clean, _ = run('afm_lofi', high, dict(bits=24, rate=8000, antiAlias=1))
    drop = 20 * np.log10(np.std(clean[RATE // 2:, 0]) / np.std(plain[RATE // 2:, 0]))
    check(drop < -20, 'anti-alias filter removes what would fold down', report, drop_db=float(drop))


def schema(report):
    devices = afm_fx.describe()
    expected = set(afm_fx.DEVICES)
    compressor = {p['id']: p for p in devices['afm_compressor']['parameters']}
    check(set(devices) == expected and compressor['threshold']['unit'] == 'dB' and compressor['threshold']['minimum'] == -60
          and devices['afm_delay']['parameters'][2]['choices'][6] == '1/8D', 'describe() lists every device with units, ranges and choices',
          report, devices=len(devices))


def cpu(report):
    noise = np.random.default_rng(1).normal(size=(5 * RATE, 2)) * .2
    budget = 128 / RATE * 1e6
    every_band = {k: v for n in (1, 2, 3, 4) for k, v in band(n, enabled=1, frequency=200 * n ** 2).items()}
    for kind, parameters in [('afm_delay', dict(modDepth=.5, pingPong=1, duck=6)), ('afm_modulation', dict(mode=0, voices=4)),
                             ('afm_modulation', dict(mode=2, stages=4)), ('afm_utility', dict(dcBlock=1, pan=30)),
                             ('afm_dynamic_eq', every_band), ('afm_convolution', dict(source=3)),
                             ('afm_amp', dict(model=2, cabinet=3)), ('afm_tape', dict(mode=1, crackle=.5, wow=.5)),
                             ('afm_auto_filter', dict(depth=2, envelope=1, drive=6)), ('afm_tremolo', dict(depth=1)),
                             ('afm_lofi', dict(antiAlias=1, bits=6))]:
        _, m = run(kind, noise, parameters)
        share = m[0]['medianMicros'] / budget * 100
        check(share < 10, f'{kind} CPU per 128-frame block', report, median_us=float(m[0]['medianMicros']),
              percent_of_realtime=float(share))


GROUPS = dict(delay=delay, modulation=modulation, utility=utility, dynamic_eq=dynamic_eq, convolution=convolution, amp=amp, tape=tape, auto_filter=auto_filter, tremolo=tremolo,
              lofi=lofi, schema=schema, cpu=cpu)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', default=','.join(GROUPS))
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/builtin-effects.json')
    args = parser.parse_args()
    results, failed = {}, []
    for name in args.only.split(','):
        report = []
        try:
            GROUPS[name](report)
        except Exception:
            failed.append(name)
            report.append(dict(error=traceback.format_exc()))
        results[name] = report
        print(f"{'FAIL' if name in failed else 'ok  '} {name}: " + '; '.join(
            r['check'] + ('' if r.get('passed', True) else ' [FAILED]') for r in report if 'check' in r))
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    for name in failed:
        print(results[name][-1]['error'])
    print('all effect checks passed' if not failed else 'FAILED: ' + ', '.join(failed))
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
