"""Host test for the monitor section (monitor.*) and mixer snapshots (mixer.snapshot*).

Monitor: the hosted test audio device's captured output must follow each listening mode, dim, level and cut
sample by sample against a plain-stereo baseline, a reference song (44.1 kHz, resampled) must play in time
with the mix through a look-ahead limiter on the master and be loudness-matched, and an offline render must
stay identical to the baseline whatever the monitor does. Snapshots: save, change everything, compare,
recall all or part as one undo step, skip automated values and deleted tracks.
Headless host on the private test audio device (no hardware), hardware MIDI disabled.

    python tests/smoke_monitor_snapshots_host.py [--exe app/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import struct
import sys
import wave

ROOT = Path(__file__).resolve().parents[1]
for extra in ('.tools/python', 'scripts', 'tests'):
    sys.path.insert(0, str(ROOT / extra))
import numpy as np  # noqa: E402
from test_v3 import native_host, wait_until  # noqa: E402
from integration import wait_for_job  # noqa: E402
from test_stems import float_wav  # noqa: E402

RATE = 48000
BLOCK = struct.Struct("<qqii960f")
ONSET_SECONDS = 1.0


def tone_file(path, rate, left, right, frequency, seconds=8.0):
    """16-bit stereo: silence until ONSET_SECONDS, then a steady sine (left/right amplitudes, in phase)."""
    t = np.arange(int(seconds * rate)) / rate
    tone = np.where(t >= ONSET_SECONDS, np.sin(2 * np.pi * frequency * (t - ONSET_SECONDS)), 0.0)
    data = (np.clip(np.column_stack([left * tone, right * tone]), -1, 1) * 32767).astype('<i2')
    with wave.open(str(path), 'wb') as handle:
        handle.setnchannels(2); handle.setsampwidth(2); handle.setframerate(rate)
        handle.writeframes(data.tobytes())


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/monitor-snapshots-smoke'
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    mix_file, ref_file = base / 'mix.wav', base / 'reference.wav'
    tone_file(mix_file, RATE, .2, .1, 440)
    tone_file(ref_file, 44100, .05, .05, 1000)
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **values))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str))
        if not ok:
            failures.append(name)

    with native_host(args.exe, inputs=True, audio_config={}) as h:
        edit = h.edit
        read = lambda method, params=None: h.read(method, params or {})
        metrics = lambda: wait_until(lambda: h.metrics() or None, 'Hosted metrics unavailable')
        edit('tempo.set', {'bpm': 120})
        edit('track.gain', {'trackId': 'master', 'db': 0})
        vox = edit('track.add', {'name': 'Vox', 'kind': 'audio'})['trackId']
        edit('track.gain', {'trackId': vox, 'db': 0})
        edit('audio.import', {'trackId': vox, 'path': str(mix_file), 'startBeat': 0, 'timing': 'original'})

        def capture(seconds=3.0):
            """Plays from the start and returns (stereo samples by edit timeline position, latency) for the capture."""
            edit('transport.seek', {'beat': 0})
            first = metrics()['frames'] + 480
            edit('transport.play', {})
            wait_until(lambda: metrics().get('frames', 0) > first + round(seconds * RATE), 'Hosted playback stalled', timeout=seconds + 8)
            edit('transport.stop', {})
            wait_until(lambda: metrics().get('capturedFrames', 0) > first + round(seconds * RATE), 'Output capture stalled')
            raw = (h.workspace / '.runtime/test-output.blocks').read_bytes()
            blocks = [b for b in BLOCK.iter_unpack(raw[:len(raw) // BLOCK.size * BLOCK.size]) if b[0] >= first and b[3]]
            # Map every played sample to the timeline position it represents (as the PDC test does).
            out = np.zeros((int((seconds + 1) * RATE), 2))
            for b in blocks:
                frames = np.array(b[4:]).reshape(-1, 2)
                start = b[1] - b[2]
                for i in range(len(frames)):
                    if 0 <= start + i < len(out):
                        out[start + i] = frames[i]
            return out

        def rms(x):
            return float(np.sqrt(np.mean(np.square(x))))

        window = slice(int(1.6 * RATE), int(2.6 * RATE))      # steady tone, after any 10 ms ramps

        def monitor(**values):
            return read('monitor.set', values)

        base_state = read('monitor.get')
        check(base_state['mode'] == 'stereo' and base_state['levelDb'] == 0 and not base_state['dim'] and base_state['reference'] is None,
              'the monitor starts in plain stereo at unity', state=base_state)
        stereo = capture()
        L, R = stereo[window, 0], stereo[window, 1]
        check(rms(L) > .05 and abs(rms(L) / rms(R) - 2) < .05, 'baseline: the left channel is twice the right', left=rms(L), right=rms(R))

        def compare(name, out, expected_left, expected_right, tolerance=2e-4):
            got = out[window]
            error = max(float(np.max(np.abs(got[:, 0] - expected_left))), float(np.max(np.abs(got[:, 1] - expected_right))))
            check(error < tolerance, name, max_error=error)

        monitor(mode='mono')
        compare('mono: both speakers play (L+R)/2', capture(), (L + R) / 2, (L + R) / 2)
        monitor(mode='side')
        compare('side: both speakers play (L-R)/2', capture(), (L - R) / 2, (L - R) / 2)
        monitor(mode='swap')
        compare('swap: left and right exchange', capture(), R, L)
        monitor(mode='left')
        compare('left: the left channel on both speakers', capture(), L, L)
        monitor(mode='stereo', dim=True)
        compare('dim -20 dB', capture(), L * .1, R * .1, tolerance=1e-4)
        monitor(dim=False, levelDb=-6)
        g = 10 ** (-6 / 20)
        compare('monitor level -6 dB', capture(), L * g, R * g)
        monitor(levelDb=0, cut=True)
        cut = capture()
        check(float(np.max(np.abs(cut[window]))) < 1e-6, 'cut silences the output')
        revision = read('session.get')['revision']
        monitor(cut=False, mode='mono', dim=True)
        session = read('session.get')
        check(session['revision'] == revision, 'monitor changes are not project edits (no revision change)',
              before=revision, after=session['revision'])

        # Offline render ignores the monitor completely.
        job = edit('render.start', {'startBeat': 0, 'endBeat': 6, 'format': 'wav', 'bitDepth': 32, 'sampleRate': RATE})['jobId']
        rendered = wait_for_job(h.client, job)
        rate, audio = float_wav(rendered['path'])
        rl, rr = np.asarray(audio[0::2])[window], np.asarray(audio[1::2])[window]
        check(rate == RATE and abs(rms(rl) / rms(rr) - 2) < .05 and abs(rms(rl) - rms(L)) < 1e-3,
              'an export is plain stereo at full level while the monitor is in mono with dim', left=rms(rl), right=rms(rr))
        monitor(mode='stereo', dim=False)

        # Reference: a look-ahead limiter on the master gives the mix latency; the reference must still line up.
        limiter = edit('plugin.builtin', {'trackId': 'master', 'type': 'afm_limiter'})['instanceId']
        params = {p['id']: p for p in read('plugin.parameters', {'instanceId': limiter})}
        spec = params['lookahead']
        edit('plugin.parameter_set', {'instanceId': limiter, 'parameterId': 'lookahead',
                                      'normalized': (5 - spec['minimum']) / (spec['maximum'] - spec['minimum'])})
        latency = read('plugin.telemetry', {'instanceId': limiter})['latencySamples']
        mix = capture(4.5)                              # also gives the monitor >3 s of programme to measure
        onset = lambda x: int(np.argmax(np.abs(x[:, 0]) > 1e-3))
        loaded = read('monitor.reference_load', {'path': str(ref_file)})
        ref = loaded['reference']
        expected_lufs = 20 * np.log10(.05)            # 1 kHz sine in both channels: LUFS = 20 log10(amplitude)
        check(ref and abs(ref['lufs'] - expected_lufs) < .3 and abs(ref['durationSeconds'] - 8) < .01 and ref['sampleRate'] == RATE,
              'the 44.1 kHz reference is resampled and measured', reference=ref, expected_lufs=expected_lufs)
        state = read('monitor.get')
        check(state['mixLufs'] is not None and abs(state['referenceGainDb'] - (state['mixLufs'] - ref['lufs'])) < .05,
              'matching gain = mix loudness - reference loudness', mix=state['mixLufs'], gain=state['referenceGainDb'])
        monitor(referenceOn=True)
        heard = capture(4.5)
        state = read('monitor.get')
        check(abs(onset(heard) - onset(mix)) <= 1 and latency > 0,
              'the reference plays in time with the mix through the master limiter', mix_onset=onset(mix),
              reference_onset=onset(heard), limiter_latency=latency)
        spectrum = np.abs(np.fft.rfft(heard[window, 0]))
        peak = np.fft.rfftfreq(len(heard[window, 0]), 1 / RATE)[int(np.argmax(spectrum))]
        expected = .05 / np.sqrt(2) * 10 ** (state['referenceGainDb'] / 20)
        check(abs(peak - 1000) < 2 and abs(20 * np.log10(rms(heard[window, 0]) / expected)) < .3,
              'reference on: the 1 kHz reference at the matched level replaces the mix', peak_hz=peak,
              level_db=20 * np.log10(rms(heard[window, 0])), expected_db=20 * np.log10(expected))
        monitor(referenceMatch=False)
        raw_level = rms(capture(3)[window, 0])
        check(abs(20 * np.log10(raw_level / (.05 / np.sqrt(2)))) < .3, 'matching off: the reference at its own level', level=raw_level)
        monitor(referenceOffsetSeconds=.5)
        shifted = capture(3)
        check(abs(onset(shifted) - onset(heard) - RATE // 2) <= 1, 'the reference offset moves it on the timeline',
              shift=onset(shifted) - onset(heard))
        cleared = read('monitor.reference_clear')
        check(cleared['reference'] is None and not cleared['referenceOn'], 'unloading the reference returns to the mix')
        monitor(referenceOffsetSeconds=0, referenceMatch=True)
        edit('plugin.remove', {'instanceId': limiter})

        # ------------------------------------------------------------------ mixer snapshots
        verb = edit('track.add', {'name': 'Verb', 'kind': 'return'})['trackId']
        edit('routing.send_set', {'trackId': vox, 'returnId': verb, 'db': -12})
        comp = edit('plugin.builtin', {'trackId': vox, 'type': 'afm_compressor'})['instanceId']
        comp_params = {p['id']: p for p in read('plugin.parameters', {'instanceId': comp})}
        threshold_before = comp_params['threshold']['normalized']
        edit('track.gain', {'trackId': vox, 'db': -3})
        edit('track.pan', {'trackId': vox, 'pan': -.25})
        saved = edit('mixer.snapshot_save', {'name': 'Verse'})
        listing = read('mixer.snapshots')
        check(listing['activeId'] == saved['snapshotId'] and listing['snapshots'][0]['name'] == 'Verse'
              and listing['snapshots'][0]['plugins'] >= 1, 'save a snapshot', listing=listing)
        check(read('mixer.snapshot_diff', {'snapshotId': saved['snapshotId']})['matches'], 'a fresh snapshot matches the mix')

        def vox_state():
            s = read('session.get')
            t = next(t for t in s['tracks'] if t['id'] == vox)
            plugin = next(p for p in t['plugins'] if p['id'] == comp)
            threshold = next(p for p in read('plugin.parameters', {'instanceId': comp}) if p['id'] == 'threshold')['normalized']
            return dict(gain=t['gainDb'], pan=t['pan'], muted=t['muted'], polarity=t['polarityInverted'],
                        send=t['sends'][0]['db'], comp=plugin['enabled'], threshold=round(threshold, 4), master=s['master']['gainDb'])

        verse = vox_state()
        edit('track.gain', {'trackId': vox, 'db': -9})
        edit('track.pan', {'trackId': vox, 'pan': .5})
        edit('track.mute', {'trackId': vox, 'enabled': True})
        edit('track.polarity', {'trackId': vox, 'inverted': True})
        edit('routing.send_set', {'trackId': vox, 'returnId': verb, 'db': -3})
        edit('plugin.enable', {'instanceId': comp, 'enabled': False})
        edit('plugin.parameter_set', {'instanceId': comp, 'parameterId': 'threshold', 'normalized': min(1, threshold_before + .2)})
        edit('track.gain', {'trackId': 'master', 'db': -2})
        changed = vox_state()
        diff = read('mixer.snapshot_diff', {'snapshotId': saved['snapshotId']})
        fields = sorted(c['field'] for c in diff['changes'] if c['trackId'] == vox)
        check(not diff['matches'] and {'gainDb', 'pan', 'muted', 'polarityInverted', f'send:{verb}',
                                       f'plugin:{comp}:enabled', f'plugin:{comp}:parameters'} <= set(fields)
              and any(c['trackId'] == 'master' and c['field'] == 'gainDb' for c in diff['changes']),
              'compare lists every difference, plugin parameters counted per plugin', fields=fields)
        check(read('mixer.snapshot_diff', {'snapshotId': saved['snapshotId'], 'include': ['pans'], 'trackIds': [vox]})['changes']
              == [c for c in diff['changes'] if c['field'] == 'pan'], 'compare can be limited to some parts and channels')

        partial = edit('mixer.snapshot_recall', {'snapshotId': saved['snapshotId'], 'include': ['levels']})
        now = vox_state()
        check(now['gain'] == verse['gain'] and now['master'] == verse['master'] and now['pan'] == changed['pan'] and now['muted'],
              'partial recall: only the faders come back', applied=partial['applied'], state=now)
        edit('edit.undo', {})
        check(vox_state() == changed, 'undo the partial recall in one step', state=vox_state())
        recalled = edit('mixer.snapshot_recall', {'snapshotId': saved['snapshotId']})
        check(vox_state() == verse and not recalled['skipped'], 'recall brings back the whole mix', applied=recalled['applied'], state=vox_state())
        check(read('mixer.snapshot_diff', {'snapshotId': saved['snapshotId']})['matches'], 'after a recall the mix matches the snapshot')
        edit('edit.undo', {})
        check(vox_state() == changed, 'one undo reverts the whole recall', state=vox_state())
        edit('edit.redo', {})
        check(vox_state() == verse, 'redo applies it again')

        # Automation owns automated values; deleted tracks are reported, not fatal.
        edit('track.gain', {'trackId': vox, 'db': -9})
        edit('automation.set', {'trackId': vox, 'param': 'volume', 'points': [{'beat': 0, 'value': .5}, {'beat': 4, 'value': .7}]})
        drums = edit('track.add', {'name': 'Drums', 'kind': 'audio'})['trackId']
        second = edit('mixer.snapshot_save', {'name': 'Chorus'})
        edit('track.delete', {'trackId': drums})
        result = edit('mixer.snapshot_recall', {'snapshotId': saved['snapshotId']})
        reasons = {(s['item'], s['reason']) for s in result['skipped']}
        check(('gainDb', 'automated') in reasons, 'an automated fader is skipped, not overwritten', skipped=result['skipped'])
        result = edit('mixer.snapshot_recall', {'snapshotId': second['snapshotId']})
        check(any(s['reason'] == 'track deleted' for s in result['skipped']), 'a deleted track is reported as skipped',
              skipped=result['skipped'])

        renamed = edit('mixer.snapshot_rename', {'snapshotId': second['snapshotId'], 'name': 'Chorus 2'})
        edit('mixer.snapshot_delete', {'snapshotId': saved['snapshotId']})
        names = [s['name'] for s in read('mixer.snapshots')['snapshots']]
        edit('edit.undo', {})
        restored = [s['name'] for s in read('mixer.snapshots')['snapshots']]
        check(renamed['name'] == 'Chorus 2' and names == ['Chorus 2'] and sorted(restored) == ['Chorus 2', 'Verse'],
              'rename and delete are undoable project edits', after_delete=names, after_undo=restored)
        try:
            edit('mixer.snapshot_recall', {'snapshotId': 'missing'})
            check(False, 'an unknown snapshot is an error')
        except RuntimeError as error:
            check('not found' in str(error), 'an unknown snapshot is an error', error=str(error)[:80])

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1, default=str), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all monitor and snapshot checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
