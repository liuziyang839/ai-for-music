"""P1 mode contract against private headless hosted-input processes."""
from __future__ import annotations

import argparse
from functools import partial
import hashlib
import json
from pathlib import Path
import time
import traceback
import uuid
import math
import os
from unittest.mock import patch

from test_v3 import ROOT, native_host, wait_until
from test_fader_live import live, target, clock_anchor


def mode_contract(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Modes'})['trackId']
        assert h.track(track)['automationMode'] == 'read'
        for mode in ('off', 'read', 'touch', 'latch', 'write'):
            result = h.edit('track.automation_mode', {'trackIds': [track], 'mode': mode})
            assert result[0]['mode'] == mode, result
            assert h.track(track)['automationMode'] == mode
            assert all(p['mode'] == mode for p in h.read('automation.params', {'trackId': track}))
        h.edit('project.save')
        h.edit('project.open', {'path': h.read()['projectPath']})
        assert h.track(track)['automationMode'] == 'write'
        return {'workspace': str(h.workspace), 'modes': 5, 'persisted': True}


def gesture_contract(exe, mode):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': mode})['trackId']
        points = [{'beat': 0, 'value': .5}, {'beat': 20, 'value': .5}]
        h.edit('automation.set', {'trackId': track, 'param': 'volume', 'points': points})
        h.edit('track.automation_mode', {'trackId': track, 'mode': mode})
        before = h.track(track)['automation']
        h.edit('transport.play')
        time.sleep(.2)
        revision = h.read()['revision']
        gesture = uuid.uuid4().hex
        live(h, gesture, 'begin', target(track), revision=revision)
        for i in range(12):
            live(h, gesture, 'update', value=-12-i, revision=revision)
            time.sleep(.02)
        end_reply = live(h, gesture, 'end', value=-23, revision=revision)
        # Transport snapshots use a 50 Hz display-position cache. The live
        # reply uses the same audio-context clock as the automation writer.
        release = end_reply['automationTimeSeconds'] * 2
        release_snapshot = h.read()['positionBeats']
        time.sleep(.2)
        h.edit('transport.stop')
        after = h.track(track)['automation']
        if mode in ('off', 'read'):
            assert after == before, (mode, after)
        else:
            assert after != before, (mode, after)
            lane = next(x for x in after if x['param'] == 'volume')
            assert len(lane['points']) < 60, lane
            written = [x for x in lane['points'] if x['value'] != .5]
            assert written, lane
            if mode == 'touch':
                assert release - .02 <= max(x['beat'] for x in written) <= release + .02, (release, written)
            else:
                assert max(x['beat'] for x in written) > release + .2, (release, written)
            h.edit('edit.undo')
            assert h.track(track)['automation'] == before, 'One undo must restore the entire pass'
            h.edit('edit.redo')
            assert h.track(track)['automation'] == after
        return {'workspace': str(h.workspace), 'mode': mode, 'before': before, 'after': after,
                'releaseBeat': release, 'releaseSnapshotBeat': release_snapshot}


def fixture_trigger_contract(exe):
    from test_isolation_phase1 import scan, parameter
    trace = ROOT/'.runtime'/('gesture-'+uuid.uuid4().hex+'.jsonl')
    with patch.dict(os.environ, {'AFM_GESTURE_TRACE': str(trace)}), native_host(exe, inputs=True, audio_config={}) as h:
        fixture = ROOT/'build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3'
        desc = scan(h, fixture, 'AFM Crash Test')
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Held gesture trigger'})['trackId']
        instance = h.edit('plugin.load', {'trackId': track, 'pluginId': desc['id'],
                                         'isolationMode': 'per_instance'})['instanceId']
        trigger = parameter(h, instance, 'Gesture Test')

        def events():
            return [json.loads(line) for line in trace.read_text(encoding='utf-8-sig').splitlines()] if trace.exists() else []

        for cycle in range(2):
            h.edit('plugin.parameter_set', {'instanceId': instance, 'parameterId': trigger['id'], 'normalized': 1})
            wait_until(lambda: sum(row['phase'] == 'end' for row in events()) == cycle+1,
                       'Native fixture gesture did not finish')
            current = parameter(h, instance, 'Gesture Test')
            assert current['normalized'] == 1, ('Fixture reset a held trigger', current)
            time.sleep(.15)
            assert [row['phase'] for row in events()] == (['begin']+['value']*10+['end'])*(cycle+1), events()
            h.edit('plugin.parameter_set', {'instanceId': instance, 'parameterId': trigger['id'], 'normalized': 0})
            time.sleep(.09)
        return {'workspace': str(h.workspace), 'explicitTriggers': 2, 'nativeEvents': events(),
                'heldTriggerPreserved': True, 'explicitResetRearms': True}


def isolated_gesture(exe, format, isolation='per_instance', dispatch_delay_ms=0, stop_on_native_end=False):
    from test_isolation_phase1 import scan, parameter
    trace = ROOT/'.runtime'/('gesture-'+uuid.uuid4().hex+'.jsonl')
    delivery_trace = trace.with_suffix('.delivery.jsonl')
    with patch.dict(os.environ, {'AFM_GESTURE_TRACE': str(trace),
                                'AFM_GESTURE_DELIVERY_TRACE': str(delivery_trace),
                                'AFM_GESTURE_DISPATCH_DELAY_MS': str(dispatch_delay_ms)}), native_host(exe, inputs=True, audio_config={}) as h:
        fixture = ROOT/('build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3' if format == 'vst3'
                        else 'build/AFMCrashTest_artefacts/Release/VST/AFM Crash Test.dll')
        desc = scan(h, fixture, 'AFM Crash Test')
        track = h.edit('track.add', {'kind': 'audio', 'name': format})['trackId']
        instance = h.edit('plugin.load', {'trackId': track, 'pluginId': desc['id'], 'isolationMode': isolation})['instanceId']
        gain = parameter(h, instance, 'Gain')
        trigger = parameter(h, instance, 'Gesture Test')
        param = instance + ':' + gain['id']
        h.edit('automation.set', {'trackId': track, 'param': param,
                                 'points': [{'beat': 0, 'value': .5}, {'beat': 20, 'value': .5}]})
        h.edit('track.automation_mode', {'trackId': track, 'mode': 'touch'})
        if stop_on_native_end:
            h.edit('transport.loop', {'startBeat': 0, 'endBeat': 1, 'enabled': True})
        before = h.track(track)['automation']
        h.edit('transport.play')
        time.sleep(.2)
        if stop_on_native_end:
            # Keep the fixture trigger asserted until its first native gesture
            # ends. Clearing a Touch trigger curve can release it before the
            # fixture's next 30 ms timer callback observes the value.
            h.edit('automation.set', {'trackId': track, 'param': instance+':'+trigger['id'],
                                     'points': [{'beat': 0, 'value': 1}, {'beat': 20, 'value': 1}]})
            before = h.track(track)['automation']
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                if trace.exists() and '"phase":"end"' in trace.read_text(encoding='utf-8-sig'):
                    break
                time.sleep(.001)
            else:
                raise AssertionError('Native fixture gesture did not finish')
            pending_end = not delivery_trace.exists() or '"phase": "end"' not in delivery_trace.read_text(encoding='utf-8-sig')
            assert pending_end, 'Stop regression requires an end still pending in IPC'
        else:
            revision = h.read()['revision']; key = uuid.uuid4().hex
            live(h, key, 'begin', {'method': 'plugin.parameter_set', 'params': {'instanceId': instance, 'parameterId': trigger['id']}}, revision=revision)
            live(h, key, 'update', value=1, revision=revision)
            time.sleep(.07)
            live(h, key, 'end', value=1, revision=revision)
            time.sleep(.8)
        h.edit('transport.stop')
        lane = next(x for x in h.track(track)['automation'] if x['param'] == param)
        assert 4 <= len(lane['points']) <= 30, lane
        assert len({(p['beat'], p['value']) for p in lane['points']}) == len(lane['points']), lane
        assert min(x['value'] for x in lane['points']) <= .301, lane
        assert max(x['value'] for x in lane['points']) <= .501, lane
        events = [json.loads(line) for line in trace.read_text(encoding='utf-8-sig').splitlines()]
        assert [e['phase'] for e in events] == ['begin'] + ['value']*10 + ['end'], events
        errors = []
        for event in events[1:-1]:
            assert event['sample'] >= 0 if stop_on_native_end else event['sample'] > 0, event
            crossings = []
            for a, b in zip(lane['points'], lane['points'][1:]):
                if a['value'] > b['value'] and b['value']-1e-6 <= event['value'] <= a['value']+1e-6:
                    fraction = (a['value']-event['value'])/(a['value']-b['value'])
                    crossings.append((a['beat']+(b['beat']-a['beat'])*fraction)/2)
            if stop_on_native_end:
                # A loop-start knot can be followed by a flat hold, with its
                # incoming segment at the opposite end of the loop.
                crossings.extend(p['beat']/2 for p in lane['points']
                                 if abs(p['value']-event['value']) <= 1e-6)
            assert crossings, (event, lane)
            errors.append(min(abs(t-event['sample']/48000) for t in crossings))
        assert max(errors) <= .010001, ('Plugin-origin write time exceeds one block', errors, events, lane)
        delivery = []
        if isolation == 'per_instance':
            diagnostics = h.read('plugin.isolation.status', {'instanceId': instance})['audioDiagnostics']
            assert diagnostics['parameterEventsDropped'] == 0, diagnostics
            delivery = [json.loads(line) for line in delivery_trace.read_text(encoding='utf-8-sig').splitlines()]
            assert [e['phase'] for e in delivery] == ['begin'] + ['value']*10 + ['end'], delivery
            if dispatch_delay_ms:
                assert diagnostics['parameterEventDispatchDelayMs'] == dispatch_delay_ms, diagnostics
                assert max(e['arrivalSeconds']-e['sourceSeconds'] for e in delivery) >= .06, delivery
        after = h.track(track)['automation']
        h.edit('edit.undo')
        assert h.track(track)['automation'] == before
        h.edit('edit.redo')
        assert h.track(track)['automation'] == after
        return {'workspace': str(h.workspace), 'format': format, 'isolation': isolation,
                'nativePluginOriginGesture': True, 'lane': lane, 'nativeEvents':events,
                'maxTimingErrorSeconds':max(errors), 'timingErrorsSeconds': errors, 'blockSeconds':.01,
                'dispatchDelayMs': dispatch_delay_ms, 'deliveryEvents': delivery,
                'stoppedWithPendingNativeEnd': stop_on_native_end}


def quality_contract(exe):
    from bisect import bisect_right
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Curve quality'})['trackId']
        h.edit('automation.set', {'trackId': track, 'param': 'pan',
                                'points': [{'beat': 0, 'value': .5}, {'beat': 20, 'value': .5}]})
        h.edit('track.automation_mode', {'trackId': track, 'mode': 'touch'})
        h.edit('transport.play')
        time.sleep(.15)
        revision = h.read()['revision']
        key = uuid.uuid4().hex
        live(h, key, 'begin', target(track, 'track.pan'), revision=revision)
        samples = []
        for i in range(81):
            value = -.6 + 1.2 * i / 80
            reply = live(h, key, 'update', value=value, revision=revision)
            samples.append((reply['automationTimeSeconds'], (value+1)/2))
            time.sleep(.02)
        live(h, key, 'end', value=.6, revision=revision)
        time.sleep(.1)
        h.edit('transport.stop')
        points = next(x['points'] for x in h.track(track)['automation'] if x['param'] == 'pan')
        assert len(points) <= 35, ('Point limit', len(points), points)
        assert len({(p['beat'], p['value']) for p in points}) == len(points), ('Duplicate points', points)
        stamps = [p['beat']/2 for p in points]
        def reconstructed(t):
            i = max(0, min(len(points)-2, bisect_right(stamps, t)-1))
            a, b = points[i:i+2]
            return a['value'] + (b['value']-a['value'])*(t-stamps[i])/max(1e-12, stamps[i+1]-stamps[i])
        errors = [abs(reconstructed(t)-v) for t,v in samples[1:-1]]
        assert max(errors) <= .004, ('Reconstruction error', max(errors), points, samples)
        # Midpoints exercise straight interpolation, catching inserted hold-then-jump anchors.
        midpoint_errors = [abs(reconstructed((a[0]+b[0])/2)-(a[1]+b[1])/2)
                           for a,b in zip(samples[1:-2], samples[2:-1])]
        assert max(midpoint_errors) <= .004, ('Staircase', max(midpoint_errors))
        return {'workspace': str(h.workspace), 'inputCount': len(samples), 'pointCount': len(points),
                'maxNormalizedError': max(errors), 'maxMidpointError': max(midpoint_errors),
                'errorLimit': .004, 'pointLimit': 35, 'samples': samples, 'points': points}


def targets_contract(exe):
    from test_isolation_phase1 import scan, parameter
    from test_track_macros import configure, mapping
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'All targets'})['trackId']
        returned = h.edit('track.add', {'kind': 'return', 'name': 'Return'})['trackId']
        h.edit('routing.send_set', {'trackId': track, 'returnId': returned, 'db': -18})
        fixture = scan(h, ROOT/'build/AFMCrashTest_artefacts/Release/VST3/AFM Crash Test.vst3', 'AFM Crash Test')
        instance = h.edit('plugin.load', {'trackId': track, 'pluginId': fixture['id'], 'isolationMode': 'in_process'})['instanceId']
        gain = parameter(h, instance, 'Gain')
        eq = h.edit('plugin.builtin', {'trackId': track, 'type': 'eq'})['instanceId']
        macro = configure(h, track, 'Macro', [mapping(eq, 'High-pass gain', .1, .9)])
        send = next(p['param'] for p in h.read('automation.params', {'trackId': track}) if p['param'].startswith('send:'))
        entries = [('volume', target(track), -18), ('pan', target(track, 'track.pan'), .6),
                   (send, target(track, 'routing.send_set', returnId=returned), -24),
                   (instance+':'+gain['id'], {'method': 'plugin.parameter_set', 'params': {'instanceId': instance, 'parameterId': gain['id']}}, .3),
                   ('macro:'+macro, {'method': 'macro.set', 'params': {'trackId': track, 'macroId': macro}}, .8)]
        results = {}
        for mode in ('off', 'read', 'touch', 'latch', 'write'):
            for lane, _, _ in entries:
                h.edit('automation.set', {'trackId': track, 'param': lane, 'points': [{'beat': 0, 'value': .5}, {'beat': 20, 'value': .5}]})
            h.edit('transport.seek', {'beat': 0})
            h.edit('track.automation_mode', {'trackId': track, 'mode': mode})
            before = h.track(track)['automation']
            h.edit('transport.play'); time.sleep(.1)
            timings = []
            for lane, destination, value in entries:
                rev = h.read()['revision']; key = uuid.uuid4().hex
                live(h, key, 'begin', destination, revision=rev)
                reply = live(h, key, 'update', value=value, revision=rev)
                normalized = next(p['value'] for p in h.read('automation.params', {'trackId': track}) if p['param'] == lane)
                timings.append((lane, reply['automationTimeSeconds'], normalized))
                time.sleep(.04)
                live(h, key, 'end', value=value, revision=rev)
            time.sleep(.1); h.edit('transport.stop')
            after = h.track(track)['automation']
            if mode in ('off', 'read'):
                assert before == after, (mode, before, after)
            else:
                old = {p['param']: p['points'] for p in before}
                assert all(p['points'] != old[p['param']] for p in after if p['param'] in old), (mode, after)
                time_errors = []
                for lane, stamp, value in timings:
                    points = next(p['points'] for p in after if p['param'] == lane)
                    matches = [abs(p['beat']/2-stamp) for p in points if abs(p['value']-value) < 1e-6]
                    assert matches and min(matches) <= .010001, ('Write timing exceeds 480 samples', mode, lane, stamp, value, points)
                    time_errors.append(min(matches))
                h.edit('edit.undo'); assert h.track(track)['automation'] == before
                h.edit('edit.redo'); assert h.track(track)['automation'] == after
            results[mode] = {'targetCount': len(entries), 'lanes': after,
                             'maxTimingErrorSeconds': max(time_errors) if mode not in ('off','read') else None,
                             'blockSeconds': .01}
        return results


def restrictions_contract(exe):
    from test_track_macros import configure, mapping
    from test_isolation_phase1 import source_file
    from integration import wait_for_job
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', {'kind': 'audio', 'name': 'Restrictions'})['trackId']
        path = h.workspace/'freeze.wav'; source_file(path, seconds=2)
        h.edit('audio.import', {'trackId': track, 'path': str(path), 'startBeat': 0})
        eq = h.edit('plugin.builtin', {'trackId': track, 'type': 'eq'})['instanceId']
        macro = configure(h, track, 'Restricted macro', [mapping(eq, 'High-pass gain', .2, .8)])
        mapped = next(p for p in h.read('automation.params', {'trackId': track}) if p['param'] == eq+':High-pass gain')
        assert not mapped['writable'] and '宏' in mapped['restriction'], mapped
        def reject(destination, hint):
            before = h.read()
            response = h.client.request('parameter.live', {'gestureId': uuid.uuid4().hex, 'phase': 'begin', 'target': destination}, expected_revision=before['revision'])
            assert not response['ok'] and hint in response['error'], response
            after = h.read()
            assert all(before[k] == after[k] for k in ('tracks','revision','undo','redo'))
            return response['error']
        mapped_error = reject({'method':'plugin.parameter_set','params':{'instanceId':eq,'parameterId':'High-pass gain'}}, '宏')
        wait_for_job(h.client, h.edit('track.freeze', {'trackId':track})['jobId'])
        assert not h.read('macro.get', {'trackId':track})['editable']
        locked = next(p for p in h.read('automation.params', {'trackId':track}) if p['param']=='macro:'+macro)
        assert not locked['writable'] and '解冻' in locked['restriction'], locked
        frozen_error = reject({'method':'macro.set','params':{'trackId':track,'macroId':macro}}, '解冻')
        h.edit('track.automation_mode', {'trackId':track,'mode':'touch'})
        before = h.track(track)['automation']
        h.edit('transport.play'); time.sleep(.1)
        key=uuid.uuid4().hex; revision=h.read()['revision']
        live(h,key,'begin',target(track),revision=revision)
        live(h,key,'update',value=-18,revision=revision); time.sleep(.08)
        live(h,key,'end',value=-18,revision=revision)
        h.edit('transport.stop')
        assert h.track(track)['automation'] != before, 'Frozen pre-fader tracks retain editable mixer automation'
        h.edit('edit.undo'); assert h.track(track)['automation'] == before
        return {'workspace':str(h.workspace),'mappedError':mapped_error,'frozenMacroError':frozen_error,'frozenMixerWritable':True}


def short_contract(exe):
    with native_host(exe, inputs=True, audio_config={}) as h:
        track = h.edit('track.add', {'kind':'audio','name':'Short and cancel'})['trackId']
        h.edit('track.automation_mode', {'trackId':track,'mode':'touch'})
        before = h.track(track)['automation']
        h.edit('transport.play'); time.sleep(.15)
        revision=h.read()['revision']; key=uuid.uuid4().hex
        live(h,key,'begin',target(track,'track.pan'),revision=revision)
        live(h,key,'update',value=.7,revision=revision)
        live(h,key,'end',value=.7,revision=revision)
        first=h.track(track)['automation']
        assert any(abs(p['value']-.85)<1e-6 for lane in first for p in lane['points']), first
        time.sleep(.1); key=uuid.uuid4().hex; revision=h.read()['revision']
        live(h,key,'begin',target(track,'track.pan'),revision=revision)
        live(h,key,'update',value=-.8,revision=revision)
        time.sleep(.04)
        live(h,key,'cancel',revision=revision)
        assert h.track(track)['automation']==first, 'Cancel restores only the latest segment'
        h.edit('transport.stop'); h.edit('edit.undo')
        assert h.track(track)['automation']==before
        h.edit('edit.redo'); assert h.track(track)['automation']==first
        return {'workspace':str(h.workspace),'shortGestureRecorded':True,'cancelPreservesEarlierSegment':True}


def loop_contract(exe):
    result = {}
    for mode in ('touch', 'latch', 'write'):
        with native_host(exe, inputs=True, audio_config={}) as h:
            track = h.edit('track.add', {'kind': 'audio', 'name': mode})['trackId']
            h.edit('automation.set', {'trackId': track, 'param': 'volume',
                                     'points': [{'beat': 0, 'value': .5}, {'beat': 20, 'value': .5}]})
            h.edit('track.automation_mode', {'trackId': track, 'mode': mode})
            h.edit('transport.loop', {'startBeat': 0, 'endBeat': 2, 'enabled': True})
            before = h.track(track)['automation']
            h.edit('transport.play')
            time.sleep(.2)
            revision = h.read()['revision']
            gesture = uuid.uuid4().hex
            live(h, gesture, 'begin', target(track), revision=revision)
            live(h, gesture, 'update', value=-24, revision=revision)
            time.sleep(2.5)
            live(h, gesture, 'end', value=-24, revision=revision)
            time.sleep(.2)
            h.edit('transport.stop')
            after = h.track(track)['automation']
            lane = next(x for x in after if x['param'] == 'volume')
            assert len(lane['points']) < 40, lane
            assert any(x['beat'] < .1 and x['value'] < .4 for x in lane['points']), lane
            assert any(1.9 < x['beat'] <= 2.001 and x['value'] < .4 for x in lane['points']), lane
            assert all(0 <= x['beat'] <= 2.101 or x['beat'] == 20 for x in lane['points']), lane
            h.edit('edit.undo')
            assert h.track(track)['automation'] == before
            h.edit('edit.redo')
            assert h.track(track)['automation'] == after
            result[mode] = {'workspace': str(h.workspace), 'lane': lane, 'minimumLoops': 2}
    return result


def audio_contract(exe):
    from test_fader_live import setup_signal, levels
    from test_pdc import metrics, RATE
    from test_v3 import rms
    import math
    def window_start(h):
        anchor = clock_anchor(h)
        sampled_at = time.perf_counter()
        # The metrics file can contain an old callback/QPC pair. Project that
        # pair to now, then start at a whole block, rather than replaying its
        # old frame number as the beginning of a new measurement window.
        frame_now = anchor[1] + (sampled_at-anchor[0])*RATE
        return math.ceil(frame_now/480)*480, anchor, sampled_at
    result = {}
    for mode in ('off', 'read', 'touch', 'latch', 'write'):
        with native_host(exe, inputs=True, audio_config={}) as h:
            track = setup_signal(h)
            h.edit('transport.stop')
            h.edit('track.gain', {'trackId': track, 'db': -12})
            normal = next(x['value'] for x in h.read('automation.params', {'trackId': track}) if x['param'] == 'volume')
            h.edit('automation.set', {'trackId': track, 'param': 'volume',
                                     'points': [{'beat': 0, 'value': normal}, {'beat': 80, 'value': normal}]})
            h.edit('track.automation_mode', {'trackId': track, 'mode': mode})
            h.edit('transport.seek', {'beat': 0})
            h.edit('transport.play')
            time.sleep(.2)
            transition_first = metrics(h)['frames']
            revision = h.read()['revision']
            gesture = uuid.uuid4().hex
            live(h, gesture, 'begin', target(track), revision=revision)
            update_started = time.perf_counter()
            live(h, gesture, 'update', value=-24, revision=revision)
            update_finished = time.perf_counter()
            time.sleep(.15)
            first, hold_anchor, anchor_read_at = window_start(h)
            start_seconds = h.read()['positionSeconds']
            # Measure an actual 150 ms capture window. Repeated reads of the
            # 100 ms metrics cache can return the same frame under UI stalls.
            last = first + round(.15 * RATE)
            during, jump = levels(h, first, last)
            diagnostics = dict(mode=mode, during=during, firstFrame=first, lastFrame=last,
                updateStarted=update_started, updateFinished=update_finished,
                updateRoundTripMs=(update_finished-update_started)*1000,
                anchorFrame=hold_anchor[1],anchorAfterUpdateMs=(hold_anchor[0]-update_finished)*1000,
                windowStartAfterUpdateMs=(hold_anchor[0]+(first-hold_anchor[1])/RATE-update_finished)*1000,
                sampledAnchorAgeMs=(anchor_read_at-hold_anchor[0])*1000,
                maximumDuringErrorDb=max(abs(x['db']+24) for x in during))
            if not all(abs(x['db'] + 24) < .1 for x in during):
                error = AssertionError('Automation hold audio gate')
                error.measurements = diagnostics
                raise error
            live(h, gesture, 'end', value=-24, revision=revision)
            time.sleep(.2)
            first, _, _ = window_start(h)
            last = first + round(.15 * RATE)
            after, release_jump = levels(h, first, last)
            _, transition_jump = levels(h, transition_first, last)
            expected = -12 if mode in ('read', 'touch') else -24
            assert all(abs(x['db'] - expected) < .1 for x in after), (mode, after)
            h.edit('transport.stop')
            # Read the just-recorded curve through the real offline renderer.
            if mode in ('touch', 'latch', 'write'):
                h.edit('track.automation_mode', {'trackId': track, 'mode': 'read'})
                _, (rate, samples) = h.render(4)
                a, b = round(start_seconds * rate), round((start_seconds + .08) * rate)
                db = 20 * math.log10(rms(samples[1][a:b]) / rms(samples[0][a:b]))
                assert abs(db + 24) < .15, (mode, db)
            else:
                db = None
            result[mode] = {'workspace': str(h.workspace), 'duringDb': sum(x['db'] for x in during)/len(during),
                            'afterReleaseDb': sum(x['db'] for x in after)/len(after), 'renderDb': db,
                            'maxAdjacentSampleDelta': max(jump, release_jump, transition_jump), 'sampleJumpThreshold': .004,
                            'holdDiagnostics': diagnostics}
    return result


from realtime_lock import realtime_suite


@realtime_suite()
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--only', default='contract,off,read,touch,latch,write,loop,audio,vst3,vst2,in_process_vst3,in_process_vst2,quality,targets,restrictions,short,delayed_vst3,delayed_vst2,stop_vst3,stop_vst2,fixture_trigger')
    args = parser.parse_args()
    cases = {name: partial(gesture_contract, args.exe, name)
             for name in ('off', 'read', 'touch', 'latch', 'write')}
    cases.update({
        'contract': partial(mode_contract, args.exe),
        'loop': partial(loop_contract, args.exe),
        'audio': partial(audio_contract, args.exe),
        'vst3': partial(isolated_gesture, args.exe, 'vst3'),
        'vst2': partial(isolated_gesture, args.exe, 'vst2'),
        'in_process_vst3': partial(isolated_gesture, args.exe, 'vst3', 'in_process'),
        'in_process_vst2': partial(isolated_gesture, args.exe, 'vst2', 'in_process'),
        'quality': partial(quality_contract, args.exe),
        'targets': partial(targets_contract, args.exe),
        'restrictions': partial(restrictions_contract, args.exe),
        'short': partial(short_contract, args.exe),
        'delayed_vst3': partial(isolated_gesture, args.exe, 'vst3', dispatch_delay_ms=75),
        'delayed_vst2': partial(isolated_gesture, args.exe, 'vst2', dispatch_delay_ms=75),
        'stop_vst3': partial(isolated_gesture, args.exe, 'vst3', dispatch_delay_ms=250, stop_on_native_end=True),
        'stop_vst2': partial(isolated_gesture, args.exe, 'vst2', dispatch_delay_ms=250, stop_on_native_end=True),
        'fixture_trigger': partial(fixture_trigger_contract, args.exe),
    })
    report = {'executableSha256': hashlib.sha256(args.exe.read_bytes()).hexdigest(),
              'cases': {}, 'passed': False}
    for name in args.only.split(','):
        print('START', name, flush=True)
        try:
            result = cases[name]()
            result['passed'] = True
        except Exception as error:
            result = {'passed': False, 'error': traceback.format_exc()}
            if hasattr(error, 'measurements'):
                result['measurements'] = error.measurements
        report['cases'][name] = result
        print('DONE', name, result['passed'], flush=True)
    report['passed'] = all(case['passed'] for case in report['cases'].values())
    (ROOT/'.runtime/automation-modes.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    raise SystemExit(0 if report['passed'] else 1)


if __name__ == '__main__':
    main()
