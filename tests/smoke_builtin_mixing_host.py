"""Host smoke test for the built-in mixing devices: afm_compressor, afm_deesser,
afm_transient, afm_imager and afm_reverb.

Starts a headless host (hardware MIDI disabled, no audio device) on a private
workspace, imports a generated test signal, then for each device: adds it through
the MCP tools, sets parameters in physical units, renders offline and checks the
effect on the rendered WAV. Finishes with save/reopen persistence and undo.

    python tests/smoke_builtin_mixing_host.py [--exe app/AIForMusic.exe]
"""
from __future__ import annotations

import argparse
import asyncio
import json
from pathlib import Path
import shutil
import sys
import time
import wave
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / '.tools/python'))
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'ai'))
import numpy as np  # noqa: E402
import mcp_server  # noqa: E402
from tool_models import ParameterValue, RemovePlugin  # noqa: E402
import tomi_demo  # noqa: E402

RATE = 48000


def source_signal(seconds=4.0, seed=11):
    """Drum-like hits, a 220 Hz tone, 9 kHz 'sibilance' bursts and a stereo difference; last second silent."""
    rng = np.random.default_rng(seed)
    n = int(seconds * RATE)
    t = np.arange(n) / RATE
    left = .12 * np.sin(2 * np.pi * 220 * t)
    right = .12 * np.sin(2 * np.pi * 220 * t + .9)
    for start in np.arange(.05, 2.9, .5):
        i = int(start * RATE)
        k = int(.3 * RATE)
        hit = .45 * rng.normal(size=k) * np.exp(-np.arange(k) / (.06 * RATE))
        left[i:i + k] += hit
        right[i:i + k] += .8 * hit
    for start in np.arange(.3, 2.9, .5):
        i = int(start * RATE)
        k = int(.08 * RATE)
        burst = .25 * np.sin(2 * np.pi * 9000 * np.arange(k) / RATE) * np.hanning(k)
        left[i:i + k] += burst
        right[i:i + k] += burst
    audio = np.column_stack([left, right])
    audio[int(3 * RATE):] = 0
    return audio


def write_wav(path, audio):
    data = (np.clip(audio, -1, 1) * 32767).astype('<i2')
    with wave.open(str(path), 'wb') as handle:
        handle.setnchannels(2); handle.setsampwidth(2); handle.setframerate(RATE)
        handle.writeframes(data.tobytes())


def read_wav(path):
    with wave.open(str(path), 'rb') as handle:
        width, channels, frames = handle.getsampwidth(), handle.getnchannels(), handle.getnframes()
        raw = handle.readframes(frames)
    if width == 3:
        b = np.frombuffer(raw, dtype=np.uint8).reshape(-1, 3)
        values = (b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16))
        values = np.where(values >= 1 << 23, values - (1 << 24), values) / float(1 << 23)
    else:
        values = np.frombuffer(raw, dtype='<i2') / 32768.0
    return values.reshape(-1, channels)


def band_db(audio, low, high, segment=slice(None)):
    signal = audio[segment, 0] + audio[segment, 1]
    spectrum = np.abs(np.fft.rfft(signal)) ** 2
    frequency = np.fft.rfftfreq(len(signal), 1 / RATE)
    return 10 * np.log10(np.sum(spectrum[(frequency >= low) & (frequency < high)]) + 1e-20)


def rms_db(x):
    return 20 * np.log10(np.sqrt(np.mean(np.square(x))) + 1e-12)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    args = parser.parse_args()
    base = ROOT / '.runtime/mixing-smoke'
    shutil.rmtree(base, ignore_errors=True)
    workspace = base / 'workspace'
    (workspace / '.runtime').mkdir(parents=True)
    source = base / 'source.wav'
    write_wav(source, source_signal())
    results, failures = [], []

    def check(ok, name, **values):
        results.append(dict(check=name, passed=bool(ok), **{k: round(v, 3) if isinstance(v, float) else v for k, v in values.items()}))
        print(('ok   ' if ok else 'FAIL ') + name, json.dumps(values, ensure_ascii=False, default=str))
        if not ok:
            failures.append(name)

    with tomi_demo.launch(args.exe, workspace) as host, patch.object(mcp_server, 'host', host.client):
        tool = lambda name, **kw: getattr(mcp_server, name)(**kw)
        host.call('project.create', {'name': 'Mixing smoke', 'unsaved': 'discard'}, edit=True)
        track = host.call('track.add', {'name': 'Source', 'kind': 'audio'}, edit=True)['trackId']
        host.call('audio.import', {'trackId': track, 'path': str(source), 'startBeat': 0, 'timing': 'original'}, edit=True)
        render = lambda: read_wav(asyncio.run(mcp_server.render_and_analyze(start_beat=0, end_beat=8))['path'])
        dry = render()
        check(rms_db(dry) > -45, 'baseline render has audio', rms_db=float(rms_db(dry)))

        def with_device(kind, values):
            added = tool('add_plugin', track_id=track, builtin_type=kind)
            instance = added.get('instance_id') or added.get('result', {}).get('instanceId')
            if instance is None:  # fall back to the session snapshot
                plugins = next(t for t in host.call('session.get')['tracks'] if t['id'] == track)['plugins']
                instance = next(p['id'] for p in plugins if p.get('builtinType') == kind)
            parameters = tool('get_plugin_parameters', instance_id=instance)['parameters']
            assert all('minimum' in p and 'maximum' in p and 'unit' in p for p in parameters), kind
            tool('set_plugin_parameters', instance_id=instance, values=[ParameterValue(parameter_id=k, value=v) for k, v in values.items()])
            texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=instance)['parameters']}
            telemetry = mcp_server.get_builtin_plugin_telemetry(instance_id=instance)
            wet = render()
            tool('control_plugin', instance_id=instance, command=RemovePlugin(action='remove'))
            return wet, texts, telemetry, instance

        wet, texts, telemetry, _ = with_device('afm_compressor', dict(threshold=-30, ratio=6, attack=2, release=80))
        check(wet.shape == dry.shape and rms_db(wet) < rms_db(dry) - 2 and texts['threshold'].startswith('-30'),
              'compressor turns the mix down', dry_db=float(rms_db(dry)), wet_db=float(rms_db(wet)), text=texts['threshold'],
              telemetry_keys=sorted(telemetry))
        wet, texts, _, _ = with_device('afm_deesser', dict(frequency=6000, threshold=-40, range=12))
        high, low = band_db(wet, 7000, 12000) - band_db(dry, 7000, 12000), band_db(wet, 50, 1000) - band_db(dry, 50, 1000)
        check(high < -3 and abs(low) < .5, 'de-esser lowers 7-12 kHz only', high_db=float(high), low_db=float(low))
        wet, texts, _, _ = with_device('afm_transient', dict(sustain=-100))
        # 40-150 ms after each hit (hits start every 0.5 s from 0.05 s): the drum tail, not the steady tone.
        tails = np.concatenate([np.arange(int((h + .04) * RATE), int((h + .15) * RATE)) for h in np.arange(.05, 2.9, .5)])
        change = rms_db(wet[tails]) - rms_db(dry[tails])
        check(change < -3, 'transient shaper shortens tails', tail_db=float(change))
        wet, texts, telemetry, _ = with_device('afm_imager', dict(width=0))
        check(np.max(np.abs(wet[:, 0] - wet[:, 1])) < 1e-4 and 'correlation' in telemetry, 'imager width 0 renders mono',
              max_side=float(np.max(np.abs(wet[:, 0] - wet[:, 1]))))
        wet, texts, _, reverb_id = with_device('afm_reverb', dict(decay=3, mix=.5, predelay=10))
        silence = slice(int(3.2 * RATE), int(3.9 * RATE))
        check(rms_db(wet[silence]) > rms_db(dry[silence]) + 20, 'reverb tail rings into the silent second',
              dry_db=float(rms_db(dry[silence])), wet_db=float(rms_db(wet[silence])))

        # Master insert, persistence across save/reopen, and undo.
        master = tool('add_plugin', track_id='master', builtin_type='afm_compressor')
        check(bool(master), 'compressor can go on the master')
        added = tool('add_plugin', track_id=track, builtin_type='afm_reverb')
        plugins = next(t for t in host.call('session.get')['tracks'] if t['id'] == track)['plugins']
        reverb = next(p['id'] for p in plugins if p.get('builtinType') == 'afm_reverb')
        tool('set_plugin_parameters', instance_id=reverb, values=[ParameterValue(parameter_id='decay', value=7.5),
                                                                 ParameterValue(parameter_id='damping', value=.25)])
        path = host.call('project.save', {}, edit=True).get('project', {}).get('path') or host.call('session.get')['project']['path']
        host.call('project.open', {'path': path, 'unsaved': 'discard'}, edit=True)
        plugins = next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Source')['plugins']
        reopened = next(p for p in plugins if p.get('builtinType') == 'afm_reverb')
        texts = {p['parameter_id']: p['text'] for p in tool('get_plugin_parameters', instance_id=reopened['id'])['parameters']}
        check(texts['decay'].startswith('7.5') and texts['damping'].startswith('0.25'), 'parameters survive save and reopen',
              decay=texts['decay'], damping=texts['damping'])
        before = len(plugins)
        tool('add_plugin', track_id=next(t['id'] for t in host.call('session.get')['tracks'] if t['name'] == 'Source'),
             builtin_type='afm_transient')
        tool('edit_history', action='undo')
        after = len(next(t for t in host.call('session.get')['tracks'] if t['name'] == 'Source')['plugins'])
        check(after == before, 'adding a device is one undo step', before=before, after=after)

    (base / 'report.json').write_text(json.dumps(results, ensure_ascii=False, indent=1), encoding='utf8')
    print('FAILED: ' + ', '.join(failures) if failures else 'all host smoke checks passed')
    sys.exit(1 if failures else 0)


if __name__ == '__main__':
    main()
