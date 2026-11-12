# ARA Factory Verification and Host Acceptance Plan

> Execute inline with executing-plans. The user's November 12 decision authorizes logical commits of the verified host while commercial-plugin checks remain pending.

**Goal** Independently inspect the installed Auto-Tune VST3 factories, record Auto-Tune and Melodyne verification as pending, and commit the six-group verified host.

**Architecture** A standalone Win32/Steinberg/ARA-header probe loads GetPluginFactory without JUCE host detection. It enumerates every class/category, queries factory and component ARA interfaces and records ARA API generation. A Python driver records moduleinfo.json, binary hashes, isolated-process outcomes and a positive reference-fixture control. Acceptance reports retain explicit true/false/null outcomes and reasoned pending counts.

**Tech Stack** Existing MSVC/CMake, VST3 headers, Celemony ARA SDK 2.3.0, Python standard library, existing JUCE reference fixture and native test host.

## Task 1. Independent detection

- [x] Add tests/AraFactoryProbe.cpp with LoadLibraryExW, InitDll/GetPluginFactory/ExitDll lifecycle, all class/category records, IMainFactory/IPlugInEntryPoint/IPlugInEntryPoint2 queries and optional audio-component queries. Persist enumeration before optional construction.
- [x] Add the AFMAraFactoryProbe target inside AFM_BUILD_ARA_TEST and build it with existing compiler dependencies.
- [x] Add tests/probe_ara_factory.py to run each probe in its own process, record moduleinfo.json and SHA-256, check the JUCE reference as a positive control, and delete only its registered private temporary directory.
- [x] Run the probe for Pro 9.1.0.5, Artist, Access, EFX and the reference fixture. Inspect raw classes, HRESULT values, entry-point interfaces and reported API generations before deciding whether detection requires correction.

## Task 2. Pending acceptance

- [x] Update tests/test_ara.py to record four named checks for each of Auto-Tune and Melodyne. Missing ARA2 capability produces status pending, passed null and a reason. Available-plugin region/state failures retain failure results.
- [x] Update tests/run_p1_regressions.py to distinguish passed, pending and failed. Return success for a complete run with no failures while retaining passed null for pending verification.
- [x] Add focused status-regression tests that prove pending is neither pass nor failure and genuine failures remain failures.
- [x] Run the six host groups, commercial capability discovery, status tests, MCP and UI checks, followed by the complete P1 runner and full-suite replays. The verification result is 43 passed, 1 pending and 0 failed; preserve the original 39/1/4 complete replay.

## Task 3. Realtime regression evidence

- [x] Preserve the initial 27-event stop failure and the 7,239-frame MIDI-wrapper fader round trip with all raw measurements and unchanged gates.
- [x] Independently build failure-time HEAD c12da18 from clean pinned local vendor snapshots in an owned worktree. Alternate both original cases ten times per build and retain every result.
- [x] Diagnose the gesture fixture's automatic trigger reset, reproduce it with a focused held-trigger check, fix the fixture and verify explicit rearming plus VST3/VST2 stop cases. Commit as c3f8934.
- [x] Record fader repeat results of 7/10 and 3/10 alongside the alternating 10/10 per build. The standalone repeats have not qualified for environmental-flake acceptance.
- [x] Finish the new complete P1 replay and report its actual 39 passed, one pending and four failed outcome alongside the repeat evidence.
- [x] Repeat the VCA realtime and MIDI-wrapper fader cases ten times and alternate ten times per build against the independent baseline. Include failed measurements in distribution comparisons. Current paired counts are 9/10 for each case and fail the ten-pass criterion.
- [x] Verify the built-in latency-switch observation after adding a captured-frame wait and diagnostics. Check the 200 ms stable window, exact latency and sample-delta gates through the normal function and nested complete thirteen-case replay.
- [x] Restore the legacy sampler fixture from the preserved archive, retain the frozen c622ce8 PCM and its e8cd43c9 SHA-256, and verify exact playback. The full sampler replay completes all twenty cases successfully.
- [x] Repeat the spectrum-panel production check. The final open/closed twenty runs and ten shared-clock pairs pass, followed by ten alternating runs per build. The final median difference is -0.802083 ms and p95 difference +0.208333 ms.
- [x] Complete the remaining full-suite replays. Publish 43 passed plus 1 pending and record the user's November 12 closeout decision to classify the fader end-to-end block-boundary clusters as a known measurement-method limitation. Preserve every failed result, original thresholds and the final false environmental-flake qualification. VCA and spectrum final comparisons satisfy the original rules.
- [x] Stop realtime investigation as instructed. Record all rounds in docs/realtime-output-observation.md and the Chinese acceptance report. Leave fader/VCA internal-clock measurement for the separately assigned follow-up.

## Task 4. Evidence and commits

- [x] Update docs/vocal-pitch-editing.md, DEVELOPMENT.md, related protocol/MCP/notices and acceptance reports with raw detection evidence, pending reasons and future Auto-Tune/Melodyne steps.
- [x] Preserve previous raw regression reports and record the new acceptance policy separately. Record Graph Mode, version and plugin-format findings using primary vendor documentation.
- [x] Run git diff --check before each commit. Commit SDK/host lifecycle, UI/MCP, gesture-fixture repair, durable regression evidence and acceptance/documentation in logical English commits after their verification.
- [x] Record commit hashes, final test counts, binary/probe hashes and cleanup evidence in the Chinese result. Archive 19,199 evidence files with CRC and per-file SHA-256 records; remove all 924 registered temporary directories and the owned baseline worktree, preserving 69 pre-existing directories and both existing worktrees. Final helper-file removal is recorded in the cleanup JSON.

## Verification commands

    powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests -PitchTests -AraTests
    python tests/probe_ara_factory.py --components --report .runtime/ara-factory-verification.json
    python -m unittest discover -s tests -p test_ara_status.py
    python tests/test_ara.py --report .runtime/ara-host-reviewed.json
    python tests/run_p1_regressions.py --stage ara-host-reviewed-final
    git diff --check

The reference probe must expose its ARA factory and ARA2 component entry point. Installed commercial results must retain their actual class lists and return codes. A pending report requires an explicit reason. The commercial-plugin policy yields 43 passed plus 1 pending when every other P1 suite passes. Any additional genuine failure remains failed.
