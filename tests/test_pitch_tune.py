"""Headless Pitch Tune acceptance. All host audio uses the synthetic device."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import json
import math
import os
from pathlib import Path
import time
import traceback

from eval import pitch_tune as evaluation
from eval.pitch_tune import RATE, np, sf
from realtime_lock import realtime_suite
from test_pdc import add_track, capture_blocks, measure_pair, metrics, offline
from test_sample_editor import wait_for_memory
from test_v3 import ROOT, assert_hardware_midi_isolated, native_host, wait_until

EXE = ROOT / 'app/AIForMusic.exe'
TYPE = 'afm_pitch_tune'


@contextmanager
def hosted():
    wait_for_memory()
    with native_host(EXE, inputs=True, audio_config={}) as host:
        devices = host.read('audio.devices')
        assert_hardware_midi_isolated(devices)
        assert devices['current']['type'] == 'Hosted Device' and devices['current']['isVirtual'], devices
        yield host


def insert(host, track):
    return host.edit('plugin.builtin', dict(trackId=track, type=TYPE))['instanceId']


def source(host):
    track = host.edit('track.add', dict(name='MIDI targets', kind='instrument', instrument=False))['trackId']
    notes = [dict(pitch=57 + i * 2, startBeat=i * 2, lengthBeats=2, velocity=100) for i in range(2)]
    host.edit('midi.add', dict(trackId=track, startBeat=0, lengthBeats=4, notes=notes))
    return track


def set_param(host, instance, parameter, normalized):
    return host.edit('plugin.parameter_set', dict(instanceId=instance, parameterId=parameter, normalized=normalized))


def setup(host):
    host.edit('tempo.set', dict(bpm=120))
    host.edit('track.gain', dict(trackId='master', db=0))


def expect(condition, measurement):
    if not condition:
        error = AssertionError('Pitch Tune acceptance failed')
        error.measurement = measurement
        raise error


def state():
    with hosted() as h:
        setup(h)
        track = add_track(h, 'Vocal')
        target_track = source(h)
        instance = insert(h, track)
        device = next(device for device in h.track(track)['plugins'] if device['id'] == instance)
        assert device['builtinType'] == TYPE and device['presetKey'] == f'builtin:{TYPE}'
        assert h.edit('plugin.editor', dict(instanceId=instance))['editor'] == 'embedded'
        read = lambda id=instance: h.read('plugin.parameters', dict(instanceId=id))
        values = lambda id=instance: {row['id']: row['normalized'] for row in read(id)}
        routing = lambda id=instance: h.read('plugin.pitch_tune_get', dict(instanceId=id))['trackId']
        specs = read()
        assert len(specs) == 42 and all('minimum' in row and 'defaultValue' in row for row in specs)
        initial = values()
        assert routing() is None
        h.edit('plugin.pitch_tune_set_midi_source', dict(instanceId=instance, trackId=target_track))
        assert routing() == target_track
        h.edit('edit.undo')
        assert routing() is None
        h.edit('edit.redo')
        assert routing() == target_track
        for item in specs:
            id = item['id']
            set_param(h, instance, id, .8 if initial[id] < .5 else .2)
        expected = values()
        for id in expected:
            assert abs(expected[id] - initial[id]) > .05, (id, initial[id], expected[id])
        h.edit('edit.undo')
        assert values()['bypass.11'] == initial['bypass.11']
        h.edit('edit.redo')
        assert values() == expected
        copy = h.edit('track.duplicate', dict(trackId=track))['trackId']
        cloned = next(p['id'] for p in h.track(copy)['plugins'] if p.get('builtinType') == TYPE)
        assert values(cloned) == expected and routing(cloned) == target_track
        h.edit('preset.save', dict(kind='device', name='Pitch Tune acceptance', instanceId=instance))
        preset = h.read('preset.list')['presets'][0]['id']
        set_param(h, instance, 'mix', .4)
        h.edit('plugin.pitch_tune_set_midi_source', dict(instanceId=instance, trackId=None))
        h.edit('preset.apply', dict(presetId=preset, instanceId=instance))
        assert values() == expected and routing() == target_track
        h.edit('project.save')
        h.edit('project.open', dict(path=h.read()['projectPath']))
        assert values() == expected and routing() == target_track
        assert values(cloned) == expected and routing(cloned) == target_track
        automation = {row['param'] for row in h.read('automation.params', dict(trackId=track))}
        for id in expected:
            parameter = f'{instance}:{id}'
            assert parameter in automation
            h.edit('automation.set', dict(trackId=track, param=parameter, points=[dict(beat=0, value=0), dict(beat=4, value=1)]))
        assert all(item['automated'] for item in read())
        for beat, below in [(.1, True), (3.9, False)]:
            h.edit('transport.seek', dict(beat=beat))
            wait_until(lambda: all((row['normalized'] < .5) == below for row in read()),
                       f'Automation did not drive every parameter at beat {beat}', timeout=10)
        return dict(parameters=len(expected), automation=len(expected), routingTrackId=target_track,
                    duplicate=True, undoRedo=True, projectReopen=True, preset=True)


def timing():
    with hosted() as h:
        setup(h)
        add_track(h, 'Dry reference', 0)
        wet = add_track(h, 'Pitch tune alignment', 1)
        device = insert(h, wet)
        set_param(h, device, 'mix', 0)
        results = {}
        for quality, delay in [(False, 480), (True, 1440), (False, 480)]:
            set_param(h, device, 'latencyMode', float(quality))
            measured = measure_pair(h, expected_latency=delay)
            results[f'{quality}/{len(results)}'] = measured
            checks = [*measured['offline'], measured['realtime'], *measured['realtimeTimeline'], measured['graphLatency']]
            expect(all(len(check['expectedArrivalSamples']) == len(check['measuredArrivalSamples'])
                       and max(map(abs, check['deviationSamples']), default=0) <= 1 for check in checks), results)
        return results


def live_capture(host, length):
    host.edit('transport.seek', dict(beat=0))
    first = metrics(host)['frames']
    host.edit('transport.play')
    wait_until(lambda: metrics(host).get('frames', 0) >= first + length + RATE // 3,
               'Playback capture did not finish', timeout=length / RATE + 8)
    host.edit('transport.stop')
    final = metrics(host)
    assert final['captureOverflows'] == 0
    capture = np.zeros((2, length), dtype='f4')
    driver = final['outputLatencySamples']
    for block in capture_blocks(host, first):
        if not block[3]:
            continue
        start = block[1] - block[2] - driver
        left, right = max(0, start), min(length, start + 480)
        if left < right:
            frames = np.array(block[4:], dtype='f4').reshape(-1, 2)
            capture[:, left:right] = frames[left-start:right-start].T
    return capture


def consistency():
    with hosted() as h:
        setup(h)
        track = add_track(h, 'Vocal')
        midi_track = source(h)
        instance = insert(h, track)
        h.edit('plugin.pitch_tune_set_midi_source', dict(instanceId=instance, trackId=midi_track))
        h.edit('harmony.replace', dict(
            keys=[dict(beat=0, root=9, scale='major'), dict(beat=2, root=7, scale='major')],
            chords=[dict(startBeat=0, endBeat=2, root=9, quality='major'),
                    dict(startBeat=2, endBeat=4, root=11, quality='minor')]))
        signal = np.zeros(RATE * 2, 'f4')
        for index, pitch in enumerate((57.35, 58.68)):
            begin = (index * RATE) + RATE // 5
            original = evaluation.vowel(np.full(RATE * 3 // 4, pitch))
            signal[begin:begin+len(original)] = original
        path = h.workspace / 'test-vocal.wav'
        sf.write(path, signal, RATE, subtype='PCM_24')
        h.edit('audio.import', dict(trackId=track, startBeat=0, path=str(path)))
        set_param(h, instance, 'retuneMs', 0)
        measured = {}
        expected_sets = {'midi': ([9], [11]), 'project': ([1, 2, 4, 6, 8, 9, 11], [0, 2, 4, 6, 7, 9, 11]),
                         'chords': ([1, 4, 9], [2, 6, 11])}
        for mode, code, source_name in [(0, 3, 'midi'), (0, 1, 'project'), (0, 2, 'chords'), (1, 3, 'midi')]:
            set_param(h, instance, 'latencyMode', mode)
            set_param(h, instance, 'scaleSource', code / 3)
            after = h.read('plugin.telemetry', dict(instanceId=instance))['nextSequence']
            exported = np.asarray(offline(h), 'f4')
            captured = live_capture(h, exported.shape[1])
            delta = float(np.max(np.abs(exported - captured)))
            polled = h.read('plugin.telemetry', dict(instanceId=instance, afterSequence=after))
            items = polled['history']
            assert all(a['sequence'] + 1 == b['sequence'] for a, b in zip(items, items[1:])) and len(items) <= 400
            assert all(row['sequence'] > after for row in items)
            notes = []
            for start in (.4, 1.4):
                rows = [row for row in items if start <= row['seconds'] < start + .16 and row['inputMidi'] is not None]
                assert rows, (source_name, start, len(items))
                notes.append(rows[len(rows) // 2]['activeNotes'])
            measured[f'{source_name}/{"quality" if mode else "low"}'] = dict(
                peakDelta=delta, peakDeltaDbFS=20 * math.log10(max(delta, 1.e-16)),
                masks=notes, expectedMasks=expected_sets[source_name], points=len(items))
        expect(all(row['peakDelta'] <= 10 ** (-90 / 20) and tuple(row['masks']) == row['expectedMasks']
                   for row in measured.values()), measured)
        return measured


def quality(case, directory, corpus):
    if case == 'synthetic':
        result = evaluation.synthetic_accuracy(directory)
        expect(all(x['fraction'] >= .95 and x['maxJump'][1] <= x['maxJump'][0] and
                   all(after <= before for before, after in x['transitions']) for x in result.values()), result)
    elif case == 'controls':
        result = evaluation.controls(directory)
        distance = result['envelopeDistanceDb']
        spread = result['vibratoStdCents']
        expect(result['flexExact'] and result['bypassExact'] and result['hardChangesAudio'] and
               abs(result['humanizeCorrectionCents'][1] - result['humanizeCorrectionCents'][0]) > 5 and
               all(v is not None for v in spread) and spread[0] + 3 < spread[1] and spread[1] + 3 < spread[2] and
               distance[1] <= .8 * distance[0], result)
    elif case == 'cpu':
        result = evaluation.cpu(directory)
        expect(all(x['cpuPercent'] <= 3 and x['allocations'] == 0 and x['frees'] == 0 for x in result.values()), result)
    else:
        result = evaluation.vocadito(directory, corpus)
        expect(all(x['rpa50'] >= .90 and x['recall'] >= .90 and x['correctedFraction'] >= .95
                   for x in result['modes'].values()), result)
    return result


@realtime_suite('timing', 'consistency', 'cpu')
def main():
    import tempfile
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--only', default='state,timing,consistency,synthetic,controls,cpu')
    parser.add_argument('--corpus', type=Path, default=evaluation.CORPUS)
    parser.add_argument('--report', type=Path, default=ROOT / '.runtime/pitch-tune-acceptance.json')
    args = parser.parse_args()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    cases = dict(state=state, timing=timing, consistency=consistency)
    report = {}
    with tempfile.TemporaryDirectory(prefix='pitch-tune-test-', dir=args.report.parent) as tmp:
        for name in args.only.split(','):
            try:
                result = cases[name]() if name in cases else quality(name, Path(tmp).resolve(), args.corpus)
                report[name] = dict(ok=True, measurements=result)
            except Exception as error:
                traceback.print_exc()
                report[name] = dict(ok=False, error=traceback.format_exc(), measurements=getattr(error, 'measurement', None))
            args.report.write_text(json.dumps(dict(cases=report), indent=2), encoding='utf8')
            print(name, 'PASS' if report[name]['ok'] else 'FAIL', flush=True)
    return 0 if all(case['ok'] for case in report.values()) else 1


if __name__ == '__main__':
    os.environ.setdefault('AFM_LANE', 'pitch-tune')
    raise SystemExit(main())
