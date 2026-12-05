"""Host smoke test for the multisample player (afm_multisample).

Starts a headless host (hardware MIDI disabled, no audio device) on a private
workspace and drives it through the MCP tools: writes a small SFZ instrument
(two velocity layers + a release-trigger layer) and an SF2 into the workspace's
instrument library, finds them with list_multisample_library, loads them,
renders MIDI clips offline (pitch, velocity layer, release sample, SF2 preset),
reads telemetry, applies factory playing styles and a user preset, and checks
undo and save/reopen persistence.

    python tests/smoke_builtin_multisample_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import asyncio
import json
from pathlib import Path
import shutil
import sys
import time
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
from smoke_builtin_synth_host import peak_frequency, read_wav, rms_db  # noqa: E402
from test_builtin_multisample import sine, write_sf2, write_wav  # noqa: E402


def hz(note):
    return 440.0 * 2 ** ((note - 69) / 12)


def band_db(x, rate, low, high):
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x)))) ** 2
    f = np.fft.rfftfreq(len(x), 1 / rate)
    return 10 * np.log10(np.sum(spectrum[(f >= low) & (f <= high)]) + 1e-20)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'build/AIForMusic_artefacts/Release/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/multisample-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    library = workspace / '.runtime/instruments'
    (library / 'Test Piano/Samples').mkdir(parents=True)
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **{k: round(v, 3) if isinstance(v, float) else v for k, v in values.items()}))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str), flush=True)
        if not ok:
            failures.append(name)

    # Instrument: soft layer = sine at the key, loud layer = sine an octave up, release layer = a fifth up (2 s long samples).
    samples = library / 'Test Piano/Samples'
    write_wav(samples / 'soft C4.wav', sine(hz(60), 2.0))
    write_wav(samples / 'loud C4.wav', sine(2 * hz(60), 2.0))
    write_wav(samples / 'rel C4.wav', sine(1.5 * hz(60), .5, amp=.25))
    sfz = library / 'Test Piano/Test Piano.sfz'
    sfz.write_text('<control> default_path=Samples\\\n<global> ampeg_release=0.05\n'
                   '<group> lovel=1 hivel=90\n<region> sample=soft C4.wav lokey=36 hikey=84 pitch_keycenter=60\n'
                   '<group> lovel=91 hivel=127\n<region> sample=loud C4.wav lokey=36 hikey=84 pitch_keycenter=60\n'
                   '<group> trigger=release\n<region> sample=rel C4.wav lokey=36 hikey=84 pitch_keycenter=60\n', encoding='utf8')
    rate = 22050
    period = 50
    data = np.round(16000 * np.sin(2 * np.pi * np.arange(rate) / period)).astype(np.int16)
    sf2 = write_sf2(library / 'Test GM.sf2', [dict(name='sine441', data=data, rate=rate, root=69, loop=(1000, 1000 + 200 * period))],
                    [dict(name='Sine', zones=[[(54, 1), (53, 0)]]), dict(name='Up', zones=[[(54, 1), (51, 12), (53, 0)]])],
                    [dict(name='Sine', preset=0, bank=0, zones=[[(41, 0)]]), dict(name='Octave', preset=1, bank=0, zones=[[(41, 1)]])])

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        tool = lambda tool_name, **kw: getattr(mcp_server, tool_name)(**kw)
        host.call('project.create', {'name': 'Multisample smoke', 'unsaved': 'discard'}, edit=True)
        tool('add_plugin', builtin_type='afm_multisample', new_track_name='Piano')
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Piano')
        player = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_multisample')
        check(player['type'] == 'instrument' and player['manufacturer'] == 'AI for Music' and player.get('multisample', {}).get('status') == 'empty',
              'multisample player is an empty instrument on its own track', plugin=player['name'], snapshot=player.get('multisample'))
        parameters = tool('get_plugin_parameters', instance_id=player['id'])['parameters']
        by_id = {p['parameter_id']: p for p in parameters}
        check(len(parameters) == 29 and all('minimum' in p and 'maximum' in p for p in parameters) and len(by_id['filter']['choices']) == 8,
              'all 29 parameters report units, ranges and choices', count=len(parameters))

        listed = tool('list_multisample_library')['instruments']
        names = sorted(item['name'] for item in listed)
        check(names == ['Test GM', 'Test Piano'], 'the instrument library lists the .sfz and .sf2', names=names)
        loaded = tool('load_multisample_instrument', instance_id=player['id'], path=str(sfz))
        check(loaded.get('status') == 'ready' and loaded['instrument']['regions'] == 3, 'SFZ loads (3 regions)', instrument=loaded.get('instrument'))

        clip = tool('create_midi_clip', track_id=track['id'], start_beat=0, length_beats=8,
                    notes=[MidiNote(pitch=69, start_beat=0, length_beats=2, velocity=60),
                           MidiNote(pitch=69, start_beat=4, length_beats=2, velocity=120)])
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        audio, sr = render()
        soft = audio[int(.2 * sr):int(.9 * sr), 0]
        loud = audio[int(2.2 * sr):int(2.9 * sr), 0]
        check(abs(peak_frequency(soft, sr) - 440) < 1 and abs(peak_frequency(loud, sr) - 880) < 2,
              'velocity 60 plays the soft layer at A4 (440 Hz), velocity 120 the loud layer (880 Hz)',
              soft_hz=float(peak_frequency(soft, sr)), loud_hz=float(peak_frequency(loud, sr)))
        expected = 40 * np.log10(60 / 120)
        check(abs(rms_db(soft) - rms_db(loud) - expected) < .3, 'velocity law (v/127)^2: 60 vs 120 is -12.04 dB',
              difference_db=float(rms_db(soft) - rms_db(loud)))
        release = audio[int(1.02 * sr):int(1.4 * sr), 0]
        check(band_db(release, sr, 650, 670) - band_db(release, sr, 430, 450) > 20, 'the release sample (660 Hz) plays after note-off',
              release_db=float(band_db(release, sr, 650, 670)))
        telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=player['id'])
        check(telemetry.get('status') == 'ready' and len(telemetry.get('keys', [])) == 128 and len(telemetry.get('keyMap', [])) == 128
              and telemetry['keyMap'][60] == [2, 2, 1] and telemetry['keyMap'][30] == [0, 0, 0],
              'telemetry: status, live key states and key map [layers, regions, release]', key60=telemetry.get('keyMap', [None] * 61)[60])

        tool('set_plugin_parameters', instance_id=player['id'], values=[
            ParameterValue(parameter_id='filter', choice='低通12'), ParameterValue(parameter_id='cutoff', value=600),
            ParameterValue(parameter_id='releaseTriggers', choice='关')])
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=player['id'])['parameters']}
        check(texts['filter'] == '低通12' and texts['cutoff'].startswith('600') and texts['releaseTriggers'] == '关',
              'values and choice labels round-trip', filter=texts['filter'], cutoff=texts['cutoff'])
        audio, sr = render()
        loud_filtered = audio[int(2.2 * sr):int(2.9 * sr), 0]
        attenuation = rms_db(loud_filtered) - rms_db(loud)
        check(abs(attenuation - 10 * np.log10(1 / (1 + (880 / 600) ** 4))) < .5, 'low-pass 12 at 600 Hz: Butterworth gain at 880 Hz',
              attenuation_db=float(attenuation))
        check(band_db(audio[int(1.02 * sr):int(1.4 * sr), 0], sr, 650, 670) < -60, 'release samples switched off')

        presets = tool('list_sound_presets', query='多采样', include_factory=True)['presets']
        style = next((p for p in presets if p['name'] == '演奏 · 干声（无释放采样）'), None)
        check(len(presets) >= 16 and style is not None, 'factory playing styles are listed', count=len(presets))
        if style:
            tool('load_sound_preset', preset_id=style['id'], instance_id=player['id'])
            texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=player['id'])['parameters']}
            info = tool('get_multisample_instrument', instance_id=player['id'])
            check(texts['filter'] == '文件' and texts['releaseTriggers'] == '关' and info['instrument']['name'] == 'Test Piano',
                  'a factory style resets the controls and keeps the loaded instrument', filter=texts['filter'])
        tool('set_plugin_parameters', instance_id=player['id'], values=[ParameterValue(parameter_id='releaseTriggers', choice='开')])
        saved = tool('save_sound_preset', name='My test piano', kind='device', instance_id=player['id'])

        # SF2: presets, program change, pitch.
        sf_presets = tool('list_soundfont_presets', path=str(sf2))['presets']
        check([p['name'] for p in sf_presets] == ['Sine', 'Octave'], 'SF2 presets are listed without loading', presets=sf_presets)
        loaded = tool('load_multisample_instrument', instance_id=player['id'], path=str(sf2), program=1)
        tool('edit_history', action='undo')
        deadline = time.monotonic() + 30
        while tool('get_multisample_instrument', instance_id=player['id'])['status'] != 'ready' and time.monotonic() < deadline:
            time.sleep(.2)
        info = tool('get_multisample_instrument', instance_id=player['id'])
        check(info['instrument']['name'] == 'Test Piano', 'undo returns to the previous instrument', instrument=info['instrument']['name'])
        tool('edit_history', action='redo')
        deadline = time.monotonic() + 30
        while tool('get_multisample_instrument', instance_id=player['id'])['status'] != 'ready' and time.monotonic() < deadline:
            time.sleep(.2)
        tool('write_notes', clip_id=clip['clip_id'], notes=[MidiNote(pitch=69, start_beat=0, length_beats=2, velocity=127)])
        audio, sr = render()
        measured = peak_frequency(audio[int(.2 * sr):int(.9 * sr), 0], sr)
        check(loaded.get('status') == 'ready' and abs(measured - 882) < 2, 'SF2 preset 1 (coarseTune +12) plays 441 Hz x 2',
              measured_hz=float(measured), instrument=loaded.get('instrument'))

        # A user preset stores the instrument file with the controls.
        preset_id = (saved.get('preset') or {}).get('id')
        if preset_id:
            tool('load_sound_preset', preset_id=preset_id, instance_id=player['id'])
            deadline = time.monotonic() + 30
            while tool('get_multisample_instrument', instance_id=player['id'])['status'] != 'ready' and time.monotonic() < deadline:
                time.sleep(.2)
            info = tool('get_multisample_instrument', instance_id=player['id'])
            check(info['instrument']['name'] == 'Test Piano', 'a user preset restores its instrument file', instrument=info['instrument']['name'])
        else:
            check(False, 'user preset saved', saved=saved)

        # Persistence.
        tool('load_multisample_instrument', instance_id=player['id'], path=str(sf2), program=1)
        tool('set_plugin_parameters', instance_id=player['id'], values=[ParameterValue(parameter_id='transpose', value=-12)])
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        track = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Piano')
        reopened = next(p for p in track['plugins'] if p.get('builtinType') == 'afm_multisample')
        deadline = time.monotonic() + 30
        while tool('get_multisample_instrument', instance_id=reopened['id'])['status'] != 'ready' and time.monotonic() < deadline:
            time.sleep(.2)
        info = tool('get_multisample_instrument', instance_id=reopened['id'])
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=reopened['id'])['parameters']}
        check(info['instrument']['name'] == 'Octave' and info['instrument']['program'] == 1 and texts['transpose'] == '-12 st',
              'instrument file, SF2 program and parameters survive save and reopen', instrument=info['instrument'], transpose=texts['transpose'])
        audio, sr = render()
        measured = peak_frequency(audio[int(.2 * sr):int(.9 * sr), 0], sr)
        check(abs(measured - 441) < 1, 'the reopened instrument renders (transpose -12: 441 Hz)', measured_hz=float(measured))
        # A large library (Salamander, when installed under the repository's .runtime/instruments): offline renders run in a
        # child process that rebuilds the plugin from the snapshot, and its notes must not start before the instrument is in.
        big = ROOT / '.runtime/instruments/SalamanderGrandPiano-master/Salamander Grand Piano V3.sfz'
        if big.is_file():
            tool('set_plugin_parameters', instance_id=reopened['id'], values=[ParameterValue(parameter_id='transpose', value=0)])
            loaded = tool('load_multisample_instrument', instance_id=reopened['id'], path=str(big))
            audio, sr = render()
            a4 = audio[int(.15 * sr):int(.95 * sr), 0]
            focus = band_db(a4, sr, 430, 450) - band_db(a4, sr, 300, 420)
            check(loaded.get('status') == 'ready' and rms_db(a4) > -60 and focus > 20,
                  'a large library (Salamander, 1121 regions) renders A4 right after loading', level_db=float(rms_db(a4)),
                  a4_focus_db=float(focus), regions=(loaded.get('instrument') or {}).get('regions'))
        else:
            print('skip large-library render check: Salamander is not installed under .runtime/instruments', flush=True)
        before = len(host.call('session.get')['tracks'])
        tool('add_plugin', builtin_type='afm_multisample', new_track_name='Second')
        tool('edit_history', action='undo')
        check(len(host.call('session.get')['tracks']) == before, 'adding a player on a new track is one undo step')

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all multisample host smoke checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
