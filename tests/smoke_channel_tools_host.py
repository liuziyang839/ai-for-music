"""Host test for the mixing tools added after the monitor section.

- Track delay: an impulse moves by exactly the offset in the live output (both signs, PDC-mapped) and in an export;
  undo restores it; a mixer snapshot can recall it.
- Solo safe: a solo-safe track stays audible while another track is soloed.
- Channel listen (AFL / PFL): the monitor plays only the listened channel, after or before its fader; an export is
  unaffected; deleting a listened track ends the listen.
- Spectral equaliser in linear phase: same magnitude as minimum phase at the band, a symmetric (pre-ringing) response
  centred on the original time, compensated latency.
- Match EQ: learn a dull track, match it to a bright reference, the high shelf goes up and the low shelf down.
- Master meters: phase correlation +1 / -1 for in-phase / inverted channels, sine-calibrated RMS.
- Channel-strip (track) preset: polarity, delay and sends (matched by return name) come back on another track.
- Mix assistant: a vocal with no reverb return gets a plan that creates one, and applying it adds the return,
  its reverb and the send in one undo step.
Headless host on the private test audio device (no hardware), hardware MIDI disabled.

    python tests/smoke_channel_tools_host.py [--exe app/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import struct
import sys
import time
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
ONSET = RATE  # the impulse sits at 1.0 s


def write_wav(path, rate, stereo):
    data = (np.clip(stereo, -1, 1) * 32767).astype('<i2')
    with wave.open(str(path), 'wb') as handle:
        handle.setnchannels(2); handle.setsampwidth(2); handle.setframerate(rate)
        handle.writeframes(data.tobytes())


def impulse_file(path, seconds=4.0):
    x = np.zeros((int(seconds * RATE), 2)); x[ONSET] = .5
    write_wav(path, RATE, x)


def tone_file(path, frequency, left, right, seconds=6.0, rate=RATE):
    t = np.arange(int(seconds * rate)) / rate
    s = np.sin(2 * np.pi * frequency * t)
    write_wav(path, rate, np.column_stack([left * s, right * s]))


def noise_file(path, seconds, tilt_db_per_octave, rate=RATE, seed=1):
    """Stereo noise with a spectral tilt (dB per octave around 1 kHz)."""
    rng = np.random.default_rng(seed)
    n = int(seconds * rate)
    spec = np.fft.rfft(rng.standard_normal((2, n)), axis=1)
    f = np.maximum(np.fft.rfftfreq(n, 1 / rate), 20)
    spec *= 10 ** (tilt_db_per_octave * np.log2(f / 1000) / 20)
    x = np.fft.irfft(spec, n, axis=1).T
    write_wav(path, rate, x / np.max(np.abs(x)) * .3)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/channel-tools-smoke'
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    impulse_file(base / 'click.wav')
    tone_file(base / 'a440.wav', 440, .2, .2)
    tone_file(base / 'b1000.wav', 1000, .1, .1)
    tone_file(base / 'inverted.wav', 300, .2, -.2)
    noise_file(base / 'dull.wav', 8, -3)
    noise_file(base / 'bright.wav', 8, 1, seed=2)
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

        def add_track(name, path):
            track = edit('track.add', {'name': name, 'kind': 'audio'})['trackId']
            edit('track.gain', {'trackId': track, 'db': 0})
            edit('audio.import', {'trackId': track, 'path': str(path), 'startBeat': 0, 'timing': 'original'})
            return track

        def capture(seconds=3.0):
            """Plays from the start; returns stereo output by timeline position (latency removed, as in the PDC test)."""
            edit('transport.seek', {'beat': 0})
            first = metrics()['frames'] + 480
            edit('transport.play', {})
            wait_until(lambda: metrics().get('frames', 0) > first + round(seconds * RATE), 'Hosted playback stalled', timeout=seconds + 8)
            edit('transport.stop', {})
            wait_until(lambda: metrics().get('capturedFrames', 0) > first + round(seconds * RATE), 'Output capture stalled')
            raw = (h.workspace / '.runtime/test-output.blocks').read_bytes()
            blocks = [b for b in BLOCK.iter_unpack(raw[:len(raw) // BLOCK.size * BLOCK.size]) if b[0] >= first and b[3]]
            out = np.zeros((int((seconds + 1) * RATE), 2))
            for b in blocks:
                frames = np.array(b[4:]).reshape(-1, 2)
                start = b[1] - b[2]
                lo, hi = max(0, start), min(len(out), start + len(frames))
                if hi > lo:
                    out[lo:hi] = frames[lo - start:hi - start]
            return out

        def render(end_beat=6):
            job = edit('render.start', {'startBeat': 0, 'endBeat': end_beat, 'format': 'wav', 'bitDepth': 32, 'sampleRate': RATE})['jobId']
            rendered = wait_for_job(h.client, job)
            interleaved = np.asarray(float_wav(rendered['path'])[1])
            return interleaved.reshape(-1, 2)

        def onset(x, threshold=.1):
            hits = np.flatnonzero(np.abs(x[:, 0]) > threshold)
            return int(hits[0]) if len(hits) else None

        def level(x, frequency, window=slice(int(1.5 * RATE), int(2.5 * RATE))):
            """Amplitude of one sine component in the left channel (least squares)."""
            seg = x[window, 0]
            t = np.arange(len(seg)) / RATE
            basis = np.column_stack([np.sin(2 * np.pi * frequency * t), np.cos(2 * np.pi * frequency * t)])
            coef, *_ = np.linalg.lstsq(basis, seg, rcond=None)
            return float(np.hypot(*coef))

        def track_state(track):
            return next(t for t in read('session.get')['tracks'] if t['id'] == track)

        # ---------------------------------------------------------------- track delay
        click = add_track('Click', base / 'click.wav')
        baseline = onset(capture())
        check(baseline == ONSET, 'baseline: the impulse plays at 1.0 s', onset=baseline)
        edit('track.delay', {'trackId': click, 'ms': 10})
        late = onset(capture())
        check(late == ONSET + 480, '+10 ms delays the impulse by exactly 480 samples', onset=late)
        exported = render()
        check(onset(exported) == ONSET + 480, 'an export follows the track delay', onset=onset(exported))
        edit('track.delay', {'trackId': click, 'ms': -5})
        check(track_state(click)['delayMs'] == -5, 'the snapshot reports the delay', delayMs=track_state(click)['delayMs'])
        edit('edit.undo', {})
        undone = track_state(click)['delayMs']
        check(undone == 10 and onset(capture()) == ONSET + 480, 'undo restores the previous delay and the graph follows it', delayMs=undone)
        edit('track.delay', {'trackId': click, 'ms': -5})
        early = onset(capture())
        check(early == ONSET - 240, '-5 ms plays the impulse 240 samples early (delay compensation)', onset=early)
        edit('track.delay', {'trackId': click, 'ms': 10})
        snap = edit('mixer.snapshot_save', {'name': 'delay 10'})['snapshotId']
        edit('track.delay', {'trackId': click, 'ms': 0})
        diff = read('mixer.snapshot_diff', {'snapshotId': snap, 'include': ['delay']})
        check([c['field'] for c in diff['changes']] == ['delayMs'], 'a mixer snapshot sees the delay change', changes=diff['changes'])
        edit('mixer.snapshot_recall', {'snapshotId': snap, 'include': ['delay']})
        check(track_state(click)['delayMs'] == 10, 'recalling the snapshot restores the delay')
        edit('track.delay', {'trackId': click, 'ms': 0})
        try:
            edit('track.delay', {'trackId': click, 'ms': 300})
            check(False, 'delays beyond 250 ms are refused')
        except Exception as error:  # noqa: BLE001
            check('250' in str(error) or 'ms' in str(error), 'delays beyond 250 ms are refused', error=str(error))
        edit('track.delete', {'trackId': click})

        # ---------------------------------------------------------------- solo safe and channel listen
        a = add_track('A', base / 'a440.wav')
        b = add_track('B', base / 'b1000.wav')
        edit('track.gain', {'trackId': a, 'db': -6})
        mix = capture()
        check(abs(level(mix, 440) - .2 * 10 ** (-6 / 20)) < .004 and abs(level(mix, 1000) - .1) < .003,
              'baseline mix: A at -6 dB, B at unity', a=level(mix, 440), b=level(mix, 1000))
        edit('track.solo', {'trackId': b, 'enabled': True})
        soloed = capture()
        check(level(soloed, 440) < .002, 'soloing B silences A', a=level(soloed, 440))
        edit('track.solo_safe', {'trackId': a, 'enabled': True})
        check(track_state(a)['soloSafe'] is True, 'solo safe shows in the snapshot')
        safe = capture()
        check(abs(level(safe, 440) - level(mix, 440)) < .003 and level(safe, 1000) > .09, 'a solo-safe track stays audible while B is soloed',
              a=level(safe, 440), b=level(safe, 1000))
        edit('track.solo', {'trackId': b, 'enabled': False})
        edit('track.solo_safe', {'trackId': a, 'enabled': False})

        revision = read('session.get')['revision']
        state = read('monitor.listen', {'trackId': a, 'enabled': True, 'exclusive': True})
        read('monitor.set', {'listenMode': 'afl'})
        check(read('session.get')['revision'] == revision, 'listening never changes the project revision')
        check(state['listening'] == [a] and state['listenMode'] == 'afl', 'listening to A (AFL)', state={k: state[k] for k in ('listening', 'listenMode')})
        afl = capture()
        check(abs(level(afl, 440) - level(mix, 440)) < .003 and level(afl, 1000) < .002, 'AFL plays only A, after its -6 dB fader',
              a=level(afl, 440), b=level(afl, 1000))
        read('monitor.set', {'listenMode': 'pfl'})
        pfl = capture()
        check(abs(level(pfl, 440) - .2) < .004 and level(pfl, 1000) < .002, 'PFL plays only A, before its fader', a=level(pfl, 440))
        exported = render(4)
        check(abs(level(exported, 440) - level(mix, 440)) < .003 and abs(level(exported, 1000) - .1) < .003,
              'an export ignores the listen', a=level(exported, 440), b=level(exported, 1000))
        read('monitor.listen', {'trackId': b, 'enabled': True})
        both = capture()
        check(level(both, 440) > .15 and level(both, 1000) > .09, 'Ctrl-style listen adds B to the listen (PFL)', a=level(both, 440), b=level(both, 1000))
        edit('track.delete', {'trackId': b})
        wait_until(lambda: read('monitor.get')['listening'] == [a] or None, 'Deleting a listened track did not end its listen')
        read('monitor.listen', {'clear': True})
        read('monitor.set', {'listenMode': 'afl'})
        back = capture()
        check(abs(level(back, 440) - level(mix, 440)) < .003, 'clearing the listen returns to the mix', a=level(back, 440))
        edit('track.delete', {'trackId': a})

        # ---------------------------------------------------------------- linear-phase equaliser
        click = add_track('Click', base / 'click.wav')
        eq = edit('plugin.builtin', {'trackId': click, 'type': 'afm_spectral_eq'})['instanceId']
        params = {p['id']: p for p in read('plugin.parameters', {'instanceId': eq})}

        def set_param(pid, value):
            p = params[pid]
            edit('plugin.parameter_set', {'instanceId': eq, 'parameterId': pid,
                                          'normalized': (value - p['minimum']) / (p['maximum'] - p['minimum'])})
        for pid, value in (('b5.enabled', 1), ('b5.type', 0), ('b5.frequency', 1000), ('b5.gain', 6), ('b5.q', 1)):
            set_param(pid, value)
        minimum = render(6)
        set_param('phase', 1)
        telemetry = wait_until(lambda: (t := read('plugin.telemetry', {'instanceId': eq})).get('phase') == 'linear' and t or None, 'Linear phase not reported')
        check(telemetry['latencySamples'] == 4096 // 2 + 256, 'linear phase reports half the FIR plus one partition', latency=telemetry['latencySamples'])
        linear = render(6)

        def gain_at(x, frequency):
            seg = x[ONSET - 8192:ONSET + 8192, 0]
            spectrum = np.abs(np.fft.rfft(seg))
            return 20 * np.log10(spectrum[int(round(frequency * len(seg) / RATE))] / .5)
        check(abs(gain_at(linear, 1000) - gain_at(minimum, 1000)) < .3 and abs(gain_at(linear, 1000) - 6) < .4,
              'both phase modes boost 1 kHz by 6 dB', linear=gain_at(linear, 1000), minimum=gain_at(minimum, 1000))
        peak = int(np.argmax(np.abs(linear[:, 0])))
        before = float(np.sum(linear[ONSET - 2000:ONSET - 2, 0] ** 2))
        check(abs(peak - ONSET) <= 1, 'the linear-phase response is centred on the original time (latency compensated)', peak=peak)
        check(before > 1e-6 and float(np.sum(minimum[ONSET - 2000:ONSET - 2, 0] ** 2)) < 1e-9,
              'linear phase rings before the impulse, minimum phase does not', pre_energy=before)
        set_param('phase', 0)
        # output gain (the window's right rail): +6 dB lifts the whole response, and the meter reads the output peak
        set_param('output', 6)
        louder = render(6)
        lift = 20 * np.log10(np.max(np.abs(louder[:, 0])) / np.max(np.abs(minimum[:, 0])))
        check(abs(lift - 6) < .1, 'the EQ output gain lifts the output by 6 dB', lift=lift)
        edit('transport.seek', {'beat': 0})
        edit('transport.play', {})
        peak_db = wait_until(lambda: (t := read('plugin.telemetry', {'instanceId': eq}).get('outputPeakDb', -120)) > -30 and t or None,
                             'The EQ output meter stayed silent')
        edit('transport.stop', {})
        check(-30 < peak_db <= 1, 'the EQ reports its output peak for the meter', peak_db=peak_db)
        set_param('output', 0)
        edit('track.delete', {'trackId': click})

        # ---------------------------------------------------------------- match EQ
        dull = add_track('Dull', base / 'dull.wav')
        eq = edit('plugin.builtin', {'trackId': dull, 'type': 'afm_spectral_eq'})['instanceId']
        status = read('eq.match_learn', {'instanceId': eq, 'enabled': True})
        check(status['learning'], 'match EQ starts learning')
        capture(6.0)
        status = wait_until(lambda: (s := read('eq.match_status', {'instanceId': eq}))['learnedSeconds'] >= 4 and s or None, 'Match EQ did not learn')
        read('eq.match_learn', {'instanceId': eq, 'enabled': False})
        before_revision = read('session.get')['revision']
        result = edit('eq.match_apply', {'instanceId': eq, 'amount': 100, 'referencePath': str(base / 'bright.wav')})
        gains = {b['band']: b['gainDb'] for b in result['bands']}
        check(gains[8] > 3 and gains[1] < -3, 'matching a dull track to a bright reference lifts the top and lowers the bottom', gains=gains)
        check(read('session.get')['revision'] == before_revision + 1, 'the match is one undo step')
        edit('edit.undo', {})
        values = {p['id']: p for p in read('plugin.parameters', {'instanceId': eq})}
        check(abs(values['b8.gain']['normalized'] - .5) < 1e-3 and values['b8.enabled']['normalized'] < .5, 'undo removes the matched curve',
              gain=values['b8.gain']['text'])
        edit('track.delete', {'trackId': dull})

        # ---------------------------------------------------------------- master meters
        inv = add_track('Inverted', base / 'inverted.wav')
        edit('transport.seek', {'beat': 0}); edit('transport.play', {})
        # The 300 ms window has to fill with the tone (and only the tone) before the reading settles.
        meter = wait_until(lambda: (m := read('plugin.telemetry', {'instanceId': 'master'}).get('loudness')) and m.get('rmsDb', [-120])[0] > -14.6
                           and m.get('correlation', 0) < -.98 and m or None, 'Master loudness did not settle on the inverted tone', timeout=10)
        # the first reading past the gate can still have a partly filled window: read again once it surely holds only the tone
        time.sleep(.5)
        meter = read('plugin.telemetry', {'instanceId': 'master'})['loudness']
        check(meter['correlation'] < -.98, 'inverted channels read -1 phase correlation', correlation=meter['correlation'])
        check(abs(meter['rmsDb'][0] - 20 * np.log10(.2)) < .3, 'a 0.2 sine reads -14 dB sine-calibrated RMS', rms=meter['rmsDb'])
        edit('transport.stop', {})
        edit('track.polarity', {'trackId': inv, 'inverted': False})
        edit('track.delete', {'trackId': inv})

        # ---------------------------------------------------------------- channel-strip preset with sends
        verb = edit('track.add', {'name': 'Verb', 'kind': 'return'})['trackId']
        src = add_track('Src', base / 'a440.wav')
        edit('routing.send_set', {'trackId': src, 'returnId': verb, 'db': -12, 'preFader': True})
        edit('track.polarity', {'trackId': src, 'inverted': True})
        edit('track.delay', {'trackId': src, 'ms': 3})
        preset = edit('preset.save', {'kind': 'track', 'trackId': src, 'name': 'Channel strip smoke'})
        check(preset.get('sends', [{}])[0].get('returnName') == 'Verb' and preset.get('delayMs') == 3 and preset.get('polarityInverted') is True,
              'the track preset stores sends by return name, delay and polarity', preset={k: preset.get(k) for k in ('sends', 'delayMs', 'polarityInverted')})
        dst = add_track('Dst', base / 'a440.wav')
        applied = edit('preset.apply', {'presetId': preset['id'], 'trackId': dst})
        state = track_state(dst)
        check(state['delayMs'] == 3 and state['polarityInverted'] and any(s['returnId'] == verb and abs(s['db'] + 12) < .05 and s['preFader'] for s in state['sends']),
              'applying it to another track brings back the polarity, delay and the send to Verb', sends=state['sends'], warnings=applied['warnings'])
        for track in (src, dst, verb):
            edit('track.delete', {'trackId': track})

        # ---------------------------------------------------------------- mix assistant space plan
        vocal = add_track('Lead Vocal', base / 'dull.wav')
        started = read('mix.analyze', {'goal': 'balanced', 'maxEvaluations': 32, 'seed': 7, 'roles': {vocal: 'vocal'}})
        wait_for_job(h.client, started['jobId'], timeout=120)
        plan = read('mix.get_plan', {'jobId': started['jobId']})['plan']
        create = [c for c in plan['changes'] if c['actionKind'] == 'create_return']
        sends = [c for c in plan['changes'] if c['actionKind'] == 'send_level' and c['returnId'].startswith('new:')]
        check(any(c['deviceType'] == 'afm_reverb' for c in create) and any(c['trackId'] == vocal and c['returnId'] == 'new:reverb' for c in sends),
              'with no reverb return, the plan creates one and sends the vocal to it', create=[c['deviceType'] for c in create])
        reverb_group = next(c['groupId'] for c in create if c['deviceType'] == 'afm_reverb')
        chosen = [c['changeId'] for c in plan['changes'] if c['groupId'] == reverb_group and c['actionKind'] != 'create_return']
        revision = read('session.get')['revision']
        edit('mix.apply', {'jobId': started['jobId'], 'changeIds': chosen})
        tracks = read('session.get')['tracks']
        ret = next((t for t in tracks if t['kind'] == 'return'), None)
        vocal_state = next(t for t in tracks if t['id'] == vocal)
        check(ret is not None and any(p.get('builtinType') == 'afm_reverb' for p in ret['plugins'])
              and any(s['returnId'] == ret['id'] for s in vocal_state['sends']) and read('session.get')['revision'] == revision + 1,
              'applying it adds the reverb return and the send in one step', returns=[t['name'] for t in tracks if t['kind'] == 'return'])
        edit('edit.undo', {})
        check(not any(t['kind'] == 'return' for t in read('session.get')['tracks']), 'one undo removes the whole space plan')

    print(json.dumps({'passed': len(results) - len(failures), 'failed': failures}, ensure_ascii=False))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
