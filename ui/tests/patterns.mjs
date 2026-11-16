// Cross-track pattern helpers and the mock bridge used to design the Pattern dock.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const load = async (file) => {
  const out = await build({ entryPoints: [fileURLToPath(new URL(file, import.meta.url))], bundle: true, write: false, platform: "node", format: "esm" });
  return import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));
};
const P = await load("../src/lib/patterns.ts");
const M = await load("../src/bridge/mockPatterns.ts");

const note = (pitch, startBeat, lengthBeats = 0.25, velocity = 100) => ({ pitch, startBeat, lengthBeats, velocity });

// Step rows: drums one row per sound, melodic lanes on their main pitch.
assert.deepEqual(P.laneRows([], true), [36, 38, 42]);
assert.deepEqual(P.laneRows([note(38, 0), note(36, 1)], true, [36, 38, 42, 46]), [36, 38, 42, 46]);
assert.equal(P.laneRows([note(60, 0), note(64, 0), note(64, 1)], false)[0], 64);
assert.equal(P.stepPitch([], true), 36);
assert.equal(P.stepPitch([], false), 60);

// Toggling keeps every other note and its chance/range fields.
const kept = { ...note(42, 0), chance: 0.5, velocityRange: -10 };
let notes = P.toggleStep([kept], 2, 0.25, 36, 4, 90);
assert.equal(notes.length, 2);
assert.deepEqual(notes.find((n) => n.pitch === 42), kept);
assert.deepEqual(notes.find((n) => n.pitch === 36), note(36, 0.5, 0.25, 90));
assert.equal(P.toggleStep(notes, 2, 0.25, 36, 4).length, 1, "second toggle removes it");
assert.equal(P.toggleStep([], 3, 0.5, 36, 1.75).at(0).lengthBeats, 0.25, "last cell clips at the pattern end");
const steps = P.laneSteps([note(36, 0.5, 0.25, 64), note(38, 0.6)], 2, 0.25, 36);
assert.equal(steps.length, 8);
assert.deepEqual(steps[2], { on: true, other: true, velocity: 64 });

// Session-level helpers.
const clip = (id, startBeat, extra = {}) => ({ id, type: "midi", name: id, startBeat, lengthBeats: 4, offsetBeats: 0, muted: false, notes: [], ...extra });
const track = (id, clips, extra = {}) => ({ id, name: id, kind: "instrument", color: "#fff", clips, plugins: [], ...extra });
const s = {
  patterns: [{ id: "p", name: "A", color: "#fff", lengthBeats: 4, lanes: [], instanceCount: 2 }],
  tracks: [
    track("k", [clip("k1", 0, { patternId: "p", patternInstanceId: "i1" }), clip("k2", 8, { patternId: "p", patternInstanceId: "i2", offsetBeats: 1, lengthBeats: 3 }), clip("k3", 16)]),
    track("b", [clip("b1", 0, { patternId: "p", patternInstanceId: "i1" }), clip("b2", 8, { patternId: "p", patternInstanceId: "i2", offsetBeats: 1, lengthBeats: 3 }), clip("b3", 16), clip("b4", 18)]),
    track("a", [{ ...clip("a1", 16), type: "audio" }], { kind: "audio" }),
  ],
  scenes: [{ id: "s1", name: "主歌", cells: [{ trackId: "k", loop: true, clip: clip("c1", 0, { patternId: "p", patternInstanceId: "i3" }) }] }],
};
const inst = P.patternInstances(s, "p");
assert.deepEqual(inst.map((i) => [i.where, i.startBeat, i.trimmed, i.clipIds.length]), [["timeline", 0, false, 2], ["timeline", 8, true, 2], ["scene", 0, false, 1]]);
assert.equal(inst[2].sceneName, "主歌");
assert.deepEqual(P.expandGroups(s, ["k1", "k3"]).sort(), ["b1", "k1", "k3"]);
assert.deepEqual(P.onePerGroup([{ patternInstanceId: "i1", id: 1 }, { patternInstanceId: "i1", id: 2 }, { id: 3 }]).map((c) => c.id), [1, 3]);
assert.equal(P.synthesizeBlocker(s, ["k3"]), null);
assert.match(P.synthesizeBlocker(s, ["k1"]), /已经属于/);
assert.match(P.synthesizeBlocker(s, ["a1"]), /音频/);
assert.match(P.synthesizeBlocker(s, ["b3"]), /未选中/, "b4 overlaps the b3..b3+4 span on the same track");
assert.equal(P.synthesizeBlocker(s, ["b3", "b4"]), null);
assert.equal(P.patternSubtitle({ ...s.patterns[0], lanes: [{}, {}] }), "1 小节 · 2 条轨 · 用在 2 处");
assert.equal(P.patternLengthText({ lengthBeats: 6 }), "6 拍");

// Mock bridge mirrors the host rules the dock relies on.
const ms = { revision: 1, recording: false, tracks: [track("k", []), track("b", [clip("x", 0)]), track("a", [], { kind: "audio" })], scenes: [{ id: "s1", name: "A", cells: [] }] };
const base = {
  "clip.move": () => "plain", "clip.duplicate": () => "plain",
  "clip.delete": (p) => { for (const t of ms.tracks) t.clips = t.clips.filter((c) => !p.clipIds.includes(c.id)); },
  "midi.set_notes": (p) => { ms.tracks.flatMap((t) => t.clips).find((c) => c.id === p.clipId).notes = p.notes; },
};
const { read, write } = M.mockPatternHandlers(() => ms, base);
const pat = write["pattern.save"]({ name: "G", lengthBeats: 4, lanes: [{ trackId: "k", notes: [note(36, 0)] }] });
assert.throws(() => write["pattern.lane_set"]({ patternId: pat.id, trackId: "a", notes: [] }), /instrument track/);
assert.throws(() => write["pattern.place"]({ patternId: pat.id }), /either startBeat or sceneId/);
const a = write["pattern.place"]({ patternId: pat.id, startBeat: 8 });
const b = write["pattern.place"]({ patternId: pat.id, startBeat: 16 });
assert.throws(() => write["pattern.lane_set"]({ patternId: pat.id, trackId: "b", notes: [], }) && write["pattern.place"]({ patternId: pat.id, startBeat: 0 }), /overlap/);
assert.equal(ms.tracks[1].clips.length, 3, "adding the b lane filled both placements");
write["midi.set_notes"]({ clipId: a.clipIds[0], notes: [note(38, 1)] });
const clipsOf = (inst) => ms.tracks.flatMap((t) => t.clips).filter((c) => c.patternInstanceId === inst);
assert.deepEqual(clipsOf(b.instanceId).find((c) => ms.tracks[0].clips.includes(c)).notes, [note(38, 1)], "edit on one placement reaches the other");
write["clip.move"]({ clipId: a.clipIds[0], startBeat: 24 });
assert.ok(clipsOf(a.instanceId).every((c) => c.startBeat === 24), "moving one member moves the group");
assert.throws(() => write["clip.move"]({ clipId: a.clipIds[0], startBeat: 24, trackId: "b" }), /stay on their assigned lane tracks/);
const dup = write["clip.duplicate"]({ clipId: a.clipIds[0], startBeat: 32 });
assert.equal(dup.clipIds.length, 2);
write["clip.delete"]({ clipIds: [dup.clipIds[0]] });
assert.equal(clipsOf(dup.instanceId).length, 0, "deleting one member deletes the group");
assert.throws(() => write["pattern.remove"]({ patternId: pat.id }), /Remove or detach/);
const u = write["pattern.make_unique"]({ instanceId: b.instanceId });
assert.notEqual(u.patternId, pat.id);
write["pattern.detach"]({ instanceId: b.instanceId });
assert.ok(ms.tracks.flatMap((t) => t.clips).every((c) => c.patternInstanceId !== b.instanceId));
assert.equal(read["pattern.get"]({}).length, 2);
ms.recording = true;
assert.throws(() => write["pattern.save"]({}), /while recording/);
console.log("Pattern helpers and mock bridge passed");
