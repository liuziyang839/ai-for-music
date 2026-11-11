"""Retain independent 480-sample targets runs for the baseline/draft/fix comparison."""
import argparse
import hashlib
import json
from pathlib import Path
import time
import traceback

from test_automation_modes import targets_contract
from test_v3 import ROOT


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, required=True)
    parser.add_argument('--label', required=True)
    parser.add_argument('--rounds', type=int, default=10)
    args = parser.parse_args()
    destination = ROOT/'.runtime'/f'midi-timing-{args.label}.json'
    report = {'executable': str(args.exe.resolve()), 'sha256': hashlib.sha256(args.exe.read_bytes()).hexdigest(),
              'limitSamples': 480, 'sampleRate': 48000, 'runs': []}
    for index in range(args.rounds):
        started = time.monotonic()
        try:
            result = targets_contract(args.exe)
            run = {'round': index+1, 'passed': True, 'result': result}
        except Exception:
            run = {'round': index+1, 'passed': False, 'error': traceback.format_exc()}
        run['seconds'] = time.monotonic()-started
        report['runs'].append(run)
        report['passed'] = all(r['passed'] for r in report['runs'])
        destination.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print(args.label, index+1, run['passed'], run.get('error', '').splitlines()[-1:], flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
