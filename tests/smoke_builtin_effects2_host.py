"""Host smoke test for afm_convolution (with a loaded impulse file), afm_amp, afm_tape,
afm_auto_filter, afm_tremolo and afm_lofi.

Starts a headless host (hardware MIDI disabled, no audio device) on a private
workspace at 90 BPM, imports a generated signal, renders through each device via
the MCP tools, and checks the result; then save/reopen keeps the loaded impulse.

    python tests/smoke_builtin_effects2_host.py [--exe app/AIForMusic.exe]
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
from tool_models import ParameterValue, RemovePlugin  # noqa: E402
from smoke_builtin_mixing_host import read_wav, write_wav  # noqa: E402

RATE = 48000
BPM = 90


def level_at(signal, frequency):
    t = np.arange(len(signal)) / RATE
    return 2 * abs(np.mean(signal * np.exp(-2j * np.pi * frequency * t)))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/effects2-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    (workspace / '.runtime').mkdir(parents=True)
    # Source: a click at 0.1 s, then a steady 440 Hz tone with a little noise, silence after 3 s.
    n = 4 * RATE
    t = np.arange(n) / RATE
    rng = np.random.default_rng(12)
    mono = .2 * np.sin(2 * np.pi * 440 * t) + .02 * rng.normal(size=n)
    mono[:int(.5 * RATE)] = 0
    mono[int(.1 * RATE)] = .9
    mono[3 * RATE:] = 0
    source = base / 'source.wav'
    write_wav(source, np.column_stack([mono, mono]))
    # Impulse response: 1 at 0 ms and 0.5 at 100 ms (unit-energy normalised by the reverb).
    impulse = np.zeros((int(.2 * RATE), 2)); impulse[0] = 1; impulse[int(.1 * RATE)] = .5
    impulse_file = base / 'two-taps.wav'
    write_wav(impulse_file, impulse)
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **values))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str))
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        tool = lambda name, **kw: getattr(mcp_server, name)(**kw)
        host.call('project.create', {'name': 'Effects smoke 2', 'unsaved': 'discard'}, edit=True)
        host.call('tempo.set', {'beat': 0, 'bpm': BPM}, edit=True)
        track = host.call('track.add', {'name': 'Source', 'kind': 'audio'}, edit=True)['trackId']
        host.call('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 0, 'timing': 'original'}, edit=True)
        beats = 4 * BPM / 60
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=beats))['path'])
        dry = render()
        click = int(np.argmax(np.abs(dry[:int(.4 * RATE), 0])))
        body = slice(int(.8 * RATE), int(2.8 * RATE))

        def device(kind, values, keep=False, extra=None):
            tool('add_plugin', track_id=track, builtin_type=kind)
            plugins = next(t for t in host.call('session.get')['tracks'] if t['id'] == track)['plugins']
            instance = next(p['id'] for p in plugins if p.get('builtinType') == kind)
            if extra:
                extra(instance)
            if values:
                tool('set_plugin_parameters', instance_id=instance, values=[ParameterValue(parameter_id=k, value=v) for k, v in values.items()])
            wet = render()
            telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=instance)
            if not keep:
                tool('control_plugin', instance_id=instance, command=RemovePlugin(action='remove'))
            return wet, telemetry, instance

        # Convolution latency (256) must be compensated: mix 0 renders the source unchanged in time.
        wet, telemetry, _ = device('afm_convolution', {'mix': 0})
        check(int(np.argmax(np.abs(wet[:int(.4 * RATE), 0]))) == click and telemetry.get('latencySamples') == 256,
              'convolution latency is compensated (click stays put)', latency=telemetry.get('latencySamples'))
        loaded = {}
        def load(instance):
            loaded['result'] = tool('load_impulse_response', instance_id=instance, path=str(impulse_file))
        wet, telemetry, reverb = device('afm_convolution', {'mix': 1, 'lowCut': 20, 'highCut': 20000}, keep=True, extra=load)
        state = mcp_server.get_plugin_state(instance_id=reverb) if hasattr(mcp_server, 'get_plugin_state') else {}
        stored = Path(str(state.get('properties', {}).get('impulse', '')))
        first, second = wet[click, 0], wet[click + int(.1 * RATE), 0]
        scale = 1 / np.sqrt(1.25)
        check(abs(first / dry[click, 0] - scale) < .01 and abs(second / first - .5) < .01,
              'loaded two-tap impulse: echo at +100 ms with half the level, unit-energy scaled',
              first_gain=float(first / dry[click, 0]), echo_ratio=float(second / first), expected_first=float(scale))
        check('Assets' in stored.parts and stored.exists() and telemetry.get('impulseFile') == 'two-taps',
              'impulse file copied into the project Assets', stored=str(stored), file_name=telemetry.get('impulseFile'))
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        again = render()
        check(abs(again[click + int(.1 * RATE), 0] / again[click, 0] - .5) < .01, 'the loaded impulse survives save and reopen',
              echo_ratio=float(again[click + int(.1 * RATE), 0] / again[click, 0]))
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Source')['id']
        for plugin in next(t for t in host.call('session.get')['tracks'] if t['id'] == track)['plugins']:
            tool('control_plugin', instance_id=plugin['id'], command=RemovePlugin(action='remove'))

        wet, _, _ = device('afm_amp', {'model': 2, 'gain': 36, 'cabinet': 3, 'output': -12})
        harmonics = sum(level_at(wet[body, 0], 440 * k) for k in (3, 5)) / level_at(wet[body, 0], 440)
        check(np.all(np.isfinite(wet)) and harmonics > .05, 'high-gain amp adds odd harmonics', ratio=float(harmonics))
        wet, _, _ = device('afm_tape', {'mode': 1, 'crackle': 1, 'noise': -60})
        tail = slice(int(3.2 * RATE), int(3.9 * RATE))
        check(np.std(wet[tail]) > 1e-4 and np.std(dry[tail]) < 1e-6, 'vinyl noise and crackle play over silence',
              tail_rms=float(np.std(wet[tail])))
        wet, _, _ = device('afm_auto_filter', {'cutoff': 300, 'depth': 0})
        drop = 20 * np.log10(level_at(wet[body, 0], 440) / level_at(dry[body, 0], 440))
        check(-8 < drop < -2, 'auto filter low-pass at 300 Hz turns 440 Hz down', at_440_db=float(drop))
        wet, telemetry, _ = device('afm_tremolo', {'sync': 1, 'division': 5, 'depth': 1})
        envelope = np.abs(np.convolve(wet[body, 0] ** 2, np.ones(480) / 480, 'same'))[::480]
        spectrum = np.abs(np.fft.rfft(envelope - envelope.mean()))
        hz = float(np.fft.rfftfreq(len(envelope), 480 / RATE)[np.argmax(spectrum)])
        check(abs(hz - 3) < .3 and telemetry.get('tempoBpm') == BPM, 'tremolo 1/8 follows 90 BPM (3 Hz)', hz=hz, bpm=telemetry.get('tempoBpm'))
        wet, _, _ = device('afm_lofi', {'bits': 24, 'rate': 8000})
        changes = np.flatnonzero(np.abs(np.diff(wet[body, 0])) > 1e-6)
        runs = np.diff(changes)
        check(np.median(runs) == 6, 'lo-fi 8 kHz holds samples in sixes', median_run=float(np.median(runs)))

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1, default=str), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all host smoke checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
