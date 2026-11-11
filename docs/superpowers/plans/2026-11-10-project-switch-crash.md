# Project Switch Crash Implementation Plan

> Execute inline in this session using executing-plans, with evidence recorded at each checkpoint.

**Goal:** Diagnose and fix intermittent host crashes during save-as/open and verify project replacement under active playback and gestures.

**Architecture:** Measure unmodified 1fb1b9a and 15cedd2 binaries independently. Add opt-in Windows crash diagnostics with local PDB symbols, use the failing stack to identify ownership violations, and fix the responsible lifetime boundary.

**Tech Stack:** C++20, JUCE, Tracktion Engine, Windows dbghelp, Python integration tests.

### Task 1: Establish baseline

- [x] Build 15cedd2 in `.worktrees/save-open-15cedd2` with independent Tracktion/JUCE sources and shared read-only compiler tools.
- [x] Run `python tests/test_commands_v2.py --plugin "C:\Program Files\Common Files\VST3\FabFilter\FabFilter Pro-Q 3.vst3"` ten times for each original binary; retain each log and exit status in `.runtime/save-open-investigation`.

### Task 2: Capture evidence and fix ownership

- [x] Add opt-in `--crash-dump-dir` diagnostics in `src/Main.cpp` and a focused diagnostics module; compile/link PDBs in `CMakeLists.txt`.
- [x] Reproduce and preserve exception context, symbolized stack and minidump. Audit the failing Edit teardown path in `src/Session.cpp`, `src/StateSync.cpp`, and the relevant engine ownership code.
- [x] Repair the demonstrated lifetime bug and add `tests/test_project_switch.py` exercising playback, live gestures, isolated VST3 and VST2 during twenty save-as/open/new operations each.
- [x] Build with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1` and run the targeted reproduction.

### Task 3: Verify and commit

- [x] Run commands-v2 twenty consecutive times with Pro-Q 3 and the new project-switch stress test.
- [x] Run isolation regressions, Python/Node fader tests, webhost, isolation basic, VST2 ott/serum/preference/fixture, and PDC (only existing dynamic/isolated_dynamic failures permitted).
- [x] Write `docs/project-switch-crash.md` with measured rates, stack evidence, fix and results; update development documentation for diagnostic/test options.
- [x] Run `git diff --check`, review changes, and create logical English commits without pushing.
- [x] Remove only the created worktree and verify no owned test processes remain.
