"""Focused coverage, scheduling, recovery and decision-rule regression tests."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

from realtime_lock import RealtimeLock, default_lock_path
from regression_flakiness import investigate
from regression_suites import SUITES, EXTRA_SUITES, CASE_NAMES, MATRIX_CASES, QUICK, case_rows
import run_regressions as runner

ROOT = Path(__file__).resolve().parents[1]


class InfrastructureTests(unittest.TestCase):
    def setUp(self):
        (ROOT / '.runtime').mkdir(exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(dir=ROOT / '.runtime', prefix='infra-test-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)

    def test_full_commands_match_frozen_head(self):
        frozen = json.loads((ROOT / 'tests/fixtures/regressions-full.json').read_text(encoding='utf8'))
        actual = []
        for name, command, artifact in SUITES:
            normalized = [value.replace(str(ROOT), '{root}').replace('\\', '/') for value in command]
            if normalized[0] == sys.executable.replace('\\', '/'):
                normalized[0] = '{python}'
            actual.append(dict(name=name, command=normalized, artifact=artifact,
                               cases=list(CASE_NAMES.get(name, MATRIX_CASES.get(name, ())))))
        self.assertEqual(actual, frozen['suites'])
        self.assertEqual(len(actual), frozen['suiteCount'])
        for name, command, _ in SUITES:
            groups = runner.suite_groups(name, command, 'full')
            cases = [case for _, values, _ in groups for case in values]
            self.assertCountEqual(cases, CASE_NAMES.get(name, MATRIX_CASES.get(name, ())))
            self.assertEqual(len(cases), len(set(cases)))

    def test_quick_covers_all_areas_and_stems(self):
        full = {suite[0] for suite in SUITES}
        extra = {suite[0] for suite in EXTRA_SUITES}
        quick = {suite[0] for suite in runner.select_suites('quick', None, None)}
        self.assertIn('stems', extra)
        self.assertEqual(quick, full | extra)
        for name, values in QUICK.items():
            full_cases = CASE_NAMES.get(name, MATRIX_CASES.get(name))
            if full_cases is not None:
                self.assertTrue(set(values) <= set(full_cases), name)

    def test_filters_are_exact_and_reject_typos(self):
        self.assertEqual([s[0] for s in runner.select_suites('full', ['ara,fader'], None)], ['ara', 'fader'])
        self.assertNotIn('ara', {s[0] for s in runner.select_suites('full', None, ['ara'])})
        for only, skip in [(['unknown'], None), (['ara'], ['ara'])]:
            with self.assertRaises(ValueError):
                runner.select_suites('full', only, skip)

    def test_pending_remains_pending(self):
        from acceptance_results import summarize_results
        value = summarize_results({'ara': dict(passed=None, status='pending', reason='真实 ARA2 待验证')}, 1)
        self.assertIsNone(value['passed'])
        self.assertTrue(value['accepted'])
        self.assertEqual(value['summary']['pending'], 1)

    def test_merges_disjoint_case_reports_and_rejects_duplicates(self):
        merged = runner.merge_reports('fader', [dict(cases={'undo': dict(passed=True)}),
                                                dict(cases={'realtime': dict(passed=False)})])
        self.assertEqual(set(merged['cases']), {'undo', 'realtime'})
        self.assertFalse(merged['passed'])
        with self.assertRaises(ValueError):
            runner.merge_reports('fader', [merged, merged])

    def test_ten_plus_twenty_real_injected_runs(self):
        fixture = ROOT / 'tests/fixtures/realtime_failure.py'
        for mode, expected in [('transient', '环境偶发'), ('regression', '回归')]:
            calls = []

            def run(build, phase, index):
                path = self.root / f'{mode}-{phase}-{index}-{build}.json'
                command = [sys.executable, str(fixture), '--mode', mode, '--build', build,
                           '--attempt', str(index), '--report', str(path)]
                completed = subprocess.run(command, capture_output=True)
                row = json.loads(path.read_text(encoding='utf8'))
                self.assertEqual(completed.returncode, 0 if row['passed'] else 1)
                calls.append((build, phase, index))
                return row

            # The first injected current run fails under both scenarios.
            self.assertFalse(run('current', 'initial', 0)['passed'])
            result = investigate(run, True)
            self.assertEqual(result['classification'], expected)
            self.assertEqual(len(result['sameBuild']), 10)
            self.assertEqual(len(result['alternating']), 10)
            self.assertEqual([build for build, phase, _ in calls if phase == 'alternating'],
                             ['current', 'baseline'] * 10)
            (self.root / f'{mode}-decision.json').write_text(json.dumps(result, ensure_ascii=False), encoding='utf8')
            evidence = ROOT / '.runtime/test-infra-evidence/injected'
            evidence.mkdir(parents=True, exist_ok=True)
            (evidence / f'{mode}-decision.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf8')

    def test_missing_baseline_is_explicit_and_never_accepted_as_flaky(self):
        result = investigate(lambda *_: dict(passed=True, latencySeriesMs=[1, 2]), False)
        self.assertEqual(result['classification'], '需基线')
        self.assertEqual(result['sameBuildPasses'], 10)
        self.assertFalse(result['alternating'])

    def test_exact_original_distribution_boundaries(self):
        for offset, expected in [(1, '环境偶发'), (1.0001, '回归')]:
            result = investigate(lambda build, *_: dict(passed=True, latencySeriesMs=[1 + (offset if build == 'current' else 0)]), True)
            self.assertEqual(result['classification'], expected)
        # A faster current median by more than 1 ms cannot be called comparable.
        result = investigate(lambda build, *_: dict(passed=True, latencySeriesMs=[1 if build == 'current' else 4]), True)
        self.assertEqual(result['classification'], '需基线')

    def start_lock_owner(self, marker, path):
        code = ('import sys,time; from pathlib import Path; from realtime_lock import RealtimeLock; '
                f'lease=RealtimeLock(Path({str(path)!r}),timeout=5,poll=.02); lease.__enter__(); '
                f'Path({str(marker)!r}).write_text("ready"); time.sleep(30)')
        child = subprocess.Popen([sys.executable, '-c', code], cwd=ROOT / 'tests',
                                 stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        self.addCleanup(lambda: child.kill() if child.poll() is None else None)
        deadline = time.monotonic() + 10
        while not marker.exists() and child.poll() is None and time.monotonic() < deadline:
            time.sleep(.02)
        self.assertTrue(marker.exists(), child.communicate()[1].decode() if child.poll() is not None else 'No owner')
        return child

    def test_lock_timeout_and_recovery_after_owner_is_killed(self):
        path, marker = self.root / 'realtime.lock', self.root / 'ready'
        child = self.start_lock_owner(marker, path)
        with self.assertRaises(TimeoutError):
            with RealtimeLock(path, timeout=.15, poll=.02):
                self.fail('Concurrent lock entered')
        child.kill()
        child.communicate(timeout=5)
        with RealtimeLock(path, timeout=1, poll=.02) as lease:
            self.assertEqual(lease.owner['pid'], os.getpid())
        self.assertFalse(path.exists())

    def test_concurrent_owners_never_overlap_and_children_inherit(self):
        path = self.root / 'realtime.lock'
        intervals = []

        def own():
            with RealtimeLock(path, timeout=5, poll=.01) as lease:
                before = time.monotonic()
                with patch.dict(os.environ, lease.environment()):
                    with RealtimeLock(path, timeout=.1, poll=.01) as nested:
                        self.assertTrue(nested.inherited)
                time.sleep(.05)
                intervals.append((before, time.monotonic()))

        # Environment is process-wide, so thread owners must not inherit its token.
        def plain_owner():
            with RealtimeLock(path, timeout=5, poll=.01):
                before = time.monotonic()
                time.sleep(.05)
                intervals.append((before, time.monotonic()))

        own()
        intervals.clear()
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(lambda _: plain_owner(), range(2)))
        intervals.sort()
        self.assertLessEqual(intervals[0][1], intervals[1][0])

    def test_scheduler_drains_parallel_work_before_realtime(self):
        events = []
        mutex = threading.Lock()
        args = argparse.Namespace(exe=self.root / 'chosen.exe', baseline_exe=None, tier='full', stage=None,
                                  jobs=2, timeout=1, lock_timeout=3, fail_fast=False, resume_from=None, prior_report=None)
        args.exe.write_bytes(b'chosen executable')
        suites = [('a', [], None), ('b', [], None), ('webhost', [], None)]

        class ObservedRun(runner.RegressionRun):
            def execute(self, suite, group, cases, command, lease=None, **_):
                directory = self.directory / suite[0]
                directory.mkdir(exist_ok=True)
                log = directory / (group + '.log')
                log.write_text('test', encoding='utf8')
                with mutex:
                    events.append((suite[0], 'start', time.monotonic()))
                    if group == 'realtime':
                        self_test.assertIsNotNone(lease)
                time.sleep(.08)
                with mutex:
                    events.append((suite[0], 'end', time.monotonic()))
                return dict(passed=True, status='passed', exitCode=0, log=str(log), seconds=.08), None

        self_test = self
        with patch.object(runner, 'ROOT', self.root), patch.object(runner, 'RealtimeLock',
                lambda **kwargs: RealtimeLock(self.root / 'runner.lock', poll=.01, **kwargs)):
            run = ObservedRun(args, suites)
            self.assertEqual(run.run(), 0)
        times = {(suite, action): value for suite, action, value in events}
        self.assertLess(times['a', 'start'], times['b', 'end'])
        self.assertGreaterEqual(times['webhost', 'start'], max(times['a', 'end'], times['b', 'end']))

    def test_two_runner_processes_serialize_and_recover_from_kill(self):
        fixture = ROOT / 'tests/fixtures/regression_lock_runner.py'
        lock, events = self.root / 'runner.lock', self.root / 'events.jsonl'

        def start(label, hold):
            ready = self.root / (label + '.ready')
            child = subprocess.Popen([sys.executable, str(fixture), '--root', str(self.root / label),
                                      '--lock', str(lock), '--events', str(events), '--ready', str(ready),
                                      '--hold', str(hold)], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            self.addCleanup(lambda: child.kill() if child.poll() is None else None)
            return child, ready

        def wait_ready(child, ready):
            deadline = time.monotonic() + 10
            while not ready.exists() and child.poll() is None and time.monotonic() < deadline:
                time.sleep(.02)
            self.assertTrue(ready.exists(), child.communicate()[1].decode() if child.poll() is not None else 'Runner did not enter')

        first, ready = start('first', .8)
        wait_ready(first, ready)
        second, _ = start('second', .05)
        for child in (first, second):
            _, error = child.communicate(timeout=10)
            self.assertEqual(child.returncode, 0, error.decode())
        rows = [json.loads(line) for line in events.read_text(encoding='utf8').splitlines()]
        self.assertEqual([row['event'] for row in rows], ['start', 'end', 'start', 'end'])
        self.assertLessEqual(rows[1]['at'], rows[2]['at'])
        owner, ready = start('killed', 30)
        wait_ready(owner, ready)
        owner.kill()
        owner.communicate(timeout=5)
        recovered, _ = start('recovered', .05)
        _, error = recovered.communicate(timeout=10)
        self.assertEqual(recovered.returncode, 0, error.decode())
        self.assertFalse(lock.exists())
        evidence = ROOT / '.runtime/test-infra-evidence'
        evidence.mkdir(parents=True, exist_ok=True)
        (evidence / 'runner-lock-events.jsonl').write_text(events.read_text(encoding='utf8'), encoding='utf8')

    def test_owned_subprocess_tree_closes_descendants(self):
        from regression_worker import ProcessTree
        from realtime_lock import process_identity
        marker = self.root / 'grandchild.pid'
        grandchild = 'import time; time.sleep(30)'
        code = ('import subprocess,sys,time; from pathlib import Path; '
                f'child=subprocess.Popen([sys.executable,"-c",{grandchild!r}]); '
                f'Path({str(marker)!r}).write_text(str(child.pid)); time.sleep(30)')
        child = subprocess.Popen([sys.executable, '-c', code], start_new_session=os.name != 'nt')
        tree = ProcessTree(child)
        self.addCleanup(tree.close)
        deadline = time.monotonic() + 10
        while not marker.exists() and time.monotonic() < deadline:
            time.sleep(.02)
        self.assertTrue(marker.exists())
        pid = int(marker.read_text())
        tree.close()
        child.wait(timeout=5)
        deadline = time.monotonic() + 5
        while process_identity(pid) is not None and time.monotonic() < deadline:
            time.sleep(.02)
        self.assertIsNone(process_identity(pid))

    @unittest.skipUnless(os.name == 'nt', 'PowerShell build cache is Windows-specific')
    def test_ui_cache_uses_content_and_checks_deployed_outputs(self):
        script = self.root / 'cache-test.ps1'
        helper = str(ROOT / 'scripts/ui-build-cache.ps1').replace("'", "''")
        script.write_text("""$ErrorActionPreference = 'Stop'
. '%s'
$uiRoot = Join-Path $PSScriptRoot 'ui'
$dist = Join-Path $uiRoot 'dist'
$deployed = Join-Path $PSScriptRoot 'app-ui'
$cache = Join-Path $PSScriptRoot 'cache.json'
New-Item -ItemType Directory -Force -Path $uiRoot, $dist, $deployed, (Join-Path $uiRoot 'node_modules') | Out-Null
[IO.File]::WriteAllText((Join-Path $uiRoot 'source.ts'), 'initial')
[IO.File]::WriteAllText((Join-Path $dist 'index.html'), 'built')
[IO.File]::WriteAllText((Join-Path $deployed 'index.html'), 'built')
$original = Get-UiInputHash $uiRoot
Write-UiBuildCache $cache $original $dist
$hit = Test-UiBuildCache $cache $original $dist $deployed
(Get-Item -LiteralPath (Join-Path $uiRoot 'source.ts')).LastWriteTime = Get-Date
[IO.File]::WriteAllText((Join-Path $uiRoot 'node_modules/ignored.js'), 'ignored')
$sameHash = (Get-UiInputHash $uiRoot) -eq $original
[IO.File]::WriteAllText((Join-Path $uiRoot 'source.ts'), 'changed')
$sourceMiss = -not (Test-UiBuildCache $cache (Get-UiInputHash $uiRoot) $dist $deployed)
[IO.File]::WriteAllText((Join-Path $deployed 'index.html'), 'tampered')
$outputMiss = -not (Test-UiBuildCache $cache $original $dist $deployed)
[IO.File]::WriteAllText($cache, 'invalid json')
$corruptMiss = -not (Test-UiBuildCache $cache $original $dist $deployed)
@{ hit = $hit; sameHash = $sameHash; sourceMiss = $sourceMiss; outputMiss = $outputMiss; corruptMiss = $corruptMiss } | ConvertTo-Json
""" % helper, encoding='utf-8-sig')
        result = subprocess.run(['powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', str(script)],
                                capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout), dict(hit=True, sameHash=True, sourceMiss=True, outputMiss=True, corruptMiss=True))

    def test_cross_lane_lock_without_identity_waits_and_reaps(self):
        for payload_fn in [lambda pid: json.dumps({'lane': 'smart-tempo', 'pid': pid}),
                           lambda pid: f'smart-tempo {pid}']:
            path = self.root / f'cross-lane-{uuid.uuid4().hex[:6]}.lock' if 'uuid' in globals() else self.root / f'cross-lane-{time.monotonic_ns()}.lock'
            child = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(30)'])
            self.addCleanup(lambda c=child: c.kill() if c.poll() is None else None)
            path.write_text(payload_fn(child.pid), encoding='utf8')
            old = time.time() - 120
            os.utime(path, (old, old))
            with self.assertRaises(TimeoutError):
                with RealtimeLock(path, timeout=.12, poll=.02):
                    self.fail('Clobbered live cross-lane lock')
            self.assertTrue(path.exists())
            child.kill()
            child.communicate(timeout=5)
            with RealtimeLock(path, timeout=1, poll=.02) as lease:
                self.assertEqual(lease.owner['pid'], os.getpid())
            self.assertFalse(path.exists())

    def test_custom_exe_is_staged_into_private_workspace(self):
        source = self.root / 'source'
        (source / 'tests').mkdir(parents=True)
        probe = source / 'tests/probe_exe.py'
        probe.write_text(
            'from pathlib import Path; import hashlib, json\n'
            'root = Path(__file__).resolve().parents[1]\n'
            'exe = root / "app/AIForMusic.exe"\n'
            '(root / ".runtime/probe.json").write_text(json.dumps({"sha": hashlib.sha256(exe.read_bytes()).hexdigest(), "cases": {"ok": {"passed": True}}}))\n',
            encoding='utf8')
        chosen = self.root / 'portable/AIForMusic.exe'
        chosen.parent.mkdir(parents=True)
        chosen.write_bytes(b'portable-custom-executable-payload')
        expected = runner.sha256(chosen)
        args = argparse.Namespace(exe=chosen, baseline_exe=None, tier='full', stage=None,
                                  jobs=1, timeout=10, lock_timeout=3, fail_fast=False, resume_from=None, prior_report=None)
        suites = [('probe', [sys.executable, 'tests/probe_exe.py'], 'probe.json')]
        with patch.object(runner, 'ROOT', source), patch.object(subprocess, 'check_output', return_value=b'tests/probe_exe.py\0'):
            run = runner.RegressionRun(args, suites)
            self.assertEqual(run.run(), 0)
            self.assertEqual(run.report['executableSha256'], expected)
            artifact = json.loads(Path(run.report['cases']['probe']['runArtifact']).read_text(encoding='utf8'))
            self.assertEqual(artifact['sha'], expected)


if __name__ == '__main__':
    unittest.main()
