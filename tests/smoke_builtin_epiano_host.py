"""Host smoke test for the electric piano (afm_epiano).

Starts a headless host (hardware MIDI disabled, no audio device) on a private workspace and drives it through the MCP
tools: adds the electric piano on a new track, checks its parameter metadata, renders a MIDI clip (A4 at 440 Hz, the
damper after the note ends, a tune change by value, the reed model), loads factory sounds, reads telemetry, checks
that offline renders repeat exactly, and that parameters survive save and reopen.

    python tests/smoke_builtin_epiano_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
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
from tool_models import MidiNote, ParameterValue  # noqa: E402
import tomi_demo  # noqa: E402
from smoke_builtin_synth_host import read_wav  # noqa: E402


def peak_hz(x, rate, low, high):
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x)), 8 * len(x)))
    f = np.fft.rfftfreq(8 * len(x), 1 / rate)
    band = np.flatnonzero((f >= low) & (f <= high))
    return float(f[band[np.argmax(spectrum[band])]])


def rms_db(x):
    return 20 * np.log10(np.sqrt(np.mean(np.square(x))) + 1e-15)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'build/AIForMusic_artefacts/Release/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/epiano-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    workspace.mkdir(parents=True)
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **{k: round(v, 3) if isinstance(v, float) else v for k, v in values.items()}))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str), flush=True)
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        tool = lambda tool_name, **kw: getattr(mcp_server, tool_name)(**kw)
        host.call('project.create', {'name': 'Electric piano smoke', 'unsaved': 'discard'}, edit=True)
        tool('add_plugin', builtin_type='afm_epiano', new_track_name='Keys')
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Keys')
        piano = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_epiano')
        check(piano['type'] == 'instrument' and piano['manufacturer'] == 'AI for Music', 'the electric piano is an instrument on its own track', plugin=piano['name'])
        parameters = tool('get_plugin_parameters', instance_id=piano['id'])['parameters']
        by_id = {p['parameter_id']: p for p in parameters}
        check(len(parameters) == 16 and all('minimum' in p and 'maximum' in p for p in parameters) and len(by_id['model']['choices']) == 2
              and by_id['decay']['maximum'] == 30 and by_id['bell']['minimum'] == -60,
              'all 16 parameters report units, ranges and choices', count=len(parameters))

        # A4 for two beats (1 s at 120 bpm), a clean tine (no bark, no bell) so the pitch is a pure tone; a short damper.
        tool('set_plugin_parameters', instance_id=piano['id'], values=[ParameterValue(parameter_id='bark', value=0),
             ParameterValue(parameter_id='bell', value=-60), ParameterValue(parameter_id='release', value=150)])
        tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=8,
             notes=[MidiNote(pitch=69, start_beat=0, length_beats=2, velocity=110)])
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        audio, sr = render()
        a4 = peak_hz(audio[int(.3 * sr):int(.95 * sr), 0], sr, 300, 600)
        check(abs(a4 - 440) < 1, 'MIDI note 69 plays A4 at 440 Hz', measured_hz=a4)
        held, damped = rms_db(audio[int(.8 * sr):int(.98 * sr), 0]), rms_db(audio[int(1.25 * sr):int(1.4 * sr), 0])
        check(held - damped > 25, 'the damper stops the note after its key is released', held_db=float(held), damped_db=float(damped))
        again, _ = render()
        check(np.array_equal(audio, again), 'offline renders repeat sample for sample')

        tool('set_plugin_parameters', instance_id=piano['id'], values=[ParameterValue(parameter_id='tune', value=50)])
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=piano['id'])['parameters']}
        audio, sr = render()
        tuned = peak_hz(audio[int(.3 * sr):int(.95 * sr), 0], sr, 300, 600)
        check(texts['tune'].startswith('50') and abs(tuned - 440 * 2 ** (50 / 1200)) < 1, 'tune set by value: +50 cents', text=texts['tune'], measured_hz=tuned)

        tool('set_plugin_parameters', instance_id=piano['id'], values=[ParameterValue(parameter_id='model', value=1),
             ParameterValue(parameter_id='tune', value=0), ParameterValue(parameter_id='bark', value=85)])
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=piano['id'])['parameters']}
        audio, sr = render()
        segment = audio[int(.3 * sr):int(.95 * sr), 0]
        spectrum = np.abs(np.fft.rfft(segment * np.hanning(len(segment))))
        f = np.fft.rfftfreq(len(segment), 1 / sr)
        h1, h2 = (spectrum[np.argmin(np.abs(f - k * 440))] for k in (1, 2))
        check(texts['model'] == '簧片' and h2 / h1 > .1, 'the reed model with bark: strong second harmonic', model=texts['model'], h2_over_h1=float(h2 / h1))

        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=piano['id'])
        models = telemetry.get('models', [])
        check([(m['low'], m['high']) for m in models] == [(28, 100), (33, 96)] and 'notes' in telemetry and telemetry.get('pedal') is False,
              'telemetry: key lights, pedal and the two keyboards', models=models)

        presets = tool('list_sound_presets', query='电钢琴', include_factory=True)['presets']
        suitcase = next((p for p in presets if p['name'].endswith('Suitcase 立体声')), None)
        check(len(presets) >= 10 and suitcase is not None, 'the 10 factory sounds are listed', count=len(presets))
        if suitcase:
            tool('load_sound_preset', preset_id=suitcase['id'], instance_id=piano['id'])
            texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=piano['id'])['parameters']}
            check(texts['tremDepth'].startswith('70') and texts['model'] == '音叉', 'a factory sound sets its controls (Suitcase: tine, tremolo 70 %)',
                  tremDepth=texts['tremDepth'], model=texts['model'])
            audio, sr = render()
            balance = [rms_db(audio[i:i + int(.05 * sr), 0]) - rms_db(audio[i:i + int(.05 * sr), 1]) for i in range(int(.3 * sr), int(.9 * sr), int(.05 * sr))]
            check(max(balance) - min(balance) > 6, 'the Suitcase tremolo pans between the speakers', swing_db=float(max(balance) - min(balance)))

        tool('set_plugin_parameters', instance_id=piano['id'], values=[ParameterValue(parameter_id='decay', value=14.5)])
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Keys')
        reopened = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_epiano')
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=reopened['id'])['parameters']}
        check(texts['decay'].startswith('14.5'), 'parameters survive save and reopen', decay=texts['decay'])
        before = len(host.call('session.get')['tracks'])
        tool('add_plugin', builtin_type='afm_epiano', new_track_name='Second')
        tool('edit_history', action='undo')
        check(len(host.call('session.get')['tracks']) == before, 'adding an electric piano on a new track is one undo step')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failures:
        print('FAILED: ' + '; '.join(failures))
        sys.exit(1)
    print('all electric piano host smoke checks passed')


if __name__ == '__main__':
    main()
