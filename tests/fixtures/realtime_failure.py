"""Test-only deterministic failure injection for the regression infrastructure."""
import argparse
import json
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument('--mode', choices=('transient', 'regression'), required=True)
parser.add_argument('--build', choices=('current', 'baseline'), required=True)
parser.add_argument('--attempt', type=int, required=True)
parser.add_argument('--report', type=Path, required=True)
args = parser.parse_args()
bad = args.build == 'current' and (args.attempt == 0 or args.mode == 'regression')
row = dict(passed=not bad, latencySeriesMs=[8.0, 9.0, 10.0] if bad else [1.0, 2.0, 3.0],
           maximumMs=10.0 if bad else 3.0, update=dict(sequence=1, measuredMs=10.0 if bad else 3.0))
args.report.write_text(json.dumps(row), encoding='utf8')
raise SystemExit(1 if bad else 0)
