// Logical Editor rule helpers, reference evaluator and mock bridge (preview / select never change the project).
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const load = async (file) => {
  const out = await build({ entryPoints: [fileURLToPath(new URL(file, import.meta.url))], bundle: true, write: false, platform: "node", format: "esm" });
  return import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));
};
const L = await load("../src/lib/logical.ts");
const M = await load("../src/bridge/mockLogical.ts");

const n = (pitch, startBeat, extra = {}) => ({ pitch, startBeat, lengthBeats: 0.5, velocity: 90, ...extra });
// Two chords (C E G on beat 0, A C E on beat 2), a lone offbeat note and a ghost note.
const notes = [n(60, 0), n(64, 0), n(67, 0), n(57, 2), n(60, 2.005), n(64, 2), n(72, 1.5, { velocity: 15 }), n(62, 3, { lengthBeats: 0.1, chance: 0.5, muted: true })];
const ctx = { clipStartBeat: 0, clipLengthBeats: 8, barAt: (b) => ({ start: Math.floor(b / 4) * 4, meterBeat: 1 }), scalePitchClasses: [0, 2, 4, 5, 7, 9, 11] };
const match = (...conditions) => L.matchNotes(notes, conditions, ctx);

// Conditions.
assert.deepEqual(match(), [0, 1, 2, 3, 4, 5, 6, 7], "no conditions match everything");
assert.deepEqual(match({ property: "velocity", op: "lt", value: 20 }), [6]);
assert.deepEqual(match({ property: "pitch", op: "inside", value: 60, value2: 64 }), [0, 1, 4, 5, 7]);
assert.deepEqual(match({ property: "pitch", op: "outside", value: 60, value2: 70 }), [3, 6]);
assert.deepEqual(match({ property: "pitch", op: "ge", value: 64, not: true }), [0, 3, 4, 7], "not inverts");
assert.deepEqual(match({ property: "pitchClass", op: "in", values: [0] }), [0, 4, 6]);
assert.deepEqual(match({ property: "chordRank", op: "eq", value: -1 }, { property: "chordSize", op: "ge", value: 2 }), [2, 5], "top note of each chord within 1/64 beat");
assert.deepEqual(match({ property: "chordRank", op: "eq", value: 0 }, { property: "chordSize", op: "ge", value: 2 }), [0, 3]);
assert.deepEqual(match({ property: "chordSize", op: "eq", value: 1 }), [6, 7]);
assert.deepEqual(match({ property: "beatPosition", op: "inside", value: 0.375, value2: 0.625, grid: 1 }), [6], "offbeat eighth");
assert.deepEqual(match({ property: "barBeat", op: "eq", value: 1 }), [0, 1, 2]);
assert.deepEqual(match({ property: "muted", op: "eq", value: true }), [7]);
assert.deepEqual(match({ property: "chance", op: "lt", value: 1 }), [7]);
assert.deepEqual(match({ property: "length", op: "lt", value: 0.125 }), [7]);
// index follows onset order then pitch: 0,1,2 (beat 0), 6 (1.5), 3,5 (beat 2), 4 (2.005), 7 (3) -> every 2nd starting at the first.
assert.deepEqual(match({ property: "index", op: "every", value: 2, value2: 0 }).sort((a, b) => a - b), [0, 2, 3, 4], "offset counts from 0 like the host");
assert.deepEqual(match({ property: "index", op: "every", value: 2, value2: 1 }).sort((a, b) => a - b), [1, 5, 6, 7]);
assert.deepEqual(match({ property: "inScale", op: "eq", value: false }), []);
assert.throws(() => L.matchNotes(notes, [{ property: "inScale", op: "eq", value: true }], { ...ctx, scalePitchClasses: null }), /key is off/);
assert.deepEqual(L.matchNotes(notes, [], ctx, [1, 6]), [1, 6], "scope limits to the selection");

// Actions and clamping.
const rnd = () => 0.5;
assert.equal(L.applyActions(notes[0], [{ property: "pitch", op: "add", value: 12 }], ctx, rnd).note.pitch, 72);
assert.equal(L.applyActions(notes[0], [{ property: "pitch", op: "mirror", value: 62 }], ctx, rnd).note.pitch, 64);
const hi = L.applyActions(n(120, 0), [{ property: "pitch", op: "add", value: 12 }], ctx, rnd);
assert.deepEqual([hi.note.pitch, hi.clamped], [127, true]);
assert.equal(L.applyActions(n(61, 0), [{ property: "pitch", op: "toScale" }], ctx, rnd).note.pitch, 60, "ties resolve downward");
assert.equal(L.applyActions(notes[0], [{ property: "velocity", op: "multiply", value: 50 }], ctx, rnd).note.velocity, 45);
assert.equal(L.applyActions(n(60, 0, { velocity: 120 }), [{ property: "velocity", op: "compress", value: 90, value2: 0.5 }], ctx, rnd).note.velocity, 105);
assert.equal(L.applyActions(n(60, 0, { velocity: 30 }), [{ property: "velocity", op: "limit", value: 70, value2: 110 }], ctx, rnd).note.velocity, 70);
const low = L.applyActions(n(60, 0, { velocity: 5 }), [{ property: "velocity", op: "add", value: -20 }], ctx, rnd);
assert.deepEqual([low.note.velocity, low.clamped], [1, true]);
assert.equal(L.applyActions(n(60, 7.9), [{ property: "length", op: "set", value: 4 }], ctx, rnd).note.lengthBeats.toFixed(3), "0.100", "length fits the clip");
assert.equal(L.applyActions(notes[0], [{ property: "position", op: "add", value: 1 }, { property: "position", op: "add", value: 0.5 }], ctx, rnd).note.startBeat, 1.5, "actions stack in order");
assert.equal(L.applyActions(notes[7], [{ property: "muted", op: "toggle" }], ctx, rnd).note.muted, false);
assert.equal(L.applyActions(notes[0], [{ property: "chance", op: "set", value: 0.25 }], ctx, rnd).note.chance, 0.25);

// Whole rules.
const del = L.runRule(notes, { mode: "delete", conditions: [{ property: "velocity", op: "lt", value: 20 }], actions: [] }, ctx);
assert.equal(del.notes.length, 7);
const copy = L.runRule(notes, { mode: "copy", conditions: [{ property: "chordSize", op: "ge", value: 3 }], actions: [{ property: "pitch", op: "add", value: 12 }] }, ctx);
assert.equal(copy.notes.length, notes.length + 6);
assert.equal(copy.notes.at(-1).noteId, undefined, "copies get a fresh id from the host");
const r1 = L.runRule(notes, { mode: "transform", conditions: [], actions: [{ property: "velocity", op: "random", value: 8 }] }, ctx, 7);
const r2 = L.runRule(notes, { mode: "transform", conditions: [], actions: [{ property: "velocity", op: "random", value: 8 }] }, ctx, 7);
const r3 = L.runRule(notes, { mode: "transform", conditions: [], actions: [{ property: "velocity", op: "random", value: 8 }] }, ctx, 8);
assert.deepEqual(r1.notes, r2.notes, "same seed, same result");
assert.notDeepEqual(r1.notes, r3.notes);

// Rule checks and wording.
assert.deepEqual(L.ruleProblems({ mode: "transform", conditions: [], actions: [] }).map((p) => p.where), ["rule"]);
assert.equal(L.ruleProblems({ mode: "select", conditions: [{ property: "pitch", op: "lt", value: NaN }], actions: [] })[0].index, 1);
assert.equal(L.ruleProblems({ mode: "select", conditions: [{ property: "index", op: "every", value: 2, value2: 3 }], actions: [] })[0].text, "「每 N 个中的第 M 个」要求 1 ≤ M ≤ N");
assert.deepEqual(L.errorRow("Condition 3: op \"in\" is not valid for velocity"), { where: "condition", index: 3 });
assert.equal(L.errorRow("Clip not found"), null);
assert.equal(L.describeRule(L.FACTORY_PRESETS[0]), "删除力度 < 20 的音符");
assert.equal(L.describeRule({ mode: "copy", conditions: [], actions: [{ property: "pitch", op: "add", value: 12 }] }), "为全部音符叠加一份副本：音高加 12 半音");
assert.equal(L.describeCondition({ property: "chordRank", op: "eq", value: -1 }), "是和弦中的最高音");
assert.equal(L.describeAction({ property: "velocity", op: "add", value: NaN }), "力度加 ？");
assert.equal(L.describeCondition({ property: "pitch", op: "inside", value: 36, value2: 84 }), "音高在 C2–C6");
for (const p of L.FACTORY_PRESETS) assert.deepEqual(L.ruleProblems(p), [], `factory preset ${p.name} is complete`);
for (const prop of Object.keys(L.COND_PROPS)) assert.deepEqual(L.ruleProblems({ mode: "select", conditions: [L.defaultCondition(prop)], actions: [] }), [], `default ${prop} condition is valid`);
for (const [prop, meta] of Object.entries(L.ACT_PROPS)) for (const op of meta.ops)
  assert.deepEqual(L.ruleProblems({ mode: "transform", conditions: [], actions: [L.defaultAction(prop, op)] }), [], `default ${prop} ${op} action is valid`);

// Mock bridge: preview and select are read-only, presets are user-level and factory ones are protected.
const s = { revision: 1, midiEditor: { root: 0, mode: "major", fold: false, snap: false }, timeSignatureMap: [{ beat: 0, numerator: 4, denominator: 4 }],
  tracks: [{ id: "t", clips: [{ id: "c", type: "midi", startBeat: 0, lengthBeats: 8, notes: structuredClone(notes) }, { id: "h", type: "midi", startBeat: 8, lengthBeats: 4, notes: [], harmonyPart: "bass" }] }] };
const H = M.mockLogicalHandlers(() => s, (b) => ({ start: Math.floor(b / 4) * 4, meterBeat: 1 }));
const params = { targets: [{ clipId: "c" }], mode: "delete", conditions: [{ property: "velocity", op: "lt", value: 20 }], actions: [] };
assert.ok(H.readOnly("midi.logical", { ...params, preview: true }));
assert.ok(H.readOnly("midi.logical", { ...params, mode: "select" }));
assert.ok(!H.readOnly("midi.logical", params));
assert.ok(H.readOnly("midi.logical", { targets: params.targets, presetName: "只选和弦最低音" }), "a select preset is read-only");
assert.equal(L.describeCondition({ property: "index", op: "every", value: 4, value2: 2 }), "每 4 个中的第 3 个");
assert.equal(L.describeAction({ property: "velocity", op: "compress", value: 90, value2: 0.5 }), "力度以 90 为中心缩放到 50%");
assert.equal(L.ruleProblems({ mode: "select", conditions: [{ property: "pitch", op: "inside", value: 70, value2: 60 }], actions: [] })[0].text, "下限不能大于上限");
const pv = H.read["midi.logical:readonly"]({ ...params, preview: true });
assert.deepEqual([pv.matchedCount, pv.clips[0].matched, pv.clips[0].notes.length, s.tracks[0].clips[0].notes.length], [1, [6], 7, 8]);
const done = H.write["midi.logical"](params);
assert.deepEqual([done.changed, s.tracks[0].clips[0].notes.length], [1, 7]);
assert.throws(() => H.write["midi.logical"]({ ...params, targets: [{ clipId: "h" }] }), /Detach the harmony part/);
assert.throws(() => H.write["midi.logical"]({ ...params, mode: "transform" }), /require 1\.\.16 actions/);
assert.throws(() => H.write["midi.logical"]({ ...params, actions: [{ property: "pitch", op: "add", value: 1 }] }), /must be empty in select or delete/);
assert.throws(() => H.write["midi.logical"]({ targets: params.targets, presetName: "所有音符高八度叠加", conditions: [] }), /cannot be combined/);
assert.throws(() => H.write["midi.logical"]({ targets: [] , mode: "select" }), /Choose 1\.\.128 MIDI clips/);
H.write["logical.preset_save"]({ name: " 我的 ", preset: { mode: "transform", conditions: [], actions: [{ property: "velocity", op: "set", value: 100 }] } });
assert.equal(H.read["logical.presets"]().user[0].name, "我的");
H.write["logical.preset_save"]({ name: "我的", preset: { mode: "transform", conditions: [], actions: [{ property: "velocity", op: "set", value: 90 }] } });
assert.equal(H.read["logical.presets"]().user.length, 1, "same name overwrites");
assert.throws(() => H.write["logical.preset_save"]({ name: "所有音符高八度叠加", preset: { mode: "copy", conditions: [], actions: [{ property: "pitch", op: "add", value: 12 }] } }), /Factory preset cannot be overwritten/);
assert.throws(() => H.write["logical.preset_delete"]({ name: "所有音符高八度叠加" }), /Factory preset cannot be deleted/);
assert.throws(() => H.write["logical.preset_save"]({ name: "a\nb", preset: { mode: "select", conditions: [], actions: [] } }), /one line/);
H.write["logical.preset_delete"]({ name: "我的" });
assert.equal(H.read["logical.presets"]().user.length, 0);
console.log("Logical Editor helpers and mock bridge passed");
