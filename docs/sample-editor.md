# Unified sample editor

Sample edits belong to an individual audio clip. The original audio is read-only. An enabled stack produces a 32-bit float WAV in `media/edits/`, and the clip plays that file. During playback, a short output guard smooths the transition when a new render replaces the clip source. Bypass, remove, or clear steps to change the result. If no steps are enabled, the clip plays the original. Duplicated clips can share the same immutable cache. An edit is local by default, and **All** appends the same step to every arrangement clip that shares the original path.

The cache key uses the original and pasted source SHA-256 digests, the enabled operations in order, their sample ranges, their parameters and external plugin fingerprints. Collect and archive follow the original, render, diagnostic and paste references. Opening a project rebuilds missing sample caches from the persisted list when the source files and matching scanned effects are available.

## Selection and timeline mapping

- Edit and preview default to original coordinates. Set `space:"render"` to use the range visible on the committed waveform. The stored interval always uses an inclusive start and an exclusive end in the original file. Each step maps those bounds through all preceding enabled length changes.
- At a deleted seam, a render-space start or insertion point maps to the first boundary after the removed original material. A render-space end maps to the boundary before it. At inserted material, a start may use its right edge and an end may use its left edge. An insertion strictly inside the selection is included. The host returns `range_unmappable` if either endpoint cannot map back exactly, including endpoints inside inserted material or stretched frames that have no integer original boundary. Selections can cross stretch boundaries with representable endpoints.
- A deletion collapses the selected interval onto its start and shifts subsequent source frames left. Crop applies the same rule to the material before and after the selection. An insertion shifts subsequent frames right. Stretch scales positions inside the selection and shifts later frames by the length difference. Paste overwrite preserves positions where it replaces the same number of frames and extends them when it runs past the source end.
- The clip keeps its project start. Its source offset and far edge follow the frame map. Insertions at a clip edge are included. Each fade endpoint follows the map. A nonempty fade that collapses loses its length. Gain points strictly inside deletions are removed. When mapped gain points coincide, the last point wins.
- Warp anchors inside removed audio are discarded. A deletion removes the target-beat duration covered by the original Warp map, shifts later anchors forward in source frames and target beats, and places a boundary at the splice. Insertions add a span using the local Warp rate. Stretch scales both the affected source and beat intervals, preserving the local Warp rate on surviving material.
- The saved stack retains original timeline coordinates for unchanged metadata, so bypassing or clearing a step restores previously removed coordinates. Editing the trim, fades, envelope or Warp after a sample edit treats those changes as new input when the list is next rendered.

## Processing

Gain, fades, reverse, inversion, silence and DC removal operate on the selected frames. Normalize applies a shared gain across channels. Peak mode uses sample peak dBFS. LUFS mode measures integrated loudness over the selection and computes a single gain toward the requested target. Its optional true-peak ceiling reduces that gain and reports whether it took effect. Pitch shift and time stretch use Rubber Band R3 through the host's offline pitch renderer. Paste can reference the clipboard clip's original file or snapshot the selection from its committed render. A rendered paste stores its exact PCM in an immutable, content-addressed WAV under `media/sample-paste/`. Collect and media-inclusive archive retain it. The paste converts to the destination rate and maps mono and stereo as needed.

Selection export accepts absolute paths and paths relative to the project directory. It creates parent directories, keeps existing files and returns the path it wrote. When a name is in use, the first alternative is `name (2).ext`.

The plugin operation reinstantiates a built-in or scanned external effect in a separate process with the supplied state. The process uses a fresh DSP state, receives audio for the selection followed by silence, and compensates the reported latency. Tail samples mix into the dry audio after an interior selection. At the last frame, they extend the file. The worker is disposable, and the host publishes only after the worker exits successfully. A failing, crashed or stalled plugin leaves the previous clip render active. The offline worker uses its own isolation regardless of the live plugin grouping setting.

Use `sample.device_sources` to find effects in the project, then pass the returned track and instance
IDs as `fromDevice` to edit or preview. The host captures the current sound settings, including native
state from isolated plugins. A saved step keeps its source device's name and a self-contained snapshot,
so changing the device or removing it from the track leaves the saved result intact. A bypassed device
can still be captured and applied for its effect. Capture samples the current controls. Track automation
and sidechain routing belong to the live graph.

The editor accepts mono or stereo sources, up to 33,554,432 original or rendered frames and 128 steps per clip. Edits that would leave the clip shorter than the host's minimum are rejected. The editor requires a forward, individual arrangement clip for mutations. Bounce take comps, looping sources, clip effects and ARA before editing. Offline effects use the main audio buses at a fixed 120 BPM with no sidechain or MIDI input. The maximum explicit tail is 60 seconds.

The browser mock generates synthetic audio and approximate pitch, stretch and metering for UI development. Use the native bridge for audible preview, accurate measurements and file export. The complete command and response shapes are in the [bridge protocol](bridge-protocol.md#sample-editor).

## Verification

Build the host and the local VST3 fixture with `scripts/build.ps1 -Jobs 5 -SkipUI -TestMidi -SampleEditorTests`. Run
`tests/test_sample_editor.py` with the repository's Python environment. The suite uses private hosted audio and takes
the shared realtime lock for playback, timeout and waveform timing cases.
