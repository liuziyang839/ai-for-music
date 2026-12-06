"""Host smoke test for the drum synthesiser (afm_drumsynth).

Starts a headless host (hardware MIDI disabled, no audio device) on a private workspace and drives it through the MCP
tools: adds the drum synth on a new track, checks its parameter metadata, renders a MIDI clip on the General MIDI drum
notes (kick pitch, a parameter change by value, closed hat choking the open hat), loads factory kits, reads telemetry,
checks that offline renders repeat exactly, and that parameters survive save and reopen.

    python tests/smoke_builtin_drumsynth_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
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
    base = ROOT / '.runtime/drumsynth-smoke'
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
        host.call('project.create', {'name': 'Drum synth smoke', 'unsaved': 'discard'}, edit=True)
        tool('add_plugin', builtin_type='afm_drumsynth', new_track_name='Drums')
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Drums')
        drums = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_drumsynth')
        check(drums['type'] == 'instrument' and drums['manufacturer'] == 'AI for Music', 'the drum synth is an instrument on its own track', plugin=drums['name'])
        parameters = tool('get_plugin_parameters', instance_id=drums['id'])['parameters']
        by_id = {p['parameter_id']: p for p in parameters}
        check(len(parameters) == 76 and all('minimum' in p and 'maximum' in p for p in parameters) and len(by_id['choke']['choices']) == 2
              and by_id['kickPitch']['minimum'] == 30 and by_id['kickPitch']['maximum'] == 150,
              'all 76 parameters report units, ranges and choices', count=len(parameters))

        # Kick at beat 0 (no click noise, long decay: a pure settling tone), snare at beat 2, open hat at 4, closed hat at 4.5.
        tool('set_plugin_parameters', instance_id=drums['id'], values=[ParameterValue(parameter_id='kickNoise', value=0),
             ParameterValue(parameter_id='kickDecay', value=1500), ParameterValue(parameter_id='hatOpenDecay', value=2000)])
        clip = tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=8,
                    notes=[MidiNote(pitch=36, start_beat=0, length_beats=.5, velocity=127), MidiNote(pitch=38, start_beat=2, length_beats=.5, velocity=127),
                           MidiNote(pitch=46, start_beat=4, length_beats=.5, velocity=127), MidiNote(pitch=42, start_beat=4.5, length_beats=.5, velocity=60)])
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        audio, sr = render()
        kick = peak_hz(audio[int(.3 * sr):int(.95 * sr), 0], sr, 30, 120)
        check(abs(kick - 52) < 1, 'MIDI note 36 plays the kick, which settles at 52 Hz', measured_hz=kick)
        snare = rms_db(audio[int(1.0 * sr):int(1.2 * sr), 0]) - rms_db(audio[int(.95 * sr):int(.99 * sr), 0])
        check(snare > 10, 'note 38 plays the snare at beat 2', rise_db=float(snare))
        before = rms_db(audio[int(2.1 * sr):int(2.24 * sr), 0])
        after = rms_db(audio[int(2.4 * sr):int(2.6 * sr), 0])
        alone_audio = None
        check(after < before - 6, 'the closed hat (note 42) chokes the ringing open hat', open_db=float(before), after_choke_db=float(after))
        again, _ = render()
        check(np.array_equal(audio, again), 'offline renders repeat sample for sample')

        tool('set_plugin_parameters', instance_id=drums['id'], values=[ParameterValue(parameter_id='kickPitch', value=80)])
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=drums['id'])['parameters']}
        audio, sr = render()
        kick = peak_hz(audio[int(.3 * sr):int(.95 * sr), 0], sr, 30, 160)
        check(texts['kickPitch'].startswith('80') and abs(kick - 80) < 1.2, 'kickPitch set by value: the kick now settles at 80 Hz',
              text=texts['kickPitch'], measured_hz=kick)

        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=drums['id'])
        check(len(telemetry.get('drumLevels', [])) == 8 and len(telemetry.get('drums', [])) == 8
              and telemetry['drums'][0]['id'] == 'kick' and 35 in telemetry['drums'][0]['notes'],
              'telemetry: eight drum lights, hit counters and the note map', drums=[d['id'] for d in telemetry.get('drums', [])])

        presets = tool('list_sound_presets', query='鼓合成器', include_factory=True)['presets']
        trap = next((p for p in presets if p['name'].endswith('Trap 长底鼓')), None)
        check(len(presets) >= 11 and trap is not None, 'the 11 factory kits are listed', count=len(presets))
        if trap:
            tool('load_sound_preset', preset_id=trap['id'], instance_id=drums['id'])
            texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=drums['id'])['parameters']}
            check(texts['kickDecay'].startswith('1900') and texts['kickPitch'].startswith('44'), 'a factory kit sets its sounds (Trap: kick 44 Hz, 1900 ms)',
                  kickDecay=texts['kickDecay'], kickPitch=texts['kickPitch'])

        tool('set_plugin_parameters', instance_id=drums['id'], values=[ParameterValue(parameter_id='snareTone', value=4500)])
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Drums')
        reopened = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_drumsynth')
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=reopened['id'])['parameters']}
        check(texts['snareTone'].startswith('4.5') or texts['snareTone'].startswith('4500'), 'parameters survive save and reopen', snareTone=texts['snareTone'])
        before = len(host.call('session.get')['tracks'])
        tool('add_plugin', builtin_type='afm_drumsynth', new_track_name='Second')
        tool('edit_history', action='undo')
        check(len(host.call('session.get')['tracks']) == before, 'adding a drum synth on a new track is one undo step')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failures:
        print('FAILED: ' + '; '.join(failures))
        sys.exit(1)
    print('all drum synth host smoke checks passed')


if __name__ == '__main__':
    main()
