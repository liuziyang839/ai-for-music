"""Host smoke test for the granular texture instrument (afm_granular).

Starts a headless host (hardware MIDI disabled, no audio device) on a private workspace and drives it through the MCP
tools: adds the instrument on a new track, checks its parameter metadata, renders MIDI clips (the built-in sine source
at the played pitch, an imported 1 kHz WAV at 44.1 kHz played on C4 at 1 kHz), checks the import is one undo step and
survives save and reopen, loads a factory sound, reads telemetry (grains, overview, the imported file) and checks that
offline renders repeat exactly.

    python tests/smoke_builtin_granular_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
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
from test_builtin_multisample import sine, write_wav  # noqa: E402


def peak_hz(x, rate, low, high):
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x)), 32 * len(x)))
    f = np.fft.rfftfreq(32 * len(x), 1 / rate)
    band = np.flatnonzero((f >= low) & (f <= high))
    i = band[np.argmax(spectrum[band])]
    a, b, c = np.log(spectrum[i - 1:i + 2] + 1e-30)
    return float(f[i] + .5 * (a - c) / (a - 2 * b + c) * (f[1] - f[0]))


def level_at(x, rate, f):
    n = np.arange(len(x))
    w = np.hanning(len(x))
    return float(2 * abs(np.sum(x * w * np.exp(-2j * np.pi * f * n / rate))) / np.sum(w))


def rms_db(x):
    return 20 * np.log10(np.sqrt(np.mean(np.square(x))) + 1e-15)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'build/AIForMusic_artefacts/Release/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/granular-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    workspace.mkdir(parents=True)
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **{k: round(v, 3) if isinstance(v, float) else v for k, v in values.items()}))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str), flush=True)
        if not ok:
            failures.append(name)

    wav = base / 'audio/tone1k.wav'
    wav.parent.mkdir(parents=True)
    write_wav(wav, sine(1000.0, 3.0, rate=44100), rate=44100)

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        tool = lambda tool_name, **kw: getattr(mcp_server, tool_name)(**kw)
        texts_of = lambda instance: {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=instance)['parameters']}
        host.call('project.create', {'name': 'Granular smoke', 'unsaved': 'discard'}, edit=True)
        tool('add_plugin', builtin_type='afm_granular', new_track_name='Grains')
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Grains')
        device = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_granular')
        check(device['type'] == 'instrument' and device['manufacturer'] == 'AI for Music', 'the granular instrument is an instrument on its own track', plugin=device['name'])
        parameters = tool('get_plugin_parameters', instance_id=device['id'])['parameters']
        by_id = {p['parameter_id']: p for p in parameters}
        check(len(parameters) == 16 and by_id['source']['choices'] == ['正弦', '扫频', '弦乐', '人声', '钟', '风', '导入'] and by_id['size']['unit'] == 'ms',
              'all 16 parameters report units, ranges and choices', count=len(parameters))

        tool('set_plugin_parameters', instance_id=device['id'], values=[ParameterValue(parameter_id='source', choice='正弦'),
             ParameterValue(parameter_id='size', value=200), ParameterValue(parameter_id='density', value=20), ParameterValue(parameter_id='jitter', value=0),
             ParameterValue(parameter_id='spray', value=0), ParameterValue(parameter_id='detune', value=0), ParameterValue(parameter_id='spread', value=0),
             ParameterValue(parameter_id='attack', value=1), ParameterValue(parameter_id='release', value=100)])
        tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=8, notes=[MidiNote(pitch=69, start_beat=0, length_beats=4, velocity=110)])
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        audio, sr = render()
        a4 = peak_hz(audio[int(.3 * sr):int(1.8 * sr), 0], sr, 420, 460)
        check(abs(1200 * np.log2(a4 / 440)) < 1, 'the sine source plays A4 on A4 (root C4)', measured_hz=a4)
        again, _ = render()
        check(np.array_equal(audio, again), 'offline renders repeat sample for sample')

        loaded = tool('load_granular_source', instance_id=device['id'], path=str(wav))
        texts = texts_of(device['id'])
        check(texts['source'] == '导入' and '3.0 s' in loaded['summary'], 'importing audio selects it as the source', source=texts['source'], summary=loaded['summary'])
        tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=8, notes=[MidiNote(pitch=60, start_beat=0, length_beats=4, velocity=110)])
        audio, sr = render()
        tone = peak_hz(audio[int(.3 * sr):int(1.8 * sr), 0], sr, 950, 1050)
        check(abs(tone / 1000 - 1) < 3e-4, 'the imported 1 kHz file (44.1 kHz) plays 1 kHz on C4', measured_hz=tone)
        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=device['id'])
        check(telemetry.get('loadedName') == 'tone1k' and len(telemetry.get('overview', [])) == 256 and abs(telemetry.get('sourceSeconds', 0) - 3) < .01
              and 'grains' in telemetry, 'telemetry: the imported file, its overview and length, the grains', loaded=telemetry.get('loadedName'),
              seconds=telemetry.get('sourceSeconds'))

        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Grains')
        device = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_granular')
        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=device['id'])
        check(telemetry.get('loadedName') == 'tone1k' and texts_of(device['id'])['source'] == '导入', 'the imported audio survives save and reopen',
              loaded=telemetry.get('loadedName'))
        tool('load_granular_source', instance_id=device['id'])
        dropped = mcp_server.get_builtin_plugin_telemetry(instance_id=device['id']).get('loadedName')
        tool('edit_history', action='undo')
        restored = mcp_server.get_builtin_plugin_telemetry(instance_id=device['id']).get('loadedName')
        check(dropped is None and restored == 'tone1k', 'dropping the audio is one undo step', dropped=dropped, restored=restored)

        presets = tool('list_sound_presets', query='颗粒纹理', include_factory=True)['presets']
        voice = next((p for p in presets if p['name'].endswith('冻结人声')), None)
        check(len(presets) >= 10 and voice is not None, 'the 10 factory sounds are listed', count=len(presets))
        if voice:
            tool('load_sound_preset', preset_id=voice['id'], instance_id=device['id'])
            check(texts_of(device['id'])['source'] == '人声', 'a factory sound sets its source (frozen voice)', source=texts_of(device['id'])['source'])
        before = len(host.call('session.get')['tracks'])
        tool('add_plugin', builtin_type='afm_granular', new_track_name='Second')
        tool('edit_history', action='undo')
        check(len(host.call('session.get')['tracks']) == before, 'adding the instrument on a new track is one undo step')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failures:
        print('FAILED: ' + '; '.join(failures))
        sys.exit(1)
    print('all granular host smoke checks passed')


if __name__ == '__main__':
    main()
