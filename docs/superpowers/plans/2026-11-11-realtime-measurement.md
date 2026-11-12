# Internal Realtime Measurement Implementation Plan

> **For agentic workers:** Execute these tasks inline with executing-plans and verification-before-completion. Checkboxes track completion.

**Goal:** Commit accepted sampler/drum work, replace the noisy millisecond comparison with host timing, and verify all P1 regressions before starting analysis.

**Architecture:** Timestamp fader ingress and MIDI callback ingress with the same monotonic high-resolution clock. Correlate bounded per-update records with the exact gain value read by the audio processor, recording the first affected block/sample without allocating or locking in the callback. Keep output capture as an independent 40 ms gate.

**Tech Stack:** C++17, JUCE/Tracktion, Python acceptance scripts, React/TypeScript.

### Task 1: Preserve and commit accepted stage C

Files: existing sampler/drum changes in `src/`, `ui/`, `ai/`, `tests/`, and their documentation.

- [x] Run `git diff --check`, existing DSP cases and sampler UI tests; inspect previous acceptance evidence and executable hashes.
- [x] Record the accepted comparison defect in `docs/realtime-output-observation.md`: current 7/10, baseline 5/10; median 13.75 versus 13.0 ms; p95 both 17.5 ms.
- [x] Commit engine, product workflows, and verification/performance work as separate English commits with `git diff --check` before each.

### Task 2: Implement common host timing

Files: `src/MidiMapping.*`, the live-parameter ingress in `src/Session.cpp`, the existing Tracktion realtime patch, `tests/RecordingTestDevice.cpp`, and a focused diagnostic helper if required by the ownership boundaries.

- [x] Locate the existing realtime gain mailbox and its audio callback consumer before choosing the record type.
- [x] Add a disabled-by-default, bounded diagnostic stream. Record source, sequence, target value, ingress ticks, application ticks, block frame, sample offset, and explicit dropped/superseded status. Do not infer application from a parameter setter or output RMS.
- [x] Enable only through `--test-midi` in the test-enabled build; normal startup rejects diagnostic commands.
- [x] Exercise the actual setter and MIDI callback, verify timestamps are monotonic and each update has a terminal observation.

### Task 3: Replace the fine comparison and retain output gates

Files: `tests/test_midi_learn.py`, `tests/test_fader_live.py`, `tests/test_realtime_comparison.py`, a focused timing-observer unit test, and `docs/realtime-output-observation.md`.

- [x] Test exact median/p95 boundaries and rejection of incomplete, dropped, duplicate, or superseded records; use these unchanged thresholds:

```python
assert midi_median <= fader_median + 1
assert midi_p95 <= fader_p95 + 2
```

- [x] Run ten paired rounds with alternating path order; preserve every per-update internal observation and end-to-end output measurement.
- [x] Run the ten-pair comparison twice consecutively. Attach the same observer to an independently built pre-fix HEAD baseline if feasible, retaining only observer changes in that baseline.
- [x] Keep 40 ms output following, gain error, discontinuity, overrun, and overflow assertions unchanged. Document where each clock starts and ends.
- [x] Run `git diff --check`, then commit the measurement change in English.

### Task 4: Run complete P1 regressions

Files: `tests/run_p1_regressions.py` (expand to the complete requested suite if needed); artifacts under `.runtime/`.

- [x] Run all isolation, sync, commands, WebHost, fader, automation, folders, VCA, MIDI Learn/MCU/tools, built-in plugins, presets, requested VST2/basic/PDC subsets, UI and MCP suites against one frozen executable hash.
- [x] Accept only the existing `dynamic` and `isolated_dynamic` PDC exceptions. Retain failures and measured timing values.
- [x] For intermittent realtime failures, run the same build ten times and alternate ten baseline/current runs according to `.runtime/codex-briefs/builtin-continue.md`; do not change gates.
- [x] Record results and proceed to the separate analysis implementation plan only after this gate passes.
