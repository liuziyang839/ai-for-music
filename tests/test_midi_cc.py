"""Native MIDI clip controller editing and virtual-device output."""
from __future__ import annotations

import argparse
from pathlib import Path

from test_midi_tools import add, clip, note, undo_redo
from integration import wait_for_job
from test_stems import float_wav
from realtime_lock import realtime_suite
from test_v3 import ROOT, native_host, wait_until


def capture(host, track, predicate, *, start=0, end=1):
    (host.workspace / '.runtime/test-midi-output').write_text(track, encoding='utf8')
    wait_until(lambda: host.metrics().get('midiOutputTrack') == track, 'Virtual MIDI output route not ready')
    host.edit('transport.seek', {'beat': start})
    first_frame = host.metrics()['frames']
    host.edit('transport.play')
    try:
        wait_until(lambda: host.read()['positionBeats'] > end, 'MIDI playback stalled')
        events = wait_until(lambda: [
            (e['status'], e['number'], e['value']) for e in host.metrics().get('midiOutput', [])
            if e['frame'] >= first_frame
        ], 'No captured MIDI messages')
        assert predicate(events), events
        return events
    finally:
        host.edit('transport.stop')


def point(beat, value):
    return {'beat': beat, 'value': value}


@realtime_suite()
def run(exe):
    with native_host(exe, inputs=True, test_midi=True, capture_midi_output=True,
                     midi_script={'clock': 'playing', 'events': []}) as host:
        track = host.edit('track.add', dict(name='Controller lanes', kind='instrument', instrument=False))['trackId']
        cid = add(host, track, [note(60, .18, .3)], length=4)
        lanes = {
            'cc1': [point(.25, 11), point(2.25, 90)],
            'pitchbend': [point(.5, -.5), point(2.5, 0), point(3.5, 1)],
            'chanpressure': [point(.75, 62), point(2.75, 100)],
        }
        for lane, points in lanes.items():
            undo_redo(host, 'midi.cc_set', dict(clipId=cid, lane=lane, points=points))
        assert clip(host, cid)['controllers'] == lanes
        print('PASS controller write, read and undo/redo')
        host.edit('midi.quantize', dict(clipId=cid, grid=.25))
        assert clip(host, cid)['controllers'] == lanes
        undo_redo(host, 'midi.cc_clear', dict(clipId=cid, lane='cc1'))
        assert 'cc1' not in clip(host, cid)['controllers']
        host.edit('edit.undo')
        print('PASS quantize and clear')
        capture(host, track, lambda events: {(0xb0, 1, 11), (0xe0, 0, 32), (0xd0, 62, 0)} <= set(events))
        print('PASS CC, 14-bit pitch bend and pressure playback')
        pieces = undo_redo(host, 'clip.split', dict(clipId=cid, beat=2))['clipIds']
        left, right = pieces
        assert clip(host, right)['controllers'] == {
            'cc1': [point(0, 11), point(.25, 90)],
            'pitchbend': [point(0, -.5), point(.5, 0), point(1.5, 1)],
            'chanpressure': [point(0, 62), point(.75, 100)],
        }
        assert clip(host, left)['controllers'] == {lane: points[:1] for lane, points in lanes.items()}
        before = clip(host, right)['controllers']
        undo_redo(host, 'clip.move', dict(clipId=right, startBeat=6))
        assert clip(host, right)['controllers'] == before
        capture(host, track, lambda events: {(0xb0, 1, 11), (0xe0, 0, 32), (0xd0, 62, 0)} <= set(events),
                start=5.75, end=7)
        print('PASS split boundary and moved clip playback')
        dense = [point(i / 4096, i % 128) for i in range(4096)]
        host.edit('midi.cc_set', dict(clipId=right, lane='cc127', points=dense))
        assert clip(host, right)['controllers']['cc127'] == dense
        print('PASS 4096 points retained without decimation')
        copy = host.edit('clip.duplicate', dict(clipId=right, startBeat=10))['clipId']
        assert clip(host, copy)['controllers'] == clip(host, right)['controllers']
        print('PASS copied clip retains local controller points')
    with native_host(exe) as host:
        track = host.edit('track.add', dict(name='Offline bend', kind='instrument', instrument=True))['trackId']
        cid = add(host, track, [note(69, 0, 3)], length=4)

        def cycles():
            result = wait_for_job(host.client, host.edit('render.start', dict(seconds=1.25, bitDepth=32))['jobId'])
            rate, audio = float_wav(result['path'])
            left = audio[rate:2 * rate:2]  # 0.50 to 1.00 seconds, after the attack and bend.
            return sum(a <= 0 < b for a, b in zip(left, left[1:]))

        neutral = cycles()
        host.edit('midi.cc_set', dict(clipId=cid, lane='pitchbend', points=[point(.5, 1)]))
        bent = cycles()
        assert neutral > 0 and 1.10 < bent / neutral < 1.15, (neutral, bent)
        print('PASS offline synth receives full-range pitch bend', neutral, bent)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    run(parser.parse_args().exe)
