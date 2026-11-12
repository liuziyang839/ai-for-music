"""Check opt-in tracing against an actual, deliberately stalled private host.

The --test-exe binary must enable the existing guarded MIDI test fixture. The
normal --exe can be a release binary. Neither host opens physical devices.
"""
import argparse
import hashlib
import json
from pathlib import Path
import os
import time
from unittest.mock import patch

from test_v3 import ROOT, native_host, wait_until


def trace_records(path):
    if not path.is_file():
        return []
    lines = path.read_text(encoding='utf-8-sig').splitlines()
    # The last line may still be in the writer's buffer.
    records = []
    for line in lines:
        try:
            records.append(json.loads(line))
        except json.JSONDecodeError:
            continue
    return records


def run(exe, test_exe):
    report = {'releaseSha256': hashlib.sha256(exe.read_bytes()).hexdigest(),
              'testSha256': hashlib.sha256(test_exe.read_bytes()).hexdigest()}
    with patch.dict(os.environ, {'AFM_MESSAGE_THREAD_TRACE': '0'}):
        with native_host(exe, inputs=True, audio_config={}) as host:
            time.sleep(.35)
            host.read()
            assert not (host.workspace/'.runtime/message-thread').exists()
            report['disabledWorkspace'] = str(host.workspace)
    with patch.dict(os.environ, {'AFM_MESSAGE_THREAD_TRACE': '1'}):
        with native_host(test_exe, inputs=True, test_midi=True, audio_config={}) as host:
            trace = host.workspace/'.runtime/message-thread'/f'{host.process.pid}.jsonl'
            summary = trace.with_suffix('.summary.json')
            host.read('test.midi.block_message', {'milliseconds': 25})

            def stalled_request():
                return [r for r in trace_records(trace)
                        if r.get('source') == 'control.request'
                        and r.get('detail') == 'test.midi.block_message']

            rows = wait_until(stalled_request, 'Missing attributed >5 ms native request trace')
            assert len(rows) == 1, rows
            row = rows[0]
            assert row['wallMicros'] >= 25000, row
            assert row['beginTicks'] < row['endTicks'] and row['ticksPerSecond'] > 0, row
            measured = (row['endTicks']-row['beginTicks'])*1e6/row['ticksPerSecond']
            assert abs(measured-row['wallMicros']) < 1e-6, row
            assert all(r['wallMicros'] > 5000 for r in trace_records(trace) if 'source' in r)

            def complete_summary():
                try:
                    result = json.loads(summary.read_text(encoding='utf-8-sig'))
                except (OSError, json.JSONDecodeError):
                    return None
                sources = {r['source'] for r in result['tasks']}
                return result if {'juce.timer', 'juce.dispatch', 'control.dispatch_wait',
                                  'control.request', 'test.metrics_snapshot'} <= sources else None

            totals = wait_until(complete_summary, 'Missing timer/dispatch/publication source totals')
            assert totals['dropped'] == 0 and totals['thresholdMicros'] == 5000, totals
            assert any(r['source'] == 'juce.timer' and 'RecordingTestDevice' in r['detail']
                       for r in totals['tasks']), totals
            assert not any(r['source'] in {'test.metrics_publish', 'test.capture_write', 'test.capture_flush'}
                           for r in totals['tasks']), 'Filesystem work returned to the message thread'
            report.update(workspace=str(host.workspace), trace=str(trace),
                          intentionalStall=row, summary=totals)
    report['passed'] = True
    return report


def production_gate(reports):
    result = {'reports': [], 'passed': False, 'limitMicros': 10000}
    for path in reports:
        data = json.loads(path.read_text(encoding='utf8'))
        assert data['passed'] and len(data['runs']) == 10, (path, 'Incomplete production acceptance')
        rows = []
        for run in data['runs']:
            assert run['passed'], run
            summaries = list((Path(run['workspace'])/'.runtime/message-thread').glob('*.summary.json'))
            assert len(summaries) == 1, (run['workspace'], summaries)
            summary = json.loads(summaries[0].read_text(encoding='utf-8-sig'))
            assert summary['dropped'] == 0, summary
            timers = [task for task in summary['tasks'] if task['source'] == 'juce.timer']
            assert timers, ('No periodic coverage', summary)
            maximum = max(task['maxMicros'] for task in timers)
            rows.append(dict(workspace=run['workspace'], maxTimerMicros=maximum,
                             dropped=summary['dropped'], timers=timers))
            assert maximum <= 10000, ('Periodic message task exceeded 10 ms', rows[-1])
        result['reports'].append(dict(report=str(path), executableSha256=data['executableSha256'], runs=rows))
    result['maxTimerMicros'] = max(row['maxTimerMicros'] for report in result['reports'] for row in report['runs'])
    result['passed'] = True
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--test-exe', type=Path)
    parser.add_argument('--production-report', type=Path, action='append',
                        help='Check ten traced production rounds; may be supplied for open and closed panels')
    parser.add_argument('--report', type=Path, default=ROOT/'.runtime/message-thread-diagnostics.json')
    args = parser.parse_args()
    if args.production_report:
        report = production_gate(args.production_report)
    else:
        if not args.test_exe:
            parser.error('--test-exe is required for the private attribution test')
        report = run(args.exe.resolve(), args.test_exe.resolve())
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    print('Message thread diagnostics:', 'production periodic gate' if args.production_report else
          'disabled by default, attributed stall, complete timer sources, zero overflow', 'passed')


if __name__ == '__main__':
    main()
