"""The unchanged builtin-continue ten-run and alternating-baseline decision rule."""
from __future__ import annotations

import math
import statistics


def latency_series(row):
    """Keep each internal source separate and never substitute output-follow timing."""
    result = {}

    def visit(value, path):
        if isinstance(value, dict):
            for key, item in value.items():
                if key in ('internalLatencyMs', 'latencySeriesMs') and isinstance(item, list):
                    series = [float(v) for v in item if isinstance(v, (int, float)) and math.isfinite(v) and v >= 0]
                    if len(series) == len(item) and series:
                        sources = [part for part in path if part in ('midi', 'fader', 'vca')]
                        result.setdefault('.'.join(sources[-1:] + [key]), []).extend(series)
                elif key not in ('slowestMidiRound', 'initialFailure') and not (
                        'internalLatencyMs' in value and key in ('internalTiming', 'internalCase')):
                    visit(item, path + [key])
        elif isinstance(value, list):
            for item in value:
                visit(item, path)

    visit(row, [])
    return result


def distribution(values):
    ordered = sorted(values)
    return dict(count=len(ordered), median=statistics.median(ordered),
                p95=ordered[math.ceil(.95 * len(ordered)) - 1], maximum=ordered[-1])


def investigate(run, baseline_available, save=lambda report: None):
    """run(build, phase, round) returns passed and the actual case measurements."""
    report = dict(classification='需基线', thresholds=dict(medianDifferenceMs=1, p95ExtraMs=2),
                  sameBuild=[], alternating=[], comparisons={})
    for index in range(10):
        report['sameBuild'].append(run('current', 'same-build', index + 1))
        save(report)
    report['sameBuildPasses'] = sum(row['passed'] is True for row in report['sameBuild'])
    if not baseline_available:
        report['reason'] = '未提供 --baseline-exe，已完成同构建 10 次重跑'
        save(report)
        return report
    for index in range(10):
        pair = dict(round=index + 1, order=['current', 'baseline'])
        report['alternating'].append(pair)
        for build in pair['order']:
            pair[build] = run(build, 'alternating', index + 1)
            save(report)
    report['passCounts'] = {build: sum(pair[build]['passed'] is True for pair in report['alternating'])
                            for build in ('current', 'baseline')}
    series = {build: [latency_series(pair[build]) for pair in report['alternating']]
              for build in ('current', 'baseline')}
    keys = set(series['current'][0])
    comparable = bool(keys) and all(set(row) == keys for rows in series.values() for row in rows)
    for key in sorted(keys):
        if not comparable:
            break
        current, baseline = [distribution([v for row in series[build] for v in row[key]])
                             for build in ('current', 'baseline')]
        median_delta = current['median'] - baseline['median']
        p95_delta = current['p95'] - baseline['p95']
        report['comparisons'][key] = dict(current=current, baseline=baseline,
                                          medianDifferenceMs=median_delta, p95DifferenceMs=p95_delta,
                                          withinThresholds=abs(median_delta) <= 1 and p95_delta <= 2)
    within = comparable and all(row['withinThresholds'] for row in report['comparisons'].values())
    current_passes = report['passCounts']['current'] == 10
    if report['sameBuildPasses'] == 10 and current_passes and within:
        report.update(classification='环境偶发', reason='同构建及交替当前构建均 10/10 通过，毫秒分布满足原有 1/2 ms 门槛')
    elif (comparable and any(row['medianDifferenceMs'] > 1 or row['p95DifferenceMs'] > 2
                            for row in report['comparisons'].values())) or (
            report['passCounts']['baseline'] == 10 and not current_passes):
        report.update(classification='回归', reason='当前构建的失败或延迟分布明显差于基线')
    else:
        report['reason'] = '证据不足以判定环境偶发或回归，需要可比基线测量'
    save(report)
    return report
