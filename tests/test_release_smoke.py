"""Default release task and private guards, with no physical audio/MIDI ports."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import site
import time
import traceback
from unittest.mock import patch

site.addsitedir(str(Path(__file__).resolve().parents[1] / '.tools/python'))
import numpy as np
import test_fader_internal
import test_midi_build_guard
import test_midi_learn
import test_stem_integration as integration
from test_v3 import ROOT, assert_hardware_midi_isolated, native_host, stable


def run(exe, destination):
    report = dict(executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
        workspaces=[], deviceSnapshots=[], cases={}, passed=False)
    destination.parent.mkdir(parents=True, exist_ok=True)

    def save():
        destination.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf8')

    def snapshot(host, label, hosted):
        devices = host.read('audio.devices')
        report['deviceSnapshots'].append(dict(label=label, devices=devices))
        save()  # Retain the raw counters even when an assertion fails.
        assert_hardware_midi_isolated(devices)
        for direction in ('Inputs', 'Outputs'):
            rows = devices['midi' + direction]
            physical = sum(row['kind'] == 'physical' for row in rows)
            assert physical == devices['hardwareMidi' + direction], devices
            assert len(rows) - physical == devices['virtualMidi' + direction], devices
            if hosted:
                assert any(row['kind'] == 'hosted' for row in rows), devices
        aggregates = [row for row in devices['midiInputs'] if row['id'] == 'all_midi_in']
        assert all(row['kind'] == 'virtual' for row in aggregates), devices
        if hosted:
            assert aggregates, devices
            assert devices['current']['type'] == 'Hosted Device' and devices['current']['isVirtual'], devices
        return devices

    @contextmanager
    def observed_host(*args, **kwargs):
        with native_host(*args, **kwargs) as host:
            number = len(report['workspaces']) + 1
            report['workspaces'].append(dict(path=str(host.workspace), pid=host.process.pid))
            snapshot(host, f'host-{number}-before', kwargs.get('inputs', False))
            yield host
            snapshot(host, f'host-{number}-after', kwargs.get('inputs', False))

    def ordinary_devices():
        with observed_host(exe) as host:
            return dict(inputs=host.read()['inputs'], noPhysicalMidi=True)

    def short_task():
        with observed_host(exe, inputs=True, audio_config={}) as host:
            try:
                _, clip, source = integration.fixture(host, rate=48000, seconds=3, start=0)
                before = host.read()
                job = integration.start(host, clip)
                result, observed = integration.wait(host, job)
                report['cases']['release-task'].update(result=result, observed=observed)
                save()
                assert result['ok'] and result['execution']['provider'] == 'DmlExecutionProvider', result
                assert host.read()['revision'] == before['revision'] + 1
                assert len(result['files']) == 4, result
                reconstructed = sum(integration.samples(result).values())
                error = float(np.max(np.abs(reconstructed - source.astype(np.float32))))
                assert error <= 1e-6, error
                files = {row['stem']: hashlib.sha256(Path(row['path']).read_bytes()).hexdigest()
                         for row in result['files']}
                host.edit('edit.undo')
                assert stable(host.read()['tracks']) == stable(before['tracks'])
                integration.no_scratch(host)
                return dict(result=result, observed=observed, maximumReconstructionError=error,
                            assetSha256=files, oneUndo=True, noScratch=True)
            finally:
                for job in host.read()['jobs']:
                    if job['kind'] == 'separation' and job['running']:
                        host.read('stems.cancel', dict(jobId=job['jobId']))

    cases = [
        ('ordinary-devices', ordinary_devices),
        ('release-task', short_task),
        ('observation-guard', lambda: test_fader_internal.guard(exe)),
        ('midi-build-guard', lambda: test_midi_build_guard.contract(
            exe, destination.with_name(destination.stem + '-midi-build-guard.json'))),
    ]
    save()
    with patch.dict(os.environ, AFM_DISABLE_HARDWARE_MIDI='1'), \
            patch.object(test_fader_internal, 'native_host', observed_host), \
            patch.object(test_midi_learn, 'native_host', observed_host):
        for name, function in cases:
            row = dict(passed=False)
            report['cases'][name] = row
            save()
            started = time.monotonic()
            try:
                row['result'] = function()
                row['passed'] = True
            except Exception:
                row['error'] = traceback.format_exc()
                raise
            finally:
                row['seconds'] = time.monotonic() - started
                save()
            print('RELEASE', name, 'passed', flush=True)
    assert hashlib.sha256(exe.read_bytes()).hexdigest() == report['executableSha256']
    report['passed'] = True
    save()
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--report', type=Path, default=ROOT/'.runtime/release-smoke.json')
    args = parser.parse_args()
    run(args.exe, args.report)
