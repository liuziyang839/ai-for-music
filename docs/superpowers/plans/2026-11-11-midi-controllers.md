# MIDI Learn and Controllers Implementation Plan

> **For agentic workers:** Use the writing-plans and executing-plans workflows task by task. The user's phase gates control commits and progression. Execute inline in the authorized development checkout.

**Goal:** Add project/global MIDI Learn and MCU controllers without changing unmapped MIDI recording or opening hardware in tests.

**Architecture:** Filter enabled MIDI input before keyboard state, aggregate routing, monitoring and recording. Parse source messages on the input callback, publish the atomic DSP override directly, and replay source-time automation/undo events into the existing resolved `parameter.live` gestures. Store stable target identifiers rather than owning removed targets; rebind after structure/undo/focus changes. Keep controller output separate from track MIDI output.

**Tech Stack:** C++20, pinned Tracktion/JUCE, React/TypeScript, Python integration tests and MCP SDK.

**Execution status:** Stage A passed: acceptance 10/10, regressions 21/21 (only the two allowed PDC failures), baseline/draft/final targets 10/10 each, default injection guards passed. MIDI/fader medians both 13.25 ms. Preserve add-marker Ctrl+M; mapping mode uses Ctrl+Shift+M. Compare `1577ce0` and the draft/fix with ten `targets` runs each. Replace queued sound updates with callback-side atomic live publication while replaying timestamped automation/undo on the message thread. Measure ten alternating MIDI/fader pairs: MIDI median <= fader median + 1 ms, retaining every pair and its difference. Only commit A after all acceptance/regression groups pass, then implement and gate B.

## Stage A

### 1. Input boundary and test fixture

Files: `cmake/tracktion-midi-mapping.patch`, `CMakeLists.txt`, `src/Session.h`, `src/Session.cpp`, `src/Main.cpp`, `tests/RecordingTestDevice.cpp`, `tests/test_v3.py`.

- [x] Add a default-no-op `EngineBehaviour::consumeIncomingMidiMessage(MidiInputDevice&, const juce::MidiMessage&)` before native delivery. Return immediately when consumed.
- [x] Register the session's mapping handler without opening any device. Inspect `isEnabled()` at the input boundary.
- [x] Require all three flags `--headless --test-inputs --test-midi` for injection/capture. Reject `test.midi.*` in normal startup. Inject on the hosted callback, preserving order and routing unconsumed messages into the native recorder.
- [x] Run a negative fixture check against the baseline executable: `python tests/test_midi_learn.py --only guard` must reject the missing feature rather than silently pass.

### 2. Source parsing and mapping lifecycle

Files: `src/MidiMapping.h`, `src/MidiMapping.cpp`, `src/Commands.cpp`, `src/StateSync.cpp`.

- [x] Implement source schema `{device,channel,type,number,encoding}` with channel 1–16, CC/note 0–127 and NRPN 0–16383; support `cc`, `cc14`, `nrpn`, `pitch`, `pressure`, `note`.
- [x] Decode CC14 as `(msb << 7) | lsb`; NRPN uses 99/98 selection and 6/38 data entry, with state per device/channel. Do not treat different channels or ports as one source.
- [x] Learn a short movement burst and classify absolute, two's complement, offset-64 and sign-magnitude; retain manual encoding editing for ambiguous physical patterns.
- [x] Add `midi_map.list/create/update/delete/learn/set_enabled`, with validated complete replacements before writes. Project entries live in `AFM_MIDI_MAPS`; globals in private engine preferences. Resolve project priority by source, highlight overlaps, keep missing targets as visible rows.
- [x] Verify parser, learning, priority, disabled ports, malformed requests, retry, project save/reopen and target deletion/undo in `tests/test_midi_learn.py`.

### 3. Gesture delivery and target behavior

Files: `src/MidiMapping.cpp`, `src/Session.cpp`, `src/Session.h`.

- [x] Use `parameter.live` targets for gain/pan/send/plugin/macro/VCA/master, and normal command transactions for mute/solo/arm/transport/markers.
- [x] Cache target resolution outside per-message parameter enumeration; publish accepted values directly from MIDI callbacks through an atomic live setter. Queue source-time events for message-thread automation and undo, with explicit overflow diagnostics.
- [x] Default to pickup. Compare transformed hardware against current target; accept crossing and display direction. Implement jump, anchored scaling, bounds, inversion and linear/log curves.
- [x] Begin on the first changing accepted value, end after 500 ms unchanged (configurable), and close gestures on focus/target/project changes. Use existing automation recording/undo policy.
- [x] Implement focus macro 1–8, volume/pan/send 1–2 and selected-plugin parameter 1–8. UI selection publishes focus without musical undo.
- [x] Verify one-step undo, Touch timeout curve boundaries, Latch/Write continuity, swallowed/forwarded recorded CC, VST2 and isolated VST3 parameter control.
- [x] Measure captured sine output using the same frame clock, level residuals and adjacent-sample threshold as `tests/test_fader_live.py`; compare latency against a fresh fader run.

### 4. Chinese UI and MCP

Files: `ui/src/components/MidiMapping.tsx`, `ui/src/lib/midiMapping.ts`, controls/mixer/inspector/devices/routing/macros/toolbar/settings/app integration, `ai/mcp_server.py`, `ai/tool_models.py`, `ai/test_mcp_tools.py`, `ui/tests/midi-mapping.mjs`.

- [x] Give continuous controls a target attribute and context action “MIDI 学习”. Annotate buttons and markers with their command targets.
- [x] Preserve add-marker Ctrl+M; add Ctrl+Shift+M and toolbar “映射模式”, clickable highlighted controls, CC labels and “等待接管” arrows. Keep ordinary gestures out of mapping clicks.
- [x] Add settings mapping editor for sources, targets, ranges, encoding, pickup/jump/scaling, curves, invert, consume/forward, enable/delete and save-as-global. Include focused targets and learning cancel.
- [x] Expose the six requested dotted MCP tool names with bounded structured input and standard revision handling.
- [x] Build UI and run all UI/MCP tests.

### 5. Stage A gate and commit

Files: `tests/test_midi_learn.py`, `tests/run_midi_regressions.py`, `.runtime/midi-learn.json`, `docs/bridge-protocol.md`, `DEVELOPMENT.md`, `README.md`, `ai/README.md`.

- [x] Synchronize protocol, lifecycle, ambiguity policy, real-time limits, test-only guard and MCP documentation.
- [x] Run `powershell -ExecutionPolicy Bypass -File scripts/build.ps1` and `python tests/test_midi_learn.py`. Report every case and executable SHA-256.
- [x] Run all requested isolation/sync/command/WebHost/fader/automation/folder/VCA/basic/VST2/PDC/UI/MCP regressions. PDC permits only the existing `dynamic` and `isolated_dynamic` failures; never suppress others.
- [x] If any gate fails, stop and report without committing or starting Stage B. Otherwise run `git diff --check`, inspect changes and commit in logical English commits.

## Stage B (only after Stage A passes)

**Current verification:** Final B passes MCU/templates 9/9, Stage A replay 10/10 and all 23 regression groups (the original 22 plus deterministic output-observation tests). MIDI/fader medians are 13.25/14.5 ms. PDC completes 31 cases with only the two allowed dynamic failures. Default-OFF and normal-startup guards pass. The previous VCA failure was proved to be an existing RMS observation defect using its retained audio: actual matching occurs after 12.646 ms. A/B natural repeats pass 10/10 each; controlled sender pauses reproduce the old defect on both builds. Corrected final B passes natural and controlled repeats 10/10 each. The 40 ms gate and independent audio checks remain unchanged. The owned comparison worktree has been removed. Evidence: `.runtime/midi-learn.json` and `docs/realtime-output-observation.md`.

### 6. Controller templates and MCU

Files: `src/MidiControllers.h`, `src/MidiControllers.cpp`, `src/MidiMapping.cpp`, `src/Meters.h`, `src/Meters.cpp`, controller settings component.

- [x] Add editable global presets for generic eight knobs plus transport and generic eight faders. Use focus targets and explicit port selection.
- [x] Configure multiple MCU input/output pairs, reject duplicate inputs, maintain a shared bank plus per-unit eight-strip offsets.
- [x] Decode pitch-wheel channel faders, CC16–23 V-Pots, record/solo/mute/select notes, bank/channel navigation, transport and CC60 jog. Handle touch notes104–112 with real begin/end and suppress motor feedback while touched.
- [x] Emit pitch-wheel motors, note LEDs, `F0 00 00 66 14/15 12 <offset> <ASCII> F7` LCD and channel-pressure meters; cache output and bound refresh traffic. Enable real output ports only after explicit controller configuration.
- [x] Capture controller output in private test mode without opening physical MIDI outputs.

### 7. Stage B gate and commit

Files: `tests/test_mcu.py`, `.runtime/midi-learn.json`, same documentation files.

- [x] Assert exact output bytes, fader/pot/buttons/bank/jog actions, touch automation, two-device 16-channel bank changes, removal/hotplug and malformed configuration handling.
- [x] Rebuild and run Stage A and Stage B acceptance plus the full requested regression list again.
- [x] Stop without commits on failure. On success run `git diff --check` and create logical English commits. No push, history rewrite, portable deployment, physical-device tests or user-process cleanup.
- [x] Report Chinese design notes, deviations with reasons, gate results, hashes, tests and unverified real hardware.
