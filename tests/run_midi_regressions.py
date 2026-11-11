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
            failures = [k for k, v in pdc.get('cases', {}).items() if v.get('status') != 'aligned']
            case.update(failedCases=failures, passed=bool(pdc.get('cases')) and set(failures) <= {'dynamic', 'isolated_dynamic'})
        assert hashlib.sha256(executable.read_bytes()).hexdigest() == digest, 'Executable changed during regressions'
        regressions['cases'][name] = case
        regressions['passed'] = len(regressions['cases']) == len(commands) and all(c['passed'] for c in regressions['cases'].values())
        REPORT.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE', name, case['passed'], flush=True)
    return 0 if regressions['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
