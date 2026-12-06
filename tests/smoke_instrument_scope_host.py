"""Host smoke test for the instrument windows' live scope (src/InstrumentScope.h).

Starts a headless host with the test audio device (real-time playback, hardware MIDI disabled), puts the multisample
player (a 440 Hz sine SFZ), the electric piano, the tonewheel organ (8' only: a pure wheel), the drum synth and the
physical model (a long plucked string) on their
own tracks, plays A4 (the drums a kick every beat) and reads each plugin's telemetry while the transport runs: the
scope must hold 192 points within full scale and the pitched instruments must report 440 Hz. Stopping the transport
must release every key: the organ (whose keys stop at once) then reports an empty scope, the piano no held notes.

    python tests/smoke_instrument_scope_host.py [--exe build/AIForMusic_artefacts/Release/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import sys
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
sys.path.insert(0, str(ROOT / 'ai'))
sys.path.insert(0, str(ROOT / 'tests'))
import mcp_server  # noqa: E402
from tool_models import MidiNote, ParameterValue  # noqa: E402
from test_builtin_multisample import sine, write_wav  # noqa: E402
from test_v3 import native_host, wait_until  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'build/AIForMusic_artefacts/Release/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/scope-smoke'
    shutil.rmtree(base, ignore_errors=True)
    (base / 'Sine').mkdir(parents=True)
    write_wav(base / 'Sine/A4.wav', sine(440.0, 6.0))
    sfz = base / 'Sine/Sine.sfz'
    sfz.write_text('<region> sample=A4.wav lokey=0 hikey=127 pitch_keycenter=69\n', encoding='utf8')
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **values))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str), flush=True)
        if not ok:
            failures.append(name)

    with native_host(args.exe, inputs=True, audio_config={}) as h, patch.object(mcp_server, 'host', h.client):
        tool = lambda tool_name, **kw: getattr(mcp_server, tool_name)(**kw)
        h.edit('tempo.set', {'bpm': 120})
        instruments = {}
        for kind, name in (('afm_multisample', 'Sampler'), ('afm_epiano', 'EPiano'), ('afm_organ', 'Organ'), ('afm_drumsynth', 'Drums'), ('afm_physmod', 'Physical')):
            tool('add_plugin', builtin_type=kind, new_track_name=name)
            track = next(t for t in h.read()['tracks'] if t['name'] == name)
            instruments[kind] = (track, next(p for p in track['plugins'] if p.get('builtinType') == kind))
        loaded = tool('load_multisample_instrument', instance_id=instruments['afm_multisample'][1]['id'], path=str(sfz))
        check(loaded.get('status') == 'ready', 'the 440 Hz sine SFZ loads', status=loaded.get('status'))
        tool('set_plugin_parameters', instance_id=instruments['afm_organ'][1]['id'], values=[
            ParameterValue(parameter_id='db16', value=0), ParameterValue(parameter_id='db513', value=0),
            ParameterValue(parameter_id='leslie', value=0), ParameterValue(parameter_id='vibrato', value=0),
            ParameterValue(parameter_id='leakage', value=-100), ParameterValue(parameter_id='click', value=0)])
        tool('set_plugin_parameters', instance_id=instruments['afm_physmod'][1]['id'], values=[ParameterValue(parameter_id='decay', value=20)])
        for kind in ('afm_multisample', 'afm_epiano', 'afm_organ', 'afm_physmod'):
            tool('create_midi_clip', track_id=instruments[kind][0]['id'], start_beat=0, length_beats=16,
                 notes=[MidiNote(pitch=69, start_beat=0, length_beats=16, velocity=90)])
        tool('create_midi_clip', track_id=instruments['afm_drumsynth'][0]['id'], start_beat=0, length_beats=16,
             notes=[MidiNote(pitch=36, start_beat=beat * .5, length_beats=.25, velocity=110) for beat in range(32)])

        telemetry = lambda kind: tool('get_builtin_plugin_telemetry', instance_id=instruments[kind][1]['id'])
        h.edit('transport.seek', {'beat': 0})
        h.edit('transport.play', {})
        try:
            time.sleep(1.5)
            for kind, pitched in (('afm_multisample', True), ('afm_epiano', True), ('afm_organ', True), ('afm_drumsynth', False), ('afm_physmod', True)):
                live = wait_until(lambda: (t := telemetry(kind)) and len(t.get('scope', [])) == 192 and t, f'{kind}: no live scope', timeout=6)
                scope, hz = live['scope'], live.get('scopeHz', 0)
                level = max(abs(v) for v in scope)
                check(0.01 < level <= 1.0, f'{kind}: the scope holds 192 points of the live output', peak=round(level, 3))
                if pitched:
                    check(abs(hz - 440) < 440 * .01, f'{kind}: the scope reads A4 = 440 Hz', scope_hz=hz)
        finally:
            h.edit('transport.stop', {})
        # Stopping the transport releases every key (Tracktion flags the block isAllNotesOff): the organ falls silent at
        # once and its scope empties; the piano's keys are let go (its tail is the damper's, ~0.2 s).
        quiet = lambda: (t := telemetry('afm_organ')) and not t.get('scope') and not t.get('keysHeld') and t
        try:
            silent = wait_until(quiet, 'organ keeps sounding after stop', timeout=4)
        except AssertionError:
            silent = telemetry('afm_organ')
        check(not silent.get('scope') and not silent.get('keysHeld'), 'after stop the organ releases its keys and the scope empties',
              keys=silent.get('keysHeld'), points=len(silent.get('scope', [])))
        # The piano's damper tail (release T60 ~0.16 s) may still be fading at the first read: give it a moment.
        try:
            wait_until(lambda: not telemetry('afm_epiano').get('notes'), 'piano keeps sounding after stop', timeout=3)
        except AssertionError:
            pass
        notes = telemetry('afm_epiano').get('notes', [])
        check(not notes, 'after stop the electric piano releases its keys (the damper tail fades out)', notes=notes)

    print(json.dumps(dict(passed=len(results) - len(failures), failed=len(failures)), ensure_ascii=False))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
