"""Test-only scheduler process with a controllable realtime execution interval."""
import argparse
import json
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_regressions as runner
from realtime_lock import RealtimeLock

parser = argparse.ArgumentParser()
parser.add_argument('--root', type=Path, required=True)
parser.add_argument('--lock', type=Path, required=True)
parser.add_argument('--events', type=Path, required=True)
parser.add_argument('--ready', type=Path, required=True)
parser.add_argument('--hold', type=float, required=True)
options = parser.parse_args()
options.root.mkdir(parents=True, exist_ok=True)
exe = options.root / 'fixture.exe'
exe.write_bytes(b'test-only scheduler fixture')
runner.ROOT = options.root
runner.RealtimeLock = lambda **kwargs: RealtimeLock(options.lock, poll=.02, **kwargs)


class LockRun(runner.RegressionRun):
    def execute(self, suite, group, cases, command, lease=None, **_):
        assert lease is not None
        folder = self.directory / suite[0]
        folder.mkdir()
        log = folder / 'fixture.log'
        log.write_text('test-only interval', encoding='utf8')
        with options.events.open('a', encoding='utf8') as stream:
            stream.write(json.dumps(dict(event='start', pid=lease.owner['pid'], at=time.monotonic())) + '\n')
        options.ready.touch()
        time.sleep(options.hold)
        with options.events.open('a', encoding='utf8') as stream:
            stream.write(json.dumps(dict(event='end', pid=lease.owner['pid'], at=time.monotonic())) + '\n')
        return dict(passed=True, status='passed', exitCode=0, seconds=options.hold, log=str(log)), None


args = argparse.Namespace(exe=exe, baseline_exe=None, tier='full', stage=None, jobs=1,
                          timeout=10, lock_timeout=5, fail_fast=False, resume_from=None, prior_report=None)
raise SystemExit(LockRun(args, [('webhost', [], None)]).run())
