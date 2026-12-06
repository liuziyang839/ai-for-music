"""Host smoke test for the physical-model instrument (afm_physmod).

Starts a headless host (hardware MIDI disabled, no audio device) on a private workspace and drives it through the MCP
tools: adds the instrument on a new track, checks its parameter metadata, renders MIDI clips (the plucked string's
A4 in tune and released by the damper, the struck tuned bar's 1:4:10 modes, a material set by its label), loads a
factory sound, reads telemetry, checks that offline renders repeat exactly and that parameters survive save and reopen.

    python tests/smoke_builtin_physmod_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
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
    base = ROOT / '.runtime/physmod-smoke'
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
        texts_of = lambda instance: {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=instance)['parameters']}
        host.call('project.create', {'name': 'Physical model smoke', 'unsaved': 'discard'}, edit=True)
        tool('add_plugin', builtin_type='afm_physmod', new_track_name='Physical')
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Physical')
        device = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_physmod')
        check(device['type'] == 'instrument' and device['manufacturer'] == 'AI for Music', 'the physical model is an instrument on its own track', plugin=device['name'])
        parameters = tool('get_plugin_parameters', instance_id=device['id'])['parameters']
        by_id = {p['parameter_id']: p for p in parameters}
        check(len(parameters) == 13 and all('minimum' in p and 'maximum' in p for p in parameters) and by_id['material']['choices'] == ['木琴', '金属条', '钟', '鼓膜']
              and by_id['decay']['unit'] == 's', 'all 13 parameters report units, ranges and choices', count=len(parameters))

        # Plucked string: A4 held for 1 s, then released into a 100 ms damper.
        tool('set_plugin_parameters', instance_id=device['id'], values=[ParameterValue(parameter_id='decay', value=10),
             ParameterValue(parameter_id='release', value=100), ParameterValue(parameter_id='body', value=0), ParameterValue(parameter_id='spread', value=0)])
        tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=8, notes=[MidiNote(pitch=69, start_beat=0, length_beats=2, velocity=110)])
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        audio, sr = render()
        a4 = peak_hz(audio[int(.1 * sr):int(.95 * sr), 0], sr, 430, 450)
        check(abs(1200 * np.log2(a4 / 440)) < .5, 'the plucked string plays A4 within half a cent', measured_hz=a4)
        check(rms_db(audio[int(1.8 * sr):int(2.5 * sr), 0]) < -90, 'releasing the key damps the string', tail_db=rms_db(audio[int(1.8 * sr):int(2.5 * sr), 0]))
        again, _ = render()
        check(np.array_equal(audio, again), 'offline renders repeat sample for sample')

        # Struck tuned bar (set by labels): modes at 1, 4 and 10 times A4... measured on A3 (220, 880, 2200 Hz).
        tool('set_plugin_parameters', instance_id=device['id'], values=[ParameterValue(parameter_id='model', choice='敲击'),
             ParameterValue(parameter_id='material', choice='木琴'), ParameterValue(parameter_id='hardness', value=100),
             ParameterValue(parameter_id='position', value=13), ParameterValue(parameter_id='damping', value=0)])
        tool('create_midi_clip', track_id=track['id'], start_beat=4, length_beats=4, notes=[MidiNote(pitch=57, start_beat=0, length_beats=3, velocity=110)])
        audio, sr = render()
        segment = audio[int(2.05 * sr):int(3.0 * sr), 0]
        modes = [peak_hz(segment, sr, f * .98, f * 1.02) for f in (220, 880, 2200)]
        texts = texts_of(device['id'])
        check(texts['model'] == '敲击' and texts['material'] == '木琴' and all(abs(m / f - 1) < 1e-3 for m, f in zip(modes, (220, 880, 2200))),
              'struck tuned bar: modes at 1 : 4 : 10', modes_hz=[round(m, 2) for m in modes])
        ratio = 20 * np.log10(level_at(segment, sr, 880) / level_at(segment, sr, 220))
        he = 1.0 * (.6 + .4 * 110 / 127)   # hardness 100 at velocity 110: the mallet's contact 0.5 + 7.5 (1 - he) ms
        tau = (.5 + 7.5 * (1 - he)) * .001
        mallet = lambda f: abs(np.cos(np.pi * f * tau) / (1 - 4 * f * f * tau * tau))   # half-sine spectrum |F(f)| / F(0)
        expected = 20 * np.log10(.45 * abs(np.sin(2 * np.pi * .13)) / abs(np.sin(np.pi * .13)) * mallet(880) / mallet(220))
        check(abs(ratio - expected) < 2.5, 'the second mode rings at its table level times the strike-position weight and the mallet spectrum', mode2_db=ratio, expected_db=expected)

        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=device['id'])
        check(len(telemetry.get('materials', [])) == 4 and 'notes' in telemetry and telemetry.get('polyphony') == 32,
              'telemetry: sounding notes, the four materials, the polyphony', materials=len(telemetry.get('materials', [])))

        presets = tool('list_sound_presets', query='物理建模', include_factory=True)['presets']
        bell = next((p for p in presets if p['name'].endswith('教堂钟')), None)
        check(len(presets) >= 10 and bell is not None, 'the 10 factory sounds are listed', count=len(presets))
        if bell:
            tool('load_sound_preset', preset_id=bell['id'], instance_id=device['id'])
            texts = texts_of(device['id'])
            check(texts['model'] == '敲击' and texts['material'] == '钟', 'a factory sound sets its model and material (church bell)', model=texts['model'], material=texts['material'])

        tool('set_plugin_parameters', instance_id=device['id'], values=[ParameterValue(parameter_id='position', value=37)])
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Physical')
        reopened = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_physmod')
        texts = texts_of(reopened['id'])
        check(texts['position'].startswith('37'), 'parameters survive save and reopen', position=texts['position'])
        before = len(host.call('session.get')['tracks'])
        tool('add_plugin', builtin_type='afm_physmod', new_track_name='Second')
        tool('edit_history', action='undo')
        check(len(host.call('session.get')['tracks']) == before, 'adding the instrument on a new track is one undo step')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failures:
        print('FAILED: ' + '; '.join(failures))
        sys.exit(1)
    print('all physical model host smoke checks passed')


if __name__ == '__main__':
    main()
