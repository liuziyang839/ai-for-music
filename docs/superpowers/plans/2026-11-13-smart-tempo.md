# Smart Tempo Implementation Plan

> **For agentic workers:** Use executing-plans to implement this plan task-by-task in this isolated worktree. Steps use checkbox syntax for tracking.

**Goal** Implement variable beat tracking for audio and MIDI, reversible tempo adaptation and Warp conforming, and the Chinese clip dialog.

**Architecture** Reuse analysis child processes and their cancellation/progress protocol. Store manually corrected curves on clips through the Edit UndoManager. Apply piecewise constant tempo intervals so each detected beat has an exact integrated time. Preserve source playback and explicitly remap MIDI events when retaining absolute time.

**Tech Stack** C++20, JUCE/Tracktion, React/TypeScript, Python synthetic acceptance scripts.

### Task 1 — Native detection

Files `src/SmartTempoDSP.cpp`, `src/SmartTempo.h`, `src/AnalysisDSP.cpp`, `src/AnalysisWorker.cpp`, `CMakeLists.txt`.

- [x] Build a millisecond onset envelope, refine onset edges, and use interval-state dynamic programming with a tempo-change penalty.
- [x] Emit `beats`, `downbeatIndex`, `beatsPerBar`, `beatUnit`, confidence, and worker timing for both audio samples and MIDI onset events.
- [x] Run `python tests/test_smart_tempo.py --section detection` against independently synthesized constant, accelerating, slowing, rubato, step and swung performances.

### Task 2 — Edit integration

Files `src/SmartTempo.cpp`, `src/Session.h`, `src/Session.cpp`, `src/Commands.cpp`, `src/CommandsRecording.cpp`.

- [x] Add `tempo.detect_curve`, `tempo.get_curve`, `tempo.set_curve`, `tempo.adapt_to_clip`, `tempo.conform_clip`, and `tempo.settings` through the existing request transaction boundary.
- [x] Validate project/source identity before publishing or applying a curve. Store corrections using undoable ValueTree children.
- [x] Retain source and other clip absolute times by default, including MIDI notes/controllers. Use the existing edit remapper for the explicit bars option, restoring the analyzed source's absolute performance.
- [x] Generate Warp anchors from every beat for audio conforming and map MIDI note/controller positions piecewise to the project grid.
- [x] Queue optional post-recording analysis with a persisted default-off setting.
- [x] Run `python tests/test_smart_tempo.py --section editing` for rejected/stale inputs, default and bars policies, rendered PCM, undo/redo and project reopening.

### Task 3 — UI and MCP

Files `ui/src/components/SmartTempo.tsx`, `ui/src/components/smart-tempo.css`, `ui/src/components/Arranger.tsx`, `ui/src/components/Settings.tsx`, `ui/src/App.tsx`, `ai/mcp_server.py`.

- [x] Add the clip context entry and design-system dialog, progress/cancel/error feedback, draggable beats and first-downbeat correction.
- [x] List affected clips and default the content policy to absolute time before adapting.
- [x] Register the three requested dotted MCP tool names with validated typed inputs and explicit application tools.
- [x] Run `npm.cmd run build` and the production UI harness, then MCP schema and native command checks.

### Task 4 — Acceptance and delivery

Files `tests/test_smart_tempo.py`, `tests/smart_tempo_ui_harness.ts`, `docs/bridge-protocol.md`, `DEVELOPMENT.md`.

- [x] Generate every fixture in the script using the native synthetic drum kit and piano-like synthesis. Score all reference beats and downbeats without dropping missing/extra detections.
- [x] Acquire the repository-global exclusive `realtime.lock` before all elapsed-time and callback checks. Record raw measurements and failures in `.runtime/smart-tempo.json`.
- [x] Run Smart Tempo acceptance, tempo-map/Warp/groove regressions, UI build and MCP checks. Keep all requested thresholds unchanged.
- [x] Run `git diff --check`, inspect scoped changes and commit on `lane/smart-tempo` after the gates pass. Report hashes, measured results, design decisions and real-recording verification status in Chinese.
