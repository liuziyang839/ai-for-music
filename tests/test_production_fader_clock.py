"""Clock-bias controls for fine production-output comparisons; no native devices."""
import ast
import copy
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import test_builtin_production_ui as production
from test_v3 import ROOT

LEGACY = False


def observation(workspace, extra=0):
    return dict(workspace=workspace,
        updates=[dict(frameBefore=i*800, frameAfter=i*800+48) for i in range(120)],
        perUpdateFollowMs=[12.+extra]*120, followDelayMs=10.)


def pairs(extra=0):
    return [dict(passed=True, workspace=str(index), closedClockAnchor=[123., 48000],
                 openedClockAnchor=[123., 48000], closed=observation(str(index)),
                 opened=observation(str(index), extra)) for index in range(10)]


class ProductionClockTests(unittest.TestCase):
    def test_independent_clock_bias_does_not_fail_identical_common_clock_audio(self):
        # Raw follow times include an external anchor offset. Request duration
        # cancels it, and the same-host, same-anchor observation has no change.
        shared = pairs()
        precise = production.paired_output_comparisons(shared)
        shared_result = dict(passed=all(row['passed'] for row in precise.values()),
                             pairs=10, comparisons=precise)
        assets = {'test-entry.js': 'controlled-asset'}
        with tempfile.TemporaryDirectory(prefix='production-clock-', dir=ROOT/'.runtime') as directory:
            directory = Path(directory)
            assert directory.resolve().is_relative_to((ROOT/'.runtime').resolve())
            exe = directory/'controlled.exe'
            exe.write_bytes(b'No executable is launched by this unit test')
            report = dict(executableSha256=hashlib.sha256(exe.read_bytes()).hexdigest(),
                          deployedAssetSha256=assets, rounds=10, runs=[])
            for index in range(10):
                for opened in (False, True):
                    report['runs'].append(dict(passed=True, opened=opened,
                        realtime=observation('independent-'+str(index)+'-'+str(opened), 2 if opened else 0)))
            if LEGACY:
                source = subprocess.check_output(['git', 'show', 'c7075df:tests/test_builtin_production_ui.py'],
                                                 cwd=ROOT, text=True, encoding='utf8')
                node = next(n for n in ast.parse(source).body if isinstance(n, ast.FunctionDef)
                            and n.name == 'finish_fader_report')
                namespace = dict(production.__dict__, deployed_assets=lambda: assets,
                                 paired_follow_delay=lambda *_: shared_result)
                exec(compile(ast.Module(body=[node], type_ignores=[]), 'legacy_production_clock', 'exec'), namespace)
                result = namespace['finish_fader_report'](exe, report, directory/'report.json')
            else:
                with patch.object(production, 'deployed_assets', return_value=assets), \
                     patch.object(production, 'paired_follow_delay', return_value=shared_result):
                    result = production.finish_fader_report(exe, report, directory/'report.json')
            self.assertTrue(result['allRealtimeCasesPassed'])
            self.assertEqual(result['comparisons']['perUpdateFollowMs']['medianDifferenceMs'], 2)
            self.assertEqual(result['pairedFollowDelay']['comparisons']['perUpdateFollowMs']['medianDifferenceMs'], 0)

    def test_real_shared_clock_median_increase_still_fails_one_ms_budget(self):
        result = production.paired_output_comparisons(pairs(1.1))
        self.assertFalse(result['perUpdateFollowMs']['passed'])
        self.assertAlmostEqual(result['perUpdateFollowMs']['medianDifferenceMs'], 1.1)

    def test_real_shared_clock_p95_increase_still_fails_two_ms_budget(self):
        rows = pairs()
        for row in rows:
            row['opened']['perUpdateFollowMs'][-20:] = [15.]*20
        result = production.paired_output_comparisons(rows)['perUpdateFollowMs']
        self.assertEqual(result['medianDifferenceMs'], 0)
        self.assertEqual(result['p95DifferenceMs'], 3)
        self.assertFalse(result['passed'])

    def test_rejects_different_hosts_or_anchors(self):
        for field in ('workspace', 'anchor'):
            rows = pairs()
            if field == 'workspace':
                rows[0]['opened']['workspace'] = 'different-host'
            else:
                rows[0]['openedClockAnchor'][0] += .002
            with self.assertRaises(AssertionError):
                production.paired_output_comparisons(rows)

    def test_requires_all_pairs_and_all_observations(self):
        rows = pairs()
        with self.assertRaises(AssertionError):
            production.paired_output_comparisons(rows[:-1])
        incomplete = copy.deepcopy(rows)
        incomplete[0]['opened']['perUpdateFollowMs'].pop()
        with self.assertRaises(AssertionError):
            production.paired_output_comparisons(incomplete)


if __name__ == '__main__':
    if '--legacy' in sys.argv:
        LEGACY = True
        sys.argv.remove('--legacy')
    unittest.main()
