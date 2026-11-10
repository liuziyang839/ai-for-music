# Incremental synchronization measurements

Compared against 06c1cc145eeed4f8dfd9ba2eb5674513c5a3a080 with observation-only instrumentation.
The same tests/sync_benchmark.py ran both executables. Five samples per operation; 3-second idle window.
All timings below are milliseconds; idle is message-thread milliseconds per second. Arrows are before -> after.
End-to-end means command dispatch until the matching revision reaches WebView, excluding React paint.
Fixtures have no instrument DSP; autosave is disabled only in private fixture settings.

| Tracks / clips / notes | Idle ms/s | Note ms | Move ms | Fader ms | Old payload bytes (note) |
| --- | --- | --- | --- | --- | --- |
| 34 / 542 / 21680 | 475.67 -> 0.69 | 786.48 -> 2.60 | 800.24 -> 2.36 | 796.34 -> 1.56 | 1505186 |
| 100 / 2500 / 100000 | 836.50 -> 0.70 | 3254.28 -> 5.28 | 3342.06 -> 4.28 | 3367.08 -> 3.50 | 6922254 |
| 200 / 5000 / 200000 | 891.63 -> 0.69 | 6504.50 -> 8.76 | 6699.12 -> 7.20 | 6728.50 -> 6.04 | 13843654 |

All three sizes send about 2,927 bytes per note edit, 2,929 bytes per clip move and 416 bytes per fader edit after the change. Idle emitted zero state messages in all six runs.

Raw samples, fixture paths and executable SHA-256 values: .runtime/sync-benchmark.json.
Instrumentation serializes changed payloads once to count bytes in both versions; this overhead is included. See tests/SYNC_BENCHMARK.md for reproduction and the baseline patch.

## Production React App checks

- Project-4-01 copy: 35 tracks, 541 clips; 15 checks passed; 0 full pushes, 22 patches during the test.
  Normal note command to two animation-frame opportunities: [56.3, 40.8, 83.1, 67.1, 49.5] ms (median 56.3, maximum 83.1).
  Scroll/zoom frame intervals: 16.6-16.8 ms in the short sample.
- 200-track synthetic project: 200 tracks, 5000 clips; 15 checks passed; 0 full pushes, 22 patches during the test.
  Normal note command to two animation-frame opportunities: [247.4, 83.6, 33.8, 33.1, 33.3] ms (median 33.8, maximum 247.4).
  Scroll/zoom frame intervals: 16.6-16.8 ms in the short sample.

The first cold edit in the 200-track production App still reached 247 ms. Repeated explicit full reads/comparisons in the diagnostic phase produced further 200-800 ms stalls; all those samples remain in the UI reports. Full snapshots, cold initialization, tempo changes and other global transformations are not constant-cost operations.
Project verification used actual arranger DOM pointer events and production store/components, and compared UI state with independent session.get snapshots after each action. Original project SHA-256 values were unchanged. No user-desktop automation was used.

## Verification and limits

The prescribed native/UI build, test_webhost.py, test_commands_v2.py, integration.py, the reducer identity tests, 42 native consistency checks, and 200-track capacity commands passed. Native tests cover recording, undo/redo, asynchronous job completion, inherited articulation maps, linked-pattern counts, scenes and gap recovery.
No claim is made for long-duration playback with 200 active third-party instruments, human listening, physical device hot-plugging, or every third-party plugin parameter editor. Device/parameter invalidation is connected, but those hardware/plugin cases need separate acceptance. MIDI remains lossless per-clip cached data; editing a dense clip still sends its notes.
