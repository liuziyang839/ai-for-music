"""Tiered, isolated regression runner. See docs/regressions.md."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
from pathlib import Path
import shutil
import site
import subprocess
import threading
import time
import traceback
import uuid
import zipfile

from acceptance_results import summarize_results
from realtime_lock import RealtimeLock, default_lock_path
from regression_flakiness import investigate
from regression_suites import (SUITES, EXTRA_SUITES, SPECIALIZED_SUITES, CASE_NAMES, QUICK, REALTIME, REPORTS,
                               CONTAINERS, case_rows, selected_cases, is_realtime)
from regression_worker import SuiteWorkspace

ROOT = Path(__file__).resolve().parents[1]


def sha256(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def physical_jobs():
    if os.name == 'nt':
        result = subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command',
                                 '(Get-CimInstance Win32_Processor | Measure-Object -Property NumberOfCores -Sum).Sum'],
                                capture_output=True, text=True)
        try:
            return max(1, int(result.stdout.strip()) // 2)
        except ValueError:
            pass
    try:
        entries = Path('/proc/cpuinfo').read_text().split('\n\n')
        cores = set()
        for entry in entries:
            values = dict(line.split(':', 1) for line in entry.splitlines() if ':' in line)
            values = {key.strip(): value.strip() for key, value in values.items()}
            if 'core id' in values:
                cores.add((values.get('physical id', '0'), values['core id']))
        if cores:
            return max(1, len(cores) // 2)
    except OSError:
        pass
    return max(1, (os.cpu_count() or 2) // 2)


def resume_prefix(prior_path, start_name, executable_sha256, suites=None, *, tier='full'):
    names = [name for name, _, _ in (SUITES if suites is None else suites)]
    if start_name not in names:
        raise ValueError(f'Unknown suite: {start_name}')
    prior = json.loads(prior_path.read_text(encoding='utf8'))
    if prior.get('executableSha256') != executable_sha256:
        raise ValueError('Prior report belongs to a different executable')
    if prior.get('tier', 'full') != tier:
        raise ValueError('Prior report belongs to a different tier')
    prefix = {}
    for name in names[:names.index(start_name)]:
        case = dict(prior.get('cases', {}).get(name, {}))
        if case.get('exitCode') != 0 or case.get('status') not in ('passed', 'pending'):
            raise ValueError(f'Prior suite {name} was not accepted')
        if not summarize_results({name: case})['accepted']:
            raise ValueError(f'Prior suite {name} was not accepted')
        case['carriedFrom'] = str(prior_path.resolve())
        prefix[name] = case
    return prefix


def replace_only(command, cases):
    result = list(command)
    if '--only' in result:
        index = result.index('--only')
        del result[index:index + 2]
    return result + ['--only', ','.join(cases)]


def suite_groups(name, command, tier):
    selected = selected_cases(name, tier)
    sensitive = REALTIME.get(name, ())
    if name in CASE_NAMES and sensitive and '*' not in sensitive:
        parallel = tuple(case for case in selected if case not in sensitive)
        realtime = tuple(case for case in selected if case in sensitive)
        return [(label, cases, replace_only(command, cases)) for label, cases in
                [('parallel', parallel), ('realtime', realtime)] if cases]
    if tier == 'quick' and name in QUICK:
        command = replace_only(command, selected)
    return [('realtime' if is_realtime(name, selected) else 'parallel', selected, command)]


def select_suites(tier, only, skip):
    catalog = SUITES + EXTRA_SUITES + SPECIALIZED_SUITES
    known = {name for name, _, _ in catalog}
    only_names = {value for item in (only or []) for value in item.split(',') if value}
    skip_names = {value for item in (skip or []) for value in item.split(',') if value}
    unknown = (only_names | skip_names) - known
    if unknown:
        raise ValueError('Unknown suites: ' + ', '.join(sorted(unknown)))
    if only_names & skip_names:
        raise ValueError('Suites occur in both --only and --skip')
    defaults = SUITES if tier == 'full' else SUITES + EXTRA_SUITES
    selected = [suite for suite in (catalog if only_names else defaults)
                if (not only_names or suite[0] in only_names) and suite[0] not in skip_names]
    if not selected:
        raise ValueError('No suites selected')
    return selected


def merge_reports(name, documents):
    if len(documents) == 1:
        return documents[0]
    result = dict(documents[-1])
    rows = {}
    for document in documents:
        for key, value in case_rows(name, document).items():
            if key in rows:
                raise ValueError(f'Duplicate case in full coverage: {name}/{key}')
            rows[key] = value
    container = result
    path = CONTAINERS.get(name, ('cases',))
    for part in path[:-1]:
        container = container.setdefault(part, {})
    container[path[-1]] = rows
    all_passed = bool(rows) and all(row.get('passed') is True for row in rows.values())
    if path[-1] == 'acceptance':
        container['acceptancePassed'] = set(rows) == set(CASE_NAMES[name]) and all_passed
        container['passed'] = container['acceptancePassed'] and container.get('regressionsPassed', False)
    else:
        container['passed'] = all_passed
    if name == 'pitch_edit':
        result['cleanup'] = dict(failures=[failure for doc in documents for failure in doc.get('cleanup', {}).get('failures', [])],
                                 ownedDirectories=sum(doc.get('cleanup', {}).get('ownedDirectories', 0) for doc in documents))
        result['passed'] = all_passed and not result['cleanup']['failures']
    return result


class RegressionRun:
    def __init__(self, args, suites):
        self.args, self.suites = args, suites
        self.started = time.monotonic()
        self.directory = ROOT / '.runtime/regression-runs' / (time.strftime('%Y%m%d-%H%M%S-') + uuid.uuid4().hex[:6])
        self.directory.mkdir(parents=True)
        self.cancelled = threading.Event()
        self.parts = {name: {} for name, _, _ in suites}
        self.shared_reports = {}
        tracked = subprocess.check_output(['git', 'ls-files', '-z'], cwd=ROOT)
        # The UI suites bundle source files, including new modules in the worktree.
        untracked_ui = subprocess.check_output(
            ['git', 'ls-files', '--others', '--exclude-standard', '-z', '--', 'ui/src'], cwd=ROOT)
        self.source_files = [value for value in (tracked + untracked_ui).decode('utf8').split('\0') if value]
        self.digest = sha256(args.exe)
        self.baseline_digest = sha256(args.baseline_exe) if args.baseline_exe else None
        self.report = dict(tier=args.tier, stage=args.stage, executable=str(args.exe), executableSha256=self.digest,
                           jobs=args.jobs, cases={}, runDirectory=str(self.directory),
                           baselineExecutable=str(args.baseline_exe) if args.baseline_exe else None,
                           baselineSha256=self.baseline_digest, coverage={}, cleanupFailures=[])
        for name, command, _ in suites:
            self.report['coverage'][name] = [dict(group=label, cases=list(cases), command=cmd)
                                            for label, cases, cmd in suite_groups(name, command, args.tier)]
        self.out = ROOT / '.runtime' / f'regressions-{args.tier}.json'

    def save(self):
        self.report.update(summarize_results(self.report['cases'], len(self.suites)))
        if self.report.get('sourceExecutableChanged') or self.report['cleanupFailures']:
            self.report.update(accepted=False, passed=False, status='failed')
        self.report['wallSeconds'] = round(time.monotonic() - self.started, 3)
        for path in [self.directory / 'summary.json', self.out]:
            temporary = path.with_name(path.name + '.' + self.directory.name + '.tmp')
            temporary.write_text(json.dumps(self.report, ensure_ascii=False, indent=2), encoding='utf8')
            temporary.replace(path)
        if self.args.stage:
            shutil.copy2(self.directory / 'summary.json', ROOT / '.runtime' / f'p1-{self.args.stage}-regressions.json')

    def _allocate_workspace_root(self):
        base = ROOT / '.runtime/w'
        base.mkdir(parents=True, exist_ok=True)
        while True:
            candidate = base / uuid.uuid4().hex[:6]
            if not candidate.exists():
                return candidate

    def execute(self, suite, group, cases, command, lease=None, *, attempt=None, executable=None):
        name, _, artifact = suite
        label = group if attempt is None else attempt
        archive = self.directory / name / label
        root = self._allocate_workspace_root()
        log = self.directory / name / (label + '.log')
        log.parent.mkdir(parents=True, exist_ok=True)
        environment = dict(os.environ, AFM_SOURCE_ROOT=ROOT.as_posix(), AFM_DISABLE_HARDWARE_MIDI='1',
                           AFM_REALTIME_LOCK_PATH=str(default_lock_path()))
        if lease:
            environment.update(lease.environment())
        print('START', name, label, flush=True)
        workspace = None
        try:
            if self.cancelled.is_set():
                return dict(passed=False, status='failed', exitCode=130, command=command, log=str(log),
                            error='Cancelled before suite startup', selectedCases=list(cases), group=group), None
            workspace = SuiteWorkspace(ROOT, root, executable or self.args.exe, self.source_files)
            result = workspace.run(command, log, environment=environment, timeout=self.args.timeout, cancelled=self.cancelled)
            result.update(workspace=str(root), selectedCases=list(cases), group=group)
            report_name = artifact or REPORTS.get(name)
            document = None
            if report_name:
                path = root / '.runtime' / report_name
                if path.is_file():
                    document = json.loads(path.read_text(encoding='utf-8-sig'))
                    archived_runtime = archive / '.runtime'
                    archived_runtime.mkdir(parents=True, exist_ok=True)
                    archived_report = archived_runtime / report_name
                    shutil.copy2(path, archived_report)
                    zipped_report = path.with_suffix('.zip')
                    if zipped_report.is_file():
                        shutil.copy2(zipped_report, archived_report.with_suffix('.zip'))
                    result['artifact'] = str(archived_report)
            result['passed'] = result['exitCode'] == 0
            if report_name and document is None:
                result.update(passed=False, error='Suite did not produce its required report')
            rows = case_rows(name, document or {})
            if name in CASE_NAMES and document is not None and set(rows) != set(cases):
                result.update(passed=False, coverageError=dict(expected=list(cases), actual=list(rows)))
            if name == 'pitch_engines' and document:
                actual = [(row['spec']['name'], row['engine'], row['preserveFormants']) for row in document.get('cases', [])]
                expected = {(case, engine, preserve) for case in cases for engine in ('psola', 'rubberband', 'signalsmith')
                            for preserve in (True, False)}
                if set(actual) != expected or len(actual) != len(expected):
                    result.update(passed=False, coverageError=dict(expectedCount=len(expected), actualCount=len(actual)))
            if name == 'polyphony_short' and document and len(document.get('cases', [])) != len(cases):
                result.update(passed=False, coverageError=dict(expectedCount=len(cases), actualCount=len(document.get('cases', []))))
            result['status'] = 'passed' if result['passed'] else 'failed'
            if name == 'ara' and document:
                real = document.get('cases', {}).get('real_plugins', {})
                result.update(automatedPassed=document.get('automatedPassed', False), realPluginGates=real.get('gates', {}))
                if result['passed'] and document.get('accepted') and real.get('status') == 'pending':
                    result.update(status='pending', passed=None, reason=real['reason'])
                elif result['passed']:
                    result['passed'] = document.get('passed') is True
                    result['status'] = 'passed' if result['passed'] else 'failed'
            if name == 'pdc' and document:
                from run_midi_regressions import validate_pdc
                accepted, failures = validate_pdc(document, self.digest, result['exitCode'],
                                                  expected_cases=cases if self.args.tier == 'quick' else None)
                result.update(failedCases=failures, passed=accepted, completedCases=len(rows))
                result['status'] = 'passed' if accepted else 'failed'
            expected_digest = self.baseline_digest if executable == self.args.baseline_exe and executable else self.digest
            if sha256(root / 'app/AIForMusic.exe') != expected_digest:
                result.update(passed=False, status='failed', error='Private executable changed during regressions')
            return result, document
        except Exception:
            return dict(passed=False, status='failed', exitCode=1, command=command, log=str(log),
                        error=traceback.format_exc(), selectedCases=list(cases), group=group), None
        finally:
            if workspace:
                failures = workspace.cleanup(remove_root=True)
                if failures:
                    self.report['cleanupFailures'].extend(failures)
                try:
                    if (ROOT / '.runtime/w').is_dir() and not any((ROOT / '.runtime/w').iterdir()):
                        (ROOT / '.runtime/w').rmdir()
                except OSError:
                    pass

    def adjudicate(self, suite, result, document, lease):
        name, command, _ = suite
        rows = case_rows(name, document or {})
        failures = [case for case, row in rows.items() if row.get('passed') is False]
        if not failures:
            return result
        result['flakiness'] = {}
        for case in failures:
            path = self.directory / name / f'flakiness-{case}.json'

            def run(build, phase, index):
                attempt = f'{case}-{phase}-{index:02d}-{build}'
                row, data = self.execute(suite, 'realtime', (case,), replace_only(command, (case,)), lease,
                                         attempt=attempt,
                                         executable=self.args.exe if build == 'current' else self.args.baseline_exe)
                row['measurements'] = case_rows(name, data or {}).get(case, {})
                return row

            def save(report):
                path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')

            decision = investigate(run, bool(self.args.baseline_exe), save)
            result['flakiness'][case] = dict(classification=decision['classification'], reason=decision['reason'], report=str(path))
        if result['flakiness'] and all(row['classification'] == '环境偶发' for row in result['flakiness'].values()):
            result['initialExitCode'] = result['exitCode']
            result.update(passed=True, status='passed', exitCode=0, acceptedAfterFlakinessReview=True)
        return result

    def complete_part(self, suite, group, result, document):
        name, command, artifact = suite
        self.parts[name][group] = (result, document)
        groups = suite_groups(name, command, self.args.tier)
        if len(self.parts[name]) != len(groups):
            return
        results = [self.parts[name][label][0] for label, _, _ in groups]
        documents = [self.parts[name][label][1] for label, _, _ in groups if self.parts[name][label][1] is not None]
        accepted = all(row['status'] in ('passed', 'pending') for row in results)
        pending = accepted and any(row['status'] == 'pending' for row in results)
        exit_code = next((row['exitCode'] for row in results if row['exitCode'] != 0), 0)
        case = dict(command=command, exitCode=exit_code,
                    seconds=round(sum(row.get('seconds', 0) for row in results), 3),
                    passed=None if pending else accepted,
                    status='pending' if pending else 'passed' if accepted else 'failed', groups=results)
        decisions = {key: value for row in results for key, value in row.get('flakiness', {}).items()}
        if decisions:
            case['flakiness'] = decisions
        if pending:
            case['reason'] = ' '.join(row['reason'] for row in results if row.get('reason'))
        log = ROOT / '.runtime' / f'p1-{self.args.stage or self.args.tier}-regression-{name}.log'
        with log.open('wb') as stream:
            for row in results:
                path = Path(row['log'])
                if path.is_file():
                    stream.write(path.read_bytes())
        case['log'] = str(log)
        merged_log = self.directory / name / 'suite.log'
        shutil.copy2(log, merged_log)
        case['runLog'] = str(merged_log)
        if documents:
            merged = merge_reports(name, documents)
            report_name = artifact or REPORTS.get(name)
            if name in ('midi_learn', 'mcu'):
                previous = self.shared_reports.get(report_name, {})
                owned = 'stageA' if name == 'midi_learn' else 'stageB'
                combined = dict(merged)
                for stage in ('stageA', 'stageB'):
                    if stage != owned and stage in previous:
                        combined[stage] = previous[stage]
                merged = combined
                self.shared_reports[report_name] = merged
            target = self.directory / name / report_name
            target.write_text(json.dumps(merged, ensure_ascii=False, indent=2), encoding='utf8')
            case['runArtifact'] = str(target)
            shutil.copy2(target, ROOT / '.runtime' / report_name)
            if artifact:
                copy = ROOT / '.runtime' / f'p1-{self.args.stage or self.args.tier}-{artifact}'
                shutil.copy2(target, copy)
                case['artifact'] = str(copy)
            archives = [Path(row['artifact']).with_suffix('.zip') for row in results if 'artifact' in row
                        and Path(row['artifact']).with_suffix('.zip').exists()]
            if archives:
                archive = target.with_suffix('.zip')
                with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as zipped:
                    for index, source in enumerate(archives):
                        with zipfile.ZipFile(source) as original:
                            for entry in original.infolist():
                                zipped.writestr(f'group-{index}/{entry.filename}', original.read(entry))
                evidence = Path(case.get('artifact', str(target))).with_suffix('.zip')
                if evidence != archive:
                    shutil.copy2(archive, evidence)
                case['evidence'] = str(evidence)
            if name == 'ara':
                case.update(automatedPassed=merged.get('automatedPassed', False),
                            realPluginGates=merged.get('cases', {}).get('real_plugins', {}).get('gates', {}))
            if name == 'pdc':
                case.update(failedCases=results[0].get('failedCases', []), completedCases=len(case_rows(name, merged)))
        self.report['cases'][name] = case
        self.save()
        print('DONE', name, case['status'], flush=True)

    def run(self):
        if self.args.resume_from:
            self.report['cases'] = resume_prefix(self.args.prior_report, self.args.resume_from, self.digest,
                                                  self.suites, tier=self.args.tier)
            self.report['resumedFrom'] = self.args.resume_from
            self.report['priorReportSha256'] = sha256(self.args.prior_report)
        self.save()
        work = [(suite, label, cases, command) for suite in self.suites if suite[0] not in self.report['cases']
                for label, cases, command in suite_groups(suite[0], suite[1], self.args.tier)]
        try:
            with ThreadPoolExecutor(max_workers=self.args.jobs) as executor:
                futures = {executor.submit(self.execute, suite, label, cases, command): (suite, label)
                           for suite, label, cases, command in work if label == 'parallel'}
                try:
                    for future in as_completed(futures):
                        suite, label = futures[future]
                        result, document = future.result()
                        self.complete_part(suite, label, result, document)
                        if self.args.fail_fast and result['status'] == 'failed':
                            self.cancelled.set()
                except BaseException:
                    self.cancelled.set()
                    raise
            for suite, label, cases, command in work:
                if label != 'realtime' or self.cancelled.is_set():
                    continue
                with RealtimeLock(timeout=self.args.lock_timeout) as lease:
                    result, document = self.execute(suite, label, cases, command, lease)
                    if result['status'] == 'failed':
                        result = self.adjudicate(suite, result, document, lease)
                    self.complete_part(suite, label, result, document)
                    if self.args.fail_fast and result['status'] == 'failed':
                        break
            if sha256(self.args.exe) != self.digest or (self.args.baseline_exe and sha256(self.args.baseline_exe) != self.baseline_digest):
                self.report['sourceExecutableChanged'] = True
                raise RuntimeError('Source executable changed during regressions')
        finally:
            self.save()
        print('SUMMARY', self.report['summary'], 'wallSeconds', self.report['wallSeconds'], flush=True)
        return 0 if self.report['accepted'] else 1


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tier', choices=('quick', 'full'), default='full')
    parser.add_argument('--only', action='append', help='Comma-separated suite names, repeatable')
    parser.add_argument('--skip', action='append', help='Comma-separated suite names, repeatable')
    parser.add_argument('--exe', type=Path, default=ROOT / 'app/AIForMusic.exe')
    parser.add_argument('--baseline-exe', type=Path)
    parser.add_argument('--jobs', type=int, default=physical_jobs())
    parser.add_argument('--timeout', type=float, default=1800, help='Per suite group timeout in seconds')
    parser.add_argument('--lock-timeout', type=float, default=7200)
    parser.add_argument('--stage', help='Also retain the original p1-<stage> report and log paths')
    parser.add_argument('--fail-fast', action='store_true')
    parser.add_argument('--resume-from')
    parser.add_argument('--prior-report', type=Path)
    parser.add_argument('--list', action='store_true', help='Print commands and case groups without running')
    args = parser.parse_args(argv)
    if args.jobs < 1 or args.timeout <= 0 or args.lock_timeout <= 0:
        parser.error('jobs and timeouts must be positive')
    if bool(args.resume_from) != bool(args.prior_report):
        parser.error('--resume-from and --prior-report must be supplied together')
    if args.stage and (Path(args.stage).name != args.stage or any(c in args.stage for c in '<>:"/\\|?*')):
        parser.error('--stage must be a filename component')
    try:
        suites = select_suites(args.tier, args.only, args.skip)
        if args.resume_from and (args.only or args.skip):
            raise ValueError('Resume requires the complete tier suite list')
        if args.list:
            print(json.dumps([dict(suite=name, artifact=artifact,
                                   groups=[dict(group=label, cases=list(cases), command=cmd)
                                           for label, cases, cmd in suite_groups(name, command, args.tier)])
                              for name, command, artifact in suites], ensure_ascii=False, indent=2))
            return 0
        args.exe = args.exe.resolve(strict=True)
        if args.baseline_exe:
            args.baseline_exe = args.baseline_exe.resolve(strict=True)
        # Worker-level parallelism owns the CPU budget, including the validator's
        # imports in this process. Avoid a second BLAS thread pool per worker.
        os.environ.update(OPENBLAS_NUM_THREADS='1', OMP_NUM_THREADS='1', MKL_NUM_THREADS='1')
        site.addsitedir(str(ROOT / '.tools/python'))
        return RegressionRun(args, suites).run()
    except (ValueError, OSError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    raise SystemExit(main())
