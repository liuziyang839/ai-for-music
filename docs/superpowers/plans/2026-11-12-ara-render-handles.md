# ARA render crash and analysis handle stability implementation plan

> Execute inline, with verification at each checkpoint. Diagnostic findings determine the smallest production fix.

**Goal:** Explain the two P1 failures with historical controls, repair the crash, and pass the complete regression suite.

**Architecture:** Preserve release binaries and symbols before modifications. Run the original cases against independently built historical source, then use native crash stacks and Windows handle snapshots to identify ownership errors. Extend the existing acceptance cases with concurrent editing and sustained resource checks.

**Tech Stack:** C++20, JUCE, Tracktion, Windows native diagnostics, Python acceptance tests, PowerShell/CMake/Ninja.

### 1. Historical controls and diagnosis

- [ ] Preserve `8da9a2d` executable, PDB, and hash in `.runtime/ara-handles-fix/`.
- [ ] Build `aef4d90` in `.worktrees/ara-handles-aef4d90` with private engine dependencies and the existing portable compiler.
- [ ] Alternate each original case at least ten times per revision. Use `tests/test_ara.py::reference_audio` and `tests/test_analysis.py::foundation(harmony=True)` without changing their gates.
- [ ] Save results, exceptions, dumps/stacks, and process/temporary directory ownership in `.runtime/ara-handles-fix/`.
- [ ] Enumerate native handle type, object address and name around cancellations; compare equal lifecycle points and account for the two fluctuating handles.

### 2. Offline render repair

Files: `cmake/tracktion-ara-host.patch` or a dedicated engine patch, `CMakeLists.txt`, and `tests/test_ara.py`; host source only if the native stack identifies it.

- [ ] Read the native exception stack and matching pinned engine implementation. Establish a reproducible failing command before the repair.
- [ ] Correct the identified lifetime/ownership or synchronization defect at its owning layer.
- [ ] Add a regression that starts an offline render, repeatedly moves/trims/copies ARA clips and undoes the changes, verifies the exported snapshot, and checks the host remains responsive.
- [ ] Rebuild with `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -AraTests` and run the reference audio case twenty consecutive times plus the editing stress case.
- [ ] Run `git diff --check` and commit the verified repair in English.

### 3. Analysis resources

Files: `tests/test_analysis.py`, a focused Windows diagnostic helper under `tests/`, and production analysis code only if a leak is demonstrated.

- [ ] Run fifty cancellation cycles and retain per-cycle handle snapshots, worker exit evidence and steady-state counts.
- [ ] Repair leaked ownership if found. For bounded/transient resources, test counts at a defined quiescent lifecycle point and require the last twenty of fifty observations to remain constant; keep raw observations as evidence.
- [ ] Keep audio overrun, model integrity and process-exit gates intact. Verify the revised resource criterion rejects synthetic unbounded growth.
- [ ] Run both foundation modes and `git diff --check`, then commit the verified resource work in English.

### 4. Final acceptance and cleanup

2026-11-12 user decision: accept 44 passed, one real-commercial-ARA2 pending,
zero failed. This supersedes any literal 45/45 wording in the earlier brief.

- [ ] Run `python tests/run_p1_regressions.py --stage ara-handles-fix`. Require all 45 groups, with only the existing two permitted PDC failures. The runner's existing real-plugin pending policy is not a literal 45/45 pass: retain that distinction and stop dependent work unless the user accepts the pending item.
- [ ] If a realtime case fails, retain measured values and follow `.runtime/codex-briefs/builtin-continue.md` exactly, using an independent current-HEAD worktree. Preserve the earlier `aef4d90` / `8da9a2d` historical controls separately.
- [ ] Enumerate Windows audio endpoint metadata without opening devices. Use a positively identified virtual/null WASAPI output for non-test playback/fader tracing; otherwise record why it is skipped.
- [ ] Record results and limitations, verify protected UI has no changes, remove only owned processes/worktrees/temporary directories, and retain compact diagnostic evidence.
- [ ] Run final `git diff --check`, record commit hashes, and provide the requested Chinese report.

### 5. Isolate MIDI hardware during the native WASAPI observation

The first virtual-output report exposed physical MIDI inputs: ordinary device initialization
also enables them. That report is audio-output evidence, not proof of a hardware-free process.

- [ ] Add `cmake/tracktion-hardware-midi-policy.patch` to the existing ordered CMake patch list.
  In `DeviceManager::usesHardwareMidiDevices`, return false before discovery when
  `juce::SystemStats::getEnvironmentVariable("AFM_DISABLE_HARDWARE_MIDI", {}).trim() == "1"`.
- [ ] Add `hardwareMidiAllowed` to `audio.devices`, derived from that same explicit policy.
  The WASAPI harness sets the variable and requires this field to be false before `audio.set`;
  an older executable must fail at this preflight, while every device is still closed.
- [ ] Preserve the original probe and run the older baseline as a negative preflight control.
  Rebuild with the same guarded release options, then repeat twenty seconds of virtual WASAPI
  playback/fader updates; require no physical MIDI inputs, no audio capture and zero lost trace records.
  Permit and record only Tracktion's built-in `all_midi_in` virtual collection.
- [ ] Repeat the complete P1 against the new executable, retaining all original thresholds,
  realtime outlier controls and the explicit real-commercial-plugin pending result.
- [ ] Document the opt-in policy, its before/after evidence, hashes and remaining limitations;
  remove the owned diagnostic hosts and temporary worktree after all comparisons finish.

### 6. Gate fine output-follow comparisons on the existing shared clock

- [ ] Preserve the independent-host 1.1354167 ms failure and complete its original ten-run
  and independent-HEAD controls. The original Python observer remains loaded in that audit.
- [ ] Add a controlled clock-bias regression: identical audio/output timing with a 2 ms
  independent anchor offset must not fail an authoritative zero-difference shared-clock
  observation. The old finisher must reject this control; the repaired one must accept it.
- [ ] Keep every 40 ms output gate, 1600-frame round trip, UI budget and numerical 1 ms /
  2 ms comparison limit. Keep independent-host observations, but apply fine output-follow
  limits to `paired_follow_delay`'s existing same-host, same-anchor observations.
- [ ] Require ten complete pairs and matching host/anchor metadata, and add controls which
  reject a real 1.1 ms shared-clock increase, a >2 ms p95 increase and missing observations.
- [ ] Rebuild the MIDI-isolated host, run the controlled red/green clock and capture-window
  tests, the virtual-only WASAPI probe and original ARA/resource checks, then the full P1.
