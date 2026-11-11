# MIDI editing and tools implementation plan

> Execute inline with executing-plans and verification-before-completion. Keep the existing branch and workspace. Commit only after the requested acceptance and regression gates pass.

**Goal** Deliver the requested persistent MIDI editing, realtime arpeggiator, MCP surface and Chinese editor controls.

**Architecture** Store original timing on native note ValueTrees and editor/key settings in optional project/clip trees. Reuse the project groove library, native clip sequences, command transactions and MIDI processor infrastructure. Share the arpeggiator event scheduler between realtime processing and rendering.

**Stack** C++20, pinned Tracktion/JUCE, React/TypeScript, Python native-host integration tests and Node UI tests.

## First batch

- [x] Add `src/MidiTools.h` and `src/MidiTools.cpp`. Implement selected-note transforms in place using `MidiNote::setStartAndLength`, preserving controller and note metadata. Record the first timing before quantization. Cover straight/triplet/dotted grids, swing, strength, inside/outside capture, ends/lengths, seeded offsets and restore.
- [x] Reuse `Groove.cpp` capture for `midi.groove_extract`. Apply saved groove cell offsets through `midi.quantize` without changing the legacy grid/strength defaults.
- [x] Add `project.key` and `midi.scale_quantize`. Use the existing scale intervals, lower pitch on equal-distance ties and the full MIDI range. Save project defaults, optional clip overrides and reference-track settings. Include snapshots in `Snapshot.cpp` and types in `ui/src/bridge/types.ts`.
- [x] Extend `CommandsClips.cpp` with MIDI merge and range splitting. Expand `getSequenceLooped()`, retain event state, shift all source coordinates and original timing, preserve silence between clips and coalesce fragments carrying split provenance.
- [x] Add `ui/src/lib/midiTools.ts` for scale row mapping and readonly reference-note projection. Add `ui/src/components/MidiTools.tsx` for tool parameters and shared arrangement/editor menus. Integrate native quantization, scale fold/snap, reference tracks and editable clip switching in `PianoRoll.tsx` and scale-aware entry in `Steps.tsx`.
- [x] Keep Q and S. Reserve Ctrl+Alt combinations for the tools dialog and scale/reference controls after auditing existing handlers. Keep right-click note deletion and open the tools menu from empty grid space.
- [x] Add typed MCP parameters and tools in `ai/mcp_server.py` and model definitions. Preserve existing `quantize(clip_id, grid, strength)` callers.
- [x] Create `tests/test_midi_tools.py` with hand-computed quantization cases, two-pass restore, groove error <= 1/960 beat, all roots/scales, persistence, rejection atomicity, undo/redo and sample-exact merge/split render comparisons. Write `.runtime/midi-tools.json` even on failure. Add `ui/tests/midi-tools.mjs` to exercise production scale/reference helpers and editor/menu entry points.

## Second batch

- [x] Extend the same native transform command with seeded humanize, legato/fixed length, velocity ramp/compression/expansion and strum. Bound edits to clip and same-pitch neighbours. Add native tests with independent expected values and seed repetition.
- [x] Add `src/Arpeggiator.h` and `src/Arpeggiator.cpp`. Follow the internal MIDI plugin registration pattern in `RackZones.cpp`. Use a bounded event scheduler, zero latency and pre-instrument placement. Implement all six modes, beat/free rate, triplet/dotted rate, gate, octave, swing, latch, clock sync and original/fixed velocity.
- [x] Add `arp.set` and `arp.render`, project snapshots, shared tool controls and MCP tools. Render through the same scheduling code used by realtime processing. Test event timing at sample resolution, tempo changes, modes, persistence, history and realtime/render PCM equality.

## Verification and documentation

- [x] Build with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1`, inspect native and UI outcomes, and use `-TestMidi` for the required MIDI injection regressions.
- [x] Run `python tests/test_midi_tools.py`, `node ui/tests/midi-tools.mjs`, every existing `ui/tests/*.mjs`, and `python -m unittest discover -s ai -p test_*.py`.
- [x] Run every user-listed regression. Check the PDC case set and allow only `dynamic` and `isolated_dynamic` failures. Record executable SHA-256, commands, exit codes, logs and coverage in `.runtime/midi-tools.json`.
- [x] Update `docs/bridge-protocol.md`, `DEVELOPMENT.md`, `README.md` and `ai/README.md` with actual parameter semantics, storage, shortcuts and observed results.
- [x] Resolve the previous failed gates in the continuation below. `git diff --check` and both engine patch reverse checks pass.

## Previous gate result

Six feature groups pass. All 29 regression groups ran, with 27 passing. VCA realtime fails the existing <1600-frame request-duration assertion. MIDI Learn median is 14.5 ms against fader median 11.75 ms and the allowed +1 ms. PDC completes 31 cases with only the allowed dynamic and isolated_dynamic failures. Eight UI suites and 117 MCP tests pass. The current native hash and complete evidence are in `.runtime/midi-tools.json`. Stopped audition at later tempo-map positions remains a source-review follow-up.

## Continuation

- [x] Build detached `3960906` in `.runtime/midi-baseline-3960906` with independent engine/JUCE sources and guarded MIDI injection. Preserve the previous report and binary hash.
- [x] Alternate baseline/current VCA realtime and MIDI/fader pairs for ten rounds each, serially without builds. Keep all measurements, failures and system busy time in `.runtime/midi-realtime-comparison.json`. Diagnose version-specific changes or document shared environmental behaviour. Retain the original thresholds.
- [x] Reproduce stopped arpeggiator audition at beats 24 and 32 after a 120 to 60 BPM change at beat 16. Require exact 12000-sample pulses and 6000-sample gates at 48 kHz, unchanged stopped transport and correct first grid timing. Correct the stopped clock and verify red/green evidence.
- [x] Verify optional/disabled arpeggiators add no scheduler work to inactive tracks, including persistence and undo/redo.
- [x] Run the full feature acceptance, listed native regressions, UI and MCP suites against the final build. Record the allowed PDC failures separately.
- [x] Document the agreed copied-instrument-track print operation with source-clip muting and single-step undo, regression causes, measured gates and coverage limits.
- [x] Validate and commit the editing batch, then the arpeggiator/humanize/tools batch with English messages. Remove the worktree created in this continuation and write the Chinese result with both hashes in `.runtime/codex-briefs/midi-tools.result.md`.

## Final verification

Default and guarded-test builds pass all six feature groups. All 29 regression groups pass after MIDI realtime succeeds in two consecutive ten-pair replays. Both original alternating comparison campaigns and the initial full-run failure are retained. Final MIDI/fader medians are 10.5/13.5 ms under the original fader-plus-1-ms gate. Final VCA maximum request round trip is 629 frames under 1600. All eight UI suites and 117 MCP tests pass. PDC completes 31 cases with the specified dynamic and isolated_dynamic failures. Stopped audition note-on/off times at beats 24 and 32 match the expected samples after the tempo change at beat 16.

The staged first-batch tree was independently built and passed four feature groups, native synchronization, all eight UI suites and 117 MCP tests before committing. The temporary baseline worktree was removed after this validation. The original VCA spike's exact scheduling source, physical devices, further realtime rates/block sizes, commercial-instrument printing equality and manual visual/listening checks remain unverified.
