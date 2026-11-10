# Plugin isolation phase 1 implementation plan

> Execute inline, with verification checkpoints. The user has authorized implementation and commits.

**Goal:** Measure isolation in the actual hosted Tracktion playback graph before enabling product features.
**Architecture:** An explicit development-only gate flag installs a factory for a designated synthetic stereo effect. Local and remote processors execute the phase 0 DSP. Each remote instance owns a child generation; all graph branches share the callback deadline. A paced hosted callback records raw distributions and output continuity.
**Tech Stack:** C++20, JUCE, Tracktion, Win32 mapping/events/QPC/MMCSS, Python.

- [ ] Add `src/RemotePluginInstance.*`: designated test effect, proxy, child entry point, shared callback deadline, bounded wait and generation quarantine. Keep the normal factory for every other description.
- [ ] Add `tests/isolation/EngineGate.*`: build 35x3 and 100x1 graphs; hosted device at 48 kHz; 256/512 frames, QPC-paced MMCSS callbacks, preallocated timing storage, CPU/memory and continuity counters. No physical devices.
- [ ] Wire explicit `--headless --test-inputs --isolation-gate <config>` and `--plugin-host <slot>` in Main.cpp and CMake.
- [ ] Build with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1`; run a short smoke and check actual processor call counts, live child count, output and cleanup before committing transport/harness.
- [ ] Add Python runner for eight sequential 600-second measurements with per-run checkpoints and executable hash. Preserve raw data in `.runtime/isolation-phase1-gate.json` and report in `docs/plugin-isolation-phase1-gate.md`.
- [ ] Require remote p99.9 <= half block duration and no more callback overruns than its matched local run. Reject missing data or DSP bypass. Update README, DEVELOPMENT.md and design status; commit results.
- [ ] If any gate fails, stop and document measured limitations and possible remedies. Only if all pass, implement the separately specified product functionality and full fault/real-plugin acceptance suite.
