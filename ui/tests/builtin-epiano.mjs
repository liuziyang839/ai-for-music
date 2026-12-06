// afm_epiano panel maths and preview tables: the curves the screens draw must follow the engine's laws
// (src/EPianoDSP.h), and the preview spec table must mirror the native parameter table.
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
async function bundle(path) {
  const result = await build({ entryPoints: [fileURLToPath(new URL(path, import.meta.url))], bundle: true, write: false, platform: "node", format: "cjs" });
  const module = { exports: {} };
  new Function("require", "module", "exports", result.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
}
const close = (actual, expected, tolerance, label) => assert.ok(Math.abs(actual - expected) <= tolerance, `${label}: ${actual} vs ${expected}`);
const db = (x) => 20 * Math.log10(Math.max(x, 1e-15));

const s = await bundle("../src/components/device/epianoShapes.ts");
const { EPIANO_SPECS, EPIANO_MODELS, EPIANO_PRESETS, EPIANO_BELL_RATIO } = await bundle("../src/bridge/epianoSpecs.ts");

// Pickup laws: the Lorentzian's steepest slope is 3 sqrt(3) / 8 at 1/sqrt(3); the reed's 1 / (1 - y) has slope 1 at rest.
close(s.slope(0, 1 / Math.sqrt(3)), s.LORENTZ_SLOPE_MAX, 1e-12, "Lorentzian slope maximum");
assert.ok(s.slope(0, .5) < s.LORENTZ_SLOPE_MAX && s.slope(0, .7) < s.LORENTZ_SLOPE_MAX, "no steeper point");
close(s.slope(1, 0), 1, 1e-12, "reed slope at rest");
close(s.field(1, .5), 2, 1e-12, "reed field 1 / (1 - y)");
assert.ok(s.reedLimit(1.2)[0] < .95 && s.reedLimit(1.2)[0] > .94 && s.reedLimit(5)[0] <= .95 + 1e-12, "the reed never passes 0.95 of the gap");
close(s.reedLimit(.7)[0], .7, 0, "below the knee the reed moves freely");

// Small swing: the fundamental is h * phi'(y0) / max (tine) or h (reed), nothing else.
const tiny = s.harmonics(s.cycle(0, 40, 0, 1, 512), 4);
close(tiny[0], s.slope(0, s.restOf(0, 40)) / s.LORENTZ_SLOPE_MAX, 2e-3, "tine small-swing level");
assert.ok(db(tiny[1] / tiny[0]) < -25, "tine small swing is nearly pure");
close(s.harmonics(s.cycle(1, 35, 0, .5, 512), 1)[0], .5, 3e-3, "reed small-swing level scales with the hammer");
// A centred tine has no fundamental: the octave dominates.
const centred = s.harmonics(s.cycle(0, 0, 40, 1, 512), 3);
assert.ok(centred[0] < 1e-9 && centred[1] > 1e-3, "centred tine: octave, no fundamental");
// Bark: the second harmonic rises against the first with the hammer.
const h2 = [.25, .5, 1].map((h) => { const [a, b] = s.harmonics(s.cycle(0, 40, 60, h, 512), 2); return db(b / a); });
assert.ok(h2[0] < h2[1] && h2[1] < h2[2], `bark grows with the strike: ${h2}`);
const reed = s.harmonics(s.cycle(1, 55, 85, 1, 512), 3);
assert.ok(reed[1] / reed[0] > .1, "a hard reed strike is rich in even harmonics");

// Velocity, decay laws.
close(s.hammerOf(.5, 1.5), .5 ** 1.5, 1e-12, "h = v^s");
close(s.hammerOf(.3, 0), 1, 0, "sensitivity 0: full strike");
close(s.t60At(8, 60), 8, 0, "T60 at middle C");
close(s.t60At(8, 84), 4, 1e-12, "two octaves up: half");
close(s.hz(69, 1200), 880, 1e-9, "cents");

// Preview tables mirror the native ones.
assert.equal(EPIANO_SPECS.length, 16);
assert.equal(new Set(EPIANO_SPECS.map((x) => x[0])).size, 16);
for (const [id, , min, max, initial, step, , choices] of EPIANO_SPECS) {
  assert.ok(min <= initial && initial <= max, `${id} default in range`);
  if (choices) { assert.equal(choices.split("|").length, max - min + 1, `${id} choice count`); assert.equal(step, 1, `${id} choice step`); }
}
assert.deepEqual(EPIANO_MODELS.map((m) => [m.low, m.high]), [[28, 100], [33, 96]]);
assert.equal(EPIANO_MODELS[0].high - EPIANO_MODELS[0].low + 1, 73);
assert.equal(EPIANO_MODELS[1].high - EPIANO_MODELS[1].low + 1, 64);
close(EPIANO_BELL_RATIO, (4.694 / 1.875) ** 2, 2e-3, "bell ratio = second cantilever mode");
assert.equal(EPIANO_PRESETS.length, 10);

// Mock telemetry lights a chord.
const { mockEPianoTelemetry } = await bundle("../src/bridge/mockEPiano.ts");
const t = mockEPianoTelemetry("x");
assert.ok(t.notes.length >= 3 && t.notes.every(([n, l]) => n >= 0 && n < 128 && l >= 0 && l <= 1));
console.log("builtin-epiano ok");
