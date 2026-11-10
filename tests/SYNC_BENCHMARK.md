# Synchronization benchmark

Run from the development repository; all generated projects, private settings,
executables and reports remain under `.runtime`. No desktop automation is used.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1
python tests/sync_benchmark.py --label after
node tests/test_sync_store.mjs
python tests/test_sync_native.py
python tests/test_sync_capacity.py
python tests/test_sync_ui.py
python tests/test_sync_ui.py --synthetic
```

`sync_benchmark.py` creates 34/542/21,680, 100/2,500/100,000 and
200/5,000/200,000 track/clip/note fixtures. Each clip has 40 notes. These fixtures
exercise synchronization rather than instrument DSP. A real WebView2 page records
five samples each for a note velocity edit, a clip move and a fader change. It waits
for an event carrying the matching command revision, rather than the command reply
alone. It measures compact UTF-8 payload bytes (excluding the JUCE envelope), and
three seconds of cumulative `pushState` wall time on the message thread. Autosave
is disabled only in these fixtures' private settings to exclude background disk work.
Idle measurement reports the state message count (zero in validated runs). `--scale 34|100|200` reruns a scale
while retaining the other scales for the same executable hash.

For the before measurement, build commit
`06c1cc145eeed4f8dfd9ba2eb5674513c5a3a080` in an isolated development checkout,
with only `tests/sync_baseline_instrumentation.patch` applied. The patch exposes
the same counters without changing the old snapshot/comparison algorithm. The
instrumented baseline used in this run is retained at `.runtime/sync-baseline.exe`.
Both versions count payload bytes inside `pushState`; this adds an observation-only
JSON serialization on changed messages, and is included in measured push time.
Idle measurements do not incur that additional serialization.

```powershell
python tests/sync_benchmark.py --label before --exe .runtime/sync-baseline.exe --source-commit 06c1cc145eeed4f8dfd9ba2eb5674513c5a3a080
```

The exact same benchmark script runs both algorithms. Results, per-operation
samples, fixture paths, source commit and executable SHA-256 are written to
`.runtime/sync-benchmark.json`. This measures bridge receipt, not audible latency
or final display scanout. Initial full load and explicit MCP `session.get` remain
proportional to project size. Global transformations such as tempo changes affect
all relevant clips and therefore deliberately invalidate them.

`test_sync_ui.py` copies Project-4-01, checks source-file SHA-256 values before
and after, bundles the production React App/store with an isolated test harness,
and loads it in the real native WebView. It exercises playback, actual DOM pointer
drag handlers, note editing, undo/redo, faders and an intentionally broken sync
cursor, comparing production UI state with independent `session.get` reads after
each operation. `--synthetic` uses the 200-track fixture instead. Wheel events
exercise scrolling/zooming, with animation-frame intervals recorded in the report;
repeated note edits also record command-to-two-animation-frame timings. These
short samples are not a long-duration audio or frame-rate certification.

Other reports: `.runtime/sync-native-verification.json`,
`.runtime/sync-capacity-verification.json`, `.runtime/sync-project-ui-verification.json`,
`.runtime/sync-large-ui-verification.json`.
