"""Explicit virtual WASAPI output only; start headless with every device closed."""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import time
import uuid
from unittest.mock import patch

from test_v3 import ROOT, native_host, wait_until
from test_message_thread_diagnostics import trace_records
from test_fader_live import live, target


def isolated_midi_inputs(snapshot):
    inputs = [device for device in snapshot['inputs'] if device['type'] == 'midi']
    # Tracktion always creates this in-process collection, even with hardware
    # discovery disabled. It opens no port when there are no physical inputs.
    assert all(device['id'] == 'all_midi_in' for device in inputs), inputs
    return inputs


def run(exe, output, seconds):
    # An allowlist prevents an unattended test from selecting the Windows default.
    assert output == 'Line 1 (Virtual Audio Cable)', 'Only the verified virtual cable is allowed'
    assert seconds > 0
    workspace = None
    counter = ctypes.WinDLL('kernel32').QueryPerformanceCounter
    def ticks():
        value = ctypes.c_int64()
        assert counter(ctypes.byref(value))
        return value.value

    def remember(path):
        nonlocal workspace
        workspace = path

    try:
        return measure(exe, output, seconds, ticks, remember)
    finally:
        if workspace is not None:
            assert workspace.resolve().is_relative_to((ROOT/'.runtime').resolve())
            shutil.rmtree(workspace)


def measure(exe, output, seconds, ticks, remember):
    with patch.dict(os.environ, {'AFM_MESSAGE_THREAD_TRACE': '1', 'AFM_DISABLE_HARDWARE_MIDI': '1'}):
        with native_host(exe) as h:
            workspace = h.workspace
            remember(workspace)
            initial = h.read('audio.devices')
            assert not initial['current']['output'] and not initial['current']['input'], initial
            assert initial.get('hardwareMidiAllowed') is False, 'Host lacks MIDI hardware isolation; no audio device was opened'
            assert initial['hardwareMidiInputs'] == initial['hardwareMidiOutputs'] == 0, initial
            shared = next((kind for kind in initial['types'] if kind['name'] == 'Windows Audio'), None)
            assert shared and output in shared['outputs'], 'Verified virtual WASAPI endpoint is unavailable'
            selected = h.edit('audio.set', dict(type='Windows Audio', output=output, input='', sampleRate=48000))
            actual = h.read('audio.devices')
            assert actual['hardwareMidiInputs'] == actual['hardwareMidiOutputs'] == 0, actual
            assert (actual['current']['output'] == output and actual['current']['input'] == ''
                    and actual['current']['type'] == 'Windows Audio'
                    and actual['current']['isVirtual'] and not actual.get('error')), actual
            # Initial native device-list discovery can rebuild playback contexts.
            # Keep that startup work outside the steady playback measurement.
            time.sleep(5)
            track = h.edit('track.add', dict(kind='instrument', name='Virtual WASAPI fader'))['trackId']
            h.edit('midi.add', dict(trackId=track, startBeat=0, lengthBeats=1200,
                                  notes=[dict(pitch=60, startBeat=0, lengthBeats=1200, velocity=70)]))
            h.edit('transport.play')
            time.sleep(1)
            play_start = h.read()
            virtual_midi_inputs = isolated_midi_inputs(play_start)
            begin = ticks()
            updates = 0
            gesture = str(uuid.uuid4())
            revision = h.read()['revision']
            live(h, gesture, 'begin', target(track), revision=revision)
            start = time.perf_counter()
            while time.perf_counter()-start < seconds:
                live(h, gesture, 'update', value=-30 + 24*((updates % 60)/59), revision=revision)
                updates += 1
                time.sleep(max(0, start + updates/60 - time.perf_counter()))
            live(h, gesture, 'end', value=-30 + 24*(((updates-1) % 60)/59), revision=revision)
            end = ticks()
            play_end = h.read()
            final_devices = h.read('audio.devices')
            assert final_devices['hardwareMidiInputs'] == final_devices['hardwareMidiOutputs'] == 0, final_devices
            playing = play_start['playing'] and play_end['playing']
            trace = workspace/'.runtime/message-thread'/f'{h.process.pid}.jsonl'
            summary = trace.with_suffix('.summary.json')
            wait_until(lambda: summary.exists(), 'Missing message-thread summary')
            time.sleep(.5)
            data = json.loads(summary.read_text(encoding='utf-8-sig'))
            all_records = trace_records(trace)
            records = [row for row in all_records
                       if row.get('beginTicks', 0) < end and row.get('endTicks', 0) > begin]
            h.edit('transport.stop')
            report = dict(executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                          initialDevice=initial['current'], output=output, device=actual, selected=selected,
                          audioInputsOpened=False, physicalMidiInputsOpened=False, hardwareMidiAllowed=False,
                          virtualMidiInputs=virtual_midi_inputs,
                          finalDevices=final_devices, physicalMidiOutputsOpened=False,
                          testDeviceUsed=False, beginTicks=begin, endTicks=end, updates=updates,
                          seconds=seconds, playing=playing, summary=data, playbackSlowTasks=records,
                          gestureEndIncluded=True,
                          playStart=play_start, playEnd=play_end,
                          taskThresholdMicros=5000,
                          startupSlowTasks=[row for row in all_records
                                            if row.get('endTicks', 0) <= begin and 'source' in row],
                          over10ms=[row for row in records if row['wallMicros'] > 10000
                                    and row['source'] != 'control.dispatch_wait'],
                          zeroLostRecords=data['dropped'] == 0)
            advanced = play_end['positionSeconds'] - play_start['positionSeconds']
            assert isolated_midi_inputs(play_end) == virtual_midi_inputs, play_end['inputs']
            report['positionAdvanceSeconds'] = advanced
            report['validMeasurement'] = playing and advanced >= seconds - .5 and report['zeroLostRecords']
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--output', required=True)
    parser.add_argument('--seconds', type=float, default=20)
    parser.add_argument('--report', type=Path, default=ROOT/'.runtime/wasapi-message-thread.json')
    args = parser.parse_args()
    report = run(args.exe, args.output, args.seconds)
    args.report.write_text(json.dumps(report, indent=2), encoding='utf8')
    print('Playback tasks >10 ms:', len(report['over10ms']),
          'recorded intervals >5 ms:', len(report['playbackSlowTasks']),
          'valid continuous playback:', report['validMeasurement'])
    if not report['validMeasurement']:
        raise SystemExit('Incomplete native playback interval or lost diagnostic records')
