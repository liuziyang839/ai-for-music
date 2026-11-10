# Incremental session synchronization implementation plan

**Goal:** Make idle synchronization constant-time and editing proportional to dirty entities, retaining the complete MCP snapshot.

**Architecture:** Observe the Edit ValueTree and non-tree change sources. Cache track metadata and individual clips, send revisioned entity patches, and reconcile unchanged references in Zustand. Keep transport telemetry separate.

**Tech stack:** C++20, Tracktion/JUCE ValueTree, React 18, Zustand, Python native WebView integration tests.

## Execution checklist

- [x] Add cumulative pushState timing counters exposed by `afm_sync_stats`. Build the unchanged algorithm and run `python tests/sync_benchmark.py --label before` at 34/542/21680, 100/2500/100000, and 200/5000/200000 tracks/clips/notes. Preserve the instrumented baseline executable under `.runtime`.
- [x] Extract `describeTrack` and `snapshotHeader` from Snapshot.cpp. Register/detach Edit ValueTree and UndoManager/device listeners at project lifecycle boundaries. Classify tree changes by clip/track ancestor; invalidate global derived fields on global changes. Track structural membership, deletion, per-entity versions and a separate stream revision.
- [x] Implement `session.sync` for initial/recovery full state and revision-contiguous patches; integrate WebHost push and command completion. Preserve `session.get`, command revision, undo and MCP semantics. Build with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1` and run native regressions before committing native and protocol changes separately.
- [x] Add pure frontend reconciliation/patch application, revision-gap fallback and serialized refresh. Remove native post-command full pulls. Preserve track/clip identities, memoize track headers and mixer strips, and narrow editor selectors. Check all note consumers before deciding whether to separate MIDI data; document the decision.
- [x] Run repeatable browser benchmarks against baseline and changed executables, test entity identity and recovery, run `tests/test_webhost.py`, `tests/test_commands_v2.py`, `tests/integration.py`. Copy Project-4-01 under `.runtime`, test edits/playback/undo/redo and compare reconstructed browser state against session.get. Record limitations and evidence in `.runtime/sync-benchmark.json`.
- [x] Review `git diff --check`, build/test evidence and commit in logical English-named commits. Report hashes, measurements and unverified cases in Chinese. Never modify original projects or QA portable application; never push.

Validation hardening: the production-App test exposed an early-handshake/page-completion race; navigation now resets before loading and preserves the successful handshake. Both device managers are observed, inherited articulation/pattern references are invalidated, and project-capacity guards consistently allow 512 tracks. The final benchmark used the built executable after these changes.
