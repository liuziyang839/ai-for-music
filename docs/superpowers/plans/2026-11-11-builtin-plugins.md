# Built-in plugins implementation plan

The implementation follows the user's sequential A, B and C acceptance gates. Execute in this session. A failed stage gate stops subsequent stages and commits. Keep the existing plugin IDs, saved projects and DrumRack legacy rendering path compatible.

The resumed work starts with the uncommitted stage A draft at `82adf0b`. The earlier run stopped at 19.467 dB tape alias improvement. Keep its raw reports and repair A before B or C. The user accepts the application-internal React floating panels and requires the complete plugin wrapper CPU cost, dry/wet alignment and continuous-play latency switching evidence.

## Stage A repair sequence

- [x] Inspect the complete draft diff, original requirements, prior results, production DSP and test harness. Continue in the explicitly requested workspace and existing feature branch.
- [x] In `src/BuiltinDynamicsDSP.*`, use first-order ADAA with analytic primitives for all five oversampled nonlinear curves. Complete its half-frame group delay with symmetric padding to exactly one base-rate sample and include that sample in dry delay and PDC. Leave the zero-oversampling transfer function sample exact and zero latency.
- [x] Replace limiter absolute-convolution bounds with actual BS.1770-4 four-phase FIR peaks in the lookahead path; distribute peak constraints to the FIR window and smooth release. Test original ceiling cases and generated multitone/noise and transient drum loops: TP ceiling +0.1 dB and mean extra reduction <=0.5 dB.
- [x] Extend `tests/test_builtin_dynamics.py`: all five curves, 44.1/48 kHz, +12/+24/+36 dB at exactly 8000 Hz. At 48 kHz use a phase-axis DFT to separate folded harmonics that coincide with in-band harmonics. Retain the original coherent FFT at 44.1 kHz and all remaining formula/auto-gain/latency branches.
- [x] Verify the actual wet path and 50% mix with an impulse response and frequency-domain cancellation measurement. Require <0.1 dB cancellation through 20 kHz (or 0.45*sampleRate).
- [x] Add `tests/BuiltinHostBenchmark.*` and a private headless CLI entry point in `src/Main.cpp`. Measure `te::Plugin::applyToBufferWithAutomation` at 48 kHz/128 frames, including value dispatch, copies and telemetry. Pair with the exact DSP on identical input and require sample-identical output.
- [x] Crossfade changing delay taps/oversampling paths for 5 ms without clearing the dry history. Capture continuous playback through the real synthetic hosted device; record transitions, sample discontinuities, graph latency, stable alignment and callback overruns. Document the known asynchronous PDC transition limitation.
- [x] Build using `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -BuiltinTests -TestMidi`; after the build ends, run acceptance and all listed regressions serially. Record commands, hashes, failures and all results. Synchronize docs and run `git diff --check` before the A commit. Only then start B; apply the same complete-gate/complete-regression/commit boundary to B and C.

## Realtime gate continuation

- [x] Preserve the original failed report as `.runtime/builtin-A-before-realtime-policy.json`.
- [x] Keep all timing thresholds and add structured measured values, quantiles, slowest updates and failure diagnostics to fader/VCA/MIDI reports.
- [x] Repeat the fader realtime case ten times with the same stage A executable. All ten pass.
- [x] Build detached HEAD `82adf0b` in `.runtime/builtin-head-82adf0b` with independent engine/JUCE sources. Run baseline and current alternately ten times each, without builds or heavy work alongside them.
- [x] Require current 10/10, median difference at most 1 ms and current p95 at most baseline p95 + 2 ms before classifying the original failure as environmental.
- [x] Re-run A acceptance and full regressions, retain every failure and apply the same comparison procedure to any further realtime failure. Commit A in logical English commits after the complete gate.
- [x] Execute the B gate and stop at its true-peak precision failure. Preserve the draft and every raw attempt.
- [ ] Execute C after B passes.
- [x] Remove this continuation's worktree and verify the remaining worktree inventory.
- [x] Write the Chinese summary, commit hashes, CPU timings, failures and unverified coverage.

The earlier resumed run passed 13/13 feature groups and stopped at the fader round-trip assertion. Its complete raw report is preserved. This continuation applies the user's explicit realtime retry policy, retains every new failure and accepts the environmental failures only after the required current-build repeats and independent-baseline comparisons. All 13 feature groups and 27 regression groups satisfy the A gate under that policy.

## Architecture

Register new `te::Plugin` types through the same engine plugin manager as DrumRack. Use JUCE DSP processors with preallocated audio state, attached `AutomatableParameter` values and the host's existing live parameter, automation, undo, preset and routing entry points. React renders embedded device controls and detachable panels. Audio-to-UI measurements use bounded single-producer/single-consumer buffers, drained on the message thread.

## Stage A

- [x] Read the development, bridge and latency documents and the existing drum, meter, preset, plugin and routing implementation.
- [x] Add `src/BuiltinDynamicsDSP.h/.cpp` for independently measurable limiter, gate, saturation and LR4 multiband DSP. Keep audio processing allocation-free. Prepare delays and oversampling outside the callback.
- [x] Add `src/BuiltinDynamics.h/.cpp` for registration, parameter definitions, persistent attached values, latency reporting, gain-reduction telemetry and native host integration. Use distinct IDs `afm_limiter`, `afm_gate`, `afm_saturator` and `afm_multiband`.
- [x] Extend `src/CommandsPlugins.cpp`, `src/CommandsRouting.cpp`, `src/Session.cpp`, `src/Snapshot.cpp` and `CMakeLists.txt` so the normal insertion, parameter, sidechain, save/reopen and PDC paths accept the new types.
- [x] Extend `src/Presets.cpp` with 3–6 Chinese-named factory sounds per type through the existing preset payload mechanism. Preserve parameter curves when applying sounds.
- [x] Extend `ui/src/components/Devices.tsx`, `ui/src/plugins.ts`, `ui/src/lib/pluginGroups.ts` and bridge types for embedded controls, reduction meters and detachable React panels. Put old effects in the classic group.
- [x] Extend `ai/tool_models.py` and MCP tool descriptions for insertion, parameter control and telemetry.
- [x] Add `tests/test_builtin_dynamics.py` and a native JUCE DSP fixture in `tests/`. Generate sine, square, impulse and seeded pink noise. Check sample ceiling, independent ITU 4x true peak, exact measured latency, gate timing under 1 ms, sidechain, all transfer curves, 8 kHz alias improvement of at least 20 dB, auto-gain RMS within 1 dB, unity LR4 response within 0.1 dB, theoretical phase, band isolation and upward gain.
- [x] Add native-host coverage for automation modes, MIDI Learn, save/reopen, undo, factory presets and new lookahead/oversampling PDC cases. Measure each DSP at 48 kHz with 128 frames per block.
- [x] Build with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1`. Build guarded MIDI fixtures using `-TestMidi` for MIDI regressions. Run all requested P1, UI and MCP regressions serially after building.
- [x] Synchronize `DEVELOPMENT.md`, `README.md`, `docs/bridge-protocol.md`, `docs/latency-compensation.md` and `ai/README.md`. Document in-process hosting and measured DSP/latency behavior.
- [x] Write exact results, command exit codes, binary hashes, CPU measurements and outstanding coverage into `.runtime/builtin-plugins.json`.
- [x] Once all A gates pass, run `git diff --check` and make logically grouped English commits.

## Stage B, after A passes

### November 11 repair and completion

- [x] Preserve the previous report, verify EBU Tech 3341 section 2.9 Table 1 cases 15–23, and record the authorized +0.2/−0.4 dB true-peak limits with signed per-signal errors.
- [x] Improve the loudness meter's interpolation in `BuiltinAnalysisDSP.cpp` with a 4x, 64-tap-per-phase Kaiser-windowed sinc detector. Verify the original failure, all three sample rates and the four transient offsets.
- [x] Extend `parameter.live` in `Session.*` and `ui/src/lib/liveParameter.ts` to accept an atomic array of targets and values. Validate the whole array before applying updates, restore all targets on cancellation, and commit one undo action. Preserve the existing scalar entry point and automation recording behavior.
- [x] Use the grouped gesture for EQ XY nodes in `BuiltinAnalysis.tsx`. Check one pointer drag followed by one native undo in a production React/WebView harness, plus cancellation and invalid grouped updates.
- [x] Instrument `WebHost.*` around meter collection and the real JUCE event serialization/emission. Measure the production canvas painter, WebView animation frames, event frequency and callback overruns with FFT open and closed in `tests/test_builtin_eq_meters.py` and its UI harness.
- [x] Build with `scripts/build.ps1 -BuiltinTests -TestMidi`, then run the complete B acceptance and serial P1/PDC/UI/MCP regressions. Apply the user's ten-repeat and alternating-baseline rule to any realtime timing failure.
- [ ] Synchronize docs and signed results in `.runtime/builtin-plugins.json`, check the complete diff and commit B only after the gate passes. Continue the C checklist below, then remove this run's worktrees and write the Chinese summary.

- [x] Implement an eight-band zero-latency minimum-phase EQ using RBJ/analytic coefficients, all requested filter types, channel modes, node gestures and spectrum selection. Document the Nyquist frequency clamp and deferred linear-phase mode.
- [x] Implement BS.1770-4/EBU R128 momentary, short-term, gated integrated loudness, LRA and true peak, reset, targets and history. Add master loudness through a read-only signal observer.
- [x] Implement selectable FFT, average, peak hold, 4.5 dB/oct display slope, stereo/M/S and freeze. Compute FFT only while subscribed.
- [x] Drain bounded sample/measurement queues at approximately 30 fps through the bridge and expose equivalent MCP reads.
- [x] Add `tests/test_builtin_eq_meters.py` with independent responses, sample-exact all-disabled passthrough, zero latency, generated Tech 3341/3342 signals, loudness within 0.1 LU, LRA within 1 LU, signed true-peak error within +0.2/−0.4 dB, FFT calibration and zero callback overruns with spectrum on/off. Record message-thread overhead.
- [x] Add factory presets, UI/MCP integration, docs, the complete serial regression run and report evidence. Commit only after B passes and `git diff --check` passes.

## Stage B gate outcome

B passes 14 feature groups and 28 serial P1 regression groups. PDC aligns 42/44 cases with the authorized dynamic exceptions. The 27 signed true-peak results range from −0.130262 to +0.001530 dB under the user-approved EBU +0.2/−0.4 dB limits. Native and production WebView XY drag, undo, redo and cancellation pass. Spectrum events use a 256-point logarithmic display grid and reach 27.74 Hz with 59.95 WebView fps and zero audio callback overruns. Full telemetry exposes uniform FFT bins. A MIDI fixture revision race after timing measurements was corrected and the complete MIDI suite rerun successfully. Original attempts remain in the report. The default MIDI-disabled build and injection guard also pass.

## Stage C, after B passes

- [ ] Extend DrumRack's established renderer with explicitly versioned new sampler behavior. Keep legacy saved pads on their original sample-exact path.
- [ ] Add classic/one-shot/slice modes, root detection/manual override, trims/loops/crossfades, amp/filter ADSR, resonant LP/HP/BP, velocity, polyphony and mono glide. Reuse RackZones, transient detection, SlicePads and Assets import behavior.
- [ ] Add 16-pad defaults with the existing 32-pad limit, per-pad pitch/decay/filter/pan/sends, choke and independently routed outputs.
- [ ] Extend DrumPattern step data and compilation with probability and explicit deterministic seed, preserving legacy steps at probability 1.
- [ ] Generate deterministic 808-style and 909-style factory WAV kits from oscillators/noise/envelopes. Generate files in the workspace/project through the normal asset path.
- [ ] Add `tests/test_sampler_drums.py` for sample-exact root playback and legacy compatibility, octave error under one cent, click-free loops, ADSR under 1 ms, slice/zone selection, choke, output routing/levels, deterministic probability and identical generated WAV bytes.
- [ ] Verify save/reopen, undo, automation, UI and MCP through their normal entry points. Run the complete serial regressions, update docs/report, run `git diff --check` and commit only after C passes.

## Shared regression commands

Run every command with private headless fixtures and synthetic devices. Do not overlap audio timing tests with builds or other heavy work.

```powershell
python tests/run_isolation_regressions.py
python tests/test_sync_native.py
python tests/test_commands_v2.py
python tests/test_webhost.py
python tests/test_fader_live.py
node ui/tests/fader-live.mjs
python tests/test_automation_modes.py
python tests/test_folders.py
python tests/test_vca.py
python tests/test_midi_learn.py
python tests/test_mcu.py
python tests/test_midi_tools.py
python tests/test_isolation_phase1.py --only basic
python tests/test_vst2.py --only ott,serum,preference,fixture
python tests/test_pdc.py
python tests/test_presets.py
python -m unittest discover -s ai -p test_*.py
Get-ChildItem ui/tests/*.mjs | ForEach-Object { node $_.FullName }
```

Only the pre-existing PDC `dynamic` and `isolated_dynamic` failures are allowed. A missing fixture or an unexecuted gate is recorded as unverified and cannot count as a pass. Clean up only child processes/worktrees created by this task. Do not push or change user originals or the portable distribution.
