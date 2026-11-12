# Realtime latency investigation and stem separation implementation plan

> **For agentic workers:** Execute this plan inline, using executing-plans and verification-before-completion. The user's release gates take precedence over workflow defaults. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Diagnose release-host message-thread stalls, pass the unchanged realtime gates in a separate commit, then implement isolated local stem separation only after that commit.

**Architecture:** First compare unmodified release/test binaries and historical releases using the existing hosted audio device. Add opt-in, source-labelled wall-clock diagnostics with asynchronous output, distinguish task execution from dispatch waiting, and repair only causes supported by captured evidence. Extend the existing audio-side gain probe for faders and VCAs, retaining the end-to-end checks. Stem separation is a separately gated project using the existing jobs, worker process, model verification, folder and undo infrastructure.

**Tech Stack:** C++20, pinned Tracktion/JUCE, Windows QPC, Python native-host tests, React/TypeScript, CPU ONNX Runtime 1.23.2.

## Phase 0: evidence and regression boundary

- [x] Read `DEVELOPMENT.md`, `docs/bridge-protocol.md`, `docs/builtin-device-design.md`, `.runtime/codex-briefs/builtin-continue.md`, `src/LocalInference.cpp`, `src/Jobs.cpp`, `src/TrackFolders.*`, and the request/undo/probe implementations.
- [x] Verify clean checkout, HEAD `277fd13`, current processes and build flags. Store all new evidence under `.runtime/p2-realtime-gate/`; inventory pre-existing temporary directories.
- [x] Build the release host with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI`. This disables MIDI injection exactly as the default build does; use already-built production UI to avoid unauthorized package downloads.
- [x] Run `python tests/test_vca.py --only realtime --exe .runtime/p2-realtime-gate/head-release.exe` ten times. Archive each raw report, binary hash and exit code.
- [x] Build with `-SkipUI -BuiltinTests -TestMidi`; run the same ten unmodified tests and retain every result. Both initial variants passed 10/10; release/test combined maxima were 709/847 frames, so no build difference has yet been reproduced.
- [x] Create an owned worktree under `.runtime/p2-realtime-gate/history`, with independent local clones of the locked engine/JUCE sources and read-only junctions to the existing compiler/WebView SDK. Download no dependencies.
- [x] Build releases at `1577ce0`, `3960906`, `82adf0b`, `c622ce8`; compare ten runs per candidate. All four passed 10/10, with maxima 786, 829, 807 and 758 frames. No release/test difference or first-bad interval was reproduced; do not invent one.

## Phase 0: monitor and repair

**Files:** new `src/MessageThreadDiagnostics.h/.cpp`, `cmake/juce-message-thread-observer.patch`, `tests/test_message_thread_diagnostics.py`, `CMakeLists.txt`, `src/Main.cpp`; minimal scopes in `src/Jobs.cpp`, `src/Session.cpp`, `src/StateSync.cpp`, `src/WebHost.cpp`, `src/Autosave.cpp`, `src/MidiMapping.cpp`, `src/MidiControllers.cpp`, `src/AutomationModes.cpp`, `src/BuiltinAnalysis.cpp`, `src/BuiltinAnalysisDSP.cpp`, `src/Meters.cpp`, `src/ControlServer.cpp`, and `tests/RecordingTestDevice.cpp`. The JUCE patch covers every timer by concrete runtime type, callback-message dispatch and Windows message handling, including otherwise-unlabelled engine tasks.

- [x] Enable monitoring only when `AFM_MESSAGE_THREAD_TRACE` supplies an output path. Use scoped QPC measurements and fixed-size queue records; write reports from an owned worker thread. Capture tasks over 5 ms, all-source maxima and queue overflow. Include native command dispatch waiting separately from handler time.
- [x] Label session timers, state listeners, WebHost pushes, autosave, MIDI, MCU, automation, meters, EQ response, FFT/loudness, and test capture publication. Measure nested portions so an outer timer's delay can be attributed to the expensive operation.
- [x] Reproduce slow execution using the unmodified realtime tests and automated production-UI tests. The production closed-panel round 2 recorded `test.metrics_publish=78899.9 us`; round 10 recorded `test.capture_flush=24077.4 us`. All 20 original UI cases passed, so these are independent failures of the <10 ms periodic-work gate, not rewritten command-test outcomes. Nine preliminary headless traces never exceeded 10 ms per timer. A separate shared-QPC trace locates the 1/11 ms round-trip clusters in client connection establishment, not gain handling.
- [x] Update this plan with the measured cause and exact repair before changing behavior. `RecordingTestDevice::timerCallback` writes/flushes capture audio and serializes/atomically replaces metrics on the message thread. JUCE `TemporaryFile::overwriteTargetFileWithTemporary` additionally sleeps 100 ms per failed replacement, up to five attempts. These operations predate the tested P1 range. The original four Claude failures were not reproduced and their exact triggering operation remains unproven.

### Evidence-backed capture/publication repair

**Files:** `tests/RecordingTestDevice.h/.cpp`, new `tests/test_realtime_file_contention.py`.

- [x] Add an owned `juce::Thread` to the hosted test device. The existing audio SPSC queue has one consumer, moved from the message timer to this writer. Preserve its exact block format and capacity.
- [x] The message timer builds an immutable engine/clock snapshot and transfers it through a short mailbox lock. It performs no file reads, JSON serialization, file flushes or atomic renames. The writer takes ownership of that snapshot, drains/flushed capture audio, then publishes `capturedFrames` only after the corresponding bytes are available.
- [x] Move manual-MIDI trigger and output-route file polling to the same writer; share copied strings through the mailbox without holding the lock across I/O. The audio callback keeps its existing lock-free copy-only capture behavior.
- [x] Stop the high-resolution callback and timer before signalling/joining the writer; drain pending audio before destruction.
- [x] Reproduce blocked replacement on the frozen before binary by holding only the owned metrics file with delete sharing denied for 250 ms during the original 60 Hz realtime case. Require the before case to fail the unchanged gate and its message trace to attribute the delay. Require the repaired case to pass the same case under the same contention, with no dropped audio or overruns.
- [x] Repeat the original headless release fader/VCA cases ten times each and production panel open/closed ten times each. Retain every raw outcome and compare all timer traces against the original <10 ms periodic gate before proceeding to the clock migration.
- [x] Require release fader and VCA realtime cases each to pass ten consecutive runs with the original `<1600` frame, 40 ms, residual, sample-jump, callback-overrun and capture-overflow gates. Require monitored periodic tasks to remain below 10 ms. Apply the user's ten-repeat/independent-baseline rule to any incidental failure, keeping its original status.

## Phase 0: shared host clock

**Files:** `src/RealtimeLatencyProbe.*`, `src/VcaControls.cpp`, `src/Session.cpp`, `src/MidiMapping.cpp`, `tests/RecordingTestDevice.*`, `tests/realtime_latency.py`, `tests/test_fader_live.py`, `tests/test_vca.py`, and focused observer tests.

- [x] Extend the existing opt-in probe to the actual VCA gain processor as well as `VolumeAndPanPlugin`. Observe the value read by the processor at its first affected sample; the audio callback must allocate nothing, lock nothing and write no files.
- [x] Provide guarded hosted-device diagnostic access in release builds without exposing MIDI injection or creating MCP tools. Reject diagnostics during normal startup. Preserve the existing MIDI diagnostic contract.
- [x] Collect all 120 updates per round, requiring every record to be applied once, with no missing/coalesced/overflowed values. Use the existing acknowledgement plus deterministic phase-dither method for internal sampling; retain the original 60 Hz output stress case independently.
- [x] Run ten rounds for faders and ten for VCAs. Require median <= device block + 1 ms and nearest-rank p95 <= two device blocks. Repeat the full run twice consecutively, saving every per-update value and host block size.
- [x] Run focused observation/probe tests, complete fader/VCA suites, MIDI guard/latency regression, production UI checks, UI/MCP tests and applicable P1 checks. Record any unavailable acceptance separately.
- [x] Update `DEVELOPMENT.md`, `docs/bridge-protocol.md`, `docs/realtime-output-observation.md`, README and MCP documentation as applicable. Run `git diff --check`; commit Phase 0 alone only after its gates pass.

## Phase 1: separately planned after Phase 0 acceptance

Do not begin model downloads or stem implementation before the Phase 0 commit. Then write a concrete stem plan covering official Demucs MIT provenance and SHA-256, ONNX parity, externally implemented STFT/iSTFT, overlap/shift inference, high-quality zero-offset resampling, visible clip regions/fades/mono, float residual reconstruction, cancellation cleanup, one-step folder/clip transaction, persisted Assets, MCP and the new design-system dialog. Preserve the user's SDR thresholds and official-reference tolerance. Any quality gate failure stops submission for review without lowering thresholds. Finish with complete P1, UI/MCP and PDC regression, documentation/notices, separate English commits and cleanup of owned resources.
