# Plugin isolation phase 0 implementation plan

> **For agentic workers:** Execute inline with verification checkpoints. This task is explicitly authorized in AIForMusic-Dev; do not touch the portable installation or user projects.

**Goal:** Measure Windows IPC feasibility and exercise real VST3 control, audio, faults and owned editor windows without changing playback.

**Architecture:** A separate `AFMIsolationProbe` JUCE console target owns parent/child modes. Win32 shared memory and events carry audio; length-prefixed JSON over a separate named pipe carries control. Reusable transport stays independent of Tracktion. Python orchestrates bounded experiments and writes incremental raw JSON.

**Tech Stack:** C++20, pinned JUCE, Win32/MMCSS, Python standard library.

- [x] Read design and DEVELOPMENT.md; commit the unchanged design alone.
- [x] Add `tests/isolation/Transport.h` for shared layout, RAII handles, child jobs, QPC timing, event/spin waits and CPU accounting.
- [x] Add `tests/isolation/Probe.cpp` for matrix workers, parallel graph simulation, synthetic processing, faults and JSON results. Add standalone CMake target and build helper; run the required full build.
- [x] Add `tests/isolation/PluginProbe.cpp` for JUCE VST3 metadata, parameter callbacks, state restore, MIDI/audio comparison and short owned-window checks through Win32 queries.
- [x] Add `scripts/measure-isolation.py`: full matrix at >=30 seconds of audio per instance, checkpoints, finite CPU burners, fault/plugin suites, subprocess deadlines and cleanup. Validate smoke results before full run.
- [x] Run all experiments, inspect sample counts, MMCSS failures, CPU units, output parity, fault overshoot and child cleanup. Preserve uncensored tails and failures in `.runtime/isolation-phase0.json`.
- [x] Write `docs/plugin-isolation-phase0.md` with reproducible commands, complete result tables, gate decision, protocol and phase 1 changes. Verify source diff, report consistency and clean process inventory; commit code and report separately with English messages.

Verification commands: `powershell -ExecutionPolicy Bypass -File scripts/build.ps1`; `powershell -ExecutionPolicy Bypass -File scripts/build-isolation-probe.ps1`; `python scripts/measure-isolation.py --smoke`; `python scripts/measure-isolation.py`. Expected: successful builds, structured machine data, all combinations represented, no orphaned probe processes. Passing the latency gate is an experimental outcome, not a test assumption.
