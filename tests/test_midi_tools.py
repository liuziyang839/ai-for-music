"""MIDI tools acceptance against the native command and playback entry points."""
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
from xml.etree import ElementTree as ET

from test_v3 import ROOT, native_host, stable, wait_until
from test_scenes import pulse_file

REPORT = ROOT / '.runtime/midi-tools.json'
SCALES = {
    'off': [], 'major': [0, 2, 4, 5, 7, 9, 11], 'minor': [0, 2, 3, 5, 7, 8, 10],
    'dorian': [0, 2, 3, 5, 7, 9, 10], 'phrygian': [0, 1, 3, 5, 7, 8, 10], 'lydian': [0, 2, 4, 6, 7, 9, 11],
    'mixolydian': [0, 2, 4, 5, 7, 9, 10], 'locrian': [0, 1, 3, 5, 6, 8, 10], 'harmonic': [0, 2, 3, 5, 7, 8, 11],
    'melodic': [0, 2, 3, 5, 7, 9, 11], 'pentaMajor': [0, 2, 4, 7, 9], 'pentaMinor': [0, 3, 5, 7, 10],
    'blues': [0, 3, 5, 6, 7, 10],
}


def note(pitch, start, length=.1, velocity=90):
    return dict(pitch=pitch, startBeat=start, lengthBeats=length, velocity=velocity)


def clip(host, cid):
    return next(c for t in host.read()['tracks'] for c in t['clips'] if c['id'] == cid)


def musical(host):
    state = host.read()
    return stable({key: state.get(key) for key in ('tracks', 'midiEditor', 'grooves')})


def undo_redo(host, method, params):
    before = musical(host)
    result = host.edit(method, params)
    after = musical(host)
    host.edit('edit.undo')
    assert musical(host) == before, (method, 'undo')
    host.edit('edit.redo')
    assert musical(host) == after, (method, 'redo')
    return result


def add(host, track, notes, start=0, length=4):
    return host.edit('midi.add', dict(trackId=track, startBeat=start, lengthBeats=length, notes=notes))['clipId']


def timings(host, cid):
    return [(n['pitch'], n['startBeat'], n['lengthBeats'], n['velocity']) for n in clip(host, cid)['notes']]


def close(actual, expected):
    assert len(actual) == len(expected), (actual, expected)
    for a, b in zip(actual, expected):
        assert abs(a - b) < 1e-9, (actual, expected)


def quantize(exe):
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='Timing', kind='instrument', instrument=False))['trackId']
        cases = [
            ({'grid': .25}, [.12, .38, .62, .88], [0, .5, .5, 1]),
            ({'grid': .25}, [.125, .375], [.25, .5]),
            ({'grid': .25, 'strength': .5}, [.12, .38], [.06, .44]),
            ({'grid': .5, 'gridType': 'triplet'}, [.11, .32, .68], [0, 1/3, 2/3]),
            ({'grid': .25, 'gridType': 'dotted'}, [.1, .4, .72], [0, .375, .75]),
            ({'grid': .25, 'swing': 2/3}, [.02, .29, .51, .8], [0, 1/3, .5, 5/6]),
            ({'grid': .25, 'captureRange': .04}, [.02, .12, .48], [0, .12, .5]),
            ({'grid': .25, 'captureRange': .04, 'captureMode': 'outside'}, [.02, .12, .48], [.02, 0, .48]),
            ({'grid': .25, 'strength': 0}, [.12, .38], [.12, .38]),
            ({'grid': .25, 'swing': .75, 'strength': .5, 'captureRange': .05}, [.1, .35, .52, .85], [.1, .3625, .51, .8625]),
        ]
        for params, starts, expected in cases:
            original = [note(48 + i, at) for i, at in enumerate(starts)]
            cid = add(host, track, original)
            undo_redo(host, 'midi.quantize', dict(clipId=cid, **params))
            close([n[1] for n in sorted(timings(host, cid))], expected)
            host.edit('midi.quantize', dict(clipId=cid, grid=.5, strength=.37))
            undo_redo(host, 'midi.restore_timing', dict(clipId=cid))
            close([n[1] for n in sorted(timings(host, cid))], starts)
            close([n[2] for n in sorted(timings(host, cid))], [.1] * len(starts))
            host.edit('clip.delete', dict(clipIds=[cid]))
        cid = add(host, track, [note(60, .12, .2), note(62, 1.12, .2)])
        for params, duration in [({'ends': 'end'}, .25), ({'ends': 'length'}, .25), ({'lengths': True}, .25)]:
            host.edit('midi.quantize', dict(clipId=cid, grid=.25, fromOriginal=True, **params))
            close([n[2] for n in timings(host, cid)], [duration, duration])
        host.edit('midi.quantize', dict(clipId=cid, grid=.25, ends='length', fromOriginal=True, captureRange=.04))
        close([n[1] for n in timings(host, cid)], [.12, 1.12])
        close([n[2] for n in timings(host, cid)], [.2, .2])
        host.edit('midi.quantize', dict(clipId=cid, grid=1, noteIndices=[0], fromOriginal=True))
        host.edit('project.save')
        path = host.read()['projectPath']
        host.edit('project.open', dict(path=path))
        host.edit('midi.restore_timing', dict(clipId=cid))
        close([n[1] for n in timings(host, cid)], [.12, 1.12])
        close([n[2] for n in timings(host, cid)], [.2, .2])
        host.edit('midi.quantize', dict(clipId=cid, grid=.25, randomTicks=15, seed=123, fromOriginal=True))
        randomized = timings(host, cid)
        host.edit('midi.quantize', dict(clipId=cid, grid=.25, randomTicks=15, seed=123, fromOriginal=True))
        assert timings(host, cid) == randomized
        host.edit('midi.restore_timing', dict(clipId=cid))
        source = add(host, track, [note(70 + i, at) for i, at in enumerate([0, 1/3, .5, 5/6])])
        groove = undo_redo(host, 'midi.groove_extract', dict(clipId=source, name='Swing', grid=.25, stepCount=4))['id']
        target = add(host, track, [note(40 + i, i * .25) for i in range(8)])
        host.edit('midi.quantize', dict(clipId=target, grid=.25, grooveId=groove))
        expected = [0, 1/3, .5, 5/6, 1, 4/3, 1.5, 11/6]
        errors = [abs(n[1] - b) * 960 for n, b in zip(sorted(timings(host, target)), expected)]
        assert max(errors) <= 1, errors
        # UI note replacement carries timing identity across subsequent edits.
        edited = clip(host, cid)['notes']
        for n in edited:
            n['velocity'] = 75
        host.edit('midi.set_notes', dict(clipId=cid, notes=edited))
        host.edit('midi.quantize', dict(clipId=cid, grid=1))
        host.edit('midi.restore_timing', dict(clipId=cid))
        close([n[1] for n in timings(host, cid)], [.12, 1.12])
        before = musical(host)
        response = host.client.request('midi.quantize', dict(clipId=cid, grid=.25, swing=.9), expected_revision=host.read()['revision'])
        assert not response['ok'] and musical(host) == before
        host.edit('timesig.set', dict(numerator=7, denominator=8))
        bars = add(host, track, [note(50+i, at) for i,at in enumerate([.6, 2.2, 5])], start=.5, length=8)
        host.edit('midi.quantize', dict(clipId=bars, grid=4, gridType='bar'))
        close([n[1] for n in sorted(timings(host, bars))], [0, 3, 6.5])
        return dict(cases=len(cases), grooveMaxErrorTicks=max(errors), restoredAfterTwoPasses=True)


def scales(exe):
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='Scales', kind='instrument', instrument=False))['trackId']
        original = [note(pitch, pitch / 64, .01) for pitch in range(128)]
        cid = add(host, track, original)
        assert host.read('project.key')['mode'] == 'off'
        count = 0
        for root in range(12):
            for mode, steps in SCALES.items():
                host.edit('midi.set_notes', dict(clipId=cid, notes=original))
                host.edit('project.key', dict(root=root, mode=mode))
                host.edit('midi.scale_quantize', dict(clipId=cid))
                pitches = [p for p in range(128) if not steps or (p-root) % 12 in steps]
                expected = [min(pitches, key=lambda p: abs(p-original_pitch)) for original_pitch in range(128)]
                actual = [n[0] for n in timings(host, cid)]
                assert actual == expected, (root, mode, actual, expected)
                count += 1
        undo_redo(host, 'project.key', dict(root=2, mode='major', fold=True, snap=True, referenceMode='selected', referenceTrackIds=[track]))
        undo_redo(host, 'project.key', dict(clipId=cid, root=9, mode='minor'))
        host.edit('project.key', dict(root=6))
        assert clip(host, cid)['scale']['root'] == 9
        host.edit('project.save')
        path = host.read()['projectPath']
        host.edit('project.open', dict(path=path))
        assert host.read('project.key')['referenceTrackIds'] == [track]
        assert clip(host, cid)['scale']['root'] == 9
        host.edit('project.key', dict(clipId=cid, inherit=True))
        assert clip(host, cid)['scale']['root'] == 6
        return dict(combinations=count, pitchCases=count*128, persistence=True)


def merge(exe):
    with native_host(exe) as host:
        track = host.edit('plugin.builtin', dict(newTrack=True, type='drum_rack', name='Merge'))['trackId']
        pulse = pulse_file(host.workspace / 'Pulse.wav', .6, seconds=.3, onset=.0, duration=.2)
        for pitch in [36, 38, 42]:
            host.edit('drum.pad_set', dict(trackId=track, note=pitch, path=str(pulse), gated=True))
        first = add(host, track, [note(36, .1, .15), note(38, .6, .25)], start=.25, length=1)
        second = add(host, track, [note(42, .2, .3)], start=3, length=1)
        host.edit('project.save')
        project = Path(host.read()['projectPath'])
        native = project.parent / 'session.tracktionedit'
        xml = ET.parse(native)
        a = xml.find(f".//MIDICLIP[@id='{first}']")
        a.set('loopStartBeats', '0')
        a.set('loopLengthBeats', '1')
        a.set('length', '1.25')  # 2.5 beats at 120 BPM
        seq = a.find('SEQUENCE')
        ET.SubElement(seq, 'CONTROL', b='.3', type='1', val='6400')
        ET.SubElement(seq, 'CONTROL', b='.45', type=str(0x1005), val='9000')
        ET.SubElement(seq, 'NOTE', p='36', b='.4', l='.1', v='100', m='1')
        xml.write(native, encoding='utf-8', xml_declaration=True)
        host.edit('project.open', dict(path=str(project)))
        original_midi = host.edit('midi.export', dict(scope='track', trackId=track))['path']
        _, before = host.render(5)
        merged = undo_redo(host, 'clip.merge', dict(clipIds=[first, second]))['clipId']
        _, after = host.render(5)
        assert before == after, ('loop merge PCM', max(abs(a-b) for a,b in zip(before[1][0], after[1][0])))
        assert clip(host, merged)['lengthBeats'] == 3.75
        exported = host.edit('midi.export', dict(scope='track', trackId=track))['path']
        sys.path.insert(0, str(ROOT / '.tools/python'))
        import mido
        def events(path):
            at, result = 0, []
            for message in mido.MidiFile(path).tracks[1]:
                at += message.time
                if not message.is_meta:
                    result.append((at, message.copy(time=0)))
            return result
        assert events(original_midi) == events(exported), 'merge MIDI events including CC and pitch bend'
        parts = undo_redo(host, 'clip.split', dict(clipId=merged, startBeat=.75, endBeat=2.0))['clipIds']
        glued = host.edit('clip.merge', dict(clipIds=parts))['clipId']
        _, restored = host.render(5)
        assert restored == before, 'split then merge PCM'
        host.edit('project.save')
        host.edit('project.open', dict(path=str(project)))
        _, reopened = host.render(5)
        assert reopened == before, 'saved merge PCM'
        # A separately duplicated note must retrigger at an adjoining clip edge.
        host.edit('clip.delete', dict(clipIds=[glued]))
        whole = add(host, track, [note(36, 0, 1)], start=.25, length=1)
        parts = host.edit('clip.split', dict(clipId=whole, beat=.75))['clipIds']
        whole = host.edit('clip.merge', dict(clipIds=parts))['clipId']
        duplicate = host.edit('clip.duplicate', dict(clipId=whole))['clipId']
        _, original_duplicates = host.render(4)
        joined = host.edit('clip.merge', dict(clipIds=[whole, duplicate]))['clipId']
        _, joined_duplicates = host.render(4)
        assert original_duplicates == joined_duplicates, 'duplicate retriggers survive consolidation'
        host.edit('clip.delete', dict(clipIds=[joined]))
        # Overlapping same-pitch streams, independent channels and clip gain.
        a = add(host, track, [note(36, .1, 1.5)], start=.5, length=2)
        b = add(host, track, [note(36, 0, 1.5, 70)], start=1.1, length=2)
        host.edit('project.save')
        xml = ET.parse(native)
        xml.find(f".//MIDICLIP[@id='{a}']").set('volDb', '-6')
        xml.write(native, encoding='utf-8', xml_declaration=True)
        host.edit('project.open', dict(path=str(project)))
        _, original_overlap = host.render(4)
        joined = host.edit('clip.merge', dict(clipIds=[a, b]))['clipId']
        _, joined_overlap = host.render(4)
        assert original_overlap == joined_overlap, 'same-pitch overlap and clip volume PCM'
        host.edit('clip.delete', dict(clipIds=[joined]))
        a = add(host, track, [note(38, .2, .3)], start=.5, length=1)
        b = add(host, track, [note(42, .2, .3)], start=2, length=1)
        host.edit('midi.channel_set', dict(clipId=a, midiChannel=3))
        host.edit('midi.channel_set', dict(clipId=b, midiChannel=7))
        before_midi = events(host.edit('midi.export', dict(scope='track', trackId=track))['path'])
        joined = host.edit('clip.merge', dict(clipIds=[a, b]))['clipId']
        after_midi = events(host.edit('midi.export', dict(scope='track', trackId=track))['path'])
        assert before_midi == after_midi, 'independent clip MIDI channels'
        host.edit('midi.channel_set', dict(clipId=joined, midiChannel=5))
        assert all(message.channel == 4 for _, message in events(host.edit('midi.export', dict(scope='track', trackId=track))['path']))
        return dict(sampleExact=True, frames=len(before[1][0]), loops=True, controllers=True, pitchBend=True,
                    overlappingPitch=True, clipGain=True, independentChannels=True, duplicateRetriggers=True)


def tools(exe):
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='Tools', kind='instrument', instrument=False))['trackId']
        original = [note(60, .1, .2, 30), note(60, .7, .2, 70), note(60, 1.3, .2, 110)]
        cid = add(host, track, original, length=2)
        params = dict(clipId=cid, time=90, velocity=12, length=90, seed=872)
        undo_redo(host, 'midi.humanize', params)
        randomized = timings(host, cid)
        for i, n in enumerate(randomized):
            assert abs(n[1] - original[i]['startBeat']) <= 90/960 + 1e-9
            assert abs(n[2] - .2) <= 90/960 + 1e-9
            assert abs(n[3] - original[i]['velocity']) <= 12
            assert 0 <= n[1] < n[1] + n[2] <= 2
            if i:
                assert randomized[i-1][1] + randomized[i-1][2] <= n[1] + 1e-9
        host.edit('midi.set_notes', dict(clipId=cid, notes=original))
        host.edit('midi.humanize', params)
        assert randomized == timings(host, cid)
        host.edit('midi.set_notes', dict(clipId=cid, notes=original))
        undo_redo(host, 'midi.legato', dict(clipId=cid))
        close([n[2] for n in timings(host, cid)], [.6, .6, .7])
        undo_redo(host, 'midi.legato', dict(clipId=cid, lengthBeats=.25))
        close([n[2] for n in timings(host, cid)], [.25] * 3)
        undo_redo(host, 'midi.velocity', dict(clipId=cid, mode='ramp', value=40, end=100))
        assert [n[3] for n in timings(host, cid)] == [40, 70, 100]
        undo_redo(host, 'midi.velocity', dict(clipId=cid, mode='scale', factor=.5, centre=64))
        assert [n[3] for n in timings(host, cid)] == [52, 67, 82]
        undo_redo(host, 'midi.velocity', dict(clipId=cid, mode='scale', factor=2, centre=64))
        assert [n[3] for n in timings(host, cid)] == [40, 70, 100]
        undo_redo(host, 'midi.velocity', dict(clipId=cid, mode='fixed', value=80, noteIndices=[1]))
        assert [n[3] for n in timings(host, cid)] == [40, 80, 100]
        host.edit('midi.set_notes', dict(clipId=cid, notes=[note(p, .25, .25) for p in [60, 64, 67]]))
        undo_redo(host, 'midi.strum', dict(clipId=cid, ticks=24, direction='down'))
        close([n[1] for n in sorted(timings(host, cid))], [.3, .275, .25])
        # Tight neighbours constrain proposals within their requested ranges.
        tight = [note(62, .1, .4), note(62, .5, .4), note(62, .9, .4)]
        for unit in ['ticks', 'ms']:
            for seed in range(20):
                host.edit('midi.set_notes', dict(clipId=cid, notes=tight))
                host.edit('midi.humanize', dict(clipId=cid, timeUnit=unit, time=96, length=0, velocity=0, seed=seed))
                current = timings(host, cid)
                close([n[2] for n in current], [.4] * 3)
                maximum = .1 if unit == 'ticks' else .192
                assert all(abs(n[1]-tight[i]['startBeat']) <= maximum + 1e-9 for i,n in enumerate(current))
                assert all(a[1]+a[2] <= b[1] + 1e-9 for a,b in zip(current, current[1:]))
        return dict(seedRepeat=True, bounded=True, overlapFree=True, legato=True, fixedLength=True, velocity=True, strum=True)


def stopped_arp_audition(exe):
    from test_pdc import capture_blocks
    script = {'clock': 'manual', 'events': [
        {'seconds': .017, 'kind': 'on', 'number': 60, 'value': 90},
        {'seconds': .94, 'kind': 'off', 'number': 60, 'value': 0},
    ]}
    with native_host(exe, inputs=True, capture_midi_output=True, midi_script=script,
                     audio_config={'loopback': True}) as host:
        track = host.edit('track.add', dict(name='Stopped Arp', kind='instrument', instrument=False))['trackId']
        midi = next(d['id'] for d in host.read()['inputs'] if d['type'] == 'midi')
        host.edit('track.input', dict(trackId=track, inputId=midi))
        host.edit('track.arm', dict(trackId=track, enabled=True))
        host.edit('tempo.set', dict(beat=16, bpm=60))
        host.edit('arp.set', dict(trackId=track, enabled=True, rate=.25, gate=.5))
        (host.workspace / '.runtime/test-midi-output').write_text(track, encoding='utf8')
        wait_until(lambda: host.metrics().get('midiOutputTrack') == track, 'Stopped MIDI route not ready')
        results = []
        origin = -1
        for beat in (24, 32):
            host.edit('transport.seek', dict(beat=beat))
            assert not host.read()['playing']
            previous_origin = origin
            (host.workspace / '.runtime/test-midi-trigger.txt').write_text(str(beat), encoding='utf8')

            def triggered_snapshot():
                snapshot = host.metrics()
                return snapshot if snapshot.get('midiOrigin', -1) > previous_origin else None

            origin = wait_until(triggered_snapshot, 'Stopped input did not start')['midiOrigin']

            def captured_snapshot():
                snapshot = host.metrics()
                if snapshot.get('midiOrigin') == origin and snapshot.get('frames', 0) > origin + 48000:
                    return snapshot
                return None

            captured = wait_until(captured_snapshot, 'Stopped audition capture stalled')
            events = [e for e in captured['midiOutput'] if e['frame'] >= origin and e['number'] == 60
                      and (e['status'] & 0xf0) in (0x80, 0x90)]
            ons = [e['frame'] for e in events if (e['status'] & 0xf0) == 0x90 and e['value'] > 0]
            offs = [e['frame'] for e in events if (e['status'] & 0xf0) == 0x80 or e['value'] == 0]
            # 16 beats at 120 BPM followed by 60 BPM. The capture identifies
            # the exact device block where the stopped playhead was relocated.
            position_sample = (8 + beat - 16) * 48000
            anchor = next(b[0] for b in capture_blocks(host) if b[1] == position_sample and not b[3])
            input_sample = position_sample + origin + 816 - anchor
            first_pulse = ((input_sample + 11999) // 12000) * 12000
            expected_ons = list(range(anchor + first_pulse - position_sample, origin + 45120, 12000))
            expected_offs = [min(on + 6000, origin + 45120) for on in expected_ons]
            assert len(expected_ons) >= 3
            assert ons == expected_ons, ('Stopped grid samples', beat, ons, expected_ons)
            assert offs == expected_offs, ('Stopped gate samples', beat, offs, expected_offs)
            assert host.read()['positionBeats'] == beat and not host.read()['playing']
            results.append(dict(beat=beat, anchorFrame=anchor, noteOnFrames=ons, noteOffFrames=offs, intervalSamples=12000, gateSamples=6000))
        return dict(sampleRate=48000, blockSize=480, sampleExact=True, positions=results)


def arp(exe):
    from test_pdc import capture_blocks, offline
    modes = {'up': [60, 64, 67, 60, 64, 67, 60, 64], 'down': [67, 64, 60, 67, 64, 60, 67, 64],
             'up_down': [60, 64, 67, 64, 60, 64, 67, 64], 'played': [64, 60, 67, 64, 60, 67, 64, 60],
             'random': [67, 60, 67, 60, 64, 60, 64, 64], 'chord': [[60, 64, 67]] * 8}
    results = {}
    for mode, pitches in modes.items():
        with native_host(exe, inputs=True, capture_midi_output=True, midi_script={'clock': 'playing', 'events': []},
                         audio_config={'loopback': True}) as host:
            track = host.edit('track.add', dict(name=mode, kind='instrument', instrument=False))['trackId']
            cid = add(host, track, [note(p, .5, 2, 90) for p in [64, 60, 67]], start=.5, length=4)
            undo_redo(host, 'arp.set', dict(trackId=track, enabled=True, mode=mode, rate=.25, gate=.5, seed=0))
            assert host.read('arp.set', dict(trackId=track))['latencySamples'] == 0
            (host.workspace / '.runtime/test-midi-output').write_text(track, encoding='utf8')
            wait_until(lambda: host.metrics().get('midiOutputTrack') == track, 'MIDI output route not ready')
            host.edit('transport.seek', dict(beat=0))
            first_frame = host.metrics()['frames']
            host.edit('transport.play')
            wait_until(lambda: host.metrics().get('positionNeverSet', 0) or host.read()['positionBeats'] > 3.5, 'Arpeggiator playback stalled')
            host.edit('transport.stop')
            wait_until(lambda: host.metrics().get('capturedFrames', 0) > first_frame + 84000, 'Arpeggiator capture stalled')
            metrics = host.metrics()
            blocks = capture_blocks(host, first_frame)
            def timeline(frame):
                b = next(b for b in blocks if b[0] <= frame < b[0] + 480)
                return b[1] + frame - b[0]
            events = [(timeline(e['frame']), e['status'] & 0xf0, e['number'], e['value']) for e in metrics.get('midiOutput', [])
                      if e['frame'] >= first_frame and (e['status'] & 0xf0) in (0x80, 0x90) and e['number'] in [60, 64, 67]]
            expected = []
            for i, notes in enumerate(pitches):
                for p in notes if isinstance(notes, list) else [notes]:
                    expected.append((24000 + i*6000, 0x90, p, 90))
                for p in notes if isinstance(notes, list) else [notes]:
                    expected.append((27000 + i*6000, 0x80, p, 0))
            assert events == expected, (mode, events, expected)
            assert metrics['graphLatencySamples'] == 0
            printed = undo_redo(host, 'arp.render', dict(trackId=track, clipIds=[cid]))
            assert clip(host, cid)['muted'] and host.track(printed['trackId'])['arpeggiator']['enabled'] is False
            results[mode] = dict(events=len(events), sampleExact=True, latencySamples=0)
    with native_host(exe, inputs=True, midi_script={'clock': 'playing', 'events': []}, audio_config={'loopback': True}) as host:
        track = host.edit('plugin.builtin', dict(newTrack=True, type='drum_rack', name='Printed Arp'))['trackId']
        pulse = pulse_file(host.workspace / 'Arp.wav', .6, seconds=.09, onset=0, duration=.08)
        for p in [60, 64, 67, 72, 76, 79]:
            host.edit('drum.pad_set', dict(trackId=track, note=p, path=str(pulse), gated=True))
        cid = add(host, track, [note(p, .5, 3, 90) for p in [60, 64, 67]], start=.5, length=4)
        host.edit('arp.set', dict(trackId=track, enabled=True, mode='up_down', rate=.25, rateType='triplet', swing=.65, octaves=2, gate=.6))
        host.edit('tempo.set', dict(beat=2, bpm=90))
        before = offline(host, end=5)
        host.edit('transport.seek', dict(beat=0))
        first_frame = host.metrics().get('frames', 0)
        host.edit('transport.play')
        wait_until(lambda: host.read()['positionBeats'] > 5.25, 'Live arpeggio audio stalled', timeout=12)
        host.edit('transport.stop')
        wait_until(lambda: host.metrics().get('capturedFrames', 0) > first_frame + 120000, 'Live audio capture stalled')
        blocks = capture_blocks(host, first_frame)
        captured = [[0.0] * len(before[0]) for _ in range(2)]
        observed = set()
        for b in blocks:
            if not b[3]:
                continue
            for i in range(480):
                at = b[1] + i
                if 0 <= at < len(before[0]):
                    for channel in range(2):
                        captured[channel][at] = b[4 + 2*i + channel]
                    observed.add(at)
        assert len(observed) == len(before[0]), ('capture coverage', len(observed), len(before[0]))
        assert captured == before, ('live/offline arpeggio PCM', max(abs(a-b) for a,b in zip(captured[0], before[0])))
        printed = undo_redo(host, 'arp.render', dict(trackId=track, clipIds=[cid]))
        after = offline(host, end=5)
        assert after == before, ('printed arpeggio PCM', max(abs(a-b) for a,b in zip(after[0], before[0])))
        host.edit('project.save')
        project = host.read()['projectPath']
        host.edit('project.open', dict(path=project))
        assert host.track(track)['arpeggiator']['octaves'] == 2
        assert host.track(printed['trackId'])['arpeggiator']['enabled'] is False
        assert offline(host, end=5) == before
        results['print'] = dict(sampleExact=True, liveSampleExact=True, tempoChange=True, triplet=True, swing=True, octaves=2)
    for configuration, expected in [
        ({'rateType': 'dotted'}, [1.125, 1.5, 1.875, 2.25, 2.625]),
        ({'latch': True}, [1 + i*.25 for i in range(14)]),
        ({'velocity': 'fixed', 'fixedVelocity': 77}, [1 + i*.25 for i in range(8)]),
    ]:
        with native_host(exe) as host:
            track = host.edit('track.add', dict(name='Arp parameters', kind='instrument', instrument=False))['trackId']
            cid = add(host, track, [note(60, .5, .3 if configuration.get('latch') else 2)], start=.5, length=4)
            host.edit('arp.set', dict(trackId=track, enabled=True, rate=.25, gate=.5, **configuration))
            printed = host.edit('arp.render', dict(trackId=track, clipIds=[cid]))
            actual = clip(host, printed['clipId'])
            rate = printed['sampleRate']
            expected_samples = [int(beat * .5 * rate + .5) for beat in expected]
            assert [round((actual['startBeat'] + n['startBeat']) * .5 * rate) for n in actual['notes']] == expected_samples
            if configuration.get('velocity'):
                assert all(n['velocity'] == 77 for n in actual['notes'])
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='Free rate', kind='instrument', instrument=False))['trackId']
        cid = add(host, track, [note(60, .5, 2)], start=.5, length=4)
        host.edit('tempo.set', dict(beat=2, bpm=90))
        host.edit('arp.set', dict(trackId=track, enabled=True, sync=False, rateHz=8, gate=.5))
        printed = host.edit('arp.render', dict(trackId=track, clipIds=[cid]))
        notes = clip(host, printed['clipId'])
        positions = host.read('tempo.convert', dict(beats=[notes['startBeat'] + n['startBeat'] for n in notes['notes']]))
        rate = printed['sampleRate']
        assert [round(row['seconds'] * rate) for row in positions] == [int((.5 + i*.125)*rate+.5) for i in range(10)]
    results['parameters'] = dict(dotted=True, latch=True, fixedVelocity=True, freeHz=True)
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='Audio through MIDI effect', kind='audio'))['trackId']
        pulse = pulse_file(host.workspace/'Through.wav', .5, seconds=.8, onset=.2, duration=.4)
        host.edit('audio.import', dict(trackId=track, path=str(pulse), startBeat=0))
        original = offline(host, end=2)
        assert any(original[0]), 'passthrough source is audible'
        host.read('arp.set', dict(trackId=track))
        host.edit('project.save')
        project = Path(host.read()['projectPath'])
        native = project.parent / 'session.tracktionedit'
        assert ET.parse(native).find(".//PLUGIN[@type='afm_arpeggiator']") is None, 'Queries must not create processors'
        for enabled in [False, True, False]:
            undo_redo(host, 'arp.set', dict(trackId=track, enabled=enabled))
            assert offline(host, end=2) == original, ('arpeggiator audio passthrough', enabled)
        host.edit('project.save')
        assert ET.parse(native).find(".//PLUGIN[@type='afm_arpeggiator']").get('enabled') == '0'
        host.edit('project.open', dict(path=str(project)))
        assert not host.read('arp.set', dict(trackId=track))['enabled']
        assert offline(host, end=2) == original
        results['audioPassthrough'] = dict(disabled=True, enabled=True, sampleExact=True, queryCreatesNoProcessor=True, bypassPersists=True)
    results['stoppedAudition'] = stopped_arp_audition(exe)
    return results


def mcp(exe):
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='MCP tools', kind='instrument', instrument=False))['trackId']
        cid = add(host, track, [note(61, .12, .2), note(64, .4, .2)])

        async def exercise():
            env = dict(os.environ, PYTHONPATH=str(ROOT/'.tools/python'), AI_FOR_MUSIC_ENDPOINT=str(host.workspace/'.runtime/session.json'))
            params = StdioServerParameters(command=sys.executable, args=[str(ROOT/'ai/mcp_server.py')], env=env)
            checked = []
            async with stdio_client(params) as (read, write):
                async with ClientSession(read, write) as client:
                    await client.initialize()

                    async def call(name, payload, history=True):
                        before = musical(host)
                        response = await client.call_tool(name, payload)
                        assert not response.isError, (name, response)
                        result = json.loads(response.content[0].text)
                        if history:
                            after = musical(host)
                            host.edit('edit.undo')
                            assert musical(host) == before, (name, 'MCP undo')
                            host.edit('edit.redo')
                            assert musical(host) == after, (name, 'MCP redo')
                        checked.append(name)
                        return result

                    await call('midi.quantize', dict(clip_id=cid, grid=.25, swing=.6, ends='end', note_indices=[0, 1]))
                    await call('midi.restore_timing', dict(clip_id=cid))
                    await call('midi.groove_extract', dict(source=dict(clip_id=cid, name='MCP groove', grid=.25, step_count=4)))
                    await call('project.key', dict(root=0, mode='major', fold=True, snap=True))
                    await call('midi.scale_quantize', dict(clip_id=cid))
                    await call('midi.humanize', dict(clip_id=cid, time=8, velocity=4, length=8, seed=123))
                    await call('midi.legato', dict(clip_id=cid, length_beats=.125))
                    await call('midi.velocity', dict(clip_id=cid, mode='ramp', value=60, end=100))
                    host.edit('midi.set_notes', dict(clipId=cid, notes=[note(p, .25, .2) for p in [60, 64, 67]]))
                    await call('midi.strum', dict(clip_id=cid, ticks=24))
                    other = add(host, track, [note(72, 0)], start=4, length=2)
                    merged = await call('clip.merge', dict(clip_ids=[cid, other]))
                    pieces = await call('clip.split', dict(clip_id=merged['clip_id'], start_beat=1, end_beat=2))
                    await call('arp.set', dict(track_id=track, enabled=True, mode='up_down', rate_type='triplet'))
                    await call('arp.render', dict(track_id=track, clip_ids=pieces['clip_ids']))
                    return checked
        checked = asyncio.run(exercise())
        return dict(officialSdk=True, tools=checked, toolCount=len(checked), undoRedo=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    parser.add_argument('--only', default='quantize,scales,merge,tools,arp,mcp')
    parser.add_argument('--regressions', action='store_true')
    args = parser.parse_args()
    report = json.loads(REPORT.read_text(encoding='utf8')) if REPORT.exists() else {}
    digest = hashlib.sha256(args.exe.read_bytes()).hexdigest()
    if report.get('executableSha256') != digest:
        report = {}
    report.update(passed=False, executableSha256=digest, acceptance={})
    REPORT.parent.mkdir(exist_ok=True)
    for name in args.only.split(','):
        started = time.monotonic()
        try:
            result = globals()[name](args.exe)
            case = dict(passed=True, seconds=round(time.monotonic()-started, 3), metrics=result)
        except Exception:
            case = dict(passed=False, seconds=round(time.monotonic()-started, 3), error=traceback.format_exc())
        report['acceptance'][name] = case
        REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print(name, json.dumps(case, ensure_ascii=False), flush=True)
    required = {'quantize', 'scales', 'merge', 'tools', 'arp', 'mcp'}
    report['acceptancePassed'] = set(report['acceptance']) == required and all(c['passed'] for c in report['acceptance'].values())
    if args.regressions and report['acceptancePassed']:
        from run_midi_regressions import validate_pdc
        commands = [
            ('isolation', [sys.executable, 'tests/run_isolation_regressions.py']),
            ('sync', [sys.executable, 'tests/test_sync_native.py']),
            ('commands', [sys.executable, 'tests/test_commands_v2.py']),
            ('webhost', [sys.executable, 'tests/test_webhost.py']),
            ('fader', [sys.executable, 'tests/test_fader_live.py']),
            ('realtime_observation', [sys.executable, 'tests/test_realtime_observation.py']),
            ('automation', [sys.executable, 'tests/test_automation_modes.py']),
            ('write_same_value', [sys.executable, 'tests/test_write_same_value.py']),
            ('folders', [sys.executable, 'tests/test_folders.py']),
            ('vca', [sys.executable, 'tests/test_vca.py']),
            ('midi_learn', [sys.executable, 'tests/test_midi_learn.py']),
            ('mcu', [sys.executable, 'tests/test_mcu.py']),
            ('basic', [sys.executable, 'tests/test_isolation_phase1.py', '--only', 'basic']),
            ('vst2', [sys.executable, 'tests/test_vst2.py', '--only', 'ott,serum,preference,fixture']),
            ('pdc', [sys.executable, 'tests/test_pdc.py']),
            ('file_exchange', [sys.executable, 'tests/test_file_exchange.py']),
            ('groove', [sys.executable, 'tests/test_groove.py']),
            ('articulations', [sys.executable, 'tests/test_articulations.py']),
            ('sync_store', ['node', 'tests/test_sync_store.mjs']),
            ('sync_ui', [sys.executable, 'tests/test_sync_ui.py', '--synthetic']),
            ('mcp', [sys.executable, '-m', 'unittest', 'discover', '-s', 'ai', '-p', 'test_*.py']),
        ]
        commands.extend(('ui_' + p.stem, ['node', str(p.relative_to(ROOT))]) for p in sorted((ROOT/'ui/tests').glob('*.mjs')))
        report['regressions'] = {'passed': False, 'cases': {}}
        for name, command in commands:
            print('START', name, flush=True)
            started = time.monotonic()
            result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            log = ROOT / '.runtime' / ('midi-tools-regression-' + name + '.log')
            log.write_bytes(result.stdout)
            case = dict(passed=result.returncode == 0, exitCode=result.returncode, command=command,
                        seconds=round(time.monotonic()-started, 3), log=str(log))
            if name == 'pdc':
                data = json.loads((ROOT/'.runtime/pdc-verification.json').read_text(encoding='utf8'))
                passed, failures = validate_pdc(data, digest, result.returncode)
                snapshot = ROOT/'.runtime/midi-tools-pdc.json'
                snapshot.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding='utf8')
                case.update(passed=passed, failedCases=failures, completedCases=len(data.get('cases', {})), report=str(snapshot))
            assert hashlib.sha256(args.exe.read_bytes()).hexdigest() == digest, 'Executable changed during regressions'
            report['regressions']['cases'][name] = case
            report['regressions']['passed'] = len(report['regressions']['cases']) == len(commands) and all(c['passed'] for c in report['regressions']['cases'].values())
            REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
            print('DONE', name, case['passed'], flush=True)
    report['passed'] = report['acceptancePassed'] and report.get('regressions', {}).get('passed', False)
    REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    return 0 if (report['passed'] if args.regressions else all(c['passed'] for c in report['acceptance'].values())) else 1


if __name__ == '__main__':
    raise SystemExit(main())
