# ARA render crash and analysis handle stability implementation plan

> Execute inline, with verification at each checkpoint. Diagnostic findings determine the smallest production fix.

**Goal:** Explain the two P1 failures with historical controls, repair the crash, and pass the complete regression suite.

**Architecture:** Preserve release binaries and symbols before modifications. Run the original cases against independently built historical source, then use native crash stacks and Windows handle snapshots to identify ownership errors. Extend the existing acceptance cases with concurrent editing and sustained resource checks.

**Tech Stack:** C++20, JUCE, Tracktion, Windows native diagnostics, Python acceptance tests, PowerShell/CMake/Ninja.

### 1. Historical controls and diagnosis

- [ ] Preserve `8da9a2d` executable, PDB, and hash in `.runtime/ara-handles-fix/`.
- [ ] Build `aef4d90` in `.worktrees/ara-handles-aef4d90` with private engine dependencies and the existing portable compiler.
- [ ] Alternate each original case at least ten times per revision. Use `tests/test_ara.py::reference_audio` and `tests/test_analysis.py::foundation(harmony=True)` without changing their gates.
- [ ] Save results, exceptions, dumps/stacks, and process/temporary directory ownership in `.runtime/ara-handles-fix/`.
- [ ] Enumerate native handle type, object address and name around cancellations; compare equal lifecycle points and account for the two fluctuating handles.

### 2. Offline render repair

Files: `cmake/tracktion-ara-host.patch` or a dedicated engine patch, `CMakeLists.txt`, and `tests/test_ara.py`; host source only if the native stack identifies it.

- [ ] Read the native exception stack and matching pinned engine implementation. Establish a reproducible failing command before the repair.
- [ ] Correct the identified lifetime/ownership or synchronization defect at its owning layer.
- [ ] Add a regression that starts an offline render, repeatedly moves/trims/copies ARA clips and undoes the changes, verifies the exported snapshot, and checks the host remains responsive.
- [ ] Rebuild with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -AraTests` and run the reference audio case twenty consecutive times plus the editing stress case.
- [ ] Run `git diff --check` and commit the verified repair in English.

### 3. Analysis resources

Files: `tests/test_analysis.py`, a focused Windows diagnostic helper under `tests/`, and production analysis code only if a leak is demonstrated.

- [ ] Run fifty cancellation cycles and retain per-cycle handle snapshots, worker exit evidence and steady-state counts.
- [ ] Repair leaked ownership if found. For bounded/transient resources, test counts at a defined quiescent lifecycle point and require the last twenty of fifty observations to remain constant; keep raw observations as evidence.
- [ ] Keep audio overrun, model integrity and process-exit gates intact. Verify the revised resource criterion rejects synthetic unbounded growth.
- [ ] Run both foundation modes and `git diff --check`, then commit the verified resource work in English.

### 4. Final acceptance and cleanup

- [ ] Run `python tests/run_p1_regressions.py --stage ara-handles-fix`. Require all 45 groups, with only the existing two permitted PDC failures and existing real-plugin pending policy.
- [ ] If a realtime case fails, retain measured values and follow `.runtime/codex-briefs/builtin-continue.md` exactly, using an independent `8da9a2d` worktree if needed.
- [ ] Enumerate Windows audio endpoint metadata without opening devices. Use a positively identified virtual/null WASAPI output for non-test playback/fader tracing; otherwise record why it is skipped.
- [ ] Record results and limitations, verify protected UI has no changes, remove only owned processes/worktrees/temporary directories, and retain compact diagnostic evidence.
- [ ] Run final `git diff --check`, record commit hashes, and provide the requested Chinese report.
