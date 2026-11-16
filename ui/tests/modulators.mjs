// Track modulators: reference evaluator (shapes, sync, steps, depth) and the browser mock bridge.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const load = async (file) => {
  const out = await build({ entryPoints: [fileURLToPath(new URL(file, import.meta.url))], bundle: true, write: false, platform: "node", format: "esm" });
  return import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));
};
const L = await load("../src/lib/modulators.ts");
const M = await load("../src/bridge/mockModulators.ts");
const near = (a, b, msg, eps = 1e-6) => assert.ok(Math.abs(a - b) < eps, `${msg}: ${a} vs ${b}`);

// Shapes over one cycle (unipolar).
near(L.lfoShape("sine", 0), 0, "sine starts at the bottom");
near(L.lfoShape("sine", 0.5), 1, "sine peaks half way");
near(L.lfoShape("triangle", 0.25), 0.5, "triangle rises linearly");
near(L.lfoShape("saw_up", 0.75), 0.75, "saw up");
near(L.lfoShape("saw_down", 0.75), 0.25, "saw down");
assert.equal(L.lfoShape("square", 0.2), 1); assert.equal(L.lfoShape("square", 0.7), 0);
assert.equal(L.lfoShape("sample_hold", 0.1, 3), L.lfoShape("sample_hold", 0.9, 3), "sample & hold holds within a cycle");
assert.notEqual(L.lfoShape("sample_hold", 0.5, 3), L.lfoShape("sample_hold", 0.5, 4), "and changes per cycle");
assert.equal(L.lfoShape("smooth_random", 0.999, 2).toFixed(3), L.lfoShape("smooth_random", 0, 3).toFixed(3), "smooth random is continuous");

// Tempo sync: the same beat always has the same phase; bipolar maps to -1..1.
const lfo = { id: "a", type: "lfo", name: "LFO 1", enabled: true, targets: [], rate: 1, phase: 0, bipolar: true, shape: "sine", sync: "tempo" };
near(L.evaluate(lfo, 0), -1, "bipolar sine bottom");
near(L.evaluate(lfo, 0.5), 1, "bipolar sine top at half a beat");
near(L.evaluate(lfo, 7.5), L.evaluate(lfo, 0.5), "tempo-synced phase depends only on beat position");
near(L.evaluate({ ...lfo, phase: 0.5 }, 0), 1, "phase offset");
near(L.evaluate({ ...lfo, bipolar: false }, 0.5), 1, "unipolar top");
// Free Hz: 2 Hz at 120 BPM = one cycle per beat.
near(L.evaluate({ ...lfo, sync: "free", rate: 2 }, 0.5, 120), 1, "free rate in Hz");

// Steps and glide.
const step = { id: "s", type: "step", name: "步进 1", enabled: true, targets: [], steps: [0, 1, 0.5], stepBeats: 0.25, glide: 0, bipolar: false };
assert.equal(L.evaluate(step, 0.3), 1); assert.equal(L.evaluate(step, 0.6), 0.5); assert.equal(L.evaluate(step, 0.8), 0, "steps wrap");
near(L.evaluate({ ...step, glide: 0.5 }, 0.25 * 0.75), 0.5, "glide ramps to the next step in the last half");

// Depth is additive and clamped.
near(L.applyDepth(0.5, 1, 0.25), 0.75, "positive depth"); near(L.applyDepth(0.5, 1, -0.75), 0, "clamped at 0");
near(L.applyDepth(0.9, 1, 0.5), 1, "clamped at 1");

// Preview window and labels.
assert.equal(L.previewBeats(lfo), 2, "two cycles");
assert.equal(L.previewBeats(step), 0.75, "one pass of the steps");
assert.equal(L.describe(lfo), "正弦 · 每 1/4 一圈");
assert.equal(L.describe({ ...step, glide: 0.2 }), "3 步 · 每步 1/16 · 滑音");
assert.equal(L.depthLabel(-0.35), "-35%");
assert.equal(L.nextName("envelope", [{ name: "包络 1" }]), "包络 2");

// Mock bridge.
const state = { revision: 1, playing: false, tracks: [
  { id: "t1", name: "Synth", plugins: [{ id: "p1" }] }, { id: "t2", name: "Kick", plugins: [] },
] };
const params = { cutoff: { normalized: 0.4 }, res: { normalized: 0.2, macroId: "m1" } };
const H = M.mockModulatorHandlers({ state: () => state, beat: () => 0.5, bpm: () => 120,
  param: (i, p) => i === "p1" ? params[p] : undefined, trackOf: (i) => i === "p1" ? "t1" : undefined });
const created = H.write["modulator.configure"]({ trackId: "t1", type: "lfo", targets: [{ instanceId: "p1", parameterId: "cutoff", depth: 0.25 }] });
assert.equal(created.modulator.name, "LFO 1"); assert.equal(created.modulator.shape, "sine"); assert.equal(state.tracks[0].modulatorCount, 1);
const values = H.read["modulator.values"]({ trackId: "t1" });
near(values.values[created.modulatorId], 1, "LFO top at beat 0.5");
near(values.targets[0].modulated, 0.65, "base 0.4 + 1 x 0.25");
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", modulatorId: created.modulatorId, targets: [{ instanceId: "p1", parameterId: "res", depth: 0.5 }] }), /controlled by a track macro/);
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", modulatorId: created.modulatorId,
  targets: [{ instanceId: "p1", parameterId: "cutoff", depth: 0.5 }, { instanceId: "p1", parameterId: "cutoff", depth: 0.1 }] }), /Duplicate/);
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", modulatorId: created.modulatorId, settings: { rate: 100 } }), /LFO tempo rate must be between/);
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", modulatorId: created.modulatorId, settings: { attackMs: 5 } }), /Unknown setting 'attackMs' for lfo/);
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", type: "wobble" }), /Unknown modulator type/);
const env = H.write["modulator.configure"]({ trackId: "t1", type: "envelope", settings: { source: "t2" } });
assert.equal(env.modulator.source, "t2");
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", modulatorId: env.modulatorId, settings: { source: "t1" } }), /empty source/);
assert.deepEqual(H.modulatorIds("t1", "p1", "cutoff"), [created.modulatorId]);
for (let i = 0; i < 6; i++) H.write["modulator.configure"]({ trackId: "t1", type: "step" });
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", type: "step" }), /already has 8 modulators/);
H.write["modulator.configure"]({ trackId: "t1", modulatorId: created.modulatorId, enabled: false });
assert.equal(H.read["modulator.values"]({ trackId: "t1" }).targets.length, 0, "disabled modulators do not move targets");
H.write["modulator.remove"]({ trackId: "t1", modulatorId: created.modulatorId });
assert.equal(H.modulatorIds("t1", "p1", "cutoff"), undefined);
assert.throws(() => H.write["modulator.remove"]({ trackId: "t1", modulatorId: created.modulatorId }), /Track modulator not found/);
state.tracks[0].frozen = true;
assert.throws(() => H.write["modulator.configure"]({ trackId: "t1", type: "lfo" }), /Unfreeze/);
console.log("modulators ok");
