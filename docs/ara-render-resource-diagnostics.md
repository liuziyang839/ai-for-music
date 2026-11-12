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
