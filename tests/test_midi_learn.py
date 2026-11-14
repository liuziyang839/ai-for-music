"""Stage A acceptance through private hosted MIDI input, never physical ports."""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import site
import statistics
import time
import traceback

from test_v3 import ROOT, native_host, wait_until
from test_fader_live import setup_signal, clock_anchor, levels, summary, realtime_case, failure_diagnostics, metrics
from test_isolation_phase1 import scan, parameter

site.addsitedir(str(ROOT / '.tools/python'))
REPORT = ROOT / '.runtime/midi-learn.json'


def target(track, method='track.gain', **args):
    return {'method': method, 'params': {'trackId': track, **args}}


def mapping(h, to, number=7, **options):
    return h.edit('midi_map.create', {'source': {'type': 'cc', 'number': number, 'device': 'test:1', 'channel': 1},
                                    'target': to, **options})


def entries(h):
    return h.read('midi_map.list')['mappings']


def inject(h, *messages, device='test:1', spacing=0):
    return h.client.call('test.midi.inject', {'device': device, 'messages': [
        m if isinstance(m, dict) else {'bytes': list(m), 'delayMs': i * spacing} for i, m in enumerate(messages)]})['result']


def cc(h, number, *values, channel=1, spacing=20, device='test:1'):
    result = inject(h, *[(0xb0 + channel - 1, number, v) for v in values], device=device, spacing=spacing)
    time.sleep(.04 + spacing * max(0, len(values)-1) / 1000)
    return result


def settled(h):
    wait_until(lambda: not any(row['active'] for row in entries(h)), 'MIDI gesture did not end', timeout=7)


def guard(exe):
    with native_host(exe, inputs=True) as h:
        assert h.read('midi_map.list')['mappings'] == []
        for method, params in [('test.midi.inject', {'messages': [{'bytes': [176, 7, 64]}]}), ('test.midi.capture', {}),
                               ('test.midi.latency_start', {'trackId': '1'}), ('test.midi.latency', {}),
                               ('test.midi.quiesce', {}), ('test.midi.block_message', {'milliseconds': 1})]:
            result = h.client.request(method, params)
            assert not result['ok'] and 'require' in result['error'], result
        return {'workspace': str(h.workspace), 'normalStartupInjectionRejected': True}


def learn(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Learn'})['trackId']
        cases = [
            ('absolute', 17, [10, 30, 90], 'cc', 'absolute'),
            ('twos_complement', 18, [1, 2, 127, 126], 'cc', 'twos_complement'),
            ('offset_64', 19, [65, 66, 63, 62], 'cc', 'offset_64'),
            ('sign_magnitude', 20, [1, 2, 65, 66], 'cc', 'sign_magnitude'),
        ]
        result = {}
        for name, number, values, kind, encoding in cases:
            h.client.call('midi_map.learn', {'target': target(track)})
            cc(h, number, *values, channel=3)
            learned = wait_until(lambda: next((r for r in entries(h) if r['source']['number'] == number), None), 'Learning timed out')
            assert learned['target'] == target(track)
            assert learned['source'] == {'type': kind, 'device': 'test:1', 'number': number, 'channel': 3, 'encoding': encoding}, learned
            result[name] = learned['source']
        h.client.call('midi_map.learn', {'target': target(track)})
        inject(h, (0xb0, 2, 50), (0xb0, 34, 71), spacing=10)
        learned = wait_until(lambda: next((r for r in entries(h) if r['source']['type'] == 'cc14'), None), 'CC14 learning timed out')
        assert learned['source']['number'] == 2, learned
        result['cc14'] = learned['source']
        h.client.call('midi_map.learn', {'target': target(track)})
        inject(h, (0xb0, 99, 3), (0xb0, 98, 5), (0xb0, 6, 60), (0xb0, 38, 9), spacing=10)
        learned = wait_until(lambda: next((r for r in entries(h) if r['source']['type'] == 'nrpn'), None), 'NRPN learning timed out')
        assert learned['source']['number'] == 389, learned
        result['nrpn'] = learned['source']
        count = len(entries(h))
        h.client.call('midi_map.learn', {'target': target(track)})
        h.client.call('midi_map.learn', {'cancel': True})
        cc(h, 72, 64)
        assert len(entries(h)) == count
        return {'workspace': str(h.workspace), 'sources': result, 'cancelled': True}


def resolution(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Resolution'})['trackId']
        result = {}
        for kind, source, first, second in [
            ('cc14', {'type': 'cc14', 'number': 1}, [(176, 1, 64), (176, 33, 0)], [(176, 33, 1)]),
            ('nrpn', {'type': 'nrpn', 'number': 517}, [(176, 99, 4), (176, 98, 5), (176, 6, 64), (176, 38, 0)], [(176, 38, 1)]),
            ('pitch', {'type': 'pitch'}, [(224, 0, 64)], [(224, 1, 64)]),
        ]:
            row = h.edit('midi_map.create', {'source': source, 'target': target(track, 'track.pan'), 'takeover': 'jump'})
            inject(h, *first, spacing=5); time.sleep(.12); settled(h)
            a = h.track(track)['pan']
            inject(h, *second, spacing=5); time.sleep(.08); settled(h)
            b = h.track(track)['pan']
            assert abs(a - (8192/16383*2-1)) < 2e-6, (kind, a)
            assert abs((b-a) - 2/16383) < 2e-6, (kind, a, b)
            result[kind] = {'first': a, 'next': b, 'step': b-a}
            h.edit('midi_map.delete', {'id': row['id']})
        return result


def pickup(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Pickup'})['trackId']
        h.edit('track.gain', {'trackId': track, 'db': -12})
        row = mapping(h, target(track), min=-24, max=0)
        cc(h, 7, 0, 32)
        assert abs(h.track(track)['gainDb'] + 12) < .001
        assert entries(h)[0]['direction'] == 1 and entries(h)[0]['status'] == '等待接管'
        cc(h, 7, 80)
        settled(h)
        assert abs(h.track(track)['gainDb'] - (-24 + 80/127*24)) < .002
        acquired = h.track(track)['gainDb']
        h.edit('edit.undo')
        assert abs(h.track(track)['gainDb'] + 12) < .002
        h.edit('midi_map.update', {'id': row['id'], 'takeover': 'scaling'})
        cc(h, 7, 10); settled(h)
        assert abs(h.track(track)['gainDb'] + 12) < .002
        cc(h, 7, 127); settled(h)
        assert abs(h.track(track)['gainDb']) < .002
        h.edit('midi_map.update', {'id': row['id'], 'takeover': 'jump', 'invert': True, 'curve': 'log'})
        cc(h, 7, 127); settled(h)
        assert abs(h.track(track)['gainDb'] + 24) < .002
        return {'workspace': str(h.workspace), 'pickedUpDb': acquired, 'scalingAndInversion': True}


def focus_persistence(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        tracks = [h.edit('track.add', {'kind': 'audio', 'name': str(i)})['trackId'] for i in range(2)]
        for track in tracks:
            h.edit('track.gain', {'trackId': track, 'db': 0})
        macros = [h.edit('macro.configure', {'trackId': t, 'name': '宏 1'})['macroId'] for t in tracks]
        focused = {'method': 'focus.macro', 'params': {'index': 0}}
        row = mapping(h, focused, takeover='jump')
        h.client.call('midi_map.focus', {'trackId': tracks[0]})
        cc(h, 7, 32); settled(h)
        first = h.read('macro.get', {'trackId': tracks[0]})['macros'][0]['value']
        h.client.call('midi_map.focus', {'trackId': tracks[1]})
        cc(h, 7, 96); settled(h)
        assert abs(first-32/127) < 1e-5
        assert abs(h.read('macro.get', {'trackId': tracks[0]})['macros'][0]['value']-first) < 1e-5
        assert abs(h.read('macro.get', {'trackId': tracks[1]})['macros'][0]['value']-96/127) < 1e-5
        h.edit('midi_map.delete', {'id': row['id']})
        global_row = mapping(h, target(tracks[0]), scope='global', min=-24, max=0, takeover='jump')
        project_row = mapping(h, target(tracks[1]), min=-24, max=0, takeover='jump')
        cc(h, 7, 64); settled(h)
        assert abs(h.track(tracks[0])['gainDb']) < .002
        assert abs(h.track(tracks[1])['gainDb'] - (-24+64/127*24)) < .002
        assert all(r['conflict'] for r in entries(h))
        h.edit('project.save')
        project = h.read()['projectPath']
        h.edit('project.open', {'path': project})
        assert {r['id'] for r in entries(h)} == {global_row['id'], project_row['id']}
        h.edit('track.delete', {'trackId': tracks[1]})
        assert next(r for r in entries(h) if r['id'] == project_row['id'])['missing']
        h.edit('edit.undo')
        assert not next(r for r in entries(h) if r['id'] == project_row['id'])['missing']
        h.edit('midi_map.set_enabled', {'id': project_row['id'], 'enabled': False})
        cc(h, 7, 0); settled(h)
        assert abs(h.track(tracks[0])['gainDb']+24) < .002
        return {'workspace': str(h.workspace), 'focus': tracks, 'macros': macros, 'projectPriority': True, 'missingTargetUndo': True, 'reopened': True}


def automation(exe):
    with native_host(exe, inputs=True, test_midi=True) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Touch'})['trackId']
        h.edit('automation.set', {'trackId': track, 'param': 'volume', 'points': [{'beat': 0, 'value': .5}, {'beat': 20, 'value': .5}]})
        mapping(h, target(track), min=-24, max=0, takeover='jump')
        h.edit('track.automation_mode', {'trackId': track, 'mode': 'touch'})
        before = h.track(track)['automation']
        h.edit('transport.play')
        time.sleep(.2)
        cc(h, 7, 100, 90, 80, 70, 60, 50, spacing=40)
        end_wall = time.monotonic()
        assert entries(h)[0]['active']
        time.sleep(.3)
        assert entries(h)[0]['active'], 'Touch ended before 500 ms'
        settled(h)
        elapsed = time.monotonic()-end_wall
        assert .35 <= elapsed <= .7, elapsed
        release = h.read()['positionBeats']
        time.sleep(.15)
        h.edit('transport.stop')
        after = h.track(track)['automation']
        assert after != before
        lane = next(r for r in after if r['param'] == 'volume')
        written = [p for p in lane['points'] if abs(p['value']-.5) > .0001]
        assert written and release-.2 < max(p['beat'] for p in written) < release+.1, (release, lane)
        h.edit('edit.undo')
        assert h.track(track)['automation'] == before, 'CC pass must be one undo action'
        h.edit('edit.redo')
        assert h.track(track)['automation'] == after
        return {'workspace': str(h.workspace), 'timeoutObservedSeconds': elapsed, 'curve': lane, 'undoSteps': 1}


def plugins(exe):
    result = {}
    for kind, fixture in [('VST3', ROOT/'build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3'),
                          ('VST2', ROOT/'build/AFMCrashTest_artefacts/Release/VST/AFM Crash Test.dll')]:
        assert fixture.exists(), fixture
        with native_host(exe, inputs=True, test_midi=True) as h:
            desc = scan(h, fixture, 'AFM Crash Test')
            track = h.edit('track.add', {'kind': 'audio', 'name': kind})['trackId']
            instance = h.edit('plugin.load', {'trackId': track, 'pluginId': desc['id'], 'isolationMode': 'per_instance'})['instanceId']
            gain = parameter(h, instance, 'Gain')
            row = mapping(h, {'method': 'plugin.parameter_set', 'params': {'instanceId': instance, 'parameterId': gain['id']}}, takeover='jump')
            cc(h, 7, 32, 64, 96); settled(h)
            value = parameter(h, instance, 'Gain')['normalized']
            assert abs(value-96/127) < .0001, value
            h.edit('plugin.remove', {'instanceId': instance})
            assert next(r for r in entries(h) if r['id'] == row['id'])['missing']
            h.edit('edit.undo')
            assert not next(r for r in entries(h) if r['id'] == row['id'])['missing']
            cc(h, 7, 48); settled(h)
            assert abs(parameter(h, instance, 'Gain')['normalized']-48/127) < .0001
            result[kind] = {'workspace': str(h.workspace), 'normalized': value, 'isolation': 'per_instance', 'removeUndo': True}
    return result


def recording(exe):
    import mido
    result = {}
    for forward in (False, True):
        with native_host(exe, inputs=True, test_midi=True) as h:
            track = h.edit('track.add', {'kind': 'instrument', 'name': 'Record'})['trackId']
            midi = next(d['id'] for d in h.read()['inputs'] if d['type'] == 'midi')
            h.edit('track.input', {'trackId': track, 'inputId': midi})
            h.edit('track.arm', {'trackId': track, 'enabled': True})
            mapping(h, target(track), forward=forward, min=-24, max=0, takeover='jump')
            h.edit('transport.record')
            time.sleep(.15)
            inject(h, (144, 60, 80), (176, 7, 80), (128, 60, 0), spacing=100)
            time.sleep(.4)
            h.edit('transport.stop')
            settled(h)
            exported = h.edit('midi.export', {'scope': 'track', 'trackId': track})
            controls = [m for t in mido.MidiFile(exported['path']).tracks for m in t if m.type == 'control_change' and m.control == 7]
            assert bool(controls) == forward, (forward, controls)
            result[str(forward)] = {'workspace': str(h.workspace), 'recordedCC': len(controls)}
    return result


def midi_realtime_case(exe):
    with native_host(exe, inputs=True, test_midi=True, audio_config={}) as h:
        track = setup_signal(h)
        mapping(h, target(track), min=-24, max=0, takeover='jump')
        anchor_time, anchor_frame = clock_anchor(h)
        frame_at = lambda stamp: anchor_frame + round((stamp-anchor_time)*48000)
        updates = []
        start = time.perf_counter()+.05
        for i in range(120):
            time.sleep(max(0, start+i/60-time.perf_counter()))
            raw = round(127*(1-max(0, min(i/58, (119-i)/58, 1))))
            before = time.perf_counter()
            reply = inject(h, (176, 7, raw))
            after = time.perf_counter()
            updates.append({'db': -24+raw/127*24, 'frameBefore': frame_at(before), 'frameAfter': frame_at(after), 'inputFrame': reply['firstFrame']})
        time.sleep(.15)
        trace, jump = levels(h, anchor_frame, frame_at(time.perf_counter()))
        def errors(delay):
            values = []
            for point in trace:
                preceding = [u for u in updates if u['frameAfter'] <= point['frame']+240-delay]
                values.append(abs(point['db']-(preceding[-1]['db'] if preceding else 0)))
            return values
        delay = min(range(0, 2401, 24), key=lambda d: statistics.mean(errors(d)))
        residual = errors(delay)
        round_trips = [u['frameAfter']-u['frameBefore'] for u in updates]
        slowest = max(range(len(updates)), key=round_trips.__getitem__)
        measurements = {'followDelaySamples': delay, 'followDelayMs': delay/48,
                        'levelErrorDb': summary(residual), 'updates': updates, 'outputLevels': trace,
                        'requestRoundTripFrames': summary(round_trips),
                        'requestRoundTripMs': summary([frames/48 for frames in round_trips]),
                        'slowestUpdateIndex': slowest, 'slowestUpdate': updates[slowest]}
        assert delay <= 1920, ('Follow delay exceeds one block plus smoothing', measurements)
        assert statistics.mean(residual) < .8 and max(residual) < 2, measurements
        assert h.read('test.midi.capture')['droppedEvents'] == 0
        # Measurement has ended. A MIDI idle timeout can commit its gesture
        # between the revision read and stop request. Retry that exact optimistic
        # concurrency conflict, retaining every response and all timing samples.
        stop_requests = []
        for _ in range(3):
            revision = h.read()['revision']
            response = h.client.request('transport.stop', expected_revision=revision)
            stop_requests.append({'expectedRevision': revision, 'response': response})
            if response['ok']:
                break
            assert response.get('error') == 'Project changed; read state again', (response, measurements)
        else:
            raise AssertionError('Stop revision conflict persisted', stop_requests, measurements)
        return {**measurements, 'workspace': str(h.workspace),
                'maxAdjacentSampleDelta': jump, 'meanLevelErrorDb': statistics.mean(residual), 'maxLevelErrorDb': max(residual),
                'updates': updates, 'outputLevels': trace, 'diagnostics': h.read('test.midi.capture'), 'stopRequests': stop_requests}


def callback_direct(exe):
    with native_host(exe, inputs=True, test_midi=True, audio_config={}) as h:
        track = setup_signal(h)
        mapping(h, target(track), min=-24, max=0, takeover='jump')
        anchor_time, anchor_frame = clock_anchor(h)
        inject(h, {'bytes': [176, 7, 0], 'delayMs': 40})
        started = time.perf_counter()
        h.client.call('test.midi.block_message', {'milliseconds': 250})
        finished = time.perf_counter()
        frame_at = lambda t: anchor_frame+round((t-anchor_time)*48000)
        trace, jump = levels(h, frame_at(started+.12), frame_at(finished-.04))
        assert trace and all(abs(p['db']+24) < .1 for p in trace), ('MIDI sound waited for message thread', trace)
        return {'workspace': str(h.workspace), 'messageThreadBlockedMs': 250, 'duringBlockLevels': trace,
                'maxAdjacentSampleDelta': jump}


def latency_contract(exe):
    from test_fader_live import live, target as fader_target
    from realtime_latency import observations, distribution
    result = {}
    for source in ('fader', 'midi'):
        with native_host(exe, inputs=True, test_midi=True, audio_config={}) as h:
            track = setup_signal(h)
            if source == 'midi':
                mapping(h, target(track), min=-24, max=0, takeover='jump')
            h.client.call('test.midi.latency_start', {'trackId': track})
            values = [-24 + raw / 127 * 24 for raw in (32, 96, 16, 112, 64)]
            revision = h.read()['revision']
            gesture = 'probe-contract'
            if source == 'fader': live(h, gesture, 'begin', fader_target(track), revision=revision)
            for raw, value in zip((32, 96, 16, 112, 64), values):
                if source == 'midi': inject(h, (176, 7, raw))
                else: live(h, gesture, 'update', value=value, revision=revision)
                time.sleep(.03)
            capture = h.read('test.midi.latency')
            delay = observations(capture, source, values)
            assert [r['deviceBlockFrame'] for r in capture['updates']] == sorted(r['deviceBlockFrame'] for r in capture['updates']), capture
            result[source] = dict(capture=capture, delayMs=distribution(delay), workspace=str(h.workspace))
            if source == 'fader': live(h, gesture, 'end', value=values[-1], revision=revision)
    return result


def internal_realtime_case(exe, source):
    from test_fader_live import live, target as fader_target
    from realtime_latency import observations, distribution
    with native_host(exe, inputs=True, test_midi=True, audio_config={}) as h:
        track = setup_signal(h)
        if source == 'midi': mapping(h, target(track), min=-24, max=0, takeover='jump')
        revision = h.read()['revision']
        gesture = 'internal-latency'
        if source == 'fader': live(h, gesture, 'begin', fader_target(track), revision=revision)
        h.client.call('test.midi.latency_start', {'trackId': track})
        before = metrics(h)
        expected = []
        capture = None
        for index in range(120):
            # This collection has no wall-clock deadline to catch up to. Wait
            # for the previous actual application, then dither its next ingress
            # phase over the 10 ms callback. The separate 60 Hz output-pressure
            # fixture keeps its original sender and every original assertion.
            time.sleep(((index * 7 + 3) % 11) / 1000)
            raw = 16 + (index * 37) % 112
            value = -24 + raw / 127 * 24
            expected.append(value)
            if source == 'midi': inject(h, (176, 7, raw))
            else: live(h, gesture, 'update', value=value, revision=revision)
            deadline = time.monotonic() + 1
            while True:
                capture = h.read('test.midi.latency')
                assert capture['dropped'] == 0, capture
                if len(capture['updates']) == len(expected):
                    row = capture['updates'][-1]
                    if row['status'] == 'applied': break
                    assert row['status'] != 'superseded', ('Internal collection update coalesced', capture)
                assert time.monotonic() < deadline, ('Internal collection application missing', capture)
                time.sleep(.002)
        delays = observations(capture, source, expected)
        after = metrics(h)
        result = dict(workspace=str(h.workspace), internalCapture=capture, internalLatencyMs=delays,
                      internalDelayMs=distribution(delays),
                      inputPacing='application acknowledgement then deterministic 0..10 ms phase dither; no catch-up',
                      callbackOverruns=after['callbackOverruns']-before['callbackOverruns'],
                      captureOverflows=after['captureOverflows'])
        assert result['callbackOverruns'] == 0 and result['captureOverflows'] == 0, result
        if source == 'fader': live(h, gesture, 'end', value=expected[-1], revision=revision)
        h.edit('transport.stop')
        return result


def realtime(exe, *, destination=None):
    rounds = []
    destination = destination or ROOT/'.runtime/midi-latency-pairs.json'
    destination.write_text('[]', encoding='utf8')
    for index in range(10):
        order = ('midi', 'fader') if index % 2 == 0 else ('fader', 'midi')
        pair = {'round': index+1, 'order': order}
        pair['internal'] = {}
        rounds.append(pair)
        for name in order:
            try:
                pair[name] = midi_realtime_case(exe) if name == 'midi' else realtime_case(exe)
                pair['internal'][name] = internal_realtime_case(exe, name)
            except Exception as error:
                pair['failure'] = dict(path=name, diagnostics=failure_diagnostics(error), error=traceback.format_exc())
                destination.write_text(json.dumps(rounds, ensure_ascii=False, indent=2), encoding='utf8')
                raise
            destination.write_text(json.dumps(rounds, ensure_ascii=False, indent=2), encoding='utf8')
        pair['differenceMs'] = pair['internal']['midi']['internalDelayMs']['median']-pair['internal']['fader']['internalDelayMs']['median']
        destination.write_text(json.dumps(rounds, ensure_ascii=False, indent=2), encoding='utf8')
        print('PAIR', index+1, 'MIDI', pair['internal']['midi']['internalDelayMs']['median'], 'fader', pair['internal']['fader']['internalDelayMs']['median'],
              'difference', round(pair['differenceMs'], 3), flush=True)
    midi = [v for r in rounds for v in r['internal']['midi']['internalLatencyMs']]
    fader = [v for r in rounds for v in r['internal']['fader']['internalLatencyMs']]
    differences = [r['differenceMs'] for r in rounds]
    result = {'rounds': rounds, 'midiMedianMs': statistics.median(midi), 'faderMedianMs': statistics.median(fader),
              'midiDelayMs': summary(midi), 'faderDelayMs': summary(fader),
              'slowestMidiRound': max(rounds, key=lambda r: r['internal']['midi']['internalDelayMs']['max']),
              'allowedMedianExtraMs': 1, 'pairedDifferenceMs': {**summary(differences), 'min': min(differences), 'mean': statistics.mean(differences),
                  'negativeCount': sum(v < 0 for v in differences), 'zeroCount': sum(v == 0 for v in differences),
                  'positiveCount': sum(v > 0 for v in differences)}, 'sampleRate': 48000,
              'clock': 'host high-resolution ticks; no Python-to-audio clock mapping',
              'endToEndRole': '40 ms output-follow check only'}
    from realtime_latency import compare
    result['internalComparison'] = compare(midi, fader)
    return result


CASES = {'guard': guard, 'learn': learn, 'resolution': resolution, 'pickup': pickup,
         'focus_persistence': focus_persistence, 'automation': automation, 'plugins': plugins, 'recording': recording,
         'callback_direct': callback_direct, 'latency_contract': latency_contract, 'realtime': realtime}


from realtime_lock import realtime_suite


@realtime_suite('latency_contract', 'realtime')
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--only', help='Comma-separated cases')
    args = parser.parse_args()
    report = {'executableSha256': hashlib.sha256(args.exe.read_bytes()).hexdigest(), 'stageA': {'passed': False, 'cases': {}},
              'stageB': {'passed': False, 'status': 'not_started'}, 'realHardware': 'not_tested'}
    if REPORT.exists():
        previous = json.loads(REPORT.read_text(encoding='utf8'))
        if previous.get('executableSha256') == report['executableSha256']:
            report = previous
    if not args.only:
        report['stageA'] = {'passed': False, 'cases': {}, 'executableSha256': report['executableSha256']}
    names = args.only.split(',') if args.only else list(CASES)
    failed = False
    for name in names:
        print('START', name, flush=True)
        start = time.monotonic()
        try:
            value = CASES[name](args.exe)
            report['stageA']['cases'][name] = {'passed': True, 'seconds': time.monotonic()-start, 'result': value}
            print('PASS', name, flush=True)
        except Exception as failure:
            error = traceback.format_exc()
            report['stageA']['cases'][name] = {'passed': False, 'seconds': time.monotonic()-start, 'error': error,
                                             'diagnostics': failure_diagnostics(failure)}
            print(error, flush=True)
            failed = True
        report['stageA']['passed'] = all(report['stageA']['cases'].get(n, {}).get('passed', False) for n in CASES)
        REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
