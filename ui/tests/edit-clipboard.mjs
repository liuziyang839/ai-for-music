// Note and clip clipboard planning (lib/clipboard.ts): copy origin, paste into a clip, paste as a new clip,
// clip paste across tracks, and the cut fallback.
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

globalThis.document = { documentElement: { style: { setProperty() {} } } };
const require = createRequire(import.meta.url);
const built = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/clipboard.ts", import.meta.url))], bundle: true,
  write: false, platform: "node", format: "cjs" });
const module = { exports: {} };
new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
const c = module.exports;

const note = (pitch, startBeat, lengthBeats = 0.5, extra = {}) => ({ pitch, startBeat, lengthBeats, velocity: 100, ...extra });
const midi = (id, startBeat, lengthBeats, notes = [], extra = {}) => ({ id, type: "midi", name: id, startBeat, lengthBeats, offsetBeats: 0, muted: false, notes, ...extra });
const session = { bpm: 120, timeSig: { numerator: 4, denominator: 4 }, timeSignatureMap: [{ beat: 0, numerator: 4, denominator: 4 }], tracks: [
  { id: "keys", name: "Keys", kind: "instrument", clips: [midi("k1", 0, 8, [note(60, 1.5), note(64, 2), note(67, 3.25, 1)], {})] },
  { id: "bass", name: "Bass", kind: "instrument", clips: [] },
  { id: "vox", name: "Vox", kind: "audio", clips: [{ id: "a1", type: "audio", name: "take", startBeat: 4, lengthBeats: 4, offsetBeats: 0, muted: false }] },
  { id: "pad", name: "Pad", kind: "instrument", clips: [midi("p1", 16, 4)] },
] };
const source = session.tracks[0].clips[0];

// Copy: timing kept relative to the selection start floored to the grid; identity and timing history dropped.
const picked = [note(64, 2, 0.5, { noteId: "n2", originalTiming: { startBeat: 2, lengthBeats: 0.5 } }), note(60, 1.5), note(67, 3.25, 1)];
assert.equal(c.copyOrigin(picked, 1), 1, "a phrase starting on the and-of-one copies from beat 1");
const board = c.copyNotes(picked, c.copyOrigin(picked, 1), 1, "k1");
assert.deepEqual(board.notes.map((n) => [n.pitch, n.startBeat]), [[60, 0.5], [64, 1], [67, 2.25]], "sorted, relative to the origin");
assert.equal(board.notes.some((n) => "noteId" in n || "originalTiming" in n), false);
assert.equal(board.span, 3.25);
assert.equal(board.step, 4, "repeated pastes step by the span rounded up to the grid");
assert.equal(c.copyNotes([], 0, 1, "k1"), null);

// Paste into a clip that is long enough: one midi.set_notes; same pitch + start replaces, other notes stay.
const roomy = midi("r", 8, 8, [note(60, 4.5), note(48, 0)]);
const into = c.pasteIntoClip(session, roomy, board, 4);
assert.equal(into.request.method, "midi.set_notes");
assert.equal(into.grown, false);
assert.deepEqual(into.request.params.notes.map((n) => [n.pitch, n.startBeat]), [[48, 0], [60, 4.5], [64, 5], [67, 6.25]]);

// Paste past the clip end: the clip grows to the bar end, both steps in one batch (one undo).
const short = midi("s", 4, 4, []);
const grow = c.pasteIntoClip(session, short, board, 2);
assert.equal(grow.request.method, "batch.apply");
assert.deepEqual(grow.request.params.steps[0], { method: "clip.resize", params: { clipId: "s", startBeat: 4, lengthBeats: 8 } }, "2 + 3.25 = 5.25 -> end of bar 3 (beat 12)");
assert.equal(grow.request.params.steps[1].method, "midi.set_notes");
assert.equal(grow.grown, true);

// No clip on the track: a new clip on the bar of the paste position, ending on the bar after the last note.
const fresh = c.pasteAsNewClip(session, session.tracks[1], board, 9);
assert.equal(fresh.method, "midi.add");
assert.deepEqual({ ...fresh.params, notes: undefined }, { trackId: "bass", name: "Bass", startBeat: 8, lengthBeats: 8, notes: undefined }, "9 + 3.25 = 12.25 -> bars 3..4");
assert.deepEqual(fresh.params.notes.map((n) => [n.pitch, n.startBeat]), [[60, 1.5], [64, 2], [67, 3.25]], "notes keep their place relative to the playhead");
const exact = c.pasteAsNewClip(session, session.tracks[1], c.copyNotes([note(36, 0, 4)], 0, 1, "k1"), 4);
assert.deepEqual([exact.params.startBeat, exact.params.lengthBeats], [4, 4], "a one-bar phrase on a bar line makes a one-bar clip");

// Where notes may go.
assert.equal(c.midiClipAt(session.tracks[0], 7.9)?.id, "k1");
assert.equal(c.midiClipAt(session.tracks[0], 8), undefined, "the clip end is outside");
assert.equal(c.editableMidi(midi("h", 0, 4, [], { harmonyPart: { role: "bass" } })), false, "chord-linked clips are not pasted into");
assert.equal(c.acceptsNotes(session.tracks[1]), true);
assert.equal(c.acceptsNotes(session.tracks[2]), false, "audio tracks take no notes");
assert.equal(c.acceptsNotes({ ...session.tracks[1], frozen: true }), false);

// Clips: copied in arrangement order with relative time and track offsets; pasted with clip.duplicate.
const clips = c.copyClips(session, ["p1", "k1"]);
assert.deepEqual(clips.items.map((i) => [i.clipId, i.trackOffset, i.offset]), [["k1", 0, 0], ["p1", 3, 16]]);
assert.equal(clips.span, 20);
const pasted = c.pasteClips(session, clips, 32, "keys");
assert.deepEqual(pasted.request.params.steps, [
  { method: "clip.duplicate", params: { clipId: "k1", startBeat: 32, trackId: "keys" } },
  { method: "clip.duplicate", params: { clipId: "p1", startBeat: 48, trackId: "pad" } },
]);
assert.deepEqual(pasted.skipped, []);

// The first copied track goes to the chosen track; a MIDI clip cannot land on an audio track or off the end.
const moved = c.pasteClips(session, clips, 0, "bass");
assert.deepEqual(moved.request.params.steps, [{ method: "clip.duplicate", params: { clipId: "k1", startBeat: 0, trackId: "bass" } }]);
assert.equal(moved.skipped.length, 1, "p1 would land below the last track");
const wrong = c.pasteClips(session, c.copyClips(session, ["a1"]), 0, "keys");
assert.equal(wrong.request, null);
assert.match(wrong.skipped[0], /音频片段只能放到音频轨/);

// Cut MIDI clips come back from their notes; the snapshot does not follow later edits.
const cut = c.copyClips(session, ["k1"], true);
const gone = { ...session, tracks: session.tracks.map((t) => t.id === "keys" ? { ...t, clips: [] } : t) };
const back = c.pasteClips(gone, cut, 4, "bass");
assert.equal(back.request.params.steps[0].method, "midi.add");
assert.deepEqual({ ...back.request.params.steps[0].params, notes: back.request.params.steps[0].params.notes.length },
  { trackId: "bass", name: "k1", startBeat: 4, lengthBeats: 8, notes: 3 });
const cutAudio = c.copyClips(session, ["a1"], true);
const noAudio = { ...session, tracks: session.tracks.map((t) => t.id === "vox" ? { ...t, clips: [] } : t) };
assert.equal(c.pasteClips(noAudio, cutAudio, 0, "vox").request, null, "a deleted audio clip cannot be rebuilt");

// batch.apply results: clip.duplicate may return several IDs for pattern groups.
assert.deepEqual(c.pastedClipIds({ count: 2, results: [{ clipId: "x" }, { clipId: "y", clipIds: ["y", "z"] }] }), ["x", "y", "z"]);
assert.deepEqual(c.pastedClipIds(null), []);

console.log(JSON.stringify({ ok: true, checks: ["copy origin and relative timing", "paste into clip, replace duplicates, grow to bar end in one batch",
  "paste as a new whole-bar clip", "clip copy keeps time and track offsets", "track kind checks", "cut MIDI rebuilds from notes"] }));
