# Vocal Pitch Editing Implementation Plan

> **For agentic workers:** Execute inline, task by task. User numerical gates and stage ordering are authoritative. Do not commit this stage before its complete acceptance and P1 regression pass.

**Goal:** Add non-destructive, source-relative vocal note blobs, all requested pitch/time edits, one-gesture history, zero-extra-latency cached playback and explicit bounce.

**Architecture:** Reuse native pYIN detection in an owned worker. Persist detected curves and editing parameters on the audio clip; publish immutable managed render caches atomically. Preserve the original source reference and copy unedited samples outside bounded crossfades. Calibrate a cepstrally smoothed envelope observer, then compare native TD-PSOLA, Signalsmith 1.3.2 and pinned official Rubber Band 4.0.0 R3. Route periodic monophonic material through PSOLA and polyphonic/noisy material through R3 with a visible warning.

**Tech Stack:** C++20, JUCE/Tracktion, existing Jobs/native-worker infrastructure, Signalsmith Stretch, optional Rubber Band R3, React/TypeScript, Python/NumPy numerical observers.

---

## File responsibilities

- `src/PitchTypes.h`, `src/PitchRender.cpp`: audio-independent parameter types and deterministic offline processing, including latency trimming, formant control and original-sample bypass.
- `src/PitchTrack.cpp`, `src/PitchPSOLA.cpp`, `src/PitchEditModel.cpp`: convert/refine pYIN into stable blobs and source-relative continuous cents, retaining voiced/unvoiced boundaries.
- `src/PitchEdits.cpp`, `src/PitchEdits.h`: source validation, persistent state, commands, history and cache jobs/publication.
- `tests/PitchEngineBench.cpp`, `tests/test_pitch_engines.py`: identical synthetic inputs, both library adapters and independent pitch/envelope/artefact observers.
- `tests/test_pitch_edit.py`: all numerical and host acceptance gates, including realtime captures, save/reopen and one-step gestures.
- `cmake/tracktion-pitch-cache.patch`: opt-in managed-cache playback hook, inactive for existing clips. Source/reference, hash, waveform information and property invalidation must agree.
- `ui/src/components/PitchEditor.tsx`, UI store/arrangement entry, `ui/tests/pitch-edit.mjs`, `tests/pitch_ui_harness.ts`: blobs, curves, pointer capture, Alt free drag, controls and actual production bridge workflow.
- `ai/mcp_server.py`, `ai/test_mcp_tools.py`: typed pitch commands and schema/argument propagation checks.
- `third_party/pitch/manifest.json`, source/license notices and existing documentation: exact URLs, versions, SHA-256, engine comparison and verified scope.

## Task 1: Measure and choose the engine

- [x] Replace harmonic-peak interpolation with cepstral envelope smoothing. Retain all 12 original cases, calibrate identical audio, ideal pitch-only resynthesis and known +10% formant movement. Report every formant and calibration tolerance.
- [x] Expose the existing pYIN frame path for pitch marks. Implement PSOLA with phase-aligned pitch marks, fractional synthesis marks, grain resampling for formant shift, unvoiced copying/time handling and voiced-boundary crossfades. Test mono/instrument/polyphonic/noisy routing.
- [x] Pin/download only the official Rubber Band source archive; record its URL, tag/commit, SHA-256 and GPL-2.0-or-later license. Record the existing vendored Signalsmith version, engine commit, header hash and MIT notice without downloading another copy.
- [x] Add console target `AFMPitchEngineBench` using JUCE audio formats/DSP, existing Signalsmith headers and Rubber Band's self-contained `single/RubberBandSingle.cpp`. Do not install Meson, FFT/resampler libraries or system software.
- [x] Give the bench one JSON request path with `input`, `output`, `engine`, `semitones`, `timeRatio`, `preserveFormants`, `formantSemitones`; return metadata including engine version, frames, latency trimming and processing time. Both adapters must read/write the same original-channel float audio.
- [x] Synthesize fixed vowel-like harmonic/filter signals at multiple fundamentals and 44.1/48/96 kHz, including drift/vibrato. Compare +2 semitones, envelope preservation, independent pitch, envelope distance, harmonic distortion/sidebands and duration/alignment. Validate observers against ideal resynthesis and intentionally shifted-formant counterexamples.
- [x] Run `python tests/test_pitch_engines.py --report .runtime/pitch-engine-comparison.json`. Select using measured pitch/formant fidelity and artefact metrics; document computational cost and the absence of human listening evidence. Preserve every failed measurement. If neither backend can meet the specified gates, stop and report without committing.

## Task 2: Detection and deterministic render model

- [x] Define blobs with stable ID, original source start/end, detected centre cents, a source-time curve, target start/end, transpose cents, quantize target/strength, drift strength, vibrato scale, formant offset and preservation flag. Defaults must represent an exact bypass.
- [x] Reuse/refactor pYIN through a dedicated worker route. Refine boundaries from local energy/transient evidence, independent of test reference times. Require onset/end errors <= 30 ms and mean pitch error <= 10 cents on generated vocals.
- [x] Decompose slow drift and vibrato without mixing manual centre shift into their strengths. Use the effective project key when quantization is requested; 100% targets scale notes, 50% halves the original correction.
- [x] Render edited intervals with the chosen engine, trim library latency and bound crossfades. Copy unedited samples verbatim. Bypass processing for no edits/reset, preserving all source channels and float values.
- [x] Test +2-semitone error <= 5 cents, preserved envelope peak changes < 5%, quantize error <= 5 cents, 50% correction, proportional drift/vibrato standard deviations, explicit formant shift, time movement/stretch onset <= 5 ms with unchanged pitch, reset and untouched-region sample identity.

## Task 3: Host state, jobs and history

- [x] Add read-only analysis/get/job routes and explicit edit/quantize/reset/split/merge/time/bounce routes. Validate finite values, source identity, IDs, ranges, target collisions and unsupported transformed/take/ARA/frozen clips before mutations.
- [x] Keep original audio unchanged. Store source-relative parameters and a relative managed cache path in clip state. Source/hash/wave information changes must invalidate only the opted-in clip. Existing projects with no pitch state use the original path.
- [x] Render on an owned background worker; preserve old playback until a complete cache is validated. Reject stale/cancelled/replaced-project results. One published gesture must create one undo step containing parameters and cache identity; retain assets needed for redo.
- [x] Implement blob split and merge with curve/parameter preservation. Reset selected edits and reset all; all-reset must return exact original audio. Time targets must fit the supported visible range and reject collisions atomically.
- [x] Save/reopen/copy project using managed relative Assets. Bounce to a new audio asset with the same rendered samples; original source remains unchanged and undo restores the editable state.
- [x] Measure actual cached playback/PDC: extra latency 0. Test audible cache handoff while playing and explicit undo/redo/reset with continuous captures, finite peaks/jumps and zero callback overruns. Any smoothing is opt-in and documented, with exact untouched offline samples retained.

## Task 4: UI and MCP

- [x] Add an audio-clip pitch editor entry. Display note blobs and their detected/edited curves. Up/down drag snaps by semitone; Alt allows free cents. Pointer capture and window cancellation must release each gesture correctly.
- [x] Expose scale quantize 0–100%, drift straightening, vibrato scale, formant shift/preservation, split, merge, time movement/stretch, selected/all reset and bounce. Show pending processing and actionable errors in Chinese.
- [x] Use local pointer begin/update/end/cancel previews with a fixed baseline and one native pitch.edit at release; UI preview updates must not accumulate rounding or separate undo steps. Run a production WebView workflow, not just component snapshots.
- [x] Add typed MCP wrappers for the actual command shapes and validate each payload/schema. Update explicit catalog names/count after adding tools. Keep technical engine details in documentation and diagnostics.
- [x] Build UI using installed dependencies only (`npm.cmd run build`), deploy verified assets inside `app/ui`, and list any undeletable obsolete owned assets.

## Task 5: Full gate, regression and commit

- [x] Build `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests` plus the new native pitch target; never fetch unrelated assets or use physical devices.
- [x] Run `python tests/test_pitch_edit.py --report .runtime/pitch-A-final.json` for every specified numerical, history, persistence, bounce and realtime gate. Solidified audio must equal cached playback, or differ below -80 dBFS.
- [x] Add pitch acceptance to `tests/run_p1_regressions.py`, then run `python tests/run_p1_regressions.py --stage pitch-A`, including all analysis/short-note coverage. Only the two existing PDC dynamic exceptions are allowed. Follow the exact ten-repeat and independent alternating HEAD-baseline policy for realtime failures.
- [x] Update `DEVELOPMENT.md`, `README.md`, bridge/MCP/latency documentation, notices and program About with actual engine evidence, cache semantics, commands and unverified listening/recording scope.
- [x] Inspect all results and `git diff --check`; commit in logical English commits only after the whole A gate passes. On a failed final gate, preserve evidence and stop before ARA.

ARA implementation is a separate stage after A passes. It must follow the user's SDK provenance, main-process-only hosting, real Auto-Tune/source/region/archive tests, authorization handling, manual-checklist exception and full-P1 requirements.

Stage A acceptance completed on executable SHA-256 22f2a16a07c0e7f581fa218f84e882ebe0b21b4744f7ddf983e568d38ede418a. The qualified pitch suite passed 10/10 and the final P1 passed 42/42, retaining only the two existing PDC dynamic exceptions. R3 varying curves now use the realtime API inside the cache worker with explicit delay trimming. Evidence is retained in .runtime/p1-pitch-A-final-regressions.json.
