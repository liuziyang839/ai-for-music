# SCNet Stem Separation Implementation Plan

> **For agentic workers:** Use executing-plans to implement this plan task by task in this session. Gate failure stops work for Claude's review; do not waive a threshold.

**Goal:** Separate visible audio clips into aligned, reversible folder tracks using the two explicitly selected MIT SCNet models.

**Architecture:** Establish model provenance and native CPU inference parity/quality before modifying project or UI behavior. Keep STFT/iSTFT in native code and ONNX in the isolated worker. After the numerical gate, extend the existing Jobs, Assets and folder transaction mechanisms and add a new design-system dialog.

**Tech Stack:** C++20, JUCE DSP, ONNX Runtime 1.23.2 CPU, Python reference/acceptance, React and existing MCP bridge.

### 1. Frozen provenance and numerical gate

- [x] Pin both audiojs ONNX model revisions and local SHA-256/byte counts in `models/manifest.json`; preserve Basic Pitch by finding its ID rather than requiring one entry.
- [x] Retain upstream MIT, converter LICENSE/NOTICE and fixed URL/hash records in `third_party/scnet/`. Record MUSDB18-HQ's research/education restrictions separately from the author's MIT weight grant. No dataset download.
- [x] Add `src/SCNetInference.h/.cpp`: 4096-point rectangular centered/reflected STFT, hop 1024, orthonormal scaling; input `[1,4,2049,476]`, output `[1,16,2049,476]`, source order drums/bass/other/vocals. Validate model/runtime hashes before load. CPU-only sessions die before unloading the DLL.
- [x] Add a standalone `AFMSCNetTest` target and `tests/SCNetInferenceTest.cpp`; it never creates an engine or hardware. Process normalized 485100-sample stereo segments and write planar float32 outputs and timing/peak-memory metadata.
- [x] Extend `tests/test_stems.py` with an explicit separation acceptance option, preserving existing stem-export tests. Generate ten frozen-seed mixtures from native synthetic drums, FourOsc bass, piano-like synthesis and P1 formant-vowel synthesis with vibrato/consonant noise. Save hashes of inputs and truth.
- [x] Run unchanged official `SCNet.forward` from the pinned source/checkpoints on the same segments in a `.runtime/` venv. Score native/reference with the same BSS-eval-style projection, include per-segment differences and direct waveform SNR. Require every SDR difference `<0.5 dB` for both qualities.
- [x] Require ten-segment mean SDR vocals/drums/bass/other at least 7/7/5/3 dB. Record raw and residual-corrected results. If any model's synthetic quality fails, stop and preserve evidence for Claude; no integration or P2 commit under a failed gate.
- [x] Measure both models' actual CPU time per minute, session time and peak process memory, and reject a tampered model without inference. Delete owned venv/checkpoints/scratch after retaining compact evidence.

### 2. Worker and project integration, only after gate 1

- [x] Extend `src/AnalysisWorker.cpp` with a dedicated separation branch before mono analysis. Use source-rate stereo/mono reads, sinc resampling, 11-second overlapping segments with linear fades; normalize over the full visible signal. Cancel between segments and on worker termination.
- [x] Add `src/StemSeparation.cpp` and a distinct job payload rather than overloading stem export. Validate clip identity/source trim/fades before launching. Stage all files in an owned directory; reject source changes. Publish float WAVs to project Assets, then create an organizing folder and 4/2/1 child tracks, copy clip position/fades and mute the original clip in one undo transaction. Fail/cancel removes staged files and leaves the project unchanged.
- [x] For lossless mode compute `other = original - drums - bass - vocals` (or instrumental from original minus vocals), verify reconstruction `<=1e-6`. Mono output stays mono. Preserve model outputs and report residual when disabled.
- [x] Add bridge `stems.separate {clipId,mode,quality,lossless}`, `stems.status {jobId}`, `stems.cancel {jobId}` and MCP wrappers/catalog tests.

### 3. UI and acceptance, only after gate 1

- [x] Add `ui/src/components/StemSeparation.tsx` using existing Group/Segmented/Toggle/Readout tokens/components. Add audio-clip context menu entry and dialog mounting only in unprotected files. Modes four/vocals/instrumental; fast=SCNet INT8 (default model), high=SCNet-large INT8; lossless default on. Display progress, remaining estimate, cancellation and Chinese errors.
- [x] Add zero-offset reconstruction/impulse tests at 44.1/48/96 kHz, mono, trims/fades, folder ordering, single undo/redo, save/reopen, cancel cleanup, playback callback zero overruns, and production UI/MCP integration.
- [x] Run complete P1 (44 passed, one allowed commercial-ARA2 pending, zero failed), all UI/MCP, PDC (only dynamic/isolated_dynamic exceptions), UI build and `git diff --check`. Update README, DEVELOPMENT, bridge/MCP docs/notices. Commit separate English changes only after all gates pass. No push or portable update.

### Final acceptance evidence — 2026-11-13

Both frozen numerical gates passed, including every original-checkpoint comparison (<0.5 dB), ten-mixture mean SDR thresholds, and zero native/reference offset. All nine integration groups and actual-inference cancellation/stale-source checks passed. Complete P1: 44 passed / 1 explicitly accepted commercial ARA2 pending / 0 failed; MCP 135 tests; PDC 46 cases with exactly the original two exceptions.

Full 60-second-source tasks retained continuous playback through publication: fast 171.359 seconds, 2.370 GiB peak; high 459.457 seconds, 6.276 GiB peak. Each completed 80 unrelated edits, zero callback overruns and zero capture overflows. The earlier 20-second playback observation is preserved separately and does not substitute for this gate.

Restored the default release and smoked both qualities, reconstruction, notices and hardware isolation. Archived the exact guarded executables, then archived evidence and removed 412 verified owned runtime directories (including reference venv/checkpoints/corpus), with no failures. Results: `.runtime/stems.json`, `.runtime/codex-briefs/scnet-stems.result.md`; source commits `cdc23dd`, `9b5f30e`. Protected UI files and portable release were unchanged; no push.

### Isolation and review

Every ordinary test host launch sets `AFM_DISABLE_HARDWARE_MIDI=1`, checks `audio.devices.hardwareMidiAllowed=false` before audio selection and verifies both physical counts stay zero. Outputs use only explicitly selected Virtual Audio Cable; no computer use, system install, protected UI edits or user-program shutdown.
