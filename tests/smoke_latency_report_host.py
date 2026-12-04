"""Host test for the whole signal-chain latency report (routing.latency).

Look-ahead limiters and a gate give exactly known plugin latencies. Two tracks feed a bus, one of them keyed
by the other (the sidechain makes it wait), a third track sends to an aux return, and the master has its
own limiter. The report must match the arithmetic of the graph, agree with the running engine's own
latency, and follow edits (bypass keeps latency during playback, removing a plugin drops it).
Headless host on the test audio device (no hardware), hardware MIDI disabled.

    python tests/smoke_latency_report_host.py [--exe app/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
for extra in ('.tools/python', 'scripts', 'tests'):
    sys.path.insert(0, str(ROOT / extra))
import numpy as np  # noqa: E402
from smoke_builtin_mixing_host import write_wav  # noqa: E402
from test_v3 import native_host  # noqa: E402

RATE = 48000


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/latency-report-smoke'
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    tone = base / 'tone.wav'
    mono = .1 * np.sin(2 * np.pi * 220 * np.arange(2 * RATE) / RATE)
    write_wav(tone, np.column_stack([mono, mono]))
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **values))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str))
        if not ok:
            failures.append(name)

    with native_host(args.exe, inputs=True, audio_config={}) as h:
        edit = h.edit
        read = lambda method, params=None: h.read(method, params or {})
        ids = {}
        for name, kind in (('A', 'audio'), ('B', 'audio'), ('C', 'audio'), ('Bus', 'group'), ('Verb', 'return')):
            ids[name] = edit('track.add', {'name': name, 'kind': kind})['trackId']
            if kind == 'audio':
                edit('audio.import', {'trackId': ids[name], 'path': str(tone), 'startBeat': 0, 'timing': 'original'})
        edit('routing.output_set', {'trackIds': [ids['A'], ids['B']], 'outputId': ids['Bus']})

        def device(track, kind, **values):
            instance = edit('plugin.builtin', {'trackId': track, 'type': kind})['instanceId']
            params = {p['id']: p for p in read('plugin.parameters', {'instanceId': instance})}
            for key, value in values.items():
                spec = params[key]
                edit('plugin.parameter_set', {'instanceId': instance, 'parameterId': key,
                                              'normalized': (value - spec['minimum']) / (spec['maximum'] - spec['minimum'])})
            return instance

        plugins = {
            'A': device(ids['A'], 'afm_limiter', lookahead=5),
            'B': device(ids['B'], 'afm_gate', lookahead=2, range=0),
            'Bus': device(ids['Bus'], 'afm_limiter', lookahead=1),
            'C': device(ids['C'], 'afm_limiter', lookahead=3),
            'Verb': device(ids['Verb'], 'afm_limiter', lookahead=2),
            'master': device('master', 'afm_limiter', lookahead=.5),
        }
        keyed = device(ids['B'], 'afm_compressor')
        edit('routing.sidechain_set', {'instanceId': keyed, 'sourceTrackId': ids['A']})
        edit('routing.send_set', {'trackId': ids['C'], 'returnId': ids['Verb'], 'db': -6})
        latency = {name: read('plugin.telemetry', {'instanceId': instance})['latencySamples'] for name, instance in plugins.items()}
        compressor = read('plugin.telemetry', {'instanceId': keyed})['latencySamples']

        def report():
            # The running engine reports its latency once the graph is built; give it a moment after edits.
            deadline = time.monotonic() + 5
            while True:
                r = read('routing.latency')
                if r.get('engineSamples') == r['totalSamples'] or time.monotonic() > deadline:
                    return r
                time.sleep(.1)

        edit('transport.play', {})
        r = report()
        tracks = {t['name']: t for t in r['tracks']}
        # Expected graph arithmetic.
        a = latency['A']
        b_key = max(latency['B'], a)                       # the compressor on B waits for A's output
        b = b_key + compressor
        bus = max(a, b) + latency['Bus']
        c = latency['C']                                   # the send follows C's limiter
        verb = c + latency['Verb']
        total = max(bus, c, verb) + latency['master']
        check(all(v > 0 for v in latency.values()), 'look-ahead plugins report latency', latency=latency, compressor=compressor)
        check(tracks['A']['outputSamples'] == a and tracks['B']['outputSamples'] == b and tracks['Bus']['outputSamples'] == bus
              and tracks['C']['outputSamples'] == c and tracks['Verb']['outputSamples'] == verb,
              'each track output matches the chain arithmetic',
              got={n: tracks[n]['outputSamples'] for n in tracks}, expected=dict(A=a, B=b, Bus=bus, C=c, Verb=verb))
        wait = next(p for p in tracks['B']['plugins'] if p['instanceId'] == keyed)
        check(wait['waitSamples'] == b_key - latency['B'] and wait['sidechainSources'][0]['tapSamples'] == a,
              'the sidechained compressor waits for its key', wait=wait['waitSamples'])
        check(r['totalSamples'] == total and r['master']['ownSamples'] == latency['master'],
              'total = slowest path into the master + the master chain', total=r['totalSamples'], expected=total)
        check(r['engineSamples'] == r['totalSamples'], 'the running engine reports the same total latency',
              engine=r['engineSamples'], model=r['totalSamples'])
        paths = {n: tracks[n]['pathSamples'] for n in tracks}
        check(paths['A'] == latency['A'] + latency['Bus'] + latency['master'] and paths['C'] == latency['C'] + latency['master']
              and all(tracks[n]['compensationSamples'] == total - paths[n] for n in tracks),
              'path latency and compensation per track add up to the total', paths=paths,
              compensation={n: tracks[n]['compensationSamples'] for n in tracks})
        joins = {(j['kind'], j['fromTrackId']): j for j in tracks['Verb']['joins'] + tracks['Bus']['joins']}
        check(joins[('send', ids['C'])]['tapSamples'] == c and joins[('output', ids['A'])]['delaySamples'] == bus - latency['Bus'] - a,
              'joins: the aux send arrives after C\'s limiter; A waits at the bus for B', joins=len(joins))

        # Bypass keeps the latency in the playback graph; removing the plugin drops it.
        edit('plugin.enable', {'instanceId': plugins['master'], 'enabled': False})
        bypassed = report()
        master_row = bypassed['master']['plugins'][0] if bypassed['master']['plugins'] else {}
        check(bypassed['totalSamples'] == total and master_row.get('bypassed') and bypassed['engineSamples'] == total,
              'a bypassed plugin keeps its latency during playback', total=bypassed['totalSamples'])
        edit('plugin.remove', {'instanceId': plugins['master']})
        removed = report()
        check(removed['totalSamples'] == total - latency['master'] and removed['engineSamples'] == removed['totalSamples'],
              'removing the master limiter shortens the total', total=removed['totalSamples'], engine=removed['engineSamples'])
        edit('transport.stop', {})
        r_stop = read('routing.latency')
        check(r_stop['totalSamples'] == removed['totalSamples'] and r_stop['device']['blockSamples'] > 0,
              'the report works while stopped and lists the device', device=r_stop['device'])
        revision = read('session.get')['revision']
        read('routing.latency')
        check(read('session.get')['revision'] == revision and not read('session.get').get('canRedo'),
              'reading the report does not change the project or the undo history')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1, default=str), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all latency report checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
