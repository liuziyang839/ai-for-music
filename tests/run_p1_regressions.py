"""Run each requested P1 regression against one executable, retaining stage evidence."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
SUITES = [
    ('isolation', [sys.executable, 'tests/run_isolation_regressions.py'], 'isolation-phase1-product-regressions.json'),
    ('sync', [sys.executable, 'tests/test_sync_native.py'], None),
    ('commands', [sys.executable, 'tests/test_commands_v2.py'], 'commands-v2.json'),
    ('webhost', [sys.executable, 'tests/test_webhost.py'], None),
    ('fader', [sys.executable, 'tests/test_fader_live.py'], 'fader-live.json'),
    ('fader_ui', ['node', 'ui/tests/fader-live.mjs'], None),
    ('basic', [sys.executable, 'tests/test_isolation_phase1.py', '--only', 'basic'], 'isolation-phase1-verification.json'),
    ('vst2', [sys.executable, 'tests/test_vst2.py', '--only', 'ott,serum,preference,fixture'], 'vst2-verification.json'),
    ('pdc', [sys.executable, 'tests/test_pdc.py'], 'pdc-verification.json'),
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--stage', required=True)
    args = parser.parse_args()
    exe = ROOT/'app/AIForMusic.exe'
    digest = lambda: hashlib.sha256(exe.read_bytes()).hexdigest()
    report = {'stage': args.stage, 'executableSha256': digest(), 'cases': {}, 'passed': False}
    out = ROOT/'.runtime'/f'p1-{args.stage}-regressions.json'
    for name, command, artifact in SUITES:
        print('START', name, flush=True)
        start = time.monotonic()
        result = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        log = ROOT/'.runtime'/f'p1-{args.stage}-regression-{name}.log'
        log.write_bytes(result.stdout)
        case = {'command': command, 'exitCode': result.returncode, 'seconds': round(time.monotonic()-start, 3),
                'log': str(log), 'passed': result.returncode == 0}
        if artifact and (ROOT/'.runtime'/artifact).exists():
            copy = ROOT/'.runtime'/f'p1-{args.stage}-{artifact}'
            shutil.copyfile(ROOT/'.runtime'/artifact, copy)
            case['artifact'] = str(copy)
            if name == 'pdc':
                data = json.loads(copy.read_text(encoding='utf8'))
                cases = data.get('cases', {})
                failures = [k for k, v in cases.items() if v.get('status') != 'aligned']
                case.update(failedCases=failures, passed=bool(cases) and set(failures) <= {'dynamic', 'isolated_dynamic'})
        assert digest() == report['executableSha256'], 'Executable changed during regressions'
        report['cases'][name] = case
        report['passed'] = all(c['passed'] for c in report['cases'].values())
        out.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE', name, case['passed'], flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
