"""Native lower-zone MPE, including coexisting global controller data."""
from __future__ import annotations

import argparse
from pathlib import Path

from realtime_lock import realtime_suite
from test_midi_cc import capture, point
from test_midi_tools import add, clip, note, undo_redo
from test_v3 import ROOT, native_host


@realtime_suite()
def run(exe):
    with native_host(exe, inputs=True, test_midi=True, capture_midi_output=True,
                     midi_script={'clock': 'playing', 'events': []}) as host:
        track = host.edit('track.add', dict(name='MPE', kind='instrument', instrument=False))['trackId']
        config = dict(enabled=True, zone='lower', pitchBendRange=24)
        undo_redo(host, 'track.mpe', dict(trackId=track, **config))
        assert host.track(track)['mpe'] == config
        cid = add(host, track, [note(60, .25, 1), note(67, .5, 1)], length=3)
        expected = {
            'pitchbend': [point(.5, 12)],
            'pressure': [point(.625, 96)],
            'timbre': [point(0, 78), point(.75, 105)],
        }
        for kind, points in expected.items():
            undo_redo(host, 'midi.note_expression_set', dict(clipId=cid, noteIndex=0, kind=kind, points=points))
        host.edit('midi.note_expression_set', dict(clipId=cid, noteIndex=1, kind='pitchbend', points=[point(.5, -12)]))
        before = clip(host, cid)['notes']
        for kind, points in expected.items():
            result = before[0]['expression'][kind]
            assert len(result) == len(points)
            for actual, expected_point in zip(result, points):
                assert actual['beat'] == expected_point['beat']
                assert abs(actual['value'] - expected_point['value']) < 1e-5
        host.edit('midi.cc_set', dict(clipId=cid, lane='cc1', points=[point(.75, 23)]))
        print('PASS lower-zone settings, expression and undo')

        def expression(events):
            channels = {pitch: status & 15 for status, pitch, velocity in events
                        if status & 0xf0 == 0x90 and velocity > 0 and pitch in (60, 67)}
            c1, c2 = channels.get(60, 0), channels.get(67, 0)
            if not c1 or not c2 or c1 == c2:
                return False
            positive_bend = any(status == (0xe0 | c1) and abs((low | (high << 7)) - 12288) <= 1
                                for status, low, high in events)
            initial_timbre = (0xb0 | c1, 74, 78)
            return (positive_bend and {(0xe0 | c2, 0, 32), (0xd0 | c1, 96, 0), (0xb0 | c1, 74, 105),
                                       (0xb0, 1, 23), (0xb0, 6, 15), (0xb0 | c1, 6, 24), initial_timbre} <= set(events)
                    and events.index(initial_timbre) < events.index((0x90 | c1, 60, 90)))

        capture(host, track, expression, end=1.75)
        print('PASS distinct channels, per-note bend/pressure/timbre and global CC')
        host.edit('track.mpe', dict(trackId=track, enabled=False))
        capture(host, track, lambda events: (0x90, 60, 90) in events and (0x90, 67, 90) in events, end=1.75)
        assert clip(host, cid)['notes'] == before
        print('PASS disabled playback retains authored expression')

        host.edit('track.mpe', dict(trackId=track, enabled=True))
        pitches = range(48, 63)
        host.edit('midi.set_notes', dict(clipId=cid, notes=[note(pitch, .25, 1) for pitch in pitches]))
        capture(host, track, lambda events: {
            status & 15 for status, pitch, velocity in events
            if status & 0xf0 == 0x90 and velocity > 0 and pitch in pitches
        } == set(range(1, 16)), end=1.5)
        print('PASS 15 simultaneous voices use all lower-zone member channels')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    run(parser.parse_args().exe)
