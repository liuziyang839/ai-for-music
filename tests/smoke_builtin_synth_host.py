"""Host smoke test for the built-in synthesizer (afm_synth).

Starts a headless host (hardware MIDI disabled, no audio device) on a private
workspace and drives it through the MCP tools: adds the synth on a new track,
reads its parameter metadata, programs it by value and by choice label, plays a
MIDI clip through an offline render, reads telemetry and wavetable frames,
loads factory presets, and checks save/reopen persistence and undo.

    python tests/smoke_builtin_synth_host.py [--exe app/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import asyncio
import json
from pathlib import Path
import shutil
import sys
import wave
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'ai'))
import numpy as np  # noqa: E402
import mcp_server  # noqa: E402
from tool_models import MidiNote, ParameterValue  # noqa: E402
import tomi_demo  # noqa: E402


def read_wav(path):
    with wave.open(str(path), 'rb') as handle:
        width, channels, frames, rate = handle.getsampwidth(), handle.getnchannels(), handle.getnframes(), handle.getframerate()
        raw = handle.readframes(frames)
    if width == 3:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
        values = (b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16))
        values = np.where(values >= 1 << 23, values - (1 << 24), values) / float(1 << 23)
    else:
        values = np.frombuffer(raw, dtype='<i2') / 32768.0
    return values.reshape(-1, channels), rate


def peak_frequency(signal, rate):
    spectrum = np.abs(np.fft.rfft(signal * np.hanning(len(signal))))
    k = int(np.argmax(spectrum[1:])) + 1
    a, b, c = np.log(spectrum[k - 1:k + 2] + 1e-30)
    return (k + .5 * (a - c) / (a - 2 * b + c)) * rate / len(signal)


def rms_db(x):
    return 20 * np.log10(np.sqrt(np.mean(np.square(x))) + 1e-12)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/synth-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    (workspace / '.runtime').mkdir(parents=True)
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **{k: round(v, 3) if isinstance(v, float) else v for k, v in values.items()}))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str), flush=True)
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        tool = lambda tool_name, **kw: getattr(mcp_server, tool_name)(**kw)
        host.call('project.create', {'name': 'Synth smoke', 'unsaved': 'discard'}, edit=True)
        tool('add_plugin', builtin_type='afm_synth', new_track_name='Synth')
        session = host.call('session.get')
        track = next(t for t in session['tracks'] if t['name'] == 'Synth')
        synth = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_synth')
        check(synth['type'] == 'instrument' and synth['manufacturer'] == 'AI for Music', 'synth is an instrument on its own track',
              plugin=synth['name'])

        parameters = tool('get_plugin_parameters', instance_id=synth['id'])['parameters']
        by_id = {p['parameter_id']: p for p in parameters}
        check(len(parameters) == 251 and all('minimum' in p and 'maximum' in p for p in parameters)
              and len(by_id['m1.target']['choices']) == 48 and by_id['quality']['choices'] == ['标准', '高品质 2x'],
              'all 251 parameters report units, ranges and choices', count=len(parameters))

        # A plain sine through no filter: the render must sound at the played pitch.
        tool('set_plugin_parameters', instance_id=synth['id'], values=[
            ParameterValue(parameter_id='a.position', value=0), ParameterValue(parameter_id='f1.on', choice='关'),
            ParameterValue(parameter_id='env1.release', value=20)])
        clip = tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=4,
                    notes=[MidiNote(pitch=69, start_beat=0, length_beats=3, velocity=110)])
        check(bool(clip), 'MIDI clip created')
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        audio, rate = render()
        tempo = host.call('session.get').get('tempo') or 120
        hold = audio[int(.2 * rate):int(1.2 * rate), 0]
        frequency = peak_frequency(hold, rate)
        check(abs(frequency - 440) < 1 and rms_db(hold) > -40, 'renders A4 at 440 Hz', measured_hz=float(frequency),
              level_db=float(rms_db(hold)), tempo=tempo)
        tail = audio[int(2.2 * rate):, 0] if tempo == 120 else audio[-int(.5 * rate):, 0]
        check(rms_db(tail) < -80, 'note releases after the clip note ends', tail_db=float(rms_db(tail)))

        # Program by choice label and by value; the host must report the same.
        tool('set_plugin_parameters', instance_id=synth['id'], values=[
            ParameterValue(parameter_id='f1.on', choice='开'), ParameterValue(parameter_id='f1.type', choice='梯形低通'),
            ParameterValue(parameter_id='f1.cutoff', value=800), ParameterValue(parameter_id='a.unison', value=5),
            ParameterValue(parameter_id='m1.source', choice='LFO1'), ParameterValue(parameter_id='m1.target', choice='滤波1 截止'),
            ParameterValue(parameter_id='m1.amount', value=.25)])
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=synth['id'])['parameters']}
        check(texts['f1.type'] == '梯形低通' and texts['f1.cutoff'].startswith('800') and texts['a.unison'] == '5'
              and texts['m1.target'] == '滤波1 截止', 'values and choice labels round-trip',
              type=texts['f1.type'], cutoff=texts['f1.cutoff'], unison=texts['a.unison'], target=texts['m1.target'])

        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=synth['id'])
        shapes = telemetry.get('oscillatorShapes') or []
        check(len(shapes) == 3 and all(len(s) == 128 for s in shapes) and 'voices' in telemetry and len(telemetry.get('lfos', [])) == 4,
              'telemetry reports voices, LFOs and oscillator shapes', keys=sorted(telemetry))
        frames = host.call('plugin.telemetry', {'instanceId': synth['id'], 'wavetable': 6, 'frames': 8, 'points': 64})
        check(frames.get('name') == '风琴' and len(frames.get('frames', [])) == 8 and len(frames['frames'][0]) == 64,
              'wavetable frames for the 3-D view', table=frames.get('name'))

        # Factory presets.
        presets = tool('list_sound_presets', query='合成器', include_factory=True)['presets']
        acid = next((p for p in presets if p['name'] == '贝斯 · 酸性 303'), None)
        check(len(presets) >= 64 and acid is not None, 'factory synth sounds are listed (64)', count=len(presets))
        if acid:
            tool('load_sound_preset', preset_id=acid['id'], instance_id=synth['id'])
            texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=synth['id'])['parameters']}
            check(texts['f1.type'] == '梯形低通' and texts['voiceMode'] == '连奏' and texts['dist.on'] == '开',
                  'loading a factory sound sets its parameters', type=texts['f1.type'], mode=texts['voiceMode'])
            audio, rate = render()
            check(rms_db(audio[:int(1.5 * rate)]) > -45 and np.max(np.abs(audio)) < 1, 'the loaded sound renders below 0 dBFS',
                  level_db=float(rms_db(audio[:int(1.5 * rate)])), peak=float(np.max(np.abs(audio))))

        # Custom wavetables: an AI-designed spectrum on oscillator A, imported audio on oscillator B.
        tool('load_sound_preset', preset_id=next(p for p in presets if p['name'] == '基础 · 初始化')['id'], instance_id=synth['id'])
        tool('set_plugin_parameters', instance_id=synth['id'], values=[ParameterValue(parameter_id='f1.on', choice='关')])
        made = tool('set_synth_wavetable', instance_id=synth['id'], oscillator='a', harmonics=[[1, 0, .5]], name='AI 频谱')
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=synth['id'])['parameters']}
        audio, rate = render()
        hold = audio[int(.2 * rate):int(1.2 * rate), 0]
        t = np.arange(len(hold)) / rate
        level = lambda f: 2 * abs(np.mean(hold * np.exp(-2j * np.pi * f * t)))
        h3 = 20 * np.log10(level(1320) / level(440))
        check(texts['a.table'] == '自定义' and made.get('name') == 'AI 频谱' and abs(h3 + 6.02) < .5,
              'harmonics wavetable selects 自定义 and sets the spectrum', table=texts['a.table'], h3_db=float(h3))
        tone_path = base / 'source-220.wav'
        tt = np.arange(int(1.5 * 48000)) / 48000
        tone = .5 * sum(np.sin(2 * np.pi * 220 * h * tt) / h for h in range(1, 20))
        with wave.open(str(tone_path), 'wb') as handle:
            handle.setnchannels(1); handle.setsampwidth(2); handle.setframerate(48000)
            handle.writeframes((np.clip(tone, -1, 1) * 32767).astype('<i2').tobytes())
        imported = tool('set_synth_wavetable', instance_id=synth['id'], oscillator='b', path=str(tone_path))
        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=synth['id'])
        check(abs(imported.get('detectedFrequency', 0) - 220) < 1 and telemetry.get('userTables', [None, None])[1] == 'source-220',
              'audio import detects the pitch and names the table', detected=imported.get('detectedFrequency'),
              tables=telemetry.get('userTables'))
        frames = host.call('plugin.telemetry', {'instanceId': synth['id'], 'wavetable': 10, 'oscillator': 0, 'frames': 4, 'points': 64})
        check(frames.get('custom') and frames.get('name') == 'AI 频谱', 'custom table frames are readable', table=frames.get('name'))
        tool('edit_history', action='undo')
        undone = mcp_server.get_builtin_plugin_telemetry(instance_id=synth['id']).get('userTables')
        check(undone[1] is None and undone[0] == 'AI 频谱', 'a wavetable import is one undo step', tables=undone)
        tool('edit_history', action='redo')

        # Drawn LFO shapes and microtuning.
        tool('set_synth_lfo_shape', instance_id=synth['id'], lfo=1, steps=[1, -1, .5, 0], glide=.1)
        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=synth['id'])
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=synth['id'])['parameters']}
        check(texts['lfo1.shape'] == '自定义' and len((telemetry.get('lfoCurves') or [None])[0] or []) == 8,
              'a step sequence becomes a drawn LFO shape', shape=texts['lfo1.shape'], curves=telemetry.get('lfoCurves'))
        tool('set_plugin_parameters', instance_id=synth['id'], values=[ParameterValue(parameter_id='a.table', choice='基础形状'),
                                                                     ParameterValue(parameter_id='a.position', value=0)])
        tool('write_notes', clip_id=clip['clip_id'], notes=[MidiNote(pitch=61, start_beat=0, length_beats=3, velocity=110)])
        tuned = tool('set_synth_tuning', instance_id=synth['id'], edo=19)
        audio, rate = render()
        expected = 261.6255653 * 2 ** (1 / 19)
        measured = peak_frequency(audio[int(.2 * rate):int(1.2 * rate), 0], rate)
        check(tuned.get('name') == '19-EDO' and abs(measured / expected - 1) < 2e-4, '19-EDO tuning plays C4 + one 19th of an octave',
              measured_hz=float(measured), expected_hz=expected)
        tool('edit_history', action='undo')
        audio, rate = render()
        measured = peak_frequency(audio[int(.2 * rate):int(1.2 * rate), 0], rate)
        check(abs(measured / 277.1826 - 1) < 2e-4, 'undo returns to 12-TET (C#4)', measured_hz=float(measured))
        tool('edit_history', action='redo')
        tool('set_plugin_parameters', instance_id=synth['id'], values=[ParameterValue(parameter_id='a.table', choice='自定义')])

        # Persistence and undo.
        tool('set_plugin_parameters', instance_id=synth['id'], values=[ParameterValue(parameter_id='lfo2.rate', value=7.25),
                                                                     ParameterValue(parameter_id='b.table', choice='元音')])
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Synth')
        reopened = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_synth')
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=reopened['id'])['parameters']}
        check(texts['lfo2.rate'].startswith('7.25') and texts['b.table'] == '元音' and texts['a.table'] == '自定义',
              'parameters survive save and reopen', rate=texts['lfo2.rate'], table=texts['b.table'])
        kept = mcp_server.get_builtin_plugin_telemetry(instance_id=reopened['id']).get('userTables')
        check(kept == ['AI 频谱', 'source-220', None], 'custom wavetables survive save and reopen', tables=kept)
        reopened_telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=reopened['id'])
        check((reopened_telemetry.get('tuning') or {}).get('name') == '19-EDO' and (reopened_telemetry.get('lfoCurves') or [None])[0],
              'tuning and drawn LFO shapes survive save and reopen', tuning=reopened_telemetry.get('tuning'))
        before = len(host.call('session.get')['tracks'])
        tool('add_plugin', builtin_type='afm_synth', new_track_name='Second synth')
        tool('edit_history', action='undo')
        after = len(host.call('session.get')['tracks'])
        check(after == before, 'adding a synth on a new track is one undo step', before=before, after=after)

        # FX order, constrained random and sound matching (on the reopened synth).
        sid = reopened['id']
        revision = host.call('session.get').get('revision')
        wheels = host.call('plugin.synth_controls', {'instanceId': sid, 'bend': .5, 'modWheel': .25})
        host.call('plugin.synth_controls', {'instanceId': sid, 'bend': 0})
        check(wheels.get('ok') and host.call('session.get').get('revision') == revision,
              'on-screen pitch/mod wheels are live input, not edits', revision=revision)
        order = ['eq', 'dist', 'comp', 'chorus', 'phaser', 'delay', 'reverb']
        tool('set_synth_fx_order', instance_id=sid, order=order)
        check(mcp_server.get_builtin_plugin_telemetry(instance_id=sid).get('fxOrder') == order, 'FX order is set', order=order)
        tool('edit_history', action='undo')
        check(mcp_server.get_builtin_plugin_telemetry(instance_id=sid).get('fxOrder')[0] == 'dist', 'FX order change is one undo step')
        tool('set_synth_fx_order', instance_id=sid, order=order)
        values = lambda: {p['parameter_id']: p['minimum'] + p['normalized'] * (p['maximum'] - p['minimum'])
                          for p in tool('get_plugin_parameters', instance_id=sid)['parameters']}
        before = values()
        made = tool('randomize_synth', instance_id=sid, style='pad', seed=5)
        after = values()
        changed = [k for k in after if after[k] != before[k]]
        check(after['env1.attack'] >= 200 and after['env1.release'] >= 800 and len(changed) > 20, 'random pad: slow attack, long release',
              attack=after['env1.attack'], changed=len(changed), seed=made.get('seed'))
        audio, rate = render()
        check(np.max(np.abs(audio)) < 1 and rms_db(audio) > -60, 'random sound renders below 0 dBFS', peak=float(np.max(np.abs(audio))))
        tool('edit_history', action='undo')
        restored = values()
        check(all(abs(restored[k] - before[k]) < 1e-3 * max(1, abs(before[k])) for k in before), 'randomize is one undo step',
              differ=[k for k in before if abs(restored[k] - before[k]) >= 1e-3 * max(1, abs(before[k]))][:5])
        # Match a recording of the acid preset playing (the tuning steps above left the clip on C#4, note 61, in 19-EDO).
        tool('set_synth_tuning', instance_id=sid, clear=True)
        tool('load_sound_preset', preset_id=acid['id'], instance_id=sid)
        target = asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path']
        tool('load_sound_preset', preset_id=next(p for p in presets if p['name'] == '基础 · 初始化')['id'], instance_id=sid)
        matched = tool('match_synth_sound', instance_id=sid, path=target, evaluations=400, seed=2, timeout_seconds=180)
        check(matched.get('applied') and matched.get('note') == 61 and matched['distance'] < matched['startDistance'],
              'sound matching runs in the background and applies its result', **{k: matched.get(k) for k in
              ('distance', 'startDistance', 'startedFrom', 'note', 'evaluations', 'holdSeconds')})
        before_undo = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=sid)['parameters']}
        tool('edit_history', action='undo')
        after_undo = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=sid)['parameters']}
        check(before_undo != after_undo, 'the applied match is undoable')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all synth host smoke checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
