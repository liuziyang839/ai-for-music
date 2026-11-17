// Drum row velocity shapes (力度型) and paint strokes.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
const out = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/drumAccents.ts", import.meta.url))], bundle: true, write: false, platform: "node", format: "esm" });
const A = await import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));

const hit = (index, velocity = 100) => ({ index, velocity, repeats: 1, offset: 0, gate: 0.8 });
const hats = { note: 42, cycle: 0, steps: Array.from({ length: 16 }, (_, i) => hit(i)) };
const vel = (lane) => lane.steps.map((s) => s.velocity);

// 16th hats: beat strong, "&" medium, e/a soft.
assert.deepEqual(vel(A.shapeVelocities(hats, 0.25, "beat")).slice(0, 8), [115, 65, 85, 65, 115, 65, 85, 65]);
// 8th hats on a 1/8 grid: on-beat strong, offbeat medium.
assert.deepEqual(vel(A.shapeVelocities({ ...hats, steps: [hit(0), hit(1), hit(2), hit(3)] }, 0.5, "beat")), [115, 85, 115, 85]);
// Triplets: only the beat is accented.
assert.deepEqual(vel(A.shapeVelocities({ ...hats, steps: [hit(0), hit(1), hit(2), hit(3)] }, 1 / 3, "beat")), [115, 65, 65, 115]);
// Alternate follows lit order, not grid position.
// Steps stored as [6, 0, 3]; lit order 0, 3, 6 -> strong, soft, strong.
assert.deepEqual(vel(A.shapeVelocities({ ...hats, steps: [hit(6), hit(0), hit(3)] }, 0.25, "alternate")), [115, 115, 65]);
assert.deepEqual(vel(A.shapeVelocities(hats, 0.25, "downbeat")).slice(0, 5), [115, 65, 65, 65, 115]);
const up = vel(A.shapeVelocities(hats, 0.25, "crescendo"));
assert.equal(up[0], 50); assert.equal(up[15], 120); assert.ok(up.every((v, i) => !i || v >= up[i - 1]));
const down = vel(A.shapeVelocities(hats, 0.25, "decrescendo"));
assert.equal(down[0], 120); assert.equal(down[15], 50);
const h1 = vel(A.shapeVelocities(hats, 0.25, "humanize")), h2 = vel(A.shapeVelocities(hats, 0.25, "humanize"));
assert.deepEqual(h1, h2, "humanize is deterministic");
assert.ok(h1.every((v) => v >= 90 && v <= 110) && new Set(h1).size > 4);
assert.deepEqual([...new Set(vel(A.shapeVelocities({ ...hats, steps: [hit(0, 30), hit(5, 127)] }, 0.25, "flat")))], [100]);
// Shapes keep other step fields and never leave 1..127.
const loud = A.shapeVelocities({ ...hats, steps: [{ ...hit(0, 125), repeats: 3, probability: 0.5 }] }, 0.25, "humanize");
assert.equal(loud.steps[0].repeats, 3); assert.equal(loud.steps[0].probability, 0.5); assert.ok(loud.steps[0].velocity <= 127);

// Paint: lights or clears one cell, keeps an existing hit untouched, returns the same lane on no-op.
const empty = { note: 36, cycle: 0, steps: [] };
const make = (i) => hit(i);
const a = A.paintStep(empty, 3, true, make); assert.deepEqual(a.steps.map((s) => s.index), [3]);
const b = A.paintStep(A.paintStep(a, 1, true, make), 3, true, make); assert.deepEqual(b.steps.map((s) => s.index), [1, 3]);
assert.equal(A.paintStep(b, 3, true, make), b);
const kept = A.paintStep({ ...empty, steps: [hit(2, 40)] }, 2, true, make); assert.equal(kept.steps[0].velocity, 40);
assert.deepEqual(A.paintStep(b, 1, false, make).steps.map((s) => s.index), [3]);
console.log("drum-accents: ok");
