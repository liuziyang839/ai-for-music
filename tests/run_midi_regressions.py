"""Retain every requested regression against the frozen MIDI gate executable."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
REPORT = ROOT/'.runtime/midi-learn.json'


def validate_pdc(report, digest, exit_code, *, expected_cases=None):
    from test_pdc import BUILTIN_PDC_CONFIGURATIONS
    expected = {f'insert_{n}' for n in (0, 1, 37, 64, 256, 1000, 4096)} | {
        'serial', 'bypass', 'master', 'groups', 'send_pre', 'send_post', 'sidechain', 'parallel', 'multiout', 'midi',
        'automation', 'dynamic', 'recording_zero', 'recording_driver', 'recording_plugin', 'renders', 'instrument_freeze',
        'isolated_insert', 'isolated_groups', 'isolated_send_pre', 'isolated_send_post', 'isolated_renders',
        'isolated_dynamic', 'isolated_automation'}
    expected.update(BUILTIN_PDC_CONFIGURATIONS)
    expected.update({'builtin_sampler_zero', 'builtin_drum_machine_zero'})
    if expected_cases is not None:
        selected = set(expected_cases)
        if not selected or not selected <= expected:
            return False, ['Unknown or empty PDC case selection']
        expected = selected
    cases = report.get('cases', {})
    failures = [k for k, v in cases.items() if v.get('status') != 'aligned']
    passed = (set(cases) == expected and report.get('executableSha256') == digest
              and set(failures) <= {'dynamic', 'isolated_dynamic'}
              and all(cases[k].get('status') == 'misaligned' for k in failures)
              and exit_code == (1 if failures else 0))
    return passed, failures


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--stage', choices=['A', 'B'], default='A')
    args = parser.parse_args()
    report = json.loads(REPORT.read_text(encoding='utf8'))
    executable = ROOT/'app/AIForMusic.exe'
    digest = hashlib.sha256(executable.read_bytes()).hexdigest()
    assert digest == report['executableSha256'], 'Acceptance and regression binaries must match'
    commands = [
        ('isolation', [sys.executable, 'tests/run_isolation_regressions.py']),
        ('sync', [sys.executable, 'tests/test_sync_native.py']),
        ('commands', [sys.executable, 'tests/test_commands_v2.py']),
        ('webhost', [sys.executable, 'tests/test_webhost.py']),
        ('fader', [sys.executable, 'tests/test_fader_live.py']),
        ('realtime_observation', [sys.executable, 'tests/test_realtime_observation.py']),
        ('automation', [sys.executable, 'tests/test_automation_modes.py']),
        ('write_same_value', [sys.executable, 'tests/test_write_same_value.py']),
        ('folders', [sys.executable, 'tests/test_folders.py']),
        ('vca', [sys.executable, 'tests/test_vca.py']),
        ('basic', [sys.executable, 'tests/test_isolation_phase1.py', '--only', 'basic']),
        ('vst2', [sys.executable, 'tests/test_vst2.py', '--only', 'ott,serum,preference,fixture']),
        ('pdc', [sys.executable, 'tests/test_pdc.py']),
        ('sync_store', ['node', 'tests/test_sync_store.mjs']),
        ('sync_ui', [sys.executable, 'tests/test_sync_ui.py', '--synthetic']),
        ('mcp', [sys.executable, '-m', 'unittest', 'discover', '-s', 'ai', '-p', 'test_*.py']),
    ]
    commands.extend(('ui_'+p.stem, ['node', str(p.relative_to(ROOT))]) for p in sorted((ROOT/'ui/tests').glob('*.mjs')))
    regressions = {'passed': False, 'cases': {}}
    report.setdefault('stage'+args.stage, {})['regressions'] = regressions
    for name, command in commands:
        print('START', name, flush=True)
        started = time.monotonic()
        result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        log = ROOT/'.runtime'/f'midi-regression-{args.stage}-{name}.log'
        log.write_bytes(result.stdout)
        case = {'passed': result.returncode == 0, 'exitCode': result.returncode, 'command': command,
                'seconds': round(time.monotonic()-started, 3), 'log': str(log)}
        if name == 'pdc':
            pdc = json.loads((ROOT/'.runtime/pdc-verification.json').read_text(encoding='utf8'))
            passed, failures = validate_pdc(pdc, digest, result.returncode)
            snapshot = ROOT/'.runtime'/f'midi-pdc-stage-{args.stage}.json'
            snapshot.write_text(json.dumps(pdc, ensure_ascii=False, indent=2), encoding='utf8')
            case.update(failedCases=failures, passed=passed, report=str(snapshot), completedCases=len(pdc.get('cases', {})))
        assert hashlib.sha256(executable.read_bytes()).hexdigest() == digest, 'Executable changed during regressions'
        regressions['cases'][name] = case
        regressions['passed'] = len(regressions['cases']) == len(commands) and all(c['passed'] for c in regressions['cases'].values())
        REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE', name, case['passed'], flush=True)
    return 0 if regressions['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
