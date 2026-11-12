"""Repeat scheduling-sensitive gates and retain every failure and distribution.

Builds must finish before running this script. Use an independently built HEAD
worktree executable for --baseline-exe. All hosts use private synthetic devices.
"""
from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
from pathlib import Path
import subprocess
import time
import traceback

from test_fader_live import ROOT, failure_diagnostics, realtime_case, summary
from realtime_latency import distribution


def cpu_times():
    idle, kernel, user = wintypes.FILETIME(), wintypes.FILETIME(), wintypes.FILETIME()
    if not ctypes.windll.kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
        raise ctypes.WinError()
    ticks = lambda value: (value.dwHighDateTime << 32) | value.dwLowDateTime
    return ticks(idle), ticks(kernel) + ticks(user)


def distributions(case, results):
    measurements = [row['measurements'] for row in results if row.get('measurements')]
    if case == 'midi':
        return {'internalLatencyMs': distribution([value for result in measurements for pair in result['rounds']
                                             for value in pair['internal']['midi']['internalLatencyMs']])} if measurements else {}
    if not measurements:
        return {}
    series = {
        'requestRoundTripMs': [(update['frameAfter']-update['frameBefore'])/48
                              for result in measurements for update in result['updates']],
        'perUpdateFollowMs': [value for result in measurements for value in result.get('perUpdateFollowMs', [])
                             if value is not None],
        'followDelayMs': [result['followDelayMs'] for result in measurements]}
    if all('internalLatencyMs' in result for result in measurements):
        series['internalLatencyMs'] = [v for result in measurements for v in result['internalLatencyMs']]
    return {name: (distribution(values) if name == 'internalLatencyMs' else summary(values)) if values else None
            for name, values in series.items()}


def paired_fader_case(exe):
    return paired_gain_case(exe, 'fader', realtime_case)


def paired_vca_case(exe):
    from test_vca import realtime_output
    return paired_gain_case(exe, 'vca', realtime_output)


def paired_gain_case(exe, source, output_case):
    from test_fader_internal import collect_case
    failure = None
    try:
        output = output_case(exe)
    except Exception as error:
        # A baseline output failure must not erase its independent internal
        # measurement. Re-raise the gate failure after collecting that too.
        failure = traceback.format_exc()
        details = failure_diagnostics(error)
        output = next((v for v in details if isinstance(v, dict) and 'followDelayMs' in v), {})
        output = {**output, 'outputGateError': failure, 'outputGateDiagnostics': details}
    internal = collect_case(exe, source)
    output['internalCase'] = internal
    output['internalLatencyMs'] = internal['internalLatencyMs']
    if failure:
        raise AssertionError('End-to-end output gate failed', output)
    return output


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', type=Path, default=ROOT/'app/AIForMusic.exe')
    parser.add_argument('--baseline-exe', type=Path)
    parser.add_argument('--case', choices=['fader', 'vca', 'midi'], default='fader')
    parser.add_argument('--metric', action='append', choices=['requestRoundTripMs', 'perUpdateFollowMs', 'followDelayMs', 'internalLatencyMs'],
                        help='Defaults to host internal gain latency; explicit VCA output metrics support archived releases.')
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    if args.case in ('midi', 'fader') and args.metric and args.metric != ['internalLatencyMs']:
        parser.error('The 1/2 ms comparison requires internalLatencyMs; end-to-end data only gates 40 ms following')
    if args.case == 'vca':
        from test_vca import realtime_output
        run = realtime_output if args.metric and args.metric != ['internalLatencyMs'] else paired_vca_case
    elif args.case == 'midi':
        from test_midi_learn import realtime as run
    else:
        run = paired_fader_case
    executables = {'current': args.exe.resolve()}
    if args.baseline_exe:
        executables['baseline'] = args.baseline_exe.resolve()
    report = {'case': args.case, 'revision': subprocess.check_output(
        ['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip(),
        'executables': {name: {'path': str(path), 'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}
                        for name, path in executables.items()},
        'rounds': [], 'thresholds': {'medianDifferenceMs': 1, 'p95ExtraMs': 2}, 'passed': False}
    for index in range(10):
        order = list(executables)
        if index % 2:
            order.reverse()
        pair = {'round': index+1, 'order': order}
        report['rounds'].append(pair)
        for name in order:
            print('START', index+1, name, flush=True)
            started = time.monotonic()
            idle_before, total_before = cpu_times()
            try:
                result = {'passed': True, 'measurements': run(executables[name])}
            except Exception as error:
                result = {'passed': False, 'error': traceback.format_exc(), 'diagnostics': failure_diagnostics(error)}
                measurement_key = 'rounds' if args.case == 'midi' else 'followDelayMs'
                result['measurements'] = next((value for value in result['diagnostics'] if isinstance(value, dict)
                                               and measurement_key in value), None)
            idle_after, total_after = cpu_times()
            result.update(seconds=time.monotonic()-started,
                          systemCpuBusyPercent=100*(1-(idle_after-idle_before)/(total_after-total_before)))
            pair[name] = result
            args.report.parent.mkdir(parents=True, exist_ok=True)
            args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
            print('DONE', index+1, name, result['passed'], flush=True)
    report['distributions'] = {name: distributions(args.case, [pair[name] for pair in report['rounds']])
                               for name in executables}
    report['passCounts'] = {name: sum(pair[name]['passed'] for pair in report['rounds']) for name in executables}
    report['passed'] = report['passCounts']['current'] == 10
    if args.baseline_exe:
        metrics = args.metric or ['internalLatencyMs']
        report['comparisons'] = {}
        for metric in metrics:
            current = report['distributions']['current'].get(metric)
            baseline = report['distributions']['baseline'].get(metric)
            comparable = (all(pair[name].get('measurements') for pair in report['rounds'] for name in executables)
                          and current is not None and baseline is not None
                          and abs(current['median']-baseline['median']) <= 1
                          and current['p95']-baseline['p95'] <= 2)
            if metric == 'perUpdateFollowMs':
                comparable = comparable and all(
                    value is not None for pair in report['rounds'] for name in executables
                    for value in (pair[name].get('measurements') or {}).get('perUpdateFollowMs', [None]))
            report['comparisons'][metric] = {'metric': metric, 'withinThresholds': comparable,
                'medianDifferenceMs': current['median']-baseline['median'] if current and baseline else None,
                'p95DifferenceMs': current['p95']-baseline['p95'] if current and baseline else None}
            report['passed'] = report['passed'] and comparable
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
    print(json.dumps({key: report[key] for key in ['passed', 'passCounts', 'distributions', 'comparisons']
                      if key in report}, ensure_ascii=False), flush=True)
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
