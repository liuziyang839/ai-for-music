"""Host smoke test for the tonewheel organ (afm_organ).

Starts a headless host (hardware MIDI disabled, no audio device) on a private workspace and drives it through the MCP
tools: adds the organ on a new track, checks its parameter metadata, renders MIDI clips (A4 on its 440 Hz wheel, C4 on
its gear-ratio wheel rather than equal temperament, a drawbar set by value, the Leslie on fast), loads factory
registrations, reads telemetry, checks that offline renders repeat exactly, and that parameters survive save and reopen.

    python tests/smoke_builtin_organ_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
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
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x)), 32 * len(x)))   # 0.04 Hz bins: tells a gear-ratio wheel from equal temperament
    f = np.fft.rfftfreq(32 * len(x), 1 / rate)
    band = np.flatnonzero((f >= low) & (f <= high))
    return float(f[band[np.argmax(spectrum[band])]])


def rms_db(x):
    return 20 * np.log10(np.sqrt(np.mean(np.square(x))) + 1e-15)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'build/AIForMusic_artefacts/Release/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/organ-smoke'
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
        host.call('project.create', {'name': 'Organ smoke', 'unsaved': 'discard'}, edit=True)
        tool('add_plugin', builtin_type='afm_organ', new_track_name='Organ')
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Organ')
        organ = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_organ')
        check(organ['type'] == 'instrument' and organ['manufacturer'] == 'AI for Music', 'the organ is an instrument on its own track', plugin=organ['name'])
        parameters = tool('get_plugin_parameters', instance_id=organ['id'])['parameters']
        by_id = {p['parameter_id']: p for p in parameters}
        check(len(parameters) == 23 and all('minimum' in p and 'maximum' in p for p in parameters) and len(by_id['vibrato']['choices']) == 7
              and by_id['db8']['maximum'] == 8 and len(by_id['leslie']['choices']) == 3,
              'all 23 parameters report ranges and choices (drawbars 0-8, V1-C3, Leslie off/slow/fast)', count=len(parameters))

        # 8' alone, no Leslie, no scanner, no leakage: pure wheels. A4 then C4.
        tool('set_plugin_parameters', instance_id=organ['id'], values=[ParameterValue(parameter_id='db16', value=0),
             ParameterValue(parameter_id='db513', value=0), ParameterValue(parameter_id='leslie', value=0), ParameterValue(parameter_id='leakage', value=-100)])
        tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=8,
             notes=[MidiNote(pitch=69, start_beat=0, length_beats=2, velocity=100), MidiNote(pitch=60, start_beat=4, length_beats=2, velocity=100)])
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        audio, sr = render()
        a4 = peak_hz(audio[int(.1 * sr):int(.95 * sr), 0], sr, 400, 480)
        c4 = peak_hz(audio[int(2.1 * sr):int(2.95 * sr), 0], sr, 240, 280)
        check(abs(a4 - 440) < .05 and abs(c4 - 261.538) < .05,
              'A4 plays its 440 Hz wheel; C4 plays its gear-ratio wheel (85/104: 261.54 Hz, not equal-tempered 261.63)', a4_hz=a4, c4_hz=c4)
        check(rms_db(audio[int(1.2 * sr):int(1.8 * sr), 0]) < -120, 'released keys stop at once (no sustain on an organ)')
        again, _ = render()
        check(np.array_equal(audio, again), 'offline renders repeat sample for sample')

        tool('set_plugin_parameters', instance_id=organ['id'], values=[ParameterValue(parameter_id='db4', value=8)])
        texts = texts_of(organ['id'])
        audio, sr = render()
        segment = audio[int(.1 * sr):int(.95 * sr), 0]
        spectrum = np.abs(np.fft.rfft(segment * np.hanning(len(segment))))
        f = np.fft.rfftfreq(len(segment), 1 / sr)
        h1, h2 = (spectrum[np.argmin(np.abs(f - hz))] for hz in (440, 880))
        check(texts['db4'] == '8' and abs(20 * np.log10(h2 / h1)) < .5, "drawbar 4' set by value: the octave wheel joins at the same level", text=texts['db4'],
              octave_db=float(20 * np.log10(h2 / h1)))

        # Leslie fast, measured on A4's 2' wheel (1760 Hz): two octaves above the 800 Hz crossover, so only the horn carries it.
        tool('set_plugin_parameters', instance_id=organ['id'], values=[ParameterValue(parameter_id='leslie', value=2), ParameterValue(parameter_id='db2', value=8)])
        audio, sr = render()
        segment = audio[int(.2 * sr):int(1.0 * sr), 0]
        spectrum = np.fft.fft(segment)
        bins = np.fft.fftfreq(len(segment), 1 / sr)
        envelope = np.abs(np.fft.ifft(np.where((bins > 1600) & (bins < 1920), 2 * spectrum, 0)))   # analytic band around 1760 Hz
        e = envelope - envelope.mean()
        spec = np.abs(np.fft.rfft(e * np.hanning(len(e)), 8 * len(e)))
        fm = np.fft.rfftfreq(8 * len(e), 1 / sr)
        band = np.flatnonzero((fm > 3) & (fm < 9))
        rotor = float(fm[band[np.argmax(spec[band])]])
        check(abs(rotor - 400 / 60) < .25, "Leslie fast: the horn turns at 400 rpm (beam on the 2' wheel, 1760 Hz)", rotor_hz=rotor)

        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=organ['id'])
        check(len(telemetry.get('wheels', [])) == 91 and telemetry.get('keyCount') == 61 and 'keysHeld' in telemetry and telemetry.get('hornHz', 0) > 0,
              'telemetry: held keys, the 91 wheels, the Leslie speeds', horn_hz=telemetry.get('hornHz'))

        presets = tool('list_sound_presets', query='音轮风琴', include_factory=True)['presets']
        gospel = next((p for p in presets if p['name'].endswith('福音全开')), None)
        check(len(presets) >= 10 and gospel is not None, 'the 10 factory registrations are listed', count=len(presets))
        if gospel:
            tool('load_sound_preset', preset_id=gospel['id'], instance_id=organ['id'])
            texts = texts_of(organ['id'])
            check(texts['db1'] == '8' and texts['vibrato'] == 'C3' and texts['leslie'] == '快', 'a factory registration sets its drawbars and effects (gospel: 888888888, C3, fast)',
                  db1=texts['db1'], vibrato=texts['vibrato'], leslie=texts['leslie'])

        tool('set_plugin_parameters', instance_id=organ['id'], values=[ParameterValue(parameter_id='percDecay', value=1250)])
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Organ')
        reopened = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_organ')
        texts = texts_of(reopened['id'])
        check(texts['percDecay'].startswith('1250'), 'parameters survive save and reopen', percDecay=texts['percDecay'])
        before = len(host.call('session.get')['tracks'])
        tool('add_plugin', builtin_type='afm_organ', new_track_name='Second')
        tool('edit_history', action='undo')
        check(len(host.call('session.get')['tracks']) == before, 'adding an organ on a new track is one undo step')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    if failures:
        print('FAILED: ' + '; '.join(failures))
        sys.exit(1)
    print('all organ host smoke checks passed')


if __name__ == '__main__':
    main()
