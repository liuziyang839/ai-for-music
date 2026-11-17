"""Audio processing acceptance against actual host exports; no physical devices."""
from __future__ import annotations
import argparse
import json
import math
from pathlib import Path
import wave
import numpy as np
from test_v3 import ROOT, native_host, stable


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    parser.add_argument('--realtime-only', action='store_true')
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/audio-process.json')
    args = parser.parse_args()
    rate = 48000
    report = {'checks': [], 'metrics': {}, 'unverified': ['realtime/offline comparison', '8-track callback overruns', 'full quick regression (portable host running)']}
    def check(ok, label):
        assert ok, label
        report['checks'].append(label)
        print('PASS', label, flush=True)
    try:
        if not args.realtime_only:
            with native_host(args.exe) as h:
                h.edit('track.gain', {'trackId': 'master', 'db': 0})
                rate = 48000
                t = np.arange(rate * 4) / rate
                data = np.column_stack((.15 * np.sin(2 * np.pi * 220 * t), .1 * np.sin(2 * np.pi * 330 * t)))
                data[14400, 0] += .6
                source = h.workspace / 'asymmetric-stereo.wav'
                def write(path, samples):
                    with wave.open(str(path), 'wb') as out:
                        out.setparams((samples.shape[1], 2, rate, 0, 'NONE', 'not compressed'))
                        out.writeframes((samples * 32767).astype('<i2').tobytes())
                write(source, data)
                track = h.edit('track.add', {'name': 'Processing', 'kind': 'audio'})['trackId']
                h.edit('track.gain', {'trackId': track, 'db': 0})
                cid = h.edit('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 0})['clipId']
                def clip():
                    return next(c for c in h.track(track)['clips'] if c['id'] == cid)
                def setp(**fields):
                    return h.edit('clip.audio_set', {'clipId': cid, **fields})
                def render():
                    _, (sr, channels) = h.render(8)
                    check(sr == rate, 'render sample rate')
                    return np.asarray(channels)[:, :rate * 4]
                setp(gainDb=0, fadeInMs=0, fadeOutMs=0)
                defaults = dict(transpose=0, reversed=False, polarityInverted=False, channels='stereo', pan=0, sourceChannels=2)
                check(all(clip()[k] == v for k, v in defaults.items()), 'all default fields emitted')
                baseline = render()
                for key, value, error in [('transpose', 25, 'transpose must'), ('transpose', True, 'transpose must'),
                        ('pan', 2, 'pan must'), ('channels', 'bad', 'channels must'), ('reversed', 1, 'boolean')]:
                    before = h.read()
                    reply = h.client.request('clip.audio_set', {'clipId': cid, key: value, 'gainDb': -6}, expected_revision=before['revision'])
                    check(not reply['ok'] and (error in reply['error'] or key == 'reversed'), f'reject {key}={value}')
                    after = h.read()
                    check(before['revision'] == after['revision'] and stable(before['tracks']) == stable(after['tracks']), 'atomic state/revision')
                for fields in [dict(transpose=.5), dict(reversed=True), dict(polarityInverted=True), dict(channels='mono'), dict(pan=.4)]:
                    before = clip(); setp(**fields); h.edit('edit.undo')
                    check(clip() == before, f'undo {fields}')
                    restored = render()
                    check(np.max(np.abs(restored-baseline)) <= 1e-4, f'undo audio {fields} <= -80dBFS')
                for mode in ['left', 'right', 'mono', 'swap']:
                    setp(channels=mode)
                    output = render()
                    a, b = baseline
                    expected = np.array([a, a] if mode == 'left' else [b, b] if mode == 'right' else [(a+b)/2]*2 if mode == 'mono' else [b, a])
                    corr = [float(np.corrcoef(output[c, 100:-100], expected[c, 100:-100])[0, 1]) for c in range(2)]
                    report['metrics'][mode + '_correlations'] = corr
                    check(min(corr) >= .999, mode + ' channels >= .999')
                setp(channels='stereo', polarityInverted=True)
                inverted = render()
                residual = float(np.max(np.abs(inverted + baseline)))
                report['metrics']['polarity_residual_dbfs'] = 20 * math.log10(max(residual, 1e-15))
                check(residual <= 1e-4, 'polarity residual <= -80 dBFS')
                setp(polarityInverted=False)
                original_peaks = h.read('audio.peaks', {'clipId': cid, 'points': 512})['peaks']
                setp(channels='left')
                left_peaks = np.asarray(h.read('audio.peaks', {'clipId': cid, 'points': 512})['peaks']).reshape(-1, 2)
                raw_left = (data[:,0]*32767).astype('<i2').astype(float)/32768
                expected_peaks = np.array([(np.min(chunk), np.max(chunk)) for chunk in raw_left.reshape(512, -1)])
                check(np.allclose(left_peaks, expected_peaks, atol=1e-5), 'left waveform matches source left samples')
                setp(channels='stereo', polarityInverted=True)
                phase_peaks = np.asarray(h.read('audio.peaks', {'clipId': cid, 'points': 512})['peaks']).reshape(-1,2)
                check(np.allclose(phase_peaks, -np.asarray(original_peaks).reshape(-1,2)[:,::-1]), 'polarity waveform swaps signed extrema')
                setp(polarityInverted=False, reversed=True)
                reversed_peaks = h.read('audio.peaks', {'clipId': cid, 'points': 512})['peaks']
                check(np.allclose(np.asarray(original_peaks).reshape(-1,2)[::-1], np.asarray(reversed_peaks).reshape(-1,2), atol=1e-6), 'reverse peaks mirror before/after proxy')
                rev = render()
                impulse = int(np.argmax(np.abs(rev[0])))
                expected_impulse = len(data) - 1 - 14400
                report['metrics']['reverse_error_ms'] = abs(impulse - expected_impulse) / 48
                check(abs(impulse - expected_impulse) <= 48, 'reverse impulse <= 1ms')
                setp(reversed=False)
                for pan in [-1, 1]:
                    setp(pan=pan)
                    output = render()
                    silent = output[1 if pan == -1 else 0]
                    peak = float(np.max(np.abs(silent)))
                    report['metrics'][f'pan_{pan}_silent_dbfs'] = 20*math.log10(max(peak, 1e-15))
                    check(peak <= .001, 'pan opposite <= -60 dBFS')
                setp(pan=0)
                for shift in [12, .5]:
                    setp(transpose=shift)
                    output = render()
                    segment = output[0, rate:3*rate]
                    spec = np.abs(np.fft.rfft(segment * np.hanning(len(segment))))
                    frequency = float(np.argmax(spec) * rate / len(segment))
                    expected = 220 * 2 ** (shift / 12)
                    report['metrics'][f'pitch_{shift}_hz'] = frequency
                    check(abs(frequency/expected-1) <= .01, 'pitch error <= 1%')
                    check(abs(output.shape[1] - baseline.shape[1]) <= 512, 'pitch duration unchanged')
                setp(transpose=0)
                result = h.edit('clip.normalize', {'clipId': cid, 'targetDb': -.1, 'mode': 'peak'})
                output = render()
                peakdb = 20*math.log10(float(np.max(np.abs(output))))
                report['metrics']['normalized_peak_dbfs'] = peakdb
                check(abs(peakdb + .1) <= .1, 'normalize peak within .1dB')
                check(abs(clip()['gainDb'] - result['gainDb']) < 1e-5, 'normalize returns applied gain')
                # Copy and split retain processing state.
                setp(channels='swap', polarityInverted=True, pan=.2, transpose=.5)
                copied = h.edit('clip.duplicate', {'clipId': cid, 'startBeat': 10})['clipId']
                rows = h.track(track)['clips']
                copy = next(c for c in rows if c['id'] == copied)
                check(all(copy[k] == clip()[k] for k in defaults), 'duplicate retains processing')
                ids = h.edit('clip.split', {'clipId': cid, 'beat': 4})['clipIds']
                rows = h.track(track)['clips']
                check(all(next(c for c in rows if c['id'] == ids[0])[k] == next(c for c in rows if c['id'] == ids[1])[k] for k in defaults), 'split retains processing')
                mono = h.workspace / 'mono.wav'; write(mono, data[:, :1])
                mid = h.edit('audio.import', {'trackId': track, 'path': str(mono), 'startBeat': 20})['clipId']
                before = h.read()
                reply = h.client.request('clip.audio_set', {'clipId': mid, 'channels': 'left'}, expected_revision=before['revision'])
                check(not reply['ok'] and reply['error'] == 'This audio file is mono', 'mono rejects channel selection')
                scene = h.edit('scene.save', {'name': 'Processed'})['sceneId']
                sid = h.edit('scene.cell_set', {'sceneId': scene, 'trackId': track, 'clipId': cid})['clipId']
                set_scene = {'clipId': sid, 'pan': -.4, 'channels': 'left', 'polarityInverted': True, 'transpose': 1.25}
                h.edit('clip.audio_set', set_scene)
                cell = next(row for row in h.read('scene.get')['scenes'] if row['id'] == scene)['cells'][0]['clip']
                check(all((math.isclose(cell[k], v, abs_tol=1e-6) if isinstance(v, (float,int)) and not isinstance(v,bool) else cell[k] == v) for k,v in set_scene.items() if k != 'clipId'), 'scene processing snapshot')
                saved = stable(h.read()['tracks'])
                path = h.read()['projectPath']; h.edit('project.save'); h.edit('project.open', {'path': path})
                check(stable(h.read()['tracks']) == saved, 'save/reopen processing unchanged')
                silent = h.workspace / 'silent.wav'; write(silent, np.zeros((48000, 2)))
                silent_id = h.edit('audio.import', {'trackId': track, 'path': str(silent), 'startBeat': 30})['clipId']
                for params, error in [({'clipId': silent_id}, 'Cannot normalize a silent clip'), ({'clipId': cid, 'targetDb': 1}, 'targetDb must be between -24 and 0')]:
                    before = h.read()
                    reply = h.client.request('clip.normalize', params, expected_revision=before['revision'])
                    check(not reply['ok'] and reply['error'] == error, error)
                    check(h.read()['revision'] == before['revision'], 'normalize rejection preserves revision')
                ranged = h.edit('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 40})['clipId']
                h.edit('clip.resize', {'clipId': ranged, 'startBeat': 41, 'lengthBeats': 2})
                window_peak = float(np.max(np.abs((data[24000:72000]*32767).astype('<i2').astype(float)/32768)))
                result = h.edit('clip.normalize', {'clipId': ranged, 'targetDb': -1})
                check(abs(result['peakDb'] - 20*math.log10(window_peak)) < 1e-5, 'normalize scans only visible source interval')
                h.edit('clip.audio_set', {'clipId': ranged, 'reversed': True})
                reversed_result = h.edit('clip.normalize', {'clipId': ranged, 'targetDb': -1})
                check(abs(result['peakDb'] - reversed_result['peakDb']) < 1e-5, 'reverse normalize preserves source interval')
            from test_warp import import_audio, ANCHORS, TEMPO, seconds_at, pulse_error, pitch
            with native_host(args.exe) as h:
                track, cid = import_audio(h, 'Warp plus pitch')
                h.edit('clip.audio_set', {'clipId': cid, 'transpose': 12})
                h.edit('warp.enable', {'clipId': cid})
                h.edit('warp.set', {'clipId': cid, 'anchors': ANCHORS})
                h.edit('tempo.replace', {'points': TEMPO})
                sr, (left, _) = h.render(14)[1]
                errors = [abs(pulse_error(left, sr, t)[1]) for t in seconds_at(h, [2, 5, 6])]
                report['metrics']['warp_attack_errors_ms'] = [e*1000 for e in errors]
                check(max(errors) < .012, 'Warp plus transpose attacks <=12ms')
                estimates = [pitch(left, sr, t) for t in seconds_at(h, [2.6, 4.2, 7])]
                report['metrics']['warp_pitch_hz'] = estimates
                check(all(abs(f/880-1) <= .01 for f in estimates), 'Warp plus transpose pitch <=1%')
        from realtime_lock import RealtimeLock
        from test_v3 import wait_until
        from test_pdc import capture_blocks, metrics
        with RealtimeLock(lane='audio-process'), native_host(args.exe, inputs=True, audio_config={}) as h:
            # Eight tracks, reversal and pitch processing active before playback.
            source = h.workspace / 'realtime.wav'
            frames = np.zeros((rate*4, 2))
            frames[rate//2] = [.4, -.25]
            frames[rate*2] = [-.2, .3]
            with wave.open(str(source), 'wb') as out:
                out.setparams((2, 2, rate, 0, 'NONE', 'not compressed'))
                out.writeframes((frames*32767).astype('<i2').tobytes())
            live_ids = []
            for n in range(8):
                tr = h.edit('track.add', {'name': f'Realtime {n}', 'kind': 'audio'})['trackId']
                ci = h.edit('audio.import', {'trackId': tr, 'path': str(source), 'startBeat': 0})['clipId']
                live_ids.append(ci)
                h.edit('clip.audio_set', {'clipId': ci, 'transpose': .5, 'reversed': True, 'channels': 'swap', 'polarityInverted': True})
            _, (sr, reference) = h.render(8)
            h.edit('transport.seek', {'beat': 0})
            first = metrics(h)['frames'] + 480
            h.edit('transport.play')
            wait_until(lambda: metrics(h).get('frames',0) > first + rate*4.2, 'Playback did not advance', timeout=10)
            h.edit('transport.stop')
            wait_until(lambda: metrics(h).get('capturedFrames',0) > first + rate*4.2, 'Capture did not flush')
            m = metrics(h)
            report['metrics']['callbackOverruns'] = m['callbackOverruns']
            check(m['callbackOverruns'] == 0 and m['captureOverflows'] == 0, '8-track realtime callback overruns = 0')
            live = np.zeros((2, len(reference[0])))
            latency = m['outputLatencySamples']
            for block in capture_blocks(h, first):
                if not block[3]: continue
                start = block[1] - block[2] - latency
                data = np.asarray(block[4:]).reshape(480,2).T
                lo, hi = max(0,start), min(live.shape[1],start+480)
                if hi > lo: live[:,lo:hi] = data[:,lo-start:hi-start]
            ref = np.asarray(reference)
            # Independent stretcher instances permit the existing Warp transient tolerance.
            errors = []
            for at in [1.99998, 3.49998]:
                center = round(at*rate); bounds = slice(center-2400, center+2400)
                a = int(np.argmax(np.abs(ref[0,bounds])))
                b = int(np.argmax(np.abs(live[0,bounds])))
                errors.append(abs(a-b)/rate)
            report['metrics']['realtime_pitch_attack_errors_ms'] = [e*1000 for e in errors]
            check(max(errors) < .03, 'realtime/offline shifted attack agreement <30ms (Warp tolerance)')
            report['unverified'].remove('8-track callback overruns')
            check(np.max(np.abs(live)) > .01, 'shifted realtime capture contains audio')
            for ci in live_ids: h.edit('clip.audio_set', {'clipId': ci, 'transpose': 0})
            _, (_, reference) = h.render(8)
            h.edit('transport.seek', {'beat': 0})
            first = metrics(h)['frames'] + 480
            h.edit('transport.play')
            wait_until(lambda: metrics(h).get('frames',0) > first + rate*4.2, 'Unshifted playback did not advance', timeout=10)
            h.edit('transport.stop')
            wait_until(lambda: metrics(h).get('capturedFrames',0) > first + rate*4.2, 'Unshifted capture did not flush')
            m = metrics(h); live = np.zeros((2, len(reference[0])))
            for block in capture_blocks(h, first):
                if not block[3]: continue
                start = block[1] - block[2] - m['outputLatencySamples']
                values = np.asarray(block[4:]).reshape(480,2).T
                lo, hi = max(0,start), min(live.shape[1],start+480)
                if hi > lo: live[:,lo:hi] = values[:,lo-start:hi-start]
            residual = float(np.max(np.abs(live-np.asarray(reference))))
            report['metrics']['realtime_offline_residual_dbfs'] = 20*math.log10(max(residual,1e-15))
            check(residual <= .001, 'realtime/offline residual <= -60dBFS')
            report['unverified'].remove('realtime/offline comparison')
        report['status'] = 'passed'
    except Exception as error:
        report['status'] = 'failed'; report['error'] = str(error)
        raise
    finally:
        target = args.report; target.parent.mkdir(exist_ok=True)
        target.write_text(json.dumps(report, indent=2), encoding='utf8')
        print(json.dumps(report, indent=2))

if __name__ == '__main__':
    main()
