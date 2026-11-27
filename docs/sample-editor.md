# Unified sample editor

Sample edits belong to an individual audio clip. The original audio is read-only. An enabled stack produces a 32-bit float WAV in `media/edits/`, and the clip plays that file. Bypass, remove, or clear steps to change the result. If no steps are enabled, the clip plays the original. Duplicated clips can share the same immutable cache. An edit is local by default, and **All** appends the same step to every arrangement clip that shares the original path.

The cache key uses the original and pasted source SHA-256 digests, the enabled operations in order, their sample ranges, and their parameters. Cache paths therefore survive project relocation. Collect and archive follow the original, render and paste references. Opening a project rebuilds missing sample caches from the persisted list when the original files are available.

## Selection and timeline mapping

- Edit and preview ranges point into the original file, with an inclusive start and exclusive end. Each step maps its two bounds through all preceding enabled length changes. An insertion at the start of a later edit lies outside that edit. An insertion strictly inside the range is included.
- A deletion collapses the selected interval onto its start and shifts subsequent source frames left. Crop applies the same rule to the material before and after the selection. An insertion shifts subsequent frames right. Stretch scales positions inside the selection and shifts later frames by the length difference. Paste overwrite preserves positions where it replaces the same number of frames and extends them when it runs past the source end.
- The clip keeps its project start. Its source offset and far edge follow the frame map. Insertions at a clip edge are included. Each fade endpoint follows the map. A nonempty fade that collapses loses its length. Gain points strictly inside deletions are removed. When mapped gain points coincide, the last point wins.
- Warp anchors inside removed audio are discarded. A deletion removes the target-beat duration covered by the original Warp map, shifts later anchors forward in source frames and target beats, and places a boundary at the splice. Insertions add a span using the local Warp rate. Stretch scales both the affected source and beat intervals, preserving the local Warp rate on surviving material.
- The saved stack retains original timeline coordinates for unchanged metadata, so bypassing or clearing a step restores previously removed coordinates. Editing the trim, fades, envelope or Warp after a sample edit treats those changes as new input when the list is next rendered.

## Processing

Gain, fades, reverse, inversion, silence and DC removal operate on the selected frames. Normalize uses a shared peak gain across channels. Pitch shift and time stretch use Rubber Band R3 through the host's offline pitch renderer. Outside the selection, the float samples are copied unchanged. Paste stores the original file and frame selection. It converts to the destination rate and maps mono and stereo as needed.

The editor accepts mono or stereo sources, up to 33,554,432 original or rendered frames and 128 steps per clip. Edits that would leave the clip shorter than the host's minimum are rejected. The editor requires a forward, individual arrangement clip for mutations. Bounce take comps, looping sources, clip effects and ARA before editing. Offline plug-in processing is outside this implementation.

The browser mock generates synthetic audio and approximate pitch, stretch and metering for UI development. Use the native bridge for audible preview, accurate measurements and file export. The complete command and response shapes are in the [bridge protocol](bridge-protocol.md#sample-editor).
