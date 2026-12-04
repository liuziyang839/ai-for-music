import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const built = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/batchEdit.ts", import.meta.url))], bundle: true,
  write: false, platform: "node", format: "cjs" });
const module = { exports: {} };
new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
const b = module.exports;

const clip = (id, extra = {}) => ({ id, type: "audio", name: id, startBeat: 0, lengthBeats: 4, muted: false, ...extra });
const session = { bpm: 120, tracks: [
  { id: "t1", name: "Vox", kind: "audio", gainDb: 0, clips: [clip("b", { startBeat: 8 }), clip("a", { startBeat: 0, gainDb: 11.5 })] },
  { id: "t2", name: "Keys", kind: "instrument", gainDb: -3, clips: [clip("m", { type: "midi", startBeat: 2 }), clip("p", { type: "midi", patternId: "x" })] },
  { id: "t3", name: "Gtr", kind: "audio", gainDb: 6, gainAutomated: true, clips: [clip("c", { startBeat: 1, muted: true, fadeInMs: 50 })] },
] };
const located = b.selectedClips(session, ["c", "m", "b", "a"]);

// Arrangement order: top track first, then left to right.
assert.deepEqual(located.map((x) => x.clip.id), ["a", "b", "m", "c"]);

// Split: only clips the beat falls inside, all in one native command.
assert.deepEqual(b.splitAt(located, 3), { method: "clip.split", params: { clipIds: ["a", "m", "c"], beat: 3 } });
assert.equal(b.splitAt(located, 20), null, "nothing to split outside every clip");

// Everything else is one batch.apply = one undo step.
const mute = b.setMuted(located, true);
assert.equal(mute.method, "batch.apply");
assert.deepEqual(mute.params.steps.map((s) => s.params.clipId), ["a", "b", "m"], "already-muted clips are skipped");

const louder = b.offsetGain(located, 1);
assert.deepEqual(louder.params.steps.map((s) => [s.params.clipId, s.params.gainDb]), [["a", 12], ["b", 1], ["c", 1]],
  "audio clips only, clamped to the host's +12 dB");

// 4 beats at 120 bpm = 2000 ms: 1500 + 1500 is scaled to 1000 + 1000 so the fades never overlap.
const fades = b.setFades(located, 1500, 1500, 120);
assert.deepEqual(fades.params.steps[0].params, { clipId: "a", fadeInMs: 1000, fadeOutMs: 1000 });
const inOnly = b.setFades(located, 300, undefined, 120);
assert.deepEqual(inOnly.params.steps.find((s) => s.params.clipId === "c").params, { clipId: "c", fadeInMs: 300 });

const up = b.transpose(b.selectedClips(session, ["a", "m", "p"]), 12);
assert.deepEqual(up.params.steps[0], { method: "clip.audio_set", params: { clipId: "a", transpose: 12 } });
assert.deepEqual(up.params.steps[1], { method: "midi.logical", params: { targets: [{ clipId: "m" }], mode: "transform", conditions: [],
  actions: [{ property: "pitch", op: "add", value: 12 }] } }, "MIDI moves its notes; pattern clips are left alone");
assert.equal(b.transpose(b.selectedClips(session, ["a"]), 30).params.steps[0].params.transpose, 24, "audio transpose clamps to ±24");

assert.deepEqual(b.normalize(located, -1).params.steps.map((s) => s.params), [{ clipId: "a", targetDb: -1 }, { clipId: "b", targetDb: -1 }, { clipId: "c", targetDb: -1 }]);
assert.deepEqual(b.renameSeries(located, " Take ").params.steps.map((s) => s.params.name), ["Take 1", "Take 2", "Take 3", "Take 4"]);
assert.equal(b.renameSeries(located, "  "), null);

// Tracks.
const tracks = b.selectedTracks(session, ["t3", "t1"]);
assert.deepEqual(tracks.map((t) => t.id), ["t1", "t3"], "mixer order");
assert.deepEqual(b.offsetTrackGain(b.selectedTracks(session, ["t1", "t2", "t3"]), -2).params.steps.map((s) => [s.params.trackId, s.params.db]),
  [["t1", -2], ["t2", -5]], "automated faders are not overwritten");
assert.deepEqual(b.renameTracks(tracks, "Bus").params.steps.map((s) => s.params.name), ["Bus 1", "Bus 2"]);
assert.deepEqual(b.deleteTracks(tracks).params.steps.map((s) => s.method), ["track.delete", "track.delete"]);
assert.deepEqual(b.duplicateTracks(tracks).params.steps.map((s) => s.params.trackId), ["t1", "t3"]);
assert.deepEqual(b.colorTracks(tracks, "#336699"), { method: "track.color_batch", params: { tracks: [{ trackId: "t1", color: "#336699" }, { trackId: "t3", color: "#336699" }] } });
assert.equal(b.offsetGain([], 3), null, "empty selections send nothing");
console.log("Batch edits: ordering, split targets, single-undo steps, clamps, fade scaling, transpose, rename series, track batches passed");
