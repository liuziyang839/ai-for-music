"""Host smoke test for afm_delay, afm_modulation, afm_utility and afm_dynamic_eq.

Starts a headless host (hardware MIDI disabled, no audio device) on a private
workspace with the project at 90 BPM, imports a generated signal, then for each
device adds it through the MCP tools, sets parameters in physical units, renders
offline and checks the result. Finishes with save/reopen persistence and undo.

    python tests/smoke_builtin_effects_host.py [--exe app/AIForMusic.exe]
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
sys.path.insert(0, str(ROOT / '.tools/python'))
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'ai'))
sys.path.insert(0, str(ROOT / 'tests'))
import numpy as np  # noqa: E402
import mcp_server  # noqa: E402
import tomi_demo  # noqa: E402
from tool_models import ParameterValue, RemovePlugin  # noqa: E402
from smoke_builtin_mixing_host import read_wav, write_wav  # noqa: E402

RATE = 48000
BPM = 90


def source_signal():
    """A click at 0.1 s (for echo timing), a 3 kHz tone and a 220 Hz tone in stereo, then 1.5 s of silence."""
    n = int(4 * RATE)
    t = np.arange(n) / RATE
    left = .1 * np.sin(2 * np.pi * 220 * t) + .3 * np.sin(2 * np.pi * 3000 * t)
    right = .1 * np.sin(2 * np.pi * 220 * t + .7) + .3 * np.sin(2 * np.pi * 3000 * t)
    audio = np.column_stack([left, right])
    audio[:int(.3 * RATE)] = 0
    audio[int(.1 * RATE)] = [.9, .9]
    audio[int(2.5 * RATE):] = 0
    return audio


def level_at(signal, frequency):
    t = np.arange(len(signal)) / RATE
    return 2 * abs(np.mean(signal * np.exp(-2j * np.pi * frequency * t)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/effects-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    (workspace / '.runtime').mkdir(parents=True)
    source = base / 'source.wav'
    write_wav(source, source_signal())
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **values))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str))
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        tool = lambda name, **kw: getattr(mcp_server, name)(**kw)
        host.call('project.create', {'name': 'Effects smoke', 'unsaved': 'discard'}, edit=True)
        host.call('tempo.set', {'beat': 0, 'bpm': BPM}, edit=True)
        track = host.call('track.add', {'name': 'Source', 'kind': 'audio'}, edit=True)['trackId']
        host.call('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 0, 'timing': 'original'}, edit=True)
        beats = 4 * BPM / 60
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=beats))['path'])
        dry = render()
        click = int(np.argmax(np.abs(dry[:RATE // 2, 0])))
        check(abs(click - .1 * RATE) < 48, 'baseline render has the click at 0.1 s', click_ms=click / RATE * 1000)

        def with_device(kind, values, keep=False):
            tool('add_plugin', track_id=track, builtin_type=kind)
            plugins = next(t for t in host.call('session.get')['tracks'] if t['id'] == track)['plugins']
            instance = next(p['id'] for p in plugins if p.get('builtinType') == kind)
            parameters = tool('get_plugin_parameters', instance_id=instance)['parameters']
            assert all('minimum' in p and 'maximum' in p and 'unit' in p for p in parameters), kind
            tool('set_plugin_parameters', instance_id=instance, values=[ParameterValue(parameter_id=k, value=v) for k, v in values.items()])
            wet = render()
            telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=instance)
            if not keep:
                tool('control_plugin', instance_id=instance, command=RemovePlugin(action='remove'))
            return wet, telemetry, instance

        # 1/4 at 90 BPM = 666.7 ms after the click; feedback 0, wet only.
        wet, telemetry, _ = with_device('afm_delay', {'division': 8, 'feedback': 0, 'mix': 1, 'lowCut': 20, 'highCut': 20000})
        echo = int(np.argmax(np.abs(wet[:RATE, 0])))
        check(abs((echo - click) / RATE * 1000 - 666.7) < 1.5 and abs(telemetry.get('delayMs', 0) - 666.7) < .1
              and telemetry.get('tempoBpm') == BPM, 'delay follows the project tempo (1/4 at 90 BPM), render and telemetry',
              echo_after_click_ms=(echo - click) / RATE * 1000, telemetry_ms=telemetry.get('delayMs'), telemetry_bpm=telemetry.get('tempoBpm'))
        wet, _, _ = with_device('afm_delay', {'sync': 0, 'time': 300, 'feedback': 60, 'mix': .5})
        tail = slice(int(2.6 * RATE), int(3.6 * RATE))
        check(np.sqrt(np.mean(wet[tail] ** 2)) > 1e-3 > np.sqrt(np.mean(dry[tail] ** 2)) + 1e-9,
              'delay repeats ring past the end of the audio', tail_rms=float(np.sqrt(np.mean(wet[tail] ** 2))))
        wet, _, _ = with_device('afm_modulation', {'mode': 0, 'voices': 3, 'mix': 1})
        body = slice(int(.5 * RATE), int(2.4 * RATE))
        change = 20 * np.log10(np.std(wet[body]) / np.std(dry[body]))
        check(abs(change) < 3 and np.max(np.abs(wet[body] - dry[body])) > .01, 'chorus is audible at similar level', level_db=float(change))
        wet, _, _ = with_device('afm_utility', {'invertLeft': 1, 'gain': -6})
        expected = dry * 10 ** (-6 / 20) * np.array([-1, 1])
        check(np.max(np.abs(wet - expected)) < 1e-4, 'utility flips the left polarity and drops 6 dB',
              max_error=float(np.max(np.abs(wet - expected))))
        deq = {'b3.enabled': 1, 'b3.frequency': 3000, 'b3.q': 1, 'b3.threshold': -40, 'b3.ratio': 20, 'b3.range': -6}
        wet, telemetry, _ = with_device('afm_dynamic_eq', deq)
        cut = 20 * np.log10(level_at(wet[body, 0], 3000) / level_at(dry[body, 0], 3000))
        kept = 20 * np.log10(level_at(wet[body, 0], 220) / level_at(dry[body, 0], 220))
        check(abs(cut + 6) < .5 and abs(kept) < .3, 'dynamic EQ cuts the loud 3 kHz tone only', cut_3k_db=float(cut), at_220_db=float(kept))

        check(bool(tool('add_plugin', track_id='master', builtin_type='afm_utility')), 'utility can go on the master')
        _, _, instance = with_device('afm_dynamic_eq', deq, keep=True)
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        source_track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Source')
        reopened = next(p for p in source_track['plugins'] if p.get('builtinType') == 'afm_dynamic_eq')
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=reopened['id'])['parameters']}
        check(texts['b3.frequency'].startswith('3000') and texts['b3.range'].startswith('-6'), 'dynamic EQ bands survive save and reopen',
              frequency=texts['b3.frequency'], range=texts['b3.range'])
        before = len(source_track['plugins'])
        tool('add_plugin', track_id=source_track['id'], builtin_type='afm_delay')
        tool('edit_history', action='undo')
        after = len(next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Source')['plugins'])
        check(after == before, 'adding a device is one undo step', before=before, after=after)

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1, default=str), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all host smoke checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
