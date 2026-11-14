"""Stage A acceptance against the production JUCE DSP and normal host commands.

All input audio is generated here. The fixture opens no audio/MIDI devices.
The existing host harness uses private workspaces and synthetic devices.
"""
from __future__ import annotations

import argparse
import asyncio
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time
import traceback
import uuid
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
import numpy as np

from test_v3 import native_host, wait_until
from test_pdc import offline
from test_fader_live import live

REPORT = ROOT / '.runtime/builtin-plugins.json'
FIXTURE = ROOT / 'build/AFMBuiltinDSPTest_artefacts/Release/AFMBuiltinDSPTest.exe'
TYPES = ['afm_limiter', 'afm_gate', 'afm_saturator', 'afm_multiband']
CONTROL_PARAMETERS = {'afm_limiter': 'gain', 'afm_gate': 'threshold', 'afm_saturator': 'drive',
                      'afm_multiband': 'b2.gain', 'afm_spectral_eq': 'b1.gain', 'afm_lufs': 'target', 'afm_spectrum': 'slope',
                      'afm_sampler': 'p1.gain', 'afm_drum_machine': 'p1.gain'}

# Independently transcribed row-wise from BS.1770-4 Annex 2's coefficient table.
# Keeping this independent of the implementation detects transposition/sign errors.
TP_ROWS = np.array([
    [.001708984375, -.0291748046875, -.0189208984375, -.00830078125],
    [.010986328125, .029296875, .0330810546875, .014892578125],
    [-.0196533203125, -.0517578125, -.0582275390625, -.026611328125],
    [.033203125, .089111328125, .1015625, .047607421875],
    [-.0594482421875, -.16650390625, -.2003173828125, -.102294921875],
    [.1373291015625, .465087890625, .77978515625, .97216796875],
    [.97216796875, .77978515625, .465087890625, .1373291015625],
    [-.102294921875, -.2003173828125, -.16650390625, -.0594482421875],
    [.047607421875, .1015625, .089111328125, .033203125],
    [-.026611328125, -.0582275390625, -.0517578125, -.0196533203125],
    [.014892578125, .0330810546875, .029296875, .010986328125],
    [-.00830078125, -.0189208984375, -.0291748046875, .001708984375],
])


def db(value):
    return 20 * np.log10(np.maximum(np.abs(value), 1e-15))


def rms(value):
    return float(np.sqrt(np.mean(np.square(np.asarray(value, dtype=np.float64)))))


def pink(frames, seed=173):
    random = np.random.default_rng(seed)
    frequency = np.fft.rfftfreq(frames)
    spectrum = (random.normal(size=len(frequency)) + 1j * random.normal(size=len(frequency)))
    spectrum[1:] /= np.sqrt(frequency[1:])
    spectrum[0] = 0
    audio = np.fft.irfft(spectrum, n=frames)
    return audio / np.max(np.abs(audio)) * .95


def true_peak(audio):
    return float(max(np.max(np.abs(audio)), *[
        np.max(np.abs(np.convolve(audio[:, channel], phase)))
        for channel in range(audio.shape[1]) for phase in TP_ROWS.T
    ]))


class DSP:
    def __init__(self):
        self.directory = ROOT / '.runtime' / ('builtin-dsp-' + uuid.uuid4().hex[:8])
        self.directory.mkdir(parents=True)
        self.index = 0
        assert FIXTURE.is_file(), 'Build with scripts/build.ps1 -BuiltinTests'

    def run(self, kind, audio, parameters=None, rate=48000, sidechain=None, block=128, spectrum=False, trace=False):
        self.index += 1
        prefix = self.directory / str(self.index)
        audio = np.asarray(audio, dtype=np.float32)
        if audio.ndim == 1:
            audio = np.column_stack([audio, audio])
        if sidechain is None:
            sidechain = audio
        sidechain = np.asarray(sidechain, dtype=np.float32)
        if sidechain.ndim == 1:
            sidechain = np.column_stack([sidechain, sidechain])
        assert audio.shape == sidechain.shape and audio.shape[1] == 2
        np.column_stack([audio, sidechain]).astype('<f4').tofile(prefix.with_suffix('.input'))
        request = dict(type=kind, parameters=parameters or {}, sampleRate=rate, blockSize=block,
                       input=str(prefix.with_suffix('.input')), output=str(prefix.with_suffix('.output')),
                       spectrum=spectrum, trace=trace, traceOutput=str(prefix.with_suffix('.trace.json')))
        prefix.with_suffix('.json').write_text(json.dumps(request), encoding='utf8')
        result = subprocess.run([str(FIXTURE), str(prefix.with_suffix('.json'))], cwd=ROOT,
                                capture_output=True, text=True, timeout=60, creationflags=subprocess.CREATE_NO_WINDOW)
        assert result.returncode == 0, result.stderr
        metrics = json.loads(result.stdout)
        output = np.fromfile(prefix.with_suffix('.output'), dtype='<f4').reshape(-1, 2)
        assert output.shape == audio.shape and np.all(np.isfinite(output)), metrics
        return output, metrics


def limiter():
    dsp = DSP()
    cases = []
    for rate in [44100, 48000, 96000]:
        frames = rate // 2
        t = np.arange(frames) / rate
        impulse = np.zeros(frames)
        impulse[[100, 2001, frames // 2]] = [1, -1, 1]
        signals = dict(sine=.99 * np.sin(2 * np.pi * 997 * t + .2),
                       square=np.where(np.sin(2 * np.pi * 719 * t) >= 0, .99, -.99),
                       impulse=impulse, pink=pink(frames))
        for name, signal in signals.items():
            stereo = np.column_stack([signal, np.roll(signal, 17) * .43])
            for tp in [0, 1]:
                for ceiling in [-.1, -1, -6]:
                    output, metrics = dsp.run('afm_limiter', stereo, dict(gain=20, ceiling=ceiling, truePeak=tp), rate)
                    sample_db = float(db(np.max(np.abs(output))))
                    tp_db = float(db(true_peak(output)))
                    assert sample_db <= ceiling + .00001, (name, rate, tp, sample_db, ceiling)
                    if tp:
                        assert tp_db <= ceiling + .1, (name, rate, tp_db, ceiling)
                    cases.append(dict(signal=name, rate=rate, ceilingDb=ceiling, truePeakMode=bool(tp),
                                      samplePeakDb=sample_db, truePeakDb=tp_db, latency=metrics['latencySamples']))
        for lookahead in [.5, 2.3, 5]:
            for tp in [0, 1]:
                source = np.zeros(rate // 4)
                source[100] = .0001
                rendered, metrics = dsp.run('afm_limiter', source, dict(lookahead=lookahead, truePeak=tp), rate)
                measured = int(np.flatnonzero(np.abs(rendered[:, 0]) > 1e-8)[0]) - 100
                assert measured == metrics['latencySamples'], (rate, lookahead, tp, measured, metrics)
    # At 100% link both channels have the same gain. At 0% the quiet channel
    # remains independent while every channel still obeys its own ceiling.
    source = np.column_stack([np.full(48000, .8), np.full(48000, .01)])
    linked, _ = dsp.run('afm_limiter', source, dict(gain=20, link=1))
    independent, _ = dsp.run('afm_limiter', source, dict(gain=20, link=0))
    assert abs(linked[-1, 0] / .8 - linked[-1, 1] / .01) < 1e-5
    assert abs(independent[-1, 1] - .1) < 1e-5
    return dict(signals=cases, exactLatency=True, stereoLink=True, workspace=str(dsp.directory))


def music_signals(rate, seconds=3):
    t = np.arange(rate * seconds) / rate
    rng = np.random.default_rng(48173)
    # Band-limited multi-tone/noise and a synthesized kick/snare/hat loop.
    noise = rng.normal(size=len(t))
    spectrum = np.fft.rfft(noise)
    spectrum[np.fft.rfftfreq(len(t), 1 / rate) > 10000] = 0
    noise = np.fft.irfft(spectrum, n=len(t))
    tones = sum(np.sin(2 * np.pi * f * t + i * .713) / (i + 1)
                for i, f in enumerate([73, 197, 431, 997, 2707, 6113, 9011]))
    music = tones * (.65 + .35 * np.sin(2 * np.pi * .7 * t)) + noise * .12
    drums = np.zeros(len(t))
    for beat in np.arange(0, seconds, .25):
        start = round(beat * rate)
        age = t[:len(t) - start]
        kick = np.sin(2 * np.pi * (52 * age + 90 * .025 * (1 - np.exp(-age / .025)))) * np.exp(-age / .07)
        snare = noise[:len(age)] * np.exp(-age / .045) * (int(round(beat * 4)) % 2)
        hat = (noise[:len(age)] - np.roll(noise[:len(age)], 1)) * np.exp(-age / .008) * .15
        drums[start:] += kick + snare * .45 + hat
    return {name: np.column_stack([x, np.roll(x, 13) * .77]) * (.85 / np.max(np.abs(x)))
            for name, x in dict(multitone_noise=music, transient_drum_loop=drums).items()}


def limiter_music():
    dsp = DSP()
    cases = []
    for rate in [44100, 48000]:
        for name, source in music_signals(rate).items():
            for drive in [6, 20, 36]:
                for lookahead in [.5, 3, 5]:
                    outputs, reductions = [], []
                    for tp in [0, 1]:
                        y, m = dsp.run('afm_limiter', source, dict(gain=drive, truePeak=tp, lookahead=lookahead), rate)
                        delay = m['latencySamples']
                        original = source[:-delay] * 10 ** (drive / 20)
                        valid = np.abs(original) > .0001
                        gain = np.clip(np.abs(y[delay:][valid] / original[valid]), 1e-12, 1)
                        reductions.append(float(np.mean(-db(gain))))
                        outputs.append(y)
                    peak = float(db(true_peak(outputs[1])))
                    case = dict(rate=rate, signal=name, driveDb=drive, lookaheadMs=lookahead,
                                sampleModeMeanReductionDb=reductions[0], truePeakMeanReductionDb=reductions[1],
                                extraReductionDb=reductions[1] - reductions[0], truePeakDb=peak)
                    cases.append(case)
    failures = [c for c in cases if c['extraReductionDb'] > .5 or c['truePeakDb'] > -.9]
    assert not failures, failures
    return dict(cases=cases, maximumExtraReductionDb=max(c['extraReductionDb'] for c in cases),
                maximumTruePeakDb=max(c['truePeakDb'] for c in cases), workspace=str(dsp.directory))


def gate():
    dsp = DSP()
    rate = 48000
    programme = np.full(6000, .25)
    key = np.zeros(6000)
    key[1000:1800] = .2
    key[1800:2600] = .075  # Between the -20 dB open and -26 dB close levels.
    key[2600:] = .03
    params = dict(threshold=-20, hysteresis=6, attack=3.25, hold=12.5, release=7.5, range=60)
    output, metrics = dsp.run('afm_gate', programme, params, sidechain=key)
    gain = output[:, 0] / .25
    floor = 10 ** (-60 / 20)
    opened = np.flatnonzero(gain > .99999)
    close = np.flatnonzero((np.arange(len(gain)) > 2600) & (gain < .9999))
    shut = np.flatnonzero((np.arange(len(gain)) > 3200) & (gain < floor + 1e-5))
    measured = dict(open=int(opened[0]), close=int(close[0]), shut=int(shut[0]))
    expected = dict(open=1000 + 156 - 1, close=2600 + 600, shut=2600 + 600 + 360 - 1)
    errors = {name: (measured[name] - expected[name]) / rate * 1000 for name in expected}
    assert all(abs(error) < 1 for error in errors.values()), (measured, expected, errors)
    assert np.all(gain[1800:2600] > .9999), 'Hysteresis must keep the gate open'
    duck, _ = dsp.run('afm_gate', programme, dict(params, duck=1), sidechain=key)
    assert np.max(np.abs(duck[:, 0] / .25 + gain - 1 - floor)) < 1e-5
    for lookahead in [0, .5, 5]:
        signal = np.zeros(6000)
        signal[1000] = .1
        rendered, latency = dsp.run('afm_gate', signal, dict(range=0, lookahead=lookahead))
        at = int(np.argmax(np.abs(rendered[:, 0]))) - 1000
        assert at == latency['latencySamples'] == round(rate * lookahead / 1000)
    t = np.arange(48000) / rate
    key = np.sin(2 * np.pi * 100 * t) * .3
    listened, _ = dsp.run('afm_gate', np.zeros_like(key), dict(listen=1), sidechain=key)
    filtered, _ = dsp.run('afm_gate', np.zeros_like(key), dict(listen=1, highpass=2000), sidechain=key)
    assert np.max(np.abs(listened[:, 0] - key)) < 1e-7
    assert float(db(rms(filtered[24000:]) / rms(listened[24000:]))) < -45
    high_key = np.sin(2 * np.pi * 8000 * t) * .3
    filtered, _ = dsp.run('afm_gate', np.zeros_like(high_key), dict(listen=1, lowpass=300), sidechain=high_key)
    assert rms(filtered[24000:]) < rms(high_key[24000:]) * .01
    return dict(timingErrorMs=errors, hysteresis=True, externalSidechain=True, filters=True,
                ducking=True, zeroDefaultLatency=metrics['latencySamples'] == 0, workspace=str(dsp.directory))


def formula(shape, x):
    if shape == 0:
        return np.tanh(x)
    if shape == 1:
        return np.clip(x, -1, 1)
    if shape == 2:
        y = np.clip(x, -1, 1)
        return (3 * y - y ** 3) / 2
    if shape == 3:
        return np.where(x >= 0, np.tanh(x), .5 * np.tanh(2 * x))
    return 1 - np.abs(np.mod(x + 1, 4) - 2)


def alias_level(audio, rate, frequency):
    # Coherent one-second window. Exclude only legitimate in-band harmonics,
    # retaining folded out-of-band harmonics and all other alias energy.
    spectrum = np.fft.rfft(audio[-rate:, 0].astype(np.float64)) / rate
    fundamental = abs(spectrum[frequency])
    spectrum[0] = 0
    for harmonic in range(frequency, rate // 2 + 1, frequency):
        spectrum[harmonic] = 0
    return float(db(np.sqrt(np.sum(np.abs(spectrum) ** 2)) / max(fundamental, 1e-15)))


def phase_sweep_alias(audio, phases=256, segment=768):
    # At 48 kHz, 8 kHz harmonics alias onto the fundamental and other in-band
    # harmonics. A conventional single-phase FFT cannot distinguish them.
    # Changing the input phase by phi rotates harmonic k by k*phi even after
    # folding, so the phase-axis DFT separates these coincident components.
    steady = audio[:, 0].reshape(phases, segment)[:, -96:].reshape(phases, 16, 6).mean(axis=1)
    spectrum = np.fft.fft(steady.astype(np.float64), axis=0) / phases
    fundamental_energy = np.sum(np.abs(spectrum[[1, -1]]) ** 2)
    # Harmonics 0..3 are in band, including the exactly-Nyquist third harmonic.
    spectrum[[0, 1, 2, 3, -1, -2, -3]] = 0
    return float(db(np.sqrt(np.sum(np.abs(spectrum) ** 2) / max(fundamental_energy, 1e-30))))


def saturation():
    dsp = DSP()
    phase = 2 * np.pi * np.arange(256)[:, None] / 256 + 2 * np.pi * np.arange(768)[None, :] / 6
    calibration = .5 * np.sin(phase) + .05 * np.sin(5 * phase)
    calibration_db = phase_sweep_alias(np.column_stack([calibration.ravel()] * 2))
    assert abs(calibration_db + 20) < 1e-10, calibration_db
    transfer_errors, aliases, compensation, latency_cases = [], [], [], []
    x = np.linspace(-3, 3, 8193, dtype=np.float32)
    for shape in range(5):
        for bias in [-.37, 0, .25]:
            rendered, metrics = dsp.run('afm_saturator', x, dict(curve=shape, drive=6, bias=bias, autoGain=0, oversampling=0))
            expected = formula(shape, x.astype(np.float64) * 10 ** (6 / 20) + bias) - formula(shape, np.array(bias))
            error = float(np.max(np.abs(rendered[:, 0] - expected)))
            assert error < 3e-6, (shape, bias, error)
            assert metrics['latencySamples'] == 0
            transfer_errors.append(error)
        for rate in [44100, 48000]:
            frequency = 8000
            if rate == 44100:
                source = .8 * np.sin(2 * np.pi * frequency * np.arange(rate * 2) / rate)
                measure = lambda a: alias_level(a, rate, frequency)
            else:
                source = (.8 * np.sin(2 * np.pi * np.arange(256)[:, None] / 256
                          + 2 * np.pi * frequency * np.arange(768)[None, :] / rate)).ravel()
                measure = phase_sweep_alias
            for drive in [12, 24, 36]:
                raw, _ = dsp.run('afm_saturator', source, dict(curve=shape, drive=drive, autoGain=0, oversampling=0), rate)
                oversampled, _ = dsp.run('afm_saturator', source, dict(curve=shape, drive=drive, autoGain=0, oversampling=2), rate)
                original, reduced = measure(raw), measure(oversampled)
                aliases.append(dict(curve=shape, sampleRate=rate, frequency=frequency, driveDb=drive, offDb=original,
                                    fourTimesDb=reduced, improvementDb=original - reduced,
                                    measurement='coherent_fft' if rate == 44100 else 'phase_sweep_dft'))
        for signal in ['sine', 'pink']:
            rate = 48000
            t = np.arange(rate * 3) / rate
            source = .2 * np.sin(2 * np.pi * 997 * t) if signal == 'sine' else pink(len(t)) * .3
            for mix in [.35, 1]:
                rendered, _ = dsp.run('afm_saturator', source, dict(curve=shape, drive=24, mix=mix, autoGain=1, oversampling=2))
                error = float(db(rms(rendered[-rate:]) / rms(source[-rate:])))
                compensation.append(dict(curve=shape, signal=signal, mix=mix, rmsErrorDb=error))
                assert abs(error) <= 1, compensation[-1]
    for rate in [44100, 48000, 96000]:
        for mode in [0, 1, 2]:
            source = np.zeros(rate // 2)
            source[1000] = .001
            rendered, metrics = dsp.run('afm_saturator', source, dict(mix=0, autoGain=0, oversampling=mode), rate)
            measured = int(np.argmax(np.abs(rendered[:, 0]))) - 1000
            assert measured == metrics['latencySamples'], (mode, rate, measured, metrics)
            assert mode != 0 or measured == 0
            wet, wet_metrics = dsp.run('afm_saturator', source, dict(drive=0, mix=1, autoGain=0, oversampling=mode), rate)
            wet_measured = int(np.argmax(np.abs(wet[:, 0]))) - 1000
            assert wet_measured == wet_metrics['latencySamples'], (mode, rate, wet_measured, wet_metrics)
            latency_cases.append(dict(rate=rate, mode=mode, drySamples=measured, wetSamples=wet_measured))
    assert all(c['improvementDb'] >= 20 for c in aliases), aliases
    return dict(maximumTransferError=max(transfer_errors), alias=aliases, phaseSweepCalibrationDb=calibration_db, automaticGain=compensation,
                latency=latency_cases, workspace=str(dsp.directory))


def wet_alignment():
    dsp = DSP()
    cases = []
    for rate in [44100, 48000, 96000]:
        source = np.zeros(65536)
        source[1000] = .0001
        for mode in [0, 1, 2]:
            dry, m = dsp.run('afm_saturator', source, dict(drive=0, mix=0, autoGain=0, oversampling=mode), rate)
            wet, _ = dsp.run('afm_saturator', source, dict(drive=0, mix=1, autoGain=0, oversampling=mode), rate)
            mixed, _ = dsp.run('afm_saturator', source, dict(drive=0, mix=.5, autoGain=0, oversampling=mode), rate)
            a, b, c = [np.fft.rfft(x[:, 0]) for x in [dry, wet, mixed]]
            frequency = np.fft.rfftfreq(len(source), 1 / rate)
            selected = (frequency >= 20) & (frequency <= min(20000, rate * .45))
            # A correctly aligned mix adds magnitudes. A delay/phase error
            # instead produces cancellation and a rippling comb response.
            cancellation = float(np.max(np.abs(db(np.abs(c[selected]) / (.5 * (np.abs(a[selected]) + np.abs(b[selected])))))))
            phase = float(np.max(np.abs(np.angle(b[selected] / a[selected]))))
            cases.append(dict(rate=rate, oversampling=mode, latency=m['latencySamples'],
                              maximumMixCancellationDb=cancellation, maximumPhaseErrorRadians=phase))
    assert all(c['maximumMixCancellationDb'] < .1 for c in cases), cases
    return dict(cases=cases, workspace=str(dsp.directory))


def theoretical_allpass(frequencies, cutoff, rate):
    omega = 2 * np.pi * cutoff / rate
    alpha = np.sin(omega) / np.sqrt(2)
    a1 = -2 * np.cos(omega) / (1 + alpha)
    a2 = (1 - alpha) / (1 + alpha)
    z = np.exp(-2j * np.pi * frequencies / rate)
    return (a2 + a1 * z + z ** 2) / (1 + a1 * z + a2 * z ** 2)


def multiband():
    dsp = DSP()
    responses = []
    for rate in [44100, 48000, 96000]:
        for bands in [3, 4]:
            source = np.zeros(131072)
            source[0] = .1
            rendered, metrics = dsp.run('afm_multiband', source, dict(bands=bands), rate)
            response = np.fft.rfft(rendered[:, 0]) / .1
            frequency = np.fft.rfftfreq(len(source), 1 / rate)
            selected = (frequency >= 20) & (frequency < rate * .49)
            theoretical = np.ones(len(frequency), dtype=np.complex128)
            for cutoff in [120, 2500, 8000][:bands - 1]:
                theoretical *= theoretical_allpass(frequency, cutoff, rate)
            magnitude_error = float(np.max(np.abs(db(np.abs(response[selected])))))
            phase_error = float(np.max(np.abs(np.angle(response[selected] / theoretical[selected]))))
            assert magnitude_error <= .1 and phase_error < .001, (rate, bands, magnitude_error, phase_error)
            assert metrics['latencySamples'] == 0
            responses.append(dict(sampleRate=rate, bands=bands, magnitudeErrorDb=magnitude_error, phaseErrorRadians=phase_error))
    t = np.arange(96000) / 48000
    source = sum(.1 * np.sin(2 * np.pi * f * t) for f in [60, 700, 7000])
    baseline, _ = dsp.run('afm_multiband', source)
    changed, metrics = dsp.run('afm_multiband', source, {'b2.downRatio': 8, 'b2.downThreshold': -40})
    component_sum = np.zeros_like(changed)
    for band in [1, 2, 3]:
        component, _ = dsp.run('afm_multiband', source, {f'b{band}.solo': 1, 'b2.downRatio': 8, 'b2.downThreshold': -40})
        component_sum += component
        if band != 2:
            unchanged, _ = dsp.run('afm_multiband', source, {f'b{band}.solo': 1})
            assert np.array_equal(component, unchanged), ('An unrelated band changed', band)
    assert np.max(np.abs(changed - component_sum)) < 1e-6
    assert metrics['gainReductionDb'][1] > 5 and metrics['gainReductionDb'][0] == metrics['gainReductionDb'][2] == 0
    restored, _ = dsp.run('afm_multiband', source, {'b2.downRatio': 8, 'b2.downThreshold': -40, 'b2.bypass': 1})
    assert np.array_equal(restored, baseline), 'Per-band bypass must preserve the crossover phase'
    quiet = .001 * np.sin(2 * np.pi * 700 * t)
    original, _ = dsp.run('afm_multiband', quiet)
    boosted, upward = dsp.run('afm_multiband', quiet, {'b2.upRatio': 4, 'b2.upThreshold': -40})
    boost = float(db(rms(boosted[-48000:]) / rms(original[-48000:])))
    assert boost > 5 and upward['upwardGainDb'][1] > 5
    return dict(unity=responses, isolatedBandCompression=True, upwardBoostDb=boost, solo=True, bypass=True, workspace=str(dsp.directory))


def cpu():
    dsp = DSP()
    rate = 48000
    t = np.arange(rate * 5) / rate
    source = .25 * np.sin(2 * np.pi * 997 * t) + pink(len(t)) * .1
    metrics = {}
    variants = [('afm_limiter', {}), ('afm_limiter', dict(truePeak=1, gain=20)), ('afm_gate', {}),
                ('afm_saturator', {}), ('afm_saturator', dict(oversampling=2, drive=24)),
                ('afm_multiband', {}), ('afm_multiband', dict(bands=4, **{'b2.downRatio': 8}))]
    for kind, parameters in variants:
        _, result = dsp.run(kind, source, parameters)
        metrics[kind + ':' + json.dumps(parameters, sort_keys=True)] = result
    return dict(sampleRate=rate, blockSize=128, unit='microseconds per stereo block', configurations=metrics,
                workspace=str(dsp.directory))


def wrapper_cpu(exe):
    directory = ROOT / '.runtime' / ('builtin-wrapper-' + uuid.uuid4().hex[:8])
    result = subprocess.run([str(exe), '--headless', '--builtin-wrapper-benchmark', '--workspace', str(directory),
                             '--settings-dir', str(directory / 'settings')], cwd=ROOT, timeout=120,
                            capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
    assert result.returncode == 0, result.stderr
    report = json.loads((directory / '.runtime/builtin-wrapper.json').read_text(encoding='utf8'))
    assert len(report['results']) == 8 and all(c['maximumAudioDelta'] == 0 for c in report['results']), report
    return report


def latency_switches(exe):
    from test_pdc import capture_blocks, metrics
    cases = []
    for kind, changes, parameter, wet_mix in [
        ('afm_limiter', [.5, 5, .5, 3, .5], 'lookahead', 0),
        ('afm_gate', [0, 5, 0, 3, 0], 'lookahead', 0),
        ('afm_saturator', [0, 2, 1, 0, 2, 1], 'oversampling', 0),
        ('afm_saturator', [0, 2, 1, 0, 2, 1], 'oversampling', .5),
    ]:
        with native_host(exe, inputs=True, audio_config={}) as h:
            t = np.arange(48000 * 12) / 48000
            signal = .08 * np.sin(2 * np.pi * 997 * t) + .02 * np.sin(2 * np.pi * 173 * t)
            h.edit('track.gain', dict(trackId='master', db=0))
            for channel in [0, 1]:
                track = h.edit('track.add', dict(name=f'Switch {channel}', kind='audio'))['trackId']
                h.edit('track.gain', dict(trackId=track, db=0))
                source = np.zeros((len(t), 2))
                source[:, channel] = signal
                path = h.workspace / f'tone-{channel}.wav'
                with wave.open(str(path), 'wb') as writer:
                    writer.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
                    writer.writeframes((source * 32767).astype('<i2').tobytes())
                h.edit('audio.import', dict(trackId=track, path=str(path), startBeat=0))
            instance = h.edit('plugin.builtin', dict(trackId=track, type=kind))['instanceId']
            for name, value in ({'range': 0} if kind == 'afm_gate' else
                                {'curve': 1, 'drive': 0, 'autoGain': 0, 'mix': wet_mix} if kind == 'afm_saturator' else {}).items():
                set_parameter(h, instance, name, value)
            set_parameter(h, instance, parameter, changes[0])
            h.edit('transport.play')
            time.sleep(.5)
            first = metrics(h)['frames']
            before_overruns = metrics(h)['callbackOverruns']
            transitions = []
            for value in changes[1:]:
                before = metrics(h)['frames']
                set_parameter(h, instance, parameter, value)
                time.sleep(.45)
                observed = h.read('plugin.telemetry', dict(instanceId=instance))['latencySamples']
                last = max(before + round(48000 * .45), metrics(h)['frames'])
                wait_until(lambda: metrics(h).get('capturedFrames', 0) >= last,
                           'Latency-switch output capture stalled')
                blocks = [block for block in capture_blocks(h, before) if block[0] < last]
                stable = [b for b in blocks if b[0] >= before + 48000 * .2 and b[3]]
                observation = dict(type=kind, value=value, reportedLatency=observed, firstFrame=before,
                                   lastFrame=last, stableBlocks=len(stable),
                                   capturedFrames=metrics(h).get('capturedFrames'),
                                   latencySamples=sorted({block[2] for block in stable}))
                assert stable and all(b[2] == observed for b in stable), observation
                # Dry paths must realign after the documented 200 ms transition
                # observation window; transient offsets are retained below.
                delta = max(abs(a - b) for block in stable for a, b in zip(block[4::2], block[5::2]))
                assert delta < (.001 if wet_mix else 1e-6), (kind, value, delta)
                transitions.append(dict(value=value, firstFrame=before, lastFrame=last,
                                        stableBlocks=len(stable), reportedLatency=observed,
                                        stableMaximumChannelDelta=delta,
                                        transientMaximumChannelDelta=max(abs(a - b) for block in blocks
                                            for a, b in zip(block[4::2], block[5::2]))))
            last = metrics(h)['frames']
            h.edit('transport.stop')
            time.sleep(.2)
            blocks = [b for b in capture_blocks(h, first) if b[0] < last and b[3]]
            audio = np.asarray([b[4:] for b in blocks], dtype=np.float64).reshape(-1, 2)
            assert len(audio) and np.all(np.isfinite(audio))
            peak = float(np.max(np.abs(audio)))
            step = float(np.max(np.abs(np.diff(audio, axis=0))))
            overruns = metrics(h)['callbackOverruns'] - before_overruns
            cases.append(dict(type=kind, wetMix=wet_mix, transitions=transitions, maximumSamplePeak=peak, maximumSampleStep=step,
                              callbackOverruns=overruns, workspace=str(h.workspace)))
    assert all(c['maximumSamplePeak'] < .101 and c['maximumSampleStep'] < .02 and c['callbackOverruns'] == 0
               for c in cases), cases
    return dict(cases=cases, stableWindowMs=200)


def set_parameter(host, instance, name, value):
    parameters = host.read('plugin.parameters', dict(instanceId=instance))
    parameter = next(p for p in parameters if p['id'] == name)
    normalized = (value - parameter['minimum']) / (parameter['maximum'] - parameter['minimum'])
    return host.edit('plugin.parameter_set', dict(instanceId=instance, parameterId=name, normalized=normalized))


def host(exe):
    results = []
    with native_host(exe, inputs=True) as h:
        track = h.edit('track.add', dict(name='Builtin effects', kind='audio'))['trackId']
        h.edit('track.gain', dict(trackId=track, db=0))
        signal = (.08 * np.sin(2 * np.pi * 997 * np.arange(96000) / 48000)).astype(np.float32)
        source = h.workspace / 'generated.wav'
        with wave.open(str(source), 'wb') as writer:
            writer.setparams((2, 2, 48000, 0, 'NONE', 'not compressed'))
            writer.writeframes((np.column_stack([signal, signal]) * 32767).astype('<i2').tobytes())
        h.edit('audio.import', dict(trackId=track, path=str(source), startBeat=0))
        assert h.read('preset.list') == dict(presets=[], unreadable=0)
        factory = h.read('preset.list', dict(includeFactory=True))['presets']
        factory = [preset for preset in factory if preset['devices'][0]['key'] in ['builtin:'+kind for kind in TYPES]]
        assert len(factory) == 13 and any(p['name'] == 'OTT 风格' for p in factory), factory
        for kind in TYPES:
            instance = h.edit('plugin.builtin', dict(trackId=track, type=kind))['instanceId']
            item = next(p for p in h.track(track)['plugins'] if p['id'] == instance)
            assert item['builtinType'] == kind and item['presetKey'] == 'builtin:' + kind
            parameters = h.read('plugin.parameters', dict(instanceId=instance))
            assert all('minimum' in p and 'defaultValue' in p for p in parameters)
            parameter = parameters[0]
            before = parameter['normalized']
            after = .75 if abs(before - .75) > .1 else .25
            h.edit('plugin.parameter_set', dict(instanceId=instance, parameterId=parameter['id'], normalized=after))
            h.edit('edit.undo')
            assert abs(h.read('plugin.parameters', dict(instanceId=instance))[0]['normalized'] - before) < 1e-6
            h.edit('edit.redo')
            assert abs(h.read('plugin.parameters', dict(instanceId=instance))[0]['normalized'] - after) < 1e-6
            presets = [p for p in factory if p['devices'][0]['key'] == 'builtin:' + kind]
            assert 3 <= len(presets) <= 6
            for preset in presets:
                h.edit('preset.apply', dict(presetId=preset['id'], instanceId=instance))
            h.edit('preset.save', dict(kind='device', instanceId=instance, name='测试保存'))
            expected_parameters = h.read('plugin.parameters', dict(instanceId=instance))
            audio = offline(h)
            h.edit('project.save')
            manifest = h.read()['projectPath']
            h.edit('project.open', dict(path=manifest))
            assert h.read('plugin.parameters', dict(instanceId=instance)) == expected_parameters
            assert np.array_equal(np.asarray(offline(h)), np.asarray(audio)), kind
            statistics = h.read('plugin.telemetry', dict(instanceId=instance))
            assert statistics['latencySamples'] >= 0 and len(statistics['gainReductionDb']) == 4
            assert h.edit('plugin.editor', dict(instanceId=instance))['editor'] == 'embedded'
            response = h.client.request('plugin.isolation.set', dict(instanceId=instance, mode='per_instance'),
                                        expected_revision=h.read()['revision'])
            assert not response['ok']
            results.append(dict(type=kind, parameters=len(parameters), factoryPresets=len(presets), savedAudioExact=True,
                                undoRedo=True, latencySamples=statistics['latencySamples']))
            h.edit('plugin.remove', dict(instanceId=instance))
        # Normal external-sidechain route, driven by a separate imported clip.
        key_track = h.edit('track.add', dict(name='Detector', kind='audio'))['trackId']
        h.edit('track.pan', dict(trackId=key_track, pan=1))
        h.edit('audio.import', dict(trackId=key_track, path=str(source), startBeat=0))
        gate_id = h.edit('plugin.builtin', dict(trackId=track, type='afm_gate'))['instanceId']
        h.edit('routing.sidechain_set', dict(instanceId=gate_id, sourceTrackId=key_track))
        assert next(p for p in h.track(track)['plugins'] if p['id'] == gate_id)['sidechainSourceId'] == key_track
        set_parameter(h, gate_id, 'threshold', -30)
        set_parameter(h, gate_id, 'attack', 0)
        set_parameter(h, gate_id, 'release', 0)
        set_parameter(h, gate_id, 'hold', 0)
        # Tracktion sends post-fader sidechain audio before TrackMutingNode.
        # Use the source fader to create a genuinely silent detector input.
        h.edit('track.gain', dict(trackId=key_track, db=-100))
        assert rms(offline(h)[0]) < 1e-4, 'A silent detector must close the gate'
        h.edit('track.gain', dict(trackId=key_track, db=0))
        assert rms(offline(h)[0]) > .01, 'The routed detector must open the gate'
    return dict(plugins=results, sidechainRouting=True)


def automation(exe, types=TYPES):
    cases = []
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', dict(name='Builtin automation', kind='audio'))['trackId']
        for kind in types:
            instance = h.edit('plugin.builtin', dict(trackId=track, type=kind))['instanceId']
            parameter = CONTROL_PARAMETERS[kind]
            lane_id = instance + ':' + parameter
            points = [dict(beat=0, value=.5), dict(beat=20, value=.5)]
            for mode in ['off', 'read', 'touch', 'latch', 'write']:
                h.edit('automation.set', dict(trackId=track, param=lane_id, points=points))
                h.edit('track.automation_mode', dict(trackIds=[track], mode=mode))
                before = h.track(track)['automation']
                h.edit('transport.play')
                time.sleep(.15)
                revision = h.read()['revision']
                gesture = uuid.uuid4().hex
                target = dict(method='plugin.parameter_set', params=dict(instanceId=instance, parameterId=parameter))
                live(h, gesture, 'begin', target, revision=revision)
                for value in [.6, .7, .8]:
                    live(h, gesture, 'update', value=value, revision=revision)
                    time.sleep(.035)
                live(h, gesture, 'end', value=.8, revision=revision)
                time.sleep(.18)
                h.edit('transport.stop')
                after = h.track(track)['automation']
                if mode in ['off', 'read']:
                    assert after == before, (kind, mode)
                else:
                    assert after != before, (kind, mode)
                    lane = next(l for l in after if l['param'] == lane_id)
                    assert any(abs(p['value'] - .8) < .01 for p in lane['points']), lane
                    h.edit('edit.undo')
                    assert h.track(track)['automation'] == before, (kind, mode, 'pass undo')
                    h.edit('edit.redo')
                    assert h.track(track)['automation'] == after
                h.edit('transport.seek', dict(beat=0))
                cases.append(dict(type=kind, mode=mode))
            h.edit('plugin.remove', dict(instanceId=instance))
    return dict(cases=cases, modes=5, entirePassUndo=True)


def midi(exe, types=TYPES):
    from test_midi_learn import mapping, cc, settled
    with native_host(exe, inputs=True, test_midi=True) as h:
        cases = []
        for index, kind in enumerate(types):
            track = h.edit('track.add', dict(name='Builtin MIDI Learn ' + kind, kind='audio'))['trackId']
            instance = h.edit('plugin.builtin', dict(trackId=track, type=kind))['instanceId']
            parameter = CONTROL_PARAMETERS[kind]
            initial = next(p for p in h.read('plugin.parameters', dict(instanceId=instance)) if p['id'] == parameter)
            target = dict(method='plugin.parameter_set', params=dict(instanceId=instance, parameterId=parameter))
            mapping(h, target, number=20 + index, takeover='jump')
            h.edit('project.save')
            h.edit('project.open', dict(path=h.read()['projectPath']))
            cc(h, 20 + index, 96)
            settled(h)
            value = next(p for p in h.read('plugin.parameters', dict(instanceId=instance)) if p['id'] == parameter)
            assert abs(value['normalized'] - 96 / 127) < .001, (kind, value)
            h.edit('edit.undo')
            restored = next(p for p in h.read('plugin.parameters', dict(instanceId=instance)) if p['id'] == parameter)
            assert restored['normalized'] == initial['normalized'], (kind, initial, value, restored)
            cases.append(dict(type=kind, normalized=value['normalized'], initialNormalized=initial['normalized'],
                              restoredNormalized=restored['normalized'], undo=True, mappingReopened=True))
    return dict(cases=cases)


def mcp(exe):
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client
    with native_host(exe) as h:
        async def exercise():
            environment = dict(os.environ, PYTHONPATH=str(ROOT / '.tools/python'),
                               AI_FOR_MUSIC_ENDPOINT=str(h.workspace / '.runtime/session.json'))
            server = StdioServerParameters(command=sys.executable, args=[str(ROOT / 'ai/mcp_server.py')], env=environment)
            checked = []
            async with stdio_client(server) as (read, write):
                async with ClientSession(read, write) as client:
                    await client.initialize()

                    async def call(name, payload):
                        result = await client.call_tool(name, payload)
                        assert not result.isError, (name, result)
                        return json.loads(result.content[0].text)

                    for kind in TYPES:
                        added = await call('add_plugin', dict(track_id='master', builtin_type=kind))
                        instance = added['instance_id']
                        parameters = await call('get_plugin_parameters', dict(instance_id=instance))
                        first = parameters['parameters'][0]
                        assert 'minimum' in first and 'maximum' in first
                        await call('set_plugin_parameters', dict(instance_id=instance,
                                   values=[dict(parameter_id=first['parameter_id'], normalized=.5)]))
                        telemetry = await call('get_builtin_plugin_telemetry', dict(instance_id=instance))
                        assert len(telemetry['gainReductionDb']) == 4
                        checked.append(kind)
                    presets = await call('list_sound_presets', dict(include_factory=True))
                    dynamics = [preset for preset in presets['presets']
                                if any(device['key'] in ['builtin:'+kind for kind in TYPES] for device in preset['devices'])]
                    assert len(dynamics) == 13
            return checked
        return dict(officialSdk=True, types=asyncio.run(exercise()))


def publish(report):
    temporary = REPORT.with_suffix('.tmp')
    temporary.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    temporary.replace(REPORT)


def regressions(report, stage='A', publish_report=publish):
    from run_midi_regressions import validate_pdc
    commands = [
        ('isolation', [sys.executable, 'tests/run_isolation_regressions.py']),
        ('sync', [sys.executable, 'tests/test_sync_native.py']),
        ('commands', [sys.executable, 'tests/test_commands_v2.py']),
        ('webhost', [sys.executable, 'tests/test_webhost.py']),
        ('fader', [sys.executable, 'tests/test_fader_live.py']),
        ('automation', [sys.executable, 'tests/test_automation_modes.py']),
        ('folders', [sys.executable, 'tests/test_folders.py']),
        ('vca', [sys.executable, 'tests/test_vca.py']),
        ('midi_learn', [sys.executable, 'tests/test_midi_learn.py']),
        ('mcu', [sys.executable, 'tests/test_mcu.py']),
        ('midi_tools', [sys.executable, 'tests/test_midi_tools.py']),
        ('basic', [sys.executable, 'tests/test_isolation_phase1.py', '--only', 'basic']),
        ('vst2', [sys.executable, 'tests/test_vst2.py', '--only', 'ott,serum,preference,fixture']),
        ('pdc', [sys.executable, 'tests/test_pdc.py']),
        ('presets', [sys.executable, 'tests/test_presets.py']),
        ('sync_store', ['node', 'tests/test_sync_store.mjs']),
        ('sync_ui', [sys.executable, 'tests/test_sync_ui.py', '--synthetic']),
        ('mcp', [sys.executable, '-m', 'unittest', 'discover', '-s', 'ai', '-p', 'test_*.py']),
    ]
    commands.extend(('ui_' + p.stem, ['node', str(p.relative_to(ROOT))]) for p in sorted((ROOT / 'ui/tests').glob('*.mjs')))
    cases = report.setdefault('regressions', {})
    for name, command in commands:
        print('START regression', name, flush=True)
        started = time.monotonic()
        result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        prefix = 'builtin-A-resumed' if stage == 'A' else 'builtin-'+stage
        log = ROOT / '.runtime' / (prefix+'-regression-' + name + '.log')
        log.write_bytes(result.stdout)
        case = dict(command=command, exitCode=result.returncode, passed=result.returncode == 0,
                    seconds=round(time.monotonic() - started, 3), log=str(log))
        if name == 'pdc':
            pdc = json.loads((ROOT / '.runtime/pdc-verification.json').read_text(encoding='utf8'))
            accepted, failures = validate_pdc(pdc, report['executableSha256'], result.returncode)
            artifact = ROOT / '.runtime' / (prefix+'-pdc.json')
            artifact.write_text(json.dumps(pdc, ensure_ascii=False, indent=2), encoding='utf8')
            case.update(passed=accepted, failedCases=failures, report=str(artifact), completedCases=len(pdc['cases']))
        cases[name] = case
        assert hashlib.sha256((ROOT / 'app/AIForMusic.exe').read_bytes()).hexdigest() == report['executableSha256']
        publish_report(report)
        print('DONE regression', name, case['passed'], flush=True)
    report['regressionsPassed'] = len(cases) == len(commands) and all(c['passed'] for c in cases.values())


from realtime_lock import realtime_suite


@realtime_suite('cpu', 'wrapper_cpu', 'latency_switches')
def main():
    global REPORT
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    parser.add_argument('--only', default='limiter,limiter_music,gate,saturation,wet_alignment,multiband,cpu,wrapper_cpu,latency_switches,host,automation,midi,mcp')
    parser.add_argument('--regressions', action='store_true')
    parser.add_argument('--report', type=Path, default=REPORT)
    args = parser.parse_args()
    REPORT = args.report
    report = dict(baseCommit='82adf0bf7cb1c1c7522fc1368a9e2c52a379c928', stage='A', passed=False,
                  executableSha256=hashlib.sha256(args.exe.read_bytes()).hexdigest(),
                  dspFixtureSha256=hashlib.sha256(FIXTURE.read_bytes()).hexdigest(), acceptance={},
                  stages={'A': 'in_progress', 'B': 'pending', 'C': 'pending'})
    for name in args.only.split(','):
        print('START', name, flush=True)
        start = time.monotonic()
        try:
            result = globals()[name](args.exe) if name in ['host', 'automation', 'midi', 'mcp', 'wrapper_cpu', 'latency_switches'] else globals()[name]()
            case = dict(passed=True, metrics=result)
        except Exception:
            case = dict(passed=False, error=traceback.format_exc())
        case['seconds'] = round(time.monotonic() - start, 3)
        report['acceptance'][name] = case
        publish(report)
        print('DONE', name, json.dumps(case, ensure_ascii=False), flush=True)
    required = {'limiter', 'limiter_music', 'gate', 'saturation', 'wet_alignment', 'multiband', 'cpu', 'wrapper_cpu',
                'latency_switches', 'host', 'automation', 'midi', 'mcp'}
    report['acceptancePassed'] = set(report['acceptance']) == required and all(c['passed'] for c in report['acceptance'].values())
    if args.regressions and report['acceptancePassed']:
        regressions(report)
    report['passed'] = report['acceptancePassed'] and report.get('regressionsPassed', False)
    report['stages']['A'] = 'passed' if report['passed'] else 'failed' if args.regressions or not report['acceptancePassed'] else 'regressions_pending'
    report['unverified'] = ['Stages B and C', 'Physical audio/MIDI devices and manual visual/listening review']
    if not args.regressions:
        report['unverified'].append('Complete P1 regressions')
    publish(report)
    selected = set(args.only.split(','))
    selected_passed = bool(selected) and selected <= required and all(c['passed'] for c in report['acceptance'].values())
    return 0 if (report['passed'] if args.regressions else selected_passed) else 1


if __name__ == '__main__':
    raise SystemExit(main())
