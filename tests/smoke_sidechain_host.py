"""Host test for the extended sidechain: several sources per effect, per-source gain, pre/post-fader taps.

A steady 220 Hz pad carries an afm_compressor keyed from a kick (hits on the beat) and a snare
(hits on the off-beat). Renders measure the pad's 220 Hz level just after each hit. Headless
host, hardware MIDI disabled, no audio device.

    python tests/smoke_sidechain_host.py [--exe app/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import asyncio
import json
from pathlib import Path
import shutil
import sys
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
for extra in ('.tools/python', 'scripts', 'ai', 'tests'):
    sys.path.insert(0, str(ROOT / extra))
import numpy as np  # noqa: E402
import mcp_server  # noqa: E402
import tomi_demo  # noqa: E402
from smoke_builtin_mixing_host import read_wav, write_wav  # noqa: E402

RATE = 48000
SECONDS = 4.0


def level_at(signal, frequency):
    t = np.arange(len(signal)) / RATE
    return 2 * abs(np.mean(signal * np.exp(-2j * np.pi * frequency * t)))


def hits(offset, length, body):
    n = int(SECONDS * RATE)
    out = np.zeros(n)
    for start in np.arange(offset, SECONDS - .3, .5):
        i = int(start * RATE)
        out[i:i + int(length * RATE)] = body[:int(length * RATE)]
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/sidechain-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    (workspace / '.runtime').mkdir(parents=True)
    t = np.arange(int(SECONDS * RATE)) / RATE
    pad = .3 * np.sin(2 * np.pi * 220 * t)
    kick = hits(0.0, .04, .8 * np.sin(2 * np.pi * 60 * np.arange(RATE) / RATE))
    snare = hits(.25, .04, .6 * np.random.default_rng(3).normal(size=RATE))
    files = {}
    for name, mono in (('pad', pad), ('kick', kick), ('snare', snare)):
        files[name] = base / f'{name}.wav'
        write_wav(files[name], np.column_stack([mono, mono]))
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **values))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str))
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        host.call('project.create', {'name': 'Sidechain smoke', 'unsaved': 'discard'}, edit=True)
        ids = {}
        for name in ('pad', 'kick', 'snare'):
            ids[name] = host.call('track.add', {'name': name.capitalize(), 'kind': 'audio'}, edit=True)['trackId']
            host.call('audio.import', {'trackId': ids[name], 'path': str(files[name]), 'startBeat': 0, 'timing': 'original'}, edit=True)
        compressor = host.call('plugin.builtin', {'trackId': ids['pad'], 'type': 'afm_compressor'}, edit=True)['instanceId']
        settings = dict(threshold=-40, ratio=20, attack=.5, release=40, knee=0)
        params = {p['id']: p for p in host.call('plugin.parameters', {'instanceId': compressor})}
        for key, value in settings.items():
            spec = params[key]
            host.call('plugin.parameter_set', {'instanceId': compressor, 'parameterId': key,
                                               'normalized': (value - spec['minimum']) / (spec['maximum'] - spec['minimum'])}, edit=True)
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=SECONDS * 2))['path'])

        def ducking(audio, offset):
            """Pad 220 Hz level 15-35 ms after the hits at `offset` (+k x 0.5 s) relative to 170-230 ms after them."""
            during = np.mean([level_at(audio[int((o + .015) * RATE):int((o + .035) * RATE), 0], 220) for o in np.arange(offset, 3.5, .5)])
            between = np.mean([level_at(audio[int((o + .17) * RATE):int((o + .23) * RATE), 0], 220) for o in np.arange(offset, 3.5, .5)])
            return float(20 * np.log10(during / between))

        def route(sources):
            return host.call('routing.sidechain_set', {'instanceId': compressor, 'sources': sources}, edit=True)

        # Reference: the pad with the compressor bypassed. Without a sidechain the compressor keys from
        # the pad itself and holds it down.
        between_hits = slice(int(.17 * RATE), int(.23 * RATE))
        host.call('plugin.enable', {'instanceId': compressor, 'enabled': False}, edit=True)
        reference = level_at(render()[between_hits, 0], 220)
        host.call('plugin.enable', {'instanceId': compressor, 'enabled': True}, edit=True)
        plain = render()
        own = 20 * np.log10(level_at(plain[between_hits, 0], 220) / reference)
        result = route([{'trackId': ids['kick']}, {'trackId': ids['snare']}])
        both = render()
        released = 20 * np.log10(level_at(both[between_hits, 0], 220) / reference)
        check(own < -20 and abs(released) < .5, 'keyed by the drums, the pad is back to full level between hits',
              self_keyed_db=float(own), between_hits_db=float(released))
        check(len(result['sources']) == 2 and ducking(both, 0) < -10 and ducking(both, .25) < -10,
              'two sources: the pad ducks on kick and on snare', kick_db=ducking(both, 0), snare_db=ducking(both, .25))
        state = next(p for t in host.call('session.get')['tracks'] if t['id'] == ids['pad'] for p in t['plugins'] if p['id'] == compressor)
        check(len(state.get('sidechainSources', [])) == 2 and state.get('sidechainSourceId') == ids['kick'],
              'the project snapshot lists both sources', sources=state.get('sidechainSources'))

        mcp_server.set_mix(track_id=ids['kick'], gain_db=-60)
        route([{'trackId': ids['kick'], 'preFader': False}])
        post = render()
        route([{'trackId': ids['kick'], 'preFader': True}])
        pre = render()
        check(ducking(post, 0) > -3 and ducking(pre, 0) < -10, 'kick fader at -60 dB: post-fader tap stops, pre-fader tap still keys',
              post_db=ducking(post, 0), pre_db=ducking(pre, 0))
        mcp_server.set_mix(track_id=ids['kick'], gain_db=0)
        route([{'trackId': ids['kick'], 'gainDb': -40}])
        quiet = render()
        check(ducking(quiet, 0) > -3, 'source gain -40 dB keeps the kick under the threshold', kick_db=ducking(quiet, 0))

        simple = host.call('routing.sidechain_set', {'instanceId': compressor, 'sourceTrackId': ids['snare']}, edit=True)
        single = render()
        check(simple['sources'] == [{'trackId': ids['snare'], 'gainDb': 0.0, 'preFader': False}] and ducking(single, .25) < -10
              and ducking(single, 0) > -3, 'the simple single-source form still works and replaces the list', snare_db=ducking(single, .25))
        try:
            route([{'trackId': ids['pad']}])
            check(False, 'a track cannot key its own effect')
        except RuntimeError as error:
            check('own effect' in str(error), 'a track cannot key its own effect', error=str(error)[:80])

        route([{'trackId': ids['kick']}, {'trackId': ids['snare'], 'gainDb': -6, 'preFader': True}])
        host.call('edit.undo', {}, edit=True)
        undone = next(p for t in host.call('session.get')['tracks'] if t['id'] == ids['pad'] for p in t['plugins'] if p['id'] == compressor)
        check(undone.get('sidechainSources') == [{'trackId': ids['snare'], 'gainDb': 0.0, 'preFader': False}],
              'undo restores the previous routing', sources=undone.get('sidechainSources'))
        host.call('edit.redo', {}, edit=True)
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        tracks = {t['name']: t for t in host.call('session.get')['tracks']}
        reopened = next(p for p in tracks['Pad']['plugins'] if p.get('builtinType') == 'afm_compressor')
        check([(s['gainDb'], s['preFader']) for s in reopened.get('sidechainSources', [])] == [(0.0, False), (-6.0, True)],
              'sources, gains and taps survive save and reopen', sources=reopened.get('sidechainSources'))
        reloaded = render()
        check(ducking(reloaded, 0) < -10 and ducking(reloaded, .25) < -10, 'the reopened project still ducks on both',
              kick_db=ducking(reloaded, 0), snare_db=ducking(reloaded, .25))
        host.call('track.delete', {'trackId': tracks['Snare']['id']}, edit=True)
        after = next(p for t in host.call('session.get')['tracks'] if t['name'] == 'Pad' for p in t['plugins'] if p.get('builtinType') == 'afm_compressor')
        check([s['trackId'] for s in after.get('sidechainSources', [])] == [tracks['Kick']['id']],
              'removing a source track drops it from the list', sources=after.get('sidechainSources'))

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1, default=str), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all sidechain checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
