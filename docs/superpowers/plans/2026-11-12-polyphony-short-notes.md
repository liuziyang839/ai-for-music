# Polyphonic Short Notes Implementation Plan

> **For agentic workers:** Execute this plan inline, task by task. Steps use checkbox syntax for tracking. User stage gates take precedence over subsequent work.

**Goal:** Preserve rapid musical notes at the default harmony sensitivity, with held-out per-timbre F1 >= .80 and short-note recall >= .90, before starting vocal editing or ARA.

**Architecture:** Extend the existing native-sampler corpus without changing the original sustained progressions. Generate four independent rhythmic classes in both splits, capture production ONNX tensors, and choose decoder settings using tuning data alone. Freeze decoder/settings/corpus hashes before opening the held-out results. Retain raw failures and all event lists.

**Tech Stack:** C++20/JUCE native Basic Pitch decoder, native sampler/ORT worker, Python/NumPy synthesis and event scoring, existing PowerShell build and P1 regression runner.

---

### Task 1: Record the missing coverage

**Files:** Modify `tests/test_analysis.py`; create `tests/test_polyphony_short.py`.

- [x] Preserve the existing `polyphony_cases(split)` and original PCM hashes. Add a separate `short_polyphony_cases(split)` with fixed seeds, progressions, and timbres before examining results.
- [x] Generate sixteenths at 120 BPM, triplet subdivisions, grace notes, and dense overlapping voices. Reference note lengths include 60–125 ms; short means source MIDI duration <= 150 ms. Use the existing synthesized timbres/native sampler, with no downloaded assets.
- [x] Score one-to-one exact-pitch matches within the existing 50 ms onset tolerance. Keep matched reference indices to derive short-note recall without matching predictions twice.

```python
short_indices = {i for i, n in enumerate(reference)
                 if n['endSeconds'] - n['startSeconds'] <= .1500001}
short_true_positives = len(short_indices & matched_reference_indices)
short_recall = short_true_positives / max(1, len(short_indices))
```

- [x] Run the old decoder on tuning data, archive `.runtime/polyphony-short-before.json`, and verify that new coverage detects the omitted short notes.

### Task 2: Tune and freeze without held-out feedback

**Files:** Modify `src/BasicPitch.cpp`, `src/AnalysisTypes.h`, `tests/BasicPitchTest.cpp`, `tests/tune_polyphony.py`; create `tests/tune_polyphony_short.py`; update `tests/fixtures/polyphony-defaults.json` only after selection.

- [x] Preserve the explicit .5/.3/11, no-harmonic-filter route used for archived official-event parity.
- [x] Evaluate shorter duration settings and onset/frame thresholds on the combined original and short-note tuning corpus. Use distinct onset support for short notes if needed to avoid admitting harmonic transients.
- [x] Retain every candidate's per-timbre F1, short recall, and per-rhythm scores. Rank candidates by satisfying both unchanged gates first, worst short recall, worst F1, macro F1, then distance from official settings.
- [x] Add native activation regressions for short independent attacks, repeated notes, unsupported harmonics, silence, and monotonic sensitivity. Replace the old blanket assertion that all short musical notes are noise.
- [x] Build using existing cached dependencies only:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests
& build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe
python tests/tune_polyphony_short.py --phase tune
```

- [x] Freeze settings, source/test hashes, and the tuning report hash in a new selection file; never overwrite the previous analysis-B experiment.

### Task 3: Run the held-out gate once

**Files:** `tests/test_polyphony_short.py`, `tests/tune_polyphony_short.py`.

- [x] Run `python tests/tune_polyphony_short.py --phase holdout` with the frozen decoder and settings. Validate per-timbre F1 >= .80 and short recall >= .90. Report each rhythmic class separately, including every missed grace note; acceptance retains the user's per-timbre gates.
- [x] If the frozen held-out gate fails, preserve evidence and stop before committing or implementing stages A/B. Do not tune against held-out results.
- [x] If it passes, update production defaults and verify the native production output equals the frozen decoder output on every corpus input.

### Task 4: Regression, documentation, separate commit

**Files:** `DEVELOPMENT.md`, `docs/audio-analysis.md`, `docs/bridge-protocol.md`, `README.md`, `ai/README.md`, existing third-party notices if decoder attribution changes, `tests/run_p1_regressions.py`.

- [x] Run `python tests/test_analysis.py --stage all --require-reference --report .runtime/polyphony-short-analysis.json`.
- [x] Run `python tests/run_p1_regressions.py --stage polyphony-short`, including the new short-note suite. Follow the user's exact ten-repeat/alternating-baseline policy for any measured realtime failure.
- [x] Document actual settings, evidence, limits and default behavior. Existing project playback is unaffected; settings affect newly requested harmony analyses.
- [ ] Run `git diff --check`, inspect the full diff, and make one English prerequisite commit only after every prerequisite gate passes.
- [ ] Clean only owned processes and temporary directories after preserving reports; verify resolved paths are within this workspace. Record any failed deletion.

### Follow-on stage gates

After the prerequisite commit, prepare a separate stage-A implementation plan based on a measured Signalsmith/Rubber Band comparison. It must cover pYIN note blobs, source-preserving parameter edits/cache publication, all specified editing operations and gesture history, production UI/MCP integration, sample-level numerical gates and full P1. Do not commit stage A until its full gate passes.

Only after stage A passes, prepare the stage-B ARA integration plan using the existing Tracktion/JUCE sources and pinned official Celemony SDK. Include main-process-only hosting, document/source/region lifecycle, move/trim/duplicate synchronization, archive restoration, actual installed Auto-Tune evidence, UI/MCP commands and full P1. Authorization blockers must remain blockers, with an exact manual checklist; no activation, login or computer use.
