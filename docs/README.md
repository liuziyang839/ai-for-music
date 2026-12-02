# Documentation Index

Technical design notes, native bridge specifications, evaluation reports, and research roadmaps for **AI for Music**.

---

## Core Architecture & Protocols

- **[Development & Engineering Guide](../DEVELOPMENT.md)** — Build setup, native/WebView2 architecture, project format, subsystem notes, and regression workflow.
- **[Native Bridge Protocol](bridge-protocol.md)** — Typed JSON command schemas, revision/idempotency rules, and incremental state sync (`session.sync`).
- **[MCP Server Reference](../ai/README.md)** — Setup, musical unit conventions, concurrency/undo behavior, and structured MCP tool reference.
- **[Regression Infrastructure](regressions.md)** — Sandboxed parallel/realtime test runner (`tests/run_regressions.py`), hardware isolation guards, and latency gates.

---

## Real-Time Audio, Plugins & Engine Reliability

- **[Plugin Process Isolation](plugin-isolation.md)** — Five isolation modes, MMCSS audio worker IPC, crash recovery, and state restoration ([Phase 0](plugin-isolation-phase0.md) · [Phase 1 Gate](plugin-isolation-phase1-gate.md) · [Phase 1 Verification](plugin-isolation-phase1-verification.md)).
- **[Full-Path Latency Compensation (PDC)](latency-compensation.md)** — Deterministic pulse alignment across inserts, folders, sends, sidechains, multi-out instruments, and stems.
- **[Native VST2 Hosting](vst2-hosting.md)** — 64-bit VST2 hosting via GPL compatibility headers and reversible migration from wrapper states.
- **[Project Hub & Lifecycle Safety](project-hub.md)** — Full-window project browser, templates, version rotation, asset collection, and verified archive `.zip` export.
- **[Diagnostics & Sync](message-thread-diagnostics.md)** — Message-thread latency tracing, [Incremental Sync Benchmarks](sync-benchmark-results.md), [Realtime Output Observation](realtime-output-observation.md), and [Project Switch Crash Analysis](project-switch-crash.md).

---

## Editing, Notation & Built-In DSP Subsystems

- **[DAW Workflows](daw-workflows.md)** — Core arrangement, recording, comping, routing, and editing workflows.
- **[Non-Destructive Sample Editor](sample-editor.md)** — Render-space selections, zero-crossing snap, LUFS normalization, and offline track-device rendering.
- **[Full Score & Part Engraving](score-pages.md)** — Project-wide score layout, transposing instruments, CJK font glyph extraction, vector PDF, and MusicXML 4.0 export.
- **[Real-Time Pitch Tune](pitch-tune.md)** — Low-latency insert vocal pitch correction with scale/chord/MIDI-track targeting and formant preservation.
- **[Vocal Pitch Editing & ARA2](vocal-pitch-editing.md)** — TD-PSOLA / Rubber Band offline vocal blob editing and Celemony ARA 2.3.0 host integration ([ARA Render Diagnostics](ara-render-resource-diagnostics.md)).
- **[Built-In Devices](builtin-device-design.md)** — Sampler, 808/909 Drum Machine, 8-band Spectral EQ, Multiband Dynamics, True-Peak Limiter, Gate, ADAA Saturator, and EBU Tech 3341 LUFS/Spectrum meters.
- **[Sample Library & Accompaniment](sample-library.md)** — Local sample indexing, BPM/key classification, and [Style Accompaniment Patterns](accomp-patterns.md).

---

## Music AI, Analysis & Roadmaps

- **[Audio Analysis](audio-analysis.md)** — Isolated ONNX inference for audio-to-MIDI (`Basic Pitch` with short-note & harmonic-suppression tuning), tempo, and key detection.
- **[Stem Separation](stem-separation.md)** — Multi-tier background separation (`SCNet`, `SCNet-large`, and optional `Kim Mel-Band RoFormer`) and [Performance Evaluation](stem-performance-attempt.md).
- **[AI Session Players](ai-players.md)** — Deterministic rule-based Drummer, Bassist, and Keyboardist engines across 8 musical styles.
- **[Chord Statistics & Assistant](chord-stats.md)** — Pitch-normalized multi-genre progression transition tables ([Corpus Research](chord-stats-research.md) · [Chord Assistant Roadmap](chord-assistant-roadmap.md)).
- **[Project Roadmap](roadmap-2026-11-personal.md)** & **[Literature / Gap Surveys](research/README.md)** — Milestone tracking and surveys on controllable music AI, MIR, and modern DAW design.
