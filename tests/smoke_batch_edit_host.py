"""Host test for cross-track batch edits: every multi-selection edit the UI sends (ui/src/lib/batchEdit.ts)
is one host request and one undo step, and a batch that fails part-way changes nothing.

Two audio tracks and an instrument track; the requests below are the ones the batch helpers build.
Headless host, hardware MIDI disabled, no audio device.

    python tests/smoke_batch_edit_host.py [--exe app/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
for extra in ('.tools/python', 'scripts', 'tests'):
    sys.path.insert(0, str(ROOT / extra))
import numpy as np  # noqa: E402
import tomi_demo  # noqa: E402
from smoke_builtin_mixing_host import write_wav  # noqa: E402

RATE = 48000


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/batch-edit-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    (workspace / '.runtime').mkdir(parents=True)
    t = np.arange(4 * RATE) / RATE
    files = {}
    for name, level in (('vox', .1), ('gtr', .3)):
        files[name] = base / f'{name}.wav'
        mono = level * np.sin(2 * np.pi * 330 * t)
        write_wav(files[name], np.column_stack([mono, mono]))
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **values))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str))
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host:
        edit = lambda method, params: host.call(method, params, edit=True)
        session = lambda: host.call('session.get')
        undo = lambda: edit('edit.undo', {})
        edit('project.create', {'name': 'Batch smoke', 'unsaved': 'discard'})
        ids, clips = {}, {}
        for name in ('vox', 'gtr'):
            ids[name] = edit('track.add', {'name': name.capitalize(), 'kind': 'audio'})['trackId']
            edit('audio.import', {'trackId': ids[name], 'path': str(files[name]), 'startBeat': 0, 'timing': 'original'})
        keys = edit('plugin.builtin', {'type': '4osc', 'newTrack': True})['trackId']
        ids['keys'] = keys
        edit('midi.add', {'trackId': keys, 'startBeat': 0, 'lengthBeats': 8,
                          'notes': [{'pitch': p, 'startBeat': i, 'lengthBeats': 1, 'velocity': 90} for i, p in enumerate((60, 64, 67))]})

        def state():
            tracks = {t['id']: t for t in session()['tracks']}
            return tracks, {c['id']: c for t in tracks.values() for c in t['clips']}

        tracks, all_clips = state()
        clips = {name: tracks[ids[name]]['clips'][0]['id'] for name in ids}
        audio = [clips['vox'], clips['gtr']]

        def batch(steps):
            return edit('batch.apply', {'steps': steps})

        # Clip gain on two tracks: one request, one undo.
        batch([{'method': 'clip.audio_set', 'params': {'clipId': c, 'gainDb': 3}} for c in audio])
        _, after = state()
        undo()
        _, undone = state()
        check(all(after[c].get('gainDb') == 3 for c in audio) and all(undone[c].get('gainDb', 0) == 0 for c in audio),
              'clip gain across tracks: one step, one undo', after=[after[c].get('gainDb') for c in audio])

        # Normalize two clips of different level to -1 dBFS.
        batch([{'method': 'clip.normalize', 'params': {'clipId': c, 'targetDb': -1}} for c in audio])
        _, after = state()
        gains = [after[c].get('gainDb', 0) for c in audio]
        expected = [-1 - 20 * np.log10(.1), -1 - 20 * np.log10(.3)]
        undo()
        _, undone = state()
        check(all(abs(g - e) < .3 for g, e in zip(gains, expected)) and all(undone[c].get('gainDb', 0) == 0 for c in audio),
              'normalize brings both clips to -1 dBFS; one undo', gains=gains, expected=expected)

        # Transpose audio and MIDI together.
        batch([{'method': 'clip.audio_set', 'params': {'clipId': clips['vox'], 'transpose': 2}},
               {'method': 'midi.logical', 'params': {'targets': [{'clipId': clips['keys']}], 'mode': 'transform', 'conditions': [],
                                                     'actions': [{'property': 'pitch', 'op': 'add', 'value': 2}]}}])
        _, after = state()
        pitches = sorted(n['pitch'] for n in after[clips['keys']]['notes'])
        undo()
        _, undone = state()
        check(after[clips['vox']].get('transpose') == 2 and pitches == [62, 66, 69]
              and sorted(n['pitch'] for n in undone[clips['keys']]['notes']) == [60, 64, 67] and undone[clips['vox']].get('transpose', 0) == 0,
              'transpose: audio pitch and MIDI notes in one step, one undo', midi=pitches)

        # Split every selected clip at beat 2 (native multi-target command).
        edit('clip.split', {'clipIds': [clips['vox'], clips['gtr'], clips['keys']], 'beat': 2})
        split_counts = [len(t['clips']) for t in state()[0].values() if t['id'] in ids.values()]
        undo()
        check(split_counts == [2, 2, 2] and [len(t['clips']) for t in state()[0].values() if t['id'] in ids.values()] == [1, 1, 1],
              'split across three tracks; one undo', counts=split_counts)

        # Rename series in arrangement order.
        batch([{'method': 'clip.rename', 'params': {'clipId': c, 'name': f'Take {i + 1}'}} for i, c in enumerate(audio)])
        _, after = state()
        check([after[c]['name'] for c in audio] == ['Take 1', 'Take 2'], 'rename series', names=[after[c]['name'] for c in audio])

        # Linked faders: every selected fader moves by the same amount.
        edit('track.gain', {'trackId': ids['vox'], 'db': 0})
        edit('track.gain', {'trackId': ids['gtr'], 'db': -6})
        batch([{'method': 'track.gain', 'params': {'trackId': ids['vox'], 'db': -2}},
               {'method': 'track.gain', 'params': {'trackId': ids['gtr'], 'db': -8}}])
        tracks, _ = state()
        moved = [tracks[ids['vox']]['gainDb'], tracks[ids['gtr']]['gainDb']]
        undo()
        tracks, _ = state()
        restored = [tracks[ids['vox']]['gainDb'], tracks[ids['gtr']]['gainDb']]
        check(moved == [-2, -8] and restored == [0, -6], 'linked faders keep their offset; one undo', moved=moved, restored=restored)

        # Duplicate and delete several tracks.
        before = len(session()['tracks'])
        batch([{'method': 'track.duplicate', 'params': {'trackId': ids[n]}} for n in ('vox', 'keys')])
        duplicated = len(session()['tracks'])
        undo()
        check(duplicated == before + 2 and len(session()['tracks']) == before, 'duplicate two tracks; one undo',
              before=before, after=duplicated)
        batch([{'method': 'track.delete', 'params': {'trackId': ids[n]}} for n in ('vox', 'gtr')])
        deleted = len(session()['tracks'])
        undo()
        tracks, _ = state()
        check(deleted == before - 2 and ids['vox'] in tracks and ids['gtr'] in tracks and tracks[ids['vox']]['clips'],
              'delete two tracks; one undo brings them back with their clips', after=deleted)

        # All-or-nothing: a failing last step leaves the earlier ones undone.
        try:
            batch([{'method': 'clip.mute', 'params': {'clipId': clips['vox'], 'enabled': True}},
                   {'method': 'clip.audio_set', 'params': {'clipId': 'missing', 'gainDb': 1}}])
            check(False, 'a failing batch changes nothing')
        except RuntimeError as error:
            _, now = state()
            check(not now[clips['vox']].get('muted'), 'a failing batch changes nothing', error=str(error)[:80])

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1, default=str), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all batch edit checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
