"""Two consecutive ten-pair host-timing gates plus an optional observed baseline."""
import argparse
import hashlib
import json
from pathlib import Path
import time
import traceback

from test_midi_learn import ROOT, realtime
from test_fader_live import failure_diagnostics


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--baseline-exe', type=Path)
    parser.add_argument('--report', type=Path, default=ROOT/'.runtime/internal-latency.json')
    args = parser.parse_args()
    report = dict(passed=False, thresholdMedianExtraMs=1, thresholdP95ExtraMs=2,
                  requiredConsecutiveCurrentRuns=2, pairedRoundsPerRun=10, runs=[])
    schedule = [('current-1', args.exe), ('current-2', args.exe)]
    if args.baseline_exe: schedule.append(('baseline', args.baseline_exe))
    for label, exe in schedule:
        print('START', label, flush=True)
        digest = hashlib.sha256(exe.read_bytes()).hexdigest()
        started = time.monotonic()
        entry = dict(label=label, executable=str(exe.resolve()), executableSha256=digest, passed=False)
        report['runs'].append(entry)
        partial = args.report.with_name(args.report.stem + '-' + label + '-pairs.json')
        try:
            entry['result'] = realtime(exe, destination=partial)
            entry['passed'] = True
        except Exception as error:
            entry.update(error=traceback.format_exc(), diagnostics=failure_diagnostics(error))
            if partial.exists(): entry['partialPairs'] = json.loads(partial.read_text(encoding='utf8'))
        entry['seconds'] = time.monotonic() - started
        assert hashlib.sha256(exe.read_bytes()).hexdigest() == digest, 'Executable changed during measurement'
        report['passed'] = len(report['runs']) >= 2 and all(r['passed'] for r in report['runs'][:2])
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE', label, entry['passed'], entry.get('result', {}).get('internalComparison', {}), flush=True)
        if not entry['passed'] and label.startswith('current'):
            return 1
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
