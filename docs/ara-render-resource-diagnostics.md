# Offline render and resource regression diagnostics

The November 2026 investigation compares `aef4d90` with `8da9a2d` using the
original `reference_audio` and harmony `foundation` cases. The former was built
in a detached worktree with private copies of the pinned engine and JUCE sources.
Both executables used the same reference plugin binary and synthetic audio.
Reports and native crash evidence are retained in `.runtime/ara-handles-fix/`.

| Original case | aef4d90 failures | 8da9a2d failures |
| --- | ---: | ---: |
| ARA reference audio | 0/10 | 0/10 |
| Five-cancellation resource gate | 0/10 | 5/10 |

These short runs did not reproduce the intermittent access violation. The
previous run's preserved minidump and symbolized in-process stack identify the
failing path independently of those failure rates:

```
ntdll!RtlEnterCriticalSection
MidiInputDeviceInstanceBase::handleIncomingMidiMessage (activeNotesLock)
HostedMidiInputDevice::processBlock
HostedAudioDeviceInterface::processBlock
RecordingTestDevice::hiResTimerCallback
```

The crash happened during the ordinary baseline export, before ARA was enabled.
The hosted MIDI path traversed `instances` without `instanceLock`, although
`addInstance` and `removeInstance` use that lock. A pending device-list/playback
context rebuild could therefore remove an instance during callback dispatch.
The same unlocked implementation and pinned engine exist at both revisions:
this is an existing lifetime race, with no demonstrated increase in crash rate
in the ten-run comparison. It is not evidence of an ARA archive/render-worker
ownership failure.

`tracktion-hosted-midi-lifetime.patch` holds the instance lock throughout
dispatch, publishes hosted instances after their derived members are initialized,
and unregisters them before derived destruction. Other MIDI instances retain
their existing constructor behavior. The changes apply to hosted input dispatch;
ordinary audio processing and ARA document locking retain their existing paths.

The repaired release executable passed twenty consecutive reference-audio runs.
`reference_render_edit_stress` uses the reference fixture's opt-in non-realtime
block delay and first-processing PID marker to prove that editing overlaps actual
offline processing in a distinct worker. Forty rounds move, trim and duplicate
the live ARA clip, then undo all three edits, with dense hosted MIDI input during
playback. The exported initial snapshot and source file remain unchanged; the
measured maximum sample error and silent tail peak are both zero. The same stress
case also passed with the preserved before executable; the original intermittent
failure has not been converted into a deterministic failure claim.

## Analysis resource sampling

Read-only native handle snapshots reproduce the two-handle fluctuation in an
idle host without any analysis jobs. The changing type is `File`; captured names
include `test-inputs.json`, `test-inputs_temp*.json` and Windows replacement
`test-inputs.json~RF*.TMP` files. These handles close again after publication.
`RecordingTestDevice::run` writes the temporary metrics file and calls
`TemporaryFile::overwriteTargetFileWithTemporary` on its background writer.
Moving publication off the message thread in `8da9a2d` exposed this overlap with
the old immediate five-sample handle test. It is a new false positive from
sampling transient resources, rather than evidence of retained analysis pipes
or an ONNX pool in the host. Analysis workers exit and their process handles are
released by `Session::updateAnalysis`.

The foundation test retains immediate counts and all plateau observations. After
each confirmed worker exit, it waits for a count unchanged for 150 ms, polled
every 20 ms with a three-second timeout; it does not select the minimum. It runs
fifty cancellations and requires the final twenty plateau counts to be identical.
Native snapshots at cycles 0, 1, 30 and 50 retain handle classes, file paths and
thread descriptions. Windows process-launch initialization and background worker
caches can also change an initial count; sustained growth or an unsettled final
tail fails the gate. `test_analysis_handles.py` verifies both the real handle-type
enumerator and rejection of continuous growth, insufficient coverage and a late
increase. Audio overruns, worker termination and model-integrity gates remain.

Both repaired-release foundation modes passed fifty cancellations with zero
audio callback overruns. Harmony plateau counts were 341 for cycles 1–20 and
343 for cycles 21–50; the inference probe held 341 for cycles 1–25 and 343 for
cycles 26–50. Each final twenty was exactly constant. Snapshots show a native
thread and an event at the later transition. The new thread starts at the same
`ntdll.dll` address as existing Windows worker threads, rather than the host's
JUCE worker entry; this supports a bounded Windows worker-cache explanation.
No analysis `Process` handles remain in the retained snapshots. Immediate file
publication fluctuations and this later native-worker warmup are recorded as
separate effects. A later gate run repeats the fifty-cycle check in full P1.

## Automation capture windows during delayed metrics publication

The asynchronous metrics publisher can retain an older, otherwise valid callback
QPC/frame pair while Windows denies replacement of its JSON file. The automation
hold test previously reused that pair's frame as the start of a new window. That
could include audio from before the live update, even after waiting 150 ms.
`test_automation_modes.py` now projects the sampled pair to the current QPC time
and rounds the window start up to a complete 480-frame block. The existing 150 ms
window, 0.1 dB hold error and release/render/sample-jump checks remain unchanged.
Failure reports retain request timing, anchor age, projected window bounds and
actual audio errors.

`test_automation_capture_window.py` holds only its private metrics file for
350 ms without delete sharing. `--legacy` executes the exact `c7075df` hold
function and must fail specifically on the `off` hold's measured dB error; a
startup exception or native crash is not accepted as the expected failure.
The corrected observation must pass all five automation modes under that same
lease. The native audio implementation is unchanged by this observer repair;
the owned lease thread, host and workspace are released on every exit path.

## Resumed native verification

The MIDI-isolated guarded release has SHA-256
`b197907ebb245b2b2ad763df11af1338a79e796c0ab076032214c1d10de2450f`.
Its repeated reference-audio case passed 20/20 consecutively. Both foundation
modes completed fifty cancellations, with each final twenty counts exactly 343
and zero audio callback overruns. The concurrent render/edit case completed all
forty rounds in a distinct render worker; the snapshot error and tail peak were
zero and the host survived. The capture-window control rejected the exact legacy
hold error and passed all five modes using the corrected window.

The native shared-mode WASAPI probe selected only `Line 1 (Virtual Audio Cable)`,
with capture disabled and `AFM_DISABLE_HARDWARE_MIDI=1`. Its twenty-second window
sent 1200 live updates and advanced playback 20.02 seconds. Both playback input
snapshots were empty, diagnostic drops were zero, and no recorded task overlapped
playback above the 5 ms recording threshold. Startup/device discovery remains
separately recorded. The old HEAD executable was also rejected before `audio.set`
because it lacks the required MIDI-policy field. These reports are in
`.runtime/ara-handles-fix/midi-isolated-{validation,stress,wasapi,window-red,window-green}.json`
and `midi-policy-legacy-preflight.json`.

The earlier complete replay retained 43 passing groups, one real-commercial-ARA2
pending group and a production-UI HTTP failure. Its subsequent unchanged-observer
aggregate control completed ten same-build rounds (10/10), then ten alternating
rounds per build (current 8/10, independent `c7075df` HEAD 10/10). Two current UI
requests to `/config` failed, one before audio measurement; the latter makes the
complete cross-build audio distribution unavailable. This control is **not** an
accepted environmental outlier. All 600 owned replay workspaces were removed;
failed workspaces and raw results remain archived under
`.runtime/ara-handles-fix/production-aggregate-audit/`. The subsequent new-build
P1 replay has its own report, `.runtime/p1-ara-handles-midi-isolated-regressions.json`.

That replay completed all 45 groups: **44 passed, one pending, zero failed**.
The pending group requires real Auto-Tune/Melodyne ARA2 plugins unavailable on
this machine. The runner's existing pending policy reports `accepted=true`;
the previous brief incorrectly required literal 45/45. On 2026-11-12 the user
explicitly accepted 44 passed / one pending / zero failed as the P1 gate.
The original run did not commit or implement stem separation. MCP passed
131/131 tests and all fourteen UI suites passed. PDC completed 46 cases with
only the permitted `dynamic` and `isolated_dynamic` failures; its raw exit code
1 remains recorded. The production spectrum fader passed twenty independent
rounds and ten complete common-clock pairs; its common-clock median/p95 output
increments were 0.625/0.791667 ms, within the unchanged 1/2 ms limits.

An earlier dynamics automation heap-corruption exit remains unclassified. Both
resumed full replays passed that suite; this does not establish a heap-cause fix.

The default release was restored with MIDI test injection disabled. Its SHA-256 is
`1f0cb1c93963aeef63a213f65a1c40395b3db48faf69c45169a017a1481ef224`.
It passed a reference-audio smoke and another twenty-second native WASAPI probe,
including gesture begin/end: 1200 updates, 20.03 seconds of playback advance,
empty MIDI input snapshots, zero diagnostic loss and no recorded playback task
over 5 ms. A pure snapshot control rejects the actual older OS-MIDI input list
without launching a native process. The tested guarded executable and symbols
are archived separately from this default release.

Cleanup removed 1177 owned scratch directories, two temporary binaries, eight
dependency junctions and the detached baseline worktree, with zero failures.
Junctions were removed nonrecursively before deleting that worktree. The existing
MCP worktree was preserved. Reports, reproduction scripts and compressed native
crash evidence remain in `.runtime/ara-handles-fix/`; the consolidated result is
`final-verification.json`, with path ownership/deletion evidence in
`cleanup-plan.json` and `cleanup-result.json`.

## HTTP failures: test coordinator, not the native control server

The two failed alternating controls are current/trial 4/closed round 4
(`builtin-production-30638f6a.zip`) and current/trial 10/open round 9
(`builtin-production-f63158ba.zip`). Their archived `result.json` reports
`TypeError: Failed to fetch` from `http://127.0.0.1:54925/harness.js:237` and
`http://127.0.0.1:62884/harness.js:275`, respectively. The archived bundles map
both lines to `fetch("/config")`: the first polls the fader coordinator after
audio measurement; the second reads its initial configuration before readiness.
The first round retains a completed realtime observation; the second has none.

`tests/test_builtin_production_ui.py::production_host` owns those HTTP ports via
Python `ThreadingHTTPServer`. `/config` only serializes the harness's Python
dictionary. Native editing uses `HostClient`'s separate TCP endpoint and the
WebView `afm_request` bridge; `/config` never reaches the host command server.
Both harnesses subsequently POSTed their failure result to that Python server,
which wrote the archived JSON. Therefore these are failures of the test HTTP
control channel, with no evidence of a dropped native editing request.

The old harness suppressed HTTP access logs and retained no browser network
error codes. The evidence cannot distinguish timeout, refused connection or
reset, and does not establish their underlying OS/browser cause. No speculative
host fix or retry has been added. The old 8/10 control remains failed, not
waived. The separate common-clock P1 acceptance remains 44 passed, one explicitly
accepted commercial-plugin pending group, zero failures.
