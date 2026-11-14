"""Run the requested legacy suites against one published development executable."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / 'app/AIForMusic.exe'
PROQ = r'C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3'
SERUM = r'C:\Program Files\Common Files\VST3\Serum.vst3'
REPORT = ROOT / '.runtime/isolation-phase1-product-regressions.json'
SUITES = [
    ('test_commands_v2.py', ['--plugin', PROQ]),
    ('integration.py', ['--plugin', PROQ, '--instrument', SERUM]),
    ('test_sync_native.py', []),
    ('test_autosave_p0.py', []),
    ('test_presets.py', ['--instrument', SERUM, '--effect', PROQ]),
]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--only', help='Comma-separated legacy script names')
    args = parser.parse_args()
    selected = set(args.only.split(',')) if args.only else {name for name, _ in SUITES}
    if not selected or not selected <= {name for name, _ in SUITES}:
        parser.error('Unknown isolation regression script')
    report = dict(executableSha256=hashlib.sha256(EXE.read_bytes()).hexdigest(), suites=[], passed=False)
    for name, extra in SUITES:
        if name not in selected:
            continue
        print('START', name, flush=True)
        start = time.monotonic()
        result = subprocess.run([sys.executable, str(ROOT / 'tests' / name), *extra], cwd=ROOT,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        log = ROOT / '.runtime' / ('isolation-regression-' + name + '.log')
        log.write_bytes(result.stdout)
        report['suites'].append(dict(test=name, arguments=extra, exitCode=result.returncode,
                                    seconds=round(time.monotonic()-start, 3), log=str(log)))
        REPORT.write_text(json.dumps(report, indent=2), encoding='utf-8')
        print('DONE', name, result.returncode, flush=True)
    report['passed'] = all(s['exitCode'] == 0 for s in report['suites'])
    assert report['executableSha256'] == hashlib.sha256(EXE.read_bytes()).hexdigest(), 'Executable changed during suites'
    REPORT.write_text(json.dumps(report, indent=2), encoding='utf-8')
    if not report['passed']:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
