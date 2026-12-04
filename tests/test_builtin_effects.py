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


def cpu(report):
    noise = np.random.default_rng(1).normal(size=(5 * RATE, 2)) * .2
    budget = 128 / RATE * 1e6
    every_band = {k: v for n in (1, 2, 3, 4) for k, v in band(n, enabled=1, frequency=200 * n ** 2).items()}
    for kind, parameters in [('afm_delay', dict(modDepth=.5, pingPong=1, duck=6)), ('afm_modulation', dict(mode=0, voices=4)),
                             ('afm_modulation', dict(mode=2, stages=4)), ('afm_utility', dict(dcBlock=1, pan=30)),
                             ('afm_dynamic_eq', every_band)]:
        _, m = run(kind, noise, parameters)
        share = m[0]['medianMicros'] / budget * 100
        check(share < 10, f'{kind} CPU per 128-frame block', report, median_us=float(m[0]['medianMicros']),
              percent_of_realtime=float(share))


GROUPS = dict(delay=delay, modulation=modulation, utility=utility, dynamic_eq=dynamic_eq, cpu=cpu)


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
