# MIDI Stage B Closeout Implementation Plan

> **For agentic workers:** Use writing-plans, executing-plans and verification-before-completion inline. The user authorizes diagnosis, fixes, full acceptance/regression, logical commits after all gates pass, and removal of the owned comparison worktree.

**Goal:** Explain and eliminate the VCA realtime failure while keeping the 40 ms gate, then complete and commit MIDI controllers.

**Architecture:** Build detached `7be80b5` in `.runtime/midi-vca-7be80b5` with a private Tracktion/JUCE copy and compare against the frozen B draft. Preserve the original realtime gate during diagnosis; capture exception locals without timing instrumentation. Trace each failure through live parameter publication, VCA smoothing, hosted frame clock and RMS observation. Modify the test only with evidence that its measurement is wrong.

**Tech Stack:** C++20/Tracktion/JUCE, private hosted audio and MIDI fixtures, Python integration/regression runners, React/TypeScript and MCP tests.

## Comparison and diagnosis

- [x] Build A: `powershell -ExecutionPolicy Bypass -File .runtime/midi-vca-7be80b5/scripts/build.ps1 -TestMidi -SkipUI -Jobs 4`; retain build log and SHA-256. Build B with the same options in the development checkout and freeze its executable.
- [x] Run `.runtime/midi-vca-compare.py --build A=<A exe> --build B=<B exe> --runs 10 --report .runtime/midi-vca-before.json`. Alternate build order, retain every success/failure and per-update audio match, summarize failure rate and min/median/p95/max match times.
- [x] Read `tests/test_vca.py:realtime`, `tests/test_fader_live.py:realtime_case`, `src/VcaControls.cpp`, `src/Session.cpp`, `src/AutomationModes.cpp`, the live/automation engine patches and `tests/RecordingTestDevice.cpp`. Correlate failed request and output samples before changing source or tests.
- [x] Preserve `.runtime/midi-learn.json` and all previous failure evidence before writing the final report.

## Fix and focused verification

- [x] Implement the smallest change supported by captured evidence. Preserve the 40 ms threshold, residual and sample-jump gates. If measurement changes are justified, document the exact counterexample and add a deterministic regression that fails before the correction.
- [x] Build the corrected application and run the original failing realtime path at least ten times. Retain the same distributions and verify every run.
- [x] Review the B draft's controller input/output lifecycle, mapping and feedback costs against the original brief; correct issues found within the authorized scope.

**Diagnosis:** The previous failed capture already reaches the target range after 12.646 ms; adjacent 10 ms RMS averages miss it. Natural A/B runs pass 10/10 each. A controlled 60 ms sender pause causes the unchanged old check to fail A 6/10 and B 3/10; all missed windows have actual sample matches inside 40 ms. Corrected final B passes natural and controlled repeats 10/10 each. Keep the application binary unchanged for this test-only defect; retain all original gates. See `docs/realtime-output-observation.md`.

## Final gates and commits

- [x] `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -TestMidi -Jobs 4`; require native and UI build success and freeze the executable hash.
- [x] `python tests/test_midi_learn.py` and `python tests/test_mcu.py`; require all A and B cases, including ten paired MIDI/fader latency measurements, to pass against that hash.
- [x] `python tests/run_midi_regressions.py --stage B`; require the original 22 isolation/sync/commands/WebHost/fader/automation/Write/folders/VCA/basic/VST2/PDC/store/production-UI/MCP/UI groups plus the deterministic observation group (23 total). Only PDC `dynamic` and `isolated_dynamic` may remain misaligned.
- [x] Build default OFF with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Jobs 4`; verify normal startup and missing/disabled flags reject MIDI injection. Retain both binary hashes and exact commands.
- [x] Update `DEVELOPMENT.md`, `README.md`, `docs/bridge-protocol.md`, `ai/README.md`, existing controller plan, `.runtime/midi-learn.json` and the Chinese result brief with root cause, distributions, gates, hashes and hardware limits.
- [x] Run `git diff --check`, inspect/stage explicit paths, and commit the fix and controllers in logical English commits only after every required gate passes. Do not push or rewrite history.
- [x] Remove only `.runtime/midi-vca-7be80b5` and its owned junctions/build outputs using checked absolute paths; leave pre-existing worktrees and user processes intact. Verify final git status and worktree list.
