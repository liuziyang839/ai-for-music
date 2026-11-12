# Audio Analysis Implementation Plan

> **For agentic workers:** Execute inline with executing-plans and verification-before-completion after the realtime/P1 gate. Track each stage independently; commit only a passing stage.

**Goal:** Add local native inference, melody/drum transcription, constant tempo and key detection, then basic-pitch polyphonic transcription, with asynchronous application to the project.

**Disposition (2026-11-12 continuation):** Stage A is accepted: 8/8 feature groups,
35/35 complete P1 groups after correcting the MCP catalog count and rerunning the
entire 125-test MCP suite. No realtime exception was required; PDC has only the
two authorized dynamic exceptions. Fixed executable SHA-256 and all prior failures
are recorded in `.runtime/analysis-A-final.json`, `.runtime/p1-analysis-A-regressions.json`
and `.runtime/analysis.json`. Stage B follows only after the passing A commits.

**B disposition:** After A commits `ce93f97`, `fa70fd8`, `4d4aab3`, B reached
bit-identical official tensor inference and matching note events, but the two
native-sampler piano cases scored F1 0.857143/0.750000. Stopped under the explicit
failed-gate rule. B remains uncommitted; no B foundation/project/UI/full-P1
acceptance is claimed. Python packages were isolated in a temporary `.runtime/`
venv, with the environment report archived before cleanup.

**Architecture:** Analysis runs in an owned native child process through the existing Jobs mechanism. The child owns a dedicated analysis thread and CPU-only ONNX Runtime; the UI/audio host never executes inference. Jobs return immutable results and source fingerprints; explicit application commands validate their source/project and make one undo transaction. Originals remain intact. Existing warp, tempo-map and project-key commands perform the corresponding edits.

**Tech Stack:** C++20, JUCE DSP/audio formats, pinned ONNX Runtime 1.23.2 C/C++ API, Spotify basic-pitch v0.4.0 ONNX, Python/NumPy synthetic acceptance, React/TypeScript, MCP.


**Authorized postprocessing continuation:** The user retained F1 >= .80 and
required split-only tuning plus onset-aware harmonic suppression. Defaults were
frozen at .5 onset/.4 frame/15 frames before held-out rendering. Tuning two piano
timbres and held-out four timbres (including unseen electric piano/guitar) all
score precision/recall/F1 1.0. Final build passes 11/11 analysis and 35/35 P1
acceptance after preserving a benchmark startup TCP failure and fixed 20 startup /
3 complete fader rechecks. No realtime assertion failed. Historical Python events
are reused only with exact regenerated PCM/model hashes; no new Python run is
claimed. Cleanup denials are recorded rather than bypassed.

## Authorized continuation (2026-11-12)

Execute inline in the existing dirty workspace, preserving the prior failed reports.
The user's continuation supersedes the stopped disposition above and authorizes a
temporary `.runtime/` Python venv for official Basic Pitch comparison in stage B.

- [x] Diagnose missed/extra drum events by class and simultaneity; implement independent spectral-flux onset candidates in seven bands, merge their times and retain separate classified hits. Added dense hats and near-simultaneous ornaments.
- [x] Add log-Gaussian tempo prior and kick/snare metrical evidence. All 32 original rhythms were retained unchanged; no ambiguous case needed replacement.
- [x] Inspect full stretched/source tails: repeats were observer false positives. Full output has 16 attacks, 6 ms maximum grid error; an injected extra attack is detected. No playback boundary defect was observed.
- [x] Finish real ONNX timing, model tamper, active cancellation, owned process/handle release, zero callback overruns, and deployed production UI acceptance.
- [x] Build with existing dependencies; pass all A acceptance on one executable and complete P1/UI/MCP. Preserve the MCP catalog-count failure and full-suite correction. Commit passing A in logical English commits after diff checks.
- [x] Implement official Basic Pitch window/frame decoding and enable harmony in stage B. Render native sampler piano-like 2–4 note progressions, compare native tensors/events with official Python in a disposable venv, and require F1 >= .80.
- [x] Run all acceptance and P1 again on B, update protocol/readmes/results with evidence, commit B, remove owned temporary directories/worktrees/processes and report in Chinese.

## File responsibilities

- `src/AnalysisDSP.h/.cpp`: decoded mono audio, probabilistic YIN/Viterbi, note segmentation and optional bends, onset/tempo dynamic programming, HPCP and Krumhansl-Schmuckler ranking, band-feature drum classification.
- `src/LocalInference.h/.cpp`: manifest parsing, SHA-256/size validation, explicit app-local runtime loading, CPU thread limits, inference and cancellation primitives. No Python runtime or model download at application startup.
- `src/AnalysisWorker.h/.cpp`: bounded JSON worker configuration, source decoding/cropping, progress/cancel files, algorithm dispatch and result writing. The worker starts before Session/device creation.
- `src/Analysis.cpp`: Session commands, Job ownership, source/project fingerprints and single-transaction application.
- `src/Session.h`, `src/Jobs.cpp`, `src/Commands.cpp`, `src/Session.cpp`, `src/StemExport.cpp`, `src/Main.cpp`, `src/Snapshot.cpp`: integrate the existing job lifecycle, status, cancellation, teardown and worker entry point.
- `scripts/fetch-inference.ps1`, `scripts/build.ps1`, `CMakeLists.txt`, `models/manifest.json`: reproducible official downloads with fixed hashes and app-local staging; do not update the portable distribution.
- `ui/src/components/AudioAnalysis.tsx`, `Arranger.tsx`, `Inspector.tsx`, `Settings.tsx`, `ui/src/App.tsx`, `ui/src/bridge/types.ts`, `ui/src/styles.css`: three conversion modes, recommendation, progress/cancel, preview/application of tempo/key, and About notices.
- `ai/mcp_server.py`, `ai/tool_models.py`, `ai/test_mcp_tools.py`, `ai/README.md`: analysis and application tools using the shared bridge.
- `tests/test_analysis.py`, `tests/analysis_ui_harness.tsx`, `ui/tests/audio-analysis.mjs`: native worker, project, accuracy, responsiveness and UI/MCP acceptance.
- `docs/audio-analysis.md`, `docs/bridge-protocol.md`, `DEVELOPMENT.md`, `README.md`, third-party license files: algorithm/packaging/limitations and exact measured evidence.

## Stage A: foundation, melody, drums, tempo, key

### A1: Define source and job contracts

- [ ] Analysis requests accept an audio `clipId`; file-based requests support offline/MCP analysis without project edits. Resolve cropped source seconds, playback rate, clip start and file identity before spawning. Reject unsupported existing warp/pitch/take transformations with an actionable reason instead of silently analyzing different audio.
- [ ] `analysis.audio_to_midi {clipId,mode:"melody"|"drums",pitchBends?:false}`, `analysis.tempo {clipId}`, `analysis.key {clipId}` and `analysis.inspect {clipId}` return `jobId` without creating undo/history entries. Results include algorithm/version, analyzed duration, elapsed seconds, seconds per minute and recommendation.
- [ ] Add owned analysis job fields for source/project identity, progress/config/cancel files and applied IDs. `jobs.get` exposes progress and cancellation; closing/switching projects cannot apply a stale result. Workers are bounded, and only the owned process is cancelled.
- [ ] Verify missing files, empty/silent audio, malformed ranges, source changes, project switches, duplicate application and cancellation. Keep result files as diagnostics; clean temporary worker input/control files after collection.

### A2: Pin the inference foundation

- [ ] Download only the official CPU release `https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-win-x64-1.23.2.zip`; verify the release-published SHA-256 `0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd` before extracting under `.deps/`.
- [ ] Obtain basic-pitch ONNX only from its official repository at v0.4.0; record the exact model URL, tag/commit, SHA-256, byte length and Apache-2.0 notice in `models/manifest.json` and documentation. Cache verified assets; no inference-time downloads.
- [ ] Load ONNX Runtime explicitly from the application's directory using the manual C API initialization route. Limit CPU intra/inter-op threads, disable telemetry, and retain the DLL until every ORT object is destroyed. Ordinary startup remains usable without invoking inference.
- [ ] Validate model size/hash before opening its graph. A modified model must produce an explicit failure, followed by a successful verification after restoration.
- [ ] Exercise model/session creation and a real inference call in the worker. Cancel an active task and verify worker exit, reusable jobs and zero callback overruns during concurrent playback.

### A3: Implement pYIN melody

- [ ] Decode/resample audio on the analysis worker, preserving source-time mapping. Compute YIN cumulative mean normalized difference, local trough candidates, a beta threshold prior and candidate probabilities, then voiced/unvoiced Viterbi decoding with bounded pitch transitions. Retain continuous pitch for optional bends.
- [ ] Segment stable MIDI pitches using voiced gaps and existing transient onsets; merge vibrato within a note and preserve repeated same-pitch attacks. Return note source start/end seconds, pitch, velocity and optional timestamped 14-bit pitch bends with a documented bend range.
- [ ] Generate known FourOsc/sampler MIDI, render through the native host, then add seeded −30 dB noise, vibrato and reverb in the test script. Evaluate exact pitches and onset matching rather than inspecting file names or supplied MIDI.

```python
assert melody_metrics['f1'] >= .95
assert melody_metrics['maximumOnsetErrorSeconds'] <= .050
assert melody_metrics['wrongPitchCount'] == 0
assert melody_metrics['extraVibratoNotes'] == 0
```

### A4: Implement drums, tempo and key

- [ ] Reuse the existing transient detector for candidate onsets. Extract attack-band energy/centroid/decay features and classify kick, snare, hat or other with GM pitches and transient-derived velocity. Include simultaneous drum hits and both synthesized kits in acceptance.
- [ ] Build onset strength and a tempogram, select beat sequences using dynamic programming, refine constant tempo from beat positions and return preferred/alternative half/double tempo candidates plus the first-beat position. Free-tempo maps are excluded.
- [ ] Compute windowed spectral peaks and tuning-aware HPCP chroma, correlate against major/minor Krumhansl-Schmuckler profiles and return the top three keys with scores/confidence.
- [ ] Test multiple drum patterns, four styles including swing across 60–200 BPM, and all 24 major/minor keys with multiple progressions.

```python
assert drum_metrics['onsetF1'] >= .95
assert drum_metrics['classificationAccuracy'] >= .90
assert tempo_metrics['preferredAccuracy'] >= .90
assert tempo_metrics['eitherAccuracy'] == 1
assert tempo_metrics['maximumFirstBeatErrorSeconds'] <= .020
assert key_metrics['top1Accuracy'] >= .85
assert key_metrics['top3Accuracy'] >= .98
```

### A5: Apply results through existing edit commands

- [ ] `analysis.apply_midi {jobId}` inserts a new instrument/MIDI track at the source clip's absolute time, maps notes/bends through the current tempo map, and leaves the source unchanged. The complete insertion is one undo step; redo and save/reopen preserve notes and identities.
- [ ] `analysis.apply_tempo {jobId,candidate:0|1,action:"project"|"stretch"}` either sets project tempo through the existing tempo command or constructs constant warp anchors aligned to the detected first beat. Verify audible beats against the project grid within 10 ms, including initial silence and a nonzero clip start.
- [ ] `analysis.apply_key {jobId,candidate:0|1|2}` calls the existing `project.key` path so piano-roll scales inherit the choice. Do not change existing projects until the user applies a result.
- [ ] Add the Chinese audio context-menu panel with melody/harmony/drum choices, recommendation, progress, cancellation, result summaries and explicit application buttons. Stage A shows harmony as unavailable until Stage B. Add third-party source/license information in About.
- [ ] Add matching MCP tools and tests for omitted/default arguments, invalid modes, shared revision semantics, cancellation and applying results.

### A6: Verify and commit Stage A

- [ ] Run `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -TestMidi -BuiltinTests -SkipUI`, build the existing UI dependencies with `npm.cmd run build` in `ui/`, and stage assets under `app/` only.
- [ ] Run `python tests/test_analysis.py --stage A`; write all thresholds, per-case observations, model/runtime hashes, cancellation/leak evidence and seconds/minute timings to `.runtime/analysis.json`. Preserve every failed attempt separately.
- [ ] Run `python tests/run_p1_regressions.py --stage analysis-A` and the complete UI/MCP suites against the same executable. PDC exceptions remain exactly `dynamic` and `isolated_dynamic`. Apply the explicit realtime retry/baseline rule if needed.
- [ ] Run `git diff --check` before each English foundation, algorithms/project, UI/MCP and acceptance/docs commit. Advance only after every Stage A gate passes.

## Stage B: basic-pitch polyphony

- [x] Add official model input/output names, mono 22050 Hz preparation, 43844-sample windows, 30 overlapping output frames and correct center trimming/source-time conversion. Use the fixed official graph through the CPU-only native runtime.
- [x] Decode note/onset activations, repeated onsets, frame decay and minimum durations; retain contour output for optional pitch expression. Enable the harmony mode in the existing UI and bridge.
- [x] Render known 2–4 note piano-like chord progressions with the sampler and assess note F1 using onset/pitch matching. Record the exact test corpus seed and all predicted/reference events.

```python
assert polyphonic_metrics['f1'] >= .80
```

- [x] Attempt offline comparison with an already installed official Python implementation on the same input. Do not download extra dependencies or install anything into the system. If the reference stack is unavailable, report the exact missing packages and keep numerical reference parity explicitly unverified.
- [x] Run `python tests/test_analysis.py --stage all`, repeat cancellation/integrity/audio-overrun/performance cases with real polyphonic inference, and run `python tests/run_p1_regressions.py --stage analysis-B`.
- [x] Update the bridge, development/readme/MCP documentation with final measurements, model provenance, algorithm differences and real-recording/hardware coverage limits. Run `git diff --check` and split passing Stage B work into English commits.
- [x] Audit only this task's worktrees and processes, verify final status/hashes, and write the required Chinese result with analysis design/gates/timings/commits/tests/unverified scope. No worktree was created; deletion-denied temporary paths are listed for cleanup.
