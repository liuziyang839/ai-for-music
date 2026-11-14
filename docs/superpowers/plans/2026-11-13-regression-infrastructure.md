# Regression infrastructure implementation plan

The work runs in `.worktrees/test-infra` on `lane/test-infra`, starting at `0cd6852`.

## Outcome and structure

The full-tier P1 commands and default case selections are frozen from the original runner. A shared suite registry supplies full and quick selections and records timing/global-state dependencies. Every suite gets a private source snapshot, executable payload, settings, temporary directory and report directory. The scheduler drains parallel work before taking the repository-wide realtime lease. Existing suite reports are merged after isolated case groups finish, retaining their original acceptance semantics and pending ARA evidence.

## Tasks

- [x] Freeze the old runner commands and enumerate every default case, including nested isolation and built-in stage replays. Add the reviewable coverage inventory to `docs/regressions.md` and a machine-readable fixture.
- [x] Implement `tests/realtime_lock.py` with exclusive creation, channel/PID/process identity, a bounded wait, 30-second retries, stale-owner recovery and inherited ownership for nested tests (plus cross-lane `{lane, pid}` compatibility).
- [x] Implement the suite registry, isolated workers and `tests/run_regressions.py`. Support tier, filtering, explicit executables, jobs, timeout, listing, fail-fast and the old stage/resume interface. Keep `tests/run_p1_regressions.py` as a forwarding compatibility entry.
- [x] Add the missing case selectors required by quick mode and isolated case groups. Preserve full-mode defaults and numerical thresholds. Remove historical-report prerequisites from current acceptance execution while retaining any available historical metadata.
- [x] Implement ten same-build reruns and ten alternating current/baseline rounds. Compare each captured latency distribution using the existing 1 ms median and 2 ms p95 limits. Preserve original failures and mark missing baseline evidence explicitly.
- [x] Keep the existing build Jobs parameter, validate it, and add content-hash UI caching with deployed-output verification. Document lane build recommendations.
- [x] Add focused infrastructure tests for exact coverage, scheduler isolation, failures/pending, injected flakiness, lock competition/crash recovery, filtering and executable selection (`16/16` in `test_regression_infra.py` + `4/4` in `test_p1_resume.py`).
- [x] Build in this worktree (`SHA-256: 6169ebbc07a40a77614ac0d8fa33746e4bff348fde6dc3bef64194c7394aee2a`) and measure `--tier quick` (`379.109s`, `43 passed + 1 pending + 0 failed` across all 44 non-WebView2 suites) and `--tier full` headless P1 (`881.750s` wall vs `1411.716s` suite sum, `38/38 passed`). Native WebView2-embedding suites hit the `WinSta0\exebox-*` vs `WinSta0\Default` cross-desktop HWND limitation inside the agent sandbox and remain gated without relaxation for interactive desktop execution.
- [x] Run the focused tests and `git diff --check`, inspect the final diff, commit on `lane/test-infra`, and report the hash and unverified items in Chinese.

## Verification commands

```powershell
python -m unittest discover -s tests -p test_regression_infra.py -v
python -m unittest discover -s tests -p test_p1_resume.py -v
python tests/run_regressions.py --tier full --list
python tests/run_regressions.py --tier quick --list
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Jobs 5 -BuiltinTests -AnalysisTests -PitchTests -AraTests -StemTests
python .runtime/legacy_run_p1_regressions.py --stage test-infra-serial
python tests/run_regressions.py --tier full --stage test-infra-parallel
python tests/run_regressions.py --tier quick --stage test-infra-quick
git diff --check
```

The serial reference is copied from the starting HEAD before the compatibility entry is replaced. The measurements must use a fixed executable SHA-256 and retain every raw log and report.
