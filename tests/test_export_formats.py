"""Native export formats, quantisation and file-level loudness verification."""
from __future__ import annotations

import argparse
from math import log10, pi, sin
from pathlib import Path
import struct
import wave

from test_builtin_dynamics import np, true_peak
from test_stems import float_wav
from test_v3 import ROOT, native_host
from integration import wait_for_job

RATE = 48000


def source(path, seconds, generator):
    with wave.open(str(path), 'wb') as f:
        f.setparams((2, 3, RATE, 0, 'NONE', 'not compressed'))
        data = bytearray()
        for i in range(seconds * RATE):
            sample = int((2**23 - 1) * generator(i))
            data += sample.to_bytes(3, 'little', signed=True) * 2
        f.writeframes(data)


def render(host, **options):
    job = host.edit('render.start', dict(seconds=2, **options))['jobId']
    result = wait_for_job(host.client, job)
    assert result['ok'], result
    return result


def check_cbr(path, rate):
    data = path.read_bytes()
    bitrates = (0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320)
    offset = count = 0
    while offset < len(data):
        header = int.from_bytes(data[offset:offset + 4], 'big')
        assert header >> 21 == 0x7ff
        actual = bitrates[(header >> 12) & 15]
        if count:  # The Info metadata frame has its own valid bitrate.
            assert actual == rate, (actual, rate)
        offset += 144000 * actual // RATE + ((header >> 9) & 1)
        count += 1
    assert offset == len(data) and count > 40


def reference_lufs(audio):
    # Fixed 48 kHz K-weighting coefficients from BS.1770 Annex 1.
    shelf = (1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241, .73248077421585)
    highpass = (1, -2, 1, -1.99004745483398, .99007225036621)

    def filtered(samples, coeffs):
        b0, b1, b2, a1, a2 = coeffs
        z1 = z2 = 0.0
        for sample in samples:
            output = b0 * sample + z1
            z1, z2 = b1 * sample - a1 * output + z2, b2 * sample - a2 * output
            yield output

    weighted = np.zeros(len(audio))
    for channel in audio.T:
        channel = np.fromiter(filtered(filtered(channel.tolist(), shelf), highpass), float, len(channel))
        weighted += channel ** 2
    step = RATE // 10
    energies = [float(np.mean(weighted[i:i + 4 * step])) for i in range(0, len(weighted) - 4 * step + 1, step)]
    absolute = [energy for energy in energies if energy > 10 ** ((-70 + .691) / 10)]
    relative = sum(absolute) / len(absolute) / 10
    return -.691 + 10 * log10(np.mean([energy for energy in absolute if energy > relative]))


def run(exe):
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='Test signal', kind='audio'))['trackId']
        tone = host.workspace / 'signal.wav'
        source(tone, 2, lambda i: .045 * sin(2 * pi * 1000 * i / RATE) + (.8 if i == RATE else 0))
        host.edit('audio.import', dict(trackId=track, path=str(tone), startBeat=0))
        host.edit('track.gain', dict(trackId=track, db=0))
        cases = [
            ('wav', {'bitDepth': 16}, 16, False), ('wav', {'bitDepth': 24}, 24, False),
            ('wav', {'bitDepth': 32}, 32, True), ('flac', {}, 24, False),
            ('aiff', {'bitDepth': 16}, 16, False), ('aiff', {'bitDepth': 24}, 24, False),
            ('aiff', {'bitDepth': 32}, 32, True),
            ('ogg', {'quality': 0}, 16, True), ('ogg', {'quality': 10}, 16, True),
            ('mp3', {'bitrateKbps': 128}, 32, True), ('mp3', {'bitrateKbps': 320}, 32, True),
        ]
        for name, options, bits, floating in cases:
            result = render(host, format=name, sampleRate=RATE, **options)
            path = Path(result['path'])
            assert path.is_file() and path.suffix == '.' + name, result
            assert result['channels'] == 2 and result['sampleRate'] == RATE and result['bitDepth'] == bits, result
            assert result['floatingPoint'] is floating, result
            assert 2 * RATE <= result['frames'] <= 2 * RATE + (2304 if name == 'mp3' else 0), result
            if name == 'mp3':
                check_cbr(path, options['bitrateKbps'])
            print('PASS readback', name, options)
        _, reference = float_wav(render(host, bitDepth=32)['path'])
        raw = render(host, bitDepth=16, dither='none')
        with wave.open(raw['path'], 'rb') as f:
            pcm = [v for (v,) in struct.iter_unpack('<h', f.readframes(f.getnframes()))]
        assert pcm == [max(-32768, min(32767, int(v * 32768))) for v in reference]
        print('PASS every undithered sample equals truncation')

        # One second of digital silence after the tone isolates the dither.
        for mode, low, high in [('tpdf', -99, -95), ('shaped', -98, -92)]:
            job = host.edit('render.start', dict(startBeat=6, endBeat=8, bitDepth=16, dither=mode))['jobId']
            result = wait_for_job(host.client, job)
            noise = 20 * log10(result['rms'])
            assert low <= noise <= high, (mode, noise)
            print('PASS dither noise floor', mode, round(noise, 2), 'dBFS')

        for target in (-14, -16, -23):
            result = render(host, bitDepth=32, loudness=dict(targetLufs=target, truePeakDb=-1, mode='normalize'))
            report = result['loudness']
            assert abs(report['after']['integratedLufs'] - target) <= .1 and report['after']['truePeakDb'] <= -1, report
            _, samples = float_wav(result['path'])
            decoded = np.asarray(samples).reshape(-1, 2)
            lufs = reference_lufs(decoded)
            peak = 20 * log10(true_peak(decoded))
            assert abs(lufs - target) <= .1 and peak <= -1, (target, lufs, peak, report)
            assert abs(lufs - report['after']['integratedLufs']) <= .1, (lufs, report)
            print('PASS decoded loudness and true peak', target, round(lufs, 4), round(peak, 4))

        tail_job = host.edit('render.start', dict(seconds=1.0004, bitDepth=32))['jobId']
        tail = wait_for_job(host.client, tail_job)
        assert tail['peak'] > .25 and tail['loudness']['after']['truePeakDb'] >= 20 * log10(tail['peak']) - .001, tail
        print('PASS true peak includes the final partial meter block')

        for name, codec in [('ogg', {'quality': 0}), ('mp3', {'bitrateKbps': 128})]:
            lossy = render(host, format=name, loudness=dict(targetLufs=-14, truePeakDb=-1, mode='normalize'), **codec)
            after = lossy['loudness']['after']
            assert abs(after['integratedLufs'] + 14) <= .1 and after['truePeakDb'] <= -1, after
            print('PASS true-peak ceiling after decoding', name, after)

        options = dict(format='ogg', quality=7, loudness=dict(targetLufs=-14, truePeakDb=-1, mode='normalize'))
        stem = host.edit('render.stems', dict(startBeat=0, endBeat=4, trackIds=[track], **options))['jobId']
        manifest = wait_for_job(host.client, stem)
        assert manifest['ok'] and manifest['audioFormat'] == 'ogg' and manifest['frames'] == 2 * RATE, manifest
        assert manifest['files'][0]['loudness']['appliedGainDb'] == 0, manifest
        print('PASS stem Vorbis export reports loudness without gain')
        cue_id = host.edit('cue.add', dict(name='Export test'))['id']
        cue = host.edit('render.cue', dict(cueId=cue_id, seconds=2, format='aiff', bitDepth=32))['jobId']
        result = wait_for_job(host.client, cue)
        assert result['ok'] and result['audioFormat'] == 'aiff' and result['floatingPoint'], result
        print('PASS cue AIFF-C float')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    run(parser.parse_args().exe)
