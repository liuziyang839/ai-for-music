"""Run each requested P1 regression against one executable, retaining stage evidence."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
from acceptance_results import summarize_results

ROOT = Path(__file__).resolve().parents[1]
SUITES = [
    ('ara', [sys.executable, 'tests/test_ara.py', '--report',
             '.runtime/p1-ara-acceptance.json'], 'p1-ara-acceptance.json'),
    ('pitch_engines', [sys.executable, 'tests/test_pitch_engines.py', '--report',
                       '.runtime/p1-pitch-engine-acceptance.json'], 'p1-pitch-engine-acceptance.json'),
    ('pitch_edit', [sys.executable, 'tests/test_pitch_edit.py', '--report',
                    '.runtime/p1-pitch-edit-acceptance.json'], 'p1-pitch-edit-acceptance.json'),
    ('analysis', [sys.executable, 'tests/test_analysis.py', '--stage', 'all', '--require-reference',
                  '--report', '.runtime/p1-analysis-acceptance.json'], 'p1-analysis-acceptance.json'),
    ('polyphony_short', [sys.executable, 'tests/test_polyphony_short.py', '--report',
                        '.runtime/p1-polyphony-short-acceptance.json'], 'p1-polyphony-short-acceptance.json'),
    ('polyphony_short_metrics', [sys.executable, '-m', 'unittest', 'discover', '-s', 'tests',
                                '-p', 'test_polyphony_short_metrics.py'], None),
    ('basic_pitch_decoder', [str(ROOT/'build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe')], None),
    ('isolation', [sys.executable, 'tests/run_isolation_regressions.py'], 'isolation-phase1-product-regressions.json'),
    ('sync', [sys.executable, 'tests/test_sync_native.py'], None),
    ('commands', [sys.executable, 'tests/test_commands_v2.py'], 'commands-v2.json'),
    ('webhost', [sys.executable, 'tests/test_webhost.py'], None),
    ('fader', [sys.executable, 'tests/test_fader_live.py'], 'fader-live.json'),
    ('realtime_observation', [sys.executable, 'tests/test_realtime_observation.py'], None),
    ('realtime_latency', [sys.executable, 'tests/test_realtime_latency.py'], None),
    ('fader_ui', ['node', 'ui/tests/fader-live.mjs'], None),
    ('automation', [sys.executable, 'tests/test_automation_modes.py'], 'automation-modes.json'),
    ('write_same_value', [sys.executable, 'tests/test_write_same_value.py'], None),
    ('folders', [sys.executable, 'tests/test_folders.py'], 'folders.json'),
    ('vca', [sys.executable, 'tests/test_vca.py'], 'vca.json'),
    ('midi_learn', [sys.executable, 'tests/test_midi_learn.py'], 'midi-learn.json'),
    ('mcu', [sys.executable, 'tests/test_mcu.py'], None),
    ('midi_tools', [sys.executable, 'tests/test_midi_tools.py'], 'midi-tools.json'),
    ('builtin_dynamics', [sys.executable, 'tests/test_builtin_dynamics.py', '--report', '.runtime/p1-dynamics-acceptance.json'], 'p1-dynamics-acceptance.json'),
    ('builtin_eq_meters', [sys.executable, 'tests/test_builtin_eq_meters.py', '--report', '.runtime/p1-eq-meters-acceptance.json'], 'p1-eq-meters-acceptance.json'),
    ('sampler_drums', [sys.executable, 'tests/test_sampler_drums.py', '--report', '.runtime/p1-sampler-drums-acceptance.json'], 'p1-sampler-drums-acceptance.json'),
    ('presets', [sys.executable, 'tests/test_presets.py'], None),
    ('basic', [sys.executable, 'tests/test_isolation_phase1.py', '--only', 'basic'], 'isolation-phase1-verification.json'),
    ('vst2', [sys.executable, 'tests/test_vst2.py', '--only', 'ott,serum,preference,fixture'], 'vst2-verification.json'),
    ('pdc', [sys.executable, 'tests/test_pdc.py'], 'pdc-verification.json'),
]
SUITES.extend([
    ('sync_store', ['node', 'tests/test_sync_store.mjs'], None),
    ('sync_ui', [sys.executable, 'tests/test_sync_ui.py', '--synthetic'], None),
    ('mcp', [sys.executable, '-m', 'unittest', 'discover', '-s', 'ai', '-p', 'test_*.py'], None),
])
SUITES.extend(('ui_' + p.stem, ['node', str(p.relative_to(ROOT))], None)
              for p in sorted((ROOT/'ui/tests').glob('*.mjs')) if p.stem != 'fader-live')


def resume_prefix(prior_path, start_name, executable_sha256):
    """Reuse only the accepted prefix of the same executable's earlier run."""
    names = [name for name, _, _ in SUITES]
    if start_name not in names:
        raise ValueError(f'Unknown suite: {start_name}')
    prior = json.loads(prior_path.read_text(encoding='utf8'))
    if prior.get('executableSha256') != executable_sha256:
        raise ValueError('Prior report belongs to a different executable')
    prefix = {}
    for name in names[:names.index(start_name)]:
        case = dict(prior.get('cases', {}).get(name, {}))
        status = case.get('status')
        if case.get('exitCode') != 0 or status not in ('passed', 'pending'):
            raise ValueError(f'Prior suite {name} was not accepted')
        # Validates passed=true and pending=null with an explicit reason.
        if not summarize_results({name: case})['accepted']:
            raise ValueError(f'Prior suite {name} was not accepted')
        case['carriedFrom'] = str(prior_path.resolve())
        prefix[name] = case
    return prefix


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--stage', required=True)
    parser.add_argument('--fail-fast', action='store_true')
    parser.add_argument('--resume-from', choices=[name for name, _, _ in SUITES])
    parser.add_argument('--prior-report', type=Path)
    args = parser.parse_args()
    if bool(args.resume_from) != bool(args.prior_report):
        parser.error('--resume-from and --prior-report must be supplied together')
    exe = ROOT/'app/AIForMusic.exe'
    digest = lambda: hashlib.sha256(exe.read_bytes()).hexdigest()
    report = {'stage': args.stage, 'executableSha256': digest(), 'cases': {}}
    if args.resume_from:
        report['cases'] = resume_prefix(args.prior_report, args.resume_from, report['executableSha256'])
        report['resumedFrom'] = args.resume_from
        report['priorReportSha256'] = hashlib.sha256(args.prior_report.read_bytes()).hexdigest()
    report.update(summarize_results(report['cases'], len(SUITES)))
    out = ROOT/'.runtime'/f'p1-{args.stage}-regressions.json'
    for name, command, artifact in SUITES:
        if name in report['cases']:
            continue
        print('START', name, flush=True)
        start = time.monotonic()
        environment = dict(os.environ, AFM_DISABLE_HARDWARE_MIDI='1')
        result = subprocess.run(command, cwd=ROOT, env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        log = ROOT/'.runtime'/f'p1-{args.stage}-regression-{name}.log'
        log.write_bytes(result.stdout)
        case = {'command': command, 'exitCode': result.returncode, 'seconds': round(time.monotonic()-start, 3),
                'log': str(log), 'passed': result.returncode == 0}
        if artifact and (ROOT/'.runtime'/artifact).exists():
            copy = ROOT/'.runtime'/f'p1-{args.stage}-{artifact}'
            shutil.copyfile(ROOT/'.runtime'/artifact, copy)
            case['artifact'] = str(copy)
            archive = (ROOT/'.runtime'/artifact).with_suffix('.zip')
            if archive.exists():
                archived_copy = copy.with_suffix('.zip')
                shutil.copyfile(archive, archived_copy)
                case['evidence'] = str(archived_copy)
            if name == 'ara':
                data = json.loads(copy.read_text(encoding='utf8'))
                real = data.get('cases', {}).get('real_plugins', {})
                case.update(automatedPassed=data.get('automatedPassed', False),
                            realPluginGates=real.get('gates', {}))
                if (result.returncode == 0 and data.get('automatedPassed')
                        and data.get('completeAutomatedCoverage') and data.get('completeAcceptanceCoverage')
                        and data.get('accepted') and real.get('status') == 'pending'):
                    case.update(status='pending', passed=None, reason=real['reason'])
                else:
                    case['passed'] = result.returncode == 0 and data.get('passed') is True
            if name == 'pdc':
                from run_midi_regressions import validate_pdc
                data = json.loads(copy.read_text(encoding='utf8'))
                accepted, failures = validate_pdc(data, report['executableSha256'], result.returncode)
                case.update(failedCases=failures, passed=accepted, completedCases=len(data.get('cases', {})))
        assert digest() == report['executableSha256'], 'Executable changed during regressions'
        case.setdefault('status', 'passed' if case['passed'] is True else 'failed')
        report['cases'][name] = case
        report.update(summarize_results(report['cases'], len(SUITES)))
        out.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf8')
        print('DONE', name, case['status'], flush=True)
        if args.fail_fast and case['status'] == 'failed':
            break
    print('SUMMARY', report['summary'], flush=True)
    return 0 if report['accepted'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
