"""Host test for the arranger's audio clip edits (src/AudioClipEdits.cpp): silence detection and strip silence, slip,
time stretch and repeat. Each edit is one host request and one undo step.

The source is a 4 s file at 48 kHz: tones at 0.0-0.5 s, 1.5-2.0 s and 3.0-3.5 s, silence (-80 dBFS noise) between.
Headless host, hardware MIDI disabled, no audio device.

    python tests/smoke_audio_clip_edits_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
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
TONES = [(0.0, 0.5), (1.5, 2.0), (3.0, 3.5)]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'build/AIForMusic_artefacts/Release/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/audio-clip-edits-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    (workspace / '.runtime').mkdir(parents=True)
    t = np.arange(4 * RATE) / RATE
    mono = 1e-4 * np.random.default_rng(1).standard_normal(t.size)
    for a, b in TONES:
        inside = (t >= a) & (t < b)
        mono[inside] = .4 * np.sin(2 * np.pi * 440 * t[inside])
    source = base / 'phrases.wav'
    write_wav(source, np.column_stack([mono, mono]))
    failures = []

    def check(ok, name, **values):
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str), flush=True)
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host:
        edit = lambda method, params: host.call(method, params, edit=True)
        read = lambda method, params: host.call(method, params)
        undo = lambda: edit('edit.undo', {})
        edit('project.create', {'name': 'Audio clip edits smoke', 'unsaved': 'discard'})
        track = edit('track.add', {'name': 'Vox', 'kind': 'audio'})['trackId']
        edit('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 0, 'timing': 'original'})

        def clips():
            return sorted(next(x for x in host.call('session.get')['tracks'] if x['id'] == track)['clips'], key=lambda c: c['startBeat'])

        clip = clips()[0]
        bpm = host.call('session.get').get('bpm') or host.call('session.get').get('tempo') or 120
        beat = lambda seconds: seconds * bpm / 60

        # Silence detection: three regions, each from its tone start - pre to its end + post.
        settings = {'thresholdDb': -40, 'minSilenceMs': 100, 'preMs': 10, 'postMs': 60, 'minRegionMs': 30}
        found = read('audio.silence_detect', {'clipId': clip['id'], **settings})
        expected = [(beat(max(0, a - .01)), beat(b + .06)) for a, b in TONES]
        regions = found['regions']
        close = len(regions) == 3 and all(abs(r[0] - e[0]) < beat(.012) and abs(r[1] - e[1]) < beat(.012) for r, e in zip(regions, expected))
        check(close, 'silence detection finds the three phrases with pre / post time', regions=regions, expected=expected)
        check(abs(found['silentFraction'] - (1 - sum(e[1] - e[0] for e in expected) / clip['lengthBeats'])) < .02 and len(found['levels']) > 50,
              'detection reports the silent share and a level overview', silent=found['silentFraction'], columns=len(found['levels']))
        higher = read('audio.silence_detect', {'clipId': clip['id'], **settings, 'thresholdDb': -6})
        check(higher['regions'] == [], 'a threshold above the tones leaves nothing', regions=higher['regions'])
        bridged = read('audio.silence_detect', {'clipId': clip['id'], **settings, 'minSilenceMs': 1200})
        check(len(bridged['regions']) == 1, 'gaps shorter than the shortest silence are kept (one region)', regions=bridged['regions'])

        # Strip silence: three clips at the phrases, short fades on the cut edges; one undo restores the clip.
        stripped = edit('clip.strip_silence', {'clipId': clip['id'], **settings, 'fadeMs': 5})
        pieces = clips()
        starts = [p['startBeat'] for p in pieces]
        check(len(pieces) == 3 and stripped['removed'] >= 2 and all(abs(s - e[0]) < beat(.012) for s, e in zip(starts, expected)),
              'strip silence leaves one clip per phrase', starts=starts, removed=stripped['removed'])
        check(all((p.get('fadeOutMs') or 0) > 0 for p in pieces) and all((p.get('fadeInMs') or 0) > 0 for p in pieces[1:]),
              'the new cut edges get short fades', fades=[(p.get('fadeInMs'), p.get('fadeOutMs')) for p in pieces])
        undo()
        restored = clips()
        check(len(restored) == 1 and abs(restored[0]['lengthBeats'] - clip['lengthBeats']) < 1e-6, 'strip silence is one undo step')

        # Slip: trim the start so there is audio before the window, then slide the content.
        edit('clip.resize', {'clipId': clip['id'], 'startBeat': beat(1.0), 'lengthBeats': clip['lengthBeats'] - beat(1.0)})
        trimmed = clips()[0]
        slipped = edit('clip.slip', {'clipId': clip['id'], 'deltaBeats': beat(.5)})
        after = clips()[0]
        check(abs(after['startBeat'] - trimmed['startBeat']) < 1e-9 and abs(after['lengthBeats'] - trimmed['lengthBeats']) < 1e-9
              and abs(slipped['offsetSeconds'] - .5) < 1e-6 and not slipped['clamped'],
              'slip moves the audio, not the clip (offset 1.0 s -> 0.5 s)', offset=slipped['offsetSeconds'], start=after['startBeat'])
        found = read('audio.silence_detect', {'clipId': clip['id'], **settings})
        first = found['regions'][0][0] if found['regions'] else None
        check(first is not None and abs(first - (trimmed['startBeat'] + beat(1.5 - .5 - .01))) < beat(.012),
              'after the slip the second phrase sounds 0.5 s later', first=first)
        clamped = edit('clip.slip', {'clipId': clip['id'], 'deltaBeats': beat(5)})
        check(clamped['clamped'] and abs(clamped['offsetSeconds']) < 1e-9, 'slipping past the source start stops at it', result=clamped)
        undo(); undo(); undo()
        check(abs(clips()[0]['startBeat']) < 1e-9 and abs(clips()[0]['lengthBeats'] - clip['lengthBeats']) < 1e-6, 'slip and trim undo step by step')

        # Time stretch: twice as long, the phrases at twice the times.
        stretched = edit('clip.stretch', {'clipId': clip['id'], 'startBeat': 0, 'lengthBeats': clip['lengthBeats'] * 2})
        after = clips()[0]
        found = read('audio.silence_detect', {'clipId': clip['id'], **settings, 'preMs': 0, 'postMs': 0})
        starts = [r[0] for r in found['regions']]
        check(abs(after['lengthBeats'] - 2 * clip['lengthBeats']) < 1e-6 and abs(stretched['percent'] - 200) < 1e-6
              and len(starts) == 3 and all(abs(s - beat(2 * a)) < beat(.03) for s, (a, _) in zip(starts, TONES)),
              'stretch to 200 %: twice the length, phrases at twice the times', starts=starts, speed=stretched['speedRatio'])
        undo()
        check(abs(clips()[0]['lengthBeats'] - clip['lengthBeats']) < 1e-6, 'stretch is one undo step')
        try:
            edit('clip.stretch', {'clipId': clip['id'], 'startBeat': 0, 'lengthBeats': clip['lengthBeats'] * 5})
            check(False, 'a 500 % stretch is refused')
        except Exception as error:  # noqa: BLE001 - the host's refusal
            check('400%' in str(error) or '400 %' in str(error) or 'Stretch' in str(error), 'a 500 % stretch is refused', error=str(error)[:120])

        # Repeat: three copies back to back, one undo.
        repeated = edit('clip.repeat', {'clipId': clip['id'], 'count': 3})
        starts = [c['startBeat'] for c in clips()]
        check(len(repeated['clipIds']) == 3 and all(abs(s - i * clip['lengthBeats']) < 1e-6 for i, s in enumerate(starts)),
              'repeat x3 places the copies back to back', starts=starts)
        undo()
        check(len(clips()) == 1, 'repeat is one undo step')

    print(f"{'all audio clip edit checks passed' if not failures else 'FAILED: ' + ', '.join(failures)}")
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
