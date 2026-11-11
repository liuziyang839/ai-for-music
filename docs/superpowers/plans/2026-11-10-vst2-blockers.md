# VST2 Blockers and Migration Implementation Plan

**Goal:** Repair stage A before permitting stage B, using only x64 private test sessions.
**Architecture:** Retain JUCE loading and the existing isolation protocol. Diagnose scanner crashes before changing callbacks; protect accepted recovery checkpoints. Catalog filtering must never change saved plugin identities.
**Tech Stack:** C++20, JUCE 9, Tracktion, Python, React.

- [x] Diagnose all installed Valhalla scanners with process exit/module/opcode evidence; repair the loader and rebuild with scripts/build.ps1.
- [x] Repair VST2 rejected-state classification in src/PluginHost.cpp/JUCE adapter, validate using tests/test_vst2.py fixture.
- [x] Add UID-first and normalized vendor/name catalog filtering in src/Commands.cpp and persisted showAllFormats preference in native/UI/MCP settings; validate Serum and saved VST2 loads.
- [x] Extend tests/test_vst2.py with repeated state serialization and deterministic waveform comparisons in both execution modes. Keep non-deterministic results explicitly unresolved.
- [x] Run the full stage A gate and required regressions. Stop and report if any mandatory gate remains unproven.
- [x] Only after A passes: implement Ildaeil state extraction, replacement with stable identity/automation, undo, menu and MCP; verify a project copy with render/undo/reopen.
- [x] Compare ai/test_mcp_tools.py at ed750e9 in a private worktree, fix simple existing defects, retain evidence.
- [x] Synchronize docs/vst2-hosting.md, DEVELOPMENT.md, README.md, docs/bridge-protocol.md, and commit logical verified changes in English.

Evidence and acceptance limits are recorded in docs/vst2-hosting.md and the runtime JSON reports. Room is a proven entry-only binary failure; Omnisphere hidden-state continuity and cross-index automation remain explicitly unverified.

Final gates: phase A and focused phase B pass on 4c44aca8; full regressions pass except the two existing dynamic PDC cases. No owned host or Carla subprocess remains.
