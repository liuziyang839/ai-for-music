# Message thread diagnostics

The host can attribute slow message-thread work without enabling MIDI injection
or changing the project. Set `AFM_MESSAGE_THREAD_TRACE=1` before launching the
host to write into that workspace's `.runtime/message-thread/`. An explicit
directory path selects a different destination. Omit the variable, or set it to
`0`, to disable collection. This also works in a normal release build.

For a private, hardware-free reproduction:

```powershell
$env:AFM_MESSAGE_THREAD_TRACE = '1'
python tests/test_vca.py --only realtime
Remove-Item Env:AFM_MESSAGE_THREAD_TRACE
```

Each owned host writes `<pid>.jsonl` and `<pid>.summary.json`. JSONL records retain
only tasks whose wall-clock duration is strictly greater than 5000 microseconds.
The summary includes counts, total time, maximum time and slow counts for every
source, including tasks below the threshold. `dropped` reports bounded-queue or
nesting overflow; a trace with overflow is incomplete evidence.

Every record identifies `source`, `detail`, `beginTicks`, `endTicks`,
`ticksPerSecond`, `wallMicros`, `threadCycles` and nesting `depth`. Timestamps use
the same JUCE QPC clock as the audio gain probe. Nested intervals can overlap;
do not add parent and child durations as if they were independent CPU time.
Thread cycles help distinguish computation from a long wait, but are not a
second wall clock or an exact CPU-time conversion.

Sources include:

| Source | Scope |
| --- | --- |
| `juce.timer` | Every JUCE timer, with its concrete runtime class in `detail` |
| `juce.dispatch` | Every JUCE callback message, with its concrete runtime class |
| `juce.win32_event` | A Windows message after dequeue, with its numeric message ID |
| `control.dispatch_wait` | TCP dispatch queue waiting; this is separate from task execution |
| `control.request`, `request.ai`, `request.ui` | Native command handling, with method name |
| `session.timer`, `autosave.poll`, `automation.timer` | Host periodic work |
| `listener.*`, `state.sync`, `webhost.push_state` | State observation and incremental publication |
| `midi.drain`, `mcu.timer`, `meters.sample`, `webhost.timer` | MIDI replay, MCU feedback and display telemetry |
| `analysis.settings`, `analysis.eq_response`, `analysis.fft`, `analysis.drain` | Analysis settings, EQ response, FFT and loudness pipeline work |
| `test.metrics_snapshot` | Immutable hosted test-device engine/clock snapshot; filesystem work runs on its separate writer |

The observer uses a fixed-size queue and fixed-size nesting stack. The message
thread records timestamps, labels and thread cycles; it does not serialize JSON
or write diagnostic files. A dedicated writer publishes through the OS cache,
without durability flushes that could interfere with the storage being measured.
The disabled observer creates no thread, timer, trace directory or files.

For an installed Virtual Audio Cable endpoint, the production WASAPI path can be
measured without opening the Windows default output:

```powershell
python tests/test_wasapi_message_thread.py --output "Line 1 (Virtual Audio Cable)"
```

This harness starts a headless release host with no open device, then explicitly
selects the allowlisted virtual shared-mode WASAPI output with capture disabled.
It sets `AFM_DISABLE_HARDWARE_MIDI=1` before launch to prevent physical MIDI
device discovery/construction, including devices enabled in saved preferences.
Before selecting audio, it requires `audio.devices.hardwareMidiAllowed` to be
false; an older executable fails this preflight with all devices still closed.
The playback snapshots must expose no physical MIDI inputs. Tracktion's built-in
`all_midi_in` collection is permitted and recorded separately: the engine creates
it even without hardware discovery, and it opens no physical port on its own.
It verifies that exact endpoint is present before selection and records the
initial closed setup, selected device, executable hash and transport advance.
It does not use the hosted test device or UI automation. It waits five seconds
for initial device discovery before playing a sustained note and sending 1200
native fader updates over twenty seconds. The tick interval includes both gesture
begin and end, so release/undo-transaction work is measured too. The report checks continuous playback
and zero diagnostic loss, retains the full summary, and separately selects trace
intervals overlapping that playback window. The full summary still contains
startup/device-discovery work, which must not be mistaken for steady playback.
Startup slow intervals are also retained separately. The owned host and its
workspace are released when the measurement exits, including on an assertion.
An empty playback trace means no task exceeded the 5 ms recording threshold;
it does not mean tasks took zero time. Dispatch queue waits remain distinguishable
from executed message-thread tasks. Use this command only when that specific
virtual endpoint is installed; otherwise record the reason for skipping it.

Earlier virtual-output probes did not set the MIDI policy. Their audio-output
results remain recorded, but ordinary device initialization also auto-enabled
physical MIDI inputs. Those probes do not establish MIDI hardware isolation.

Historical before-fix traces also contain `test.capture_write`,
`test.capture_flush` and `test.metrics_publish`. Those scopes identified real
message-thread filesystem stalls. The repaired test device retains the audio
queue format and size, but its writer drains and flushes that queue, serializes
metrics, atomically replaces the metrics file, and polls MIDI trigger/route
files. Only an immutable engine/clock snapshot crosses a short mailbox lock.
`capturedFrames` is published after its corresponding capture bytes are flushed.
The audio callback performs the same bounded copy and does not access that lock.

`tests/test_realtime_file_contention.py` holds a private metrics file with
delete sharing denied for 250 ms during the original 60 Hz fader case. The
frozen before executable must fail the unchanged realtime gate; the repaired
executable must pass under the same contention. JUCE atomic replacement can
otherwise sleep 100 ms per failed attempt, which belongs on a writer rather
than the message thread. The original format/clock/output checks all remain.

When tracing is enabled, TCP replies additionally expose `controlTiming` on the
envelope, with raw QPC timestamps for socket readiness, accept, completed read,
message dispatch, completed handler and prepared reply, plus the preceding
connection close. The response cache is not modified. This separates transport
latency from message-thread work; normal replies retain their existing shape.
`AFM_CONTROL_TIMING=1` enables only these TCP phase timestamps, without starting
the message-task observer or its writer. Fader/VCA tests retain the optional
timestamps for every update, including failed rounds.

`tests/test_message_thread_diagnostics.py --test-exe <guarded-test-build>` checks
default-off behavior, source attribution of an intentional private 25 ms stall,
clock arithmetic, timer coverage and zero record loss. Deliberate test stalls
must be identified separately from normal responsiveness acceptance. Startup,
explicit exports and project operations must also be distinguished from periodic
playback work when interpreting maxima.

To gate production UI traces, run the same test with
`--production-report <closed.json> --production-report <open.json>` instead of
`--test-exe`. Each report must contain ten passing rounds, each with exactly one
host summary, zero lost diagnostic records and every JUCE timer at most 10 ms.
The resulting JSON retains every timer maximum for every round.

The host patch is `cmake/juce-message-thread-observer.patch`; it is applied
idempotently to the pinned local JUCE source during configuration. Existing JUCE
licensing applies. It does not add MCP tools or alter the public editing protocol.
