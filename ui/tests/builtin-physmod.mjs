// afm_physmod panel maths and preview tables: the screens must follow the engine's laws (src/PhysModDSP.h), and the
// preview tables must mirror the native ones.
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
const s = await bundle("../src/components/device/physmodShapes.ts");
const { PHYSMOD_SPECS, PHYSMOD_MATERIALS, PHYSMOD_BODY, PHYSMOD_PRESETS, PHYSMOD_LOW, PHYSMOD_HIGH } = await bundle("../src/bridge/physmodSpecs.ts");

// String: the fundamental's T60 is the set decay (scaled by pitch); damping shortens the upper harmonics only.
close(s.t60At(4, 84), 2, 1e-12, "T60 halves every two octaves");
for (const damping of [0, 40, 100]) close(s.stringT60(s.hz(60), 1, 4, damping), 4, 1e-6, `fundamental T60 at damping ${damping}`);
assert.ok(s.stringT60(s.hz(60), 5, 4, 80) < s.stringT60(s.hz(60), 2, 4, 80), "with damping, higher harmonics die faster");
close(s.stringT60(s.hz(60), 5, 4, 0), 4, 1e-6, "no damping: every harmonic rings as long");
close(s.lossMagnitude(.5, Math.PI), 0, 1e-12, "S = 0.5 nulls Nyquist");
// Pluck: sin(k pi beta) / k^2, the 4th harmonic gone at a quarter.
close(s.pluckLevel(4, .25), 0, 1e-12, "pluck at 25 % has no 4th harmonic");
close(s.pluckLevel(2, .5), 0, 1e-12, "pluck at the middle has no even harmonics");
close(s.pluckLevel(3, .25) / s.pluckLevel(1, .25), 1 / 9, 1e-12, "3rd harmonic at a quarter: 1/9 of the fundamental");
close(s.pickLowpass(1000, 100, 1), 1, 1e-12, "a full-hardness pick does not round the pluck");
assert.ok(s.pickLowpass(1000, 100, 0) < .1, "a soft pick rounds it");
// Mallet: half-sine spectrum, 1 at DC, a null at f tau = 1.5; position weights.
close(s.malletSpectrum(0, .004), 1, 1e-12, "mallet spectrum is 1 at DC");
close(s.malletSpectrum(1.5 / .004, .004), 0, 1e-9, "first null of a half sine at 1.5 / tau");
close(s.malletSpectrum(.5 / .004, .004), Math.PI / 4, 1e-6, "the removable point at f tau = 0.5");
close(s.contactTime(1), .0005, 1e-12, "hardest mallet: 0.5 ms"); close(s.contactTime(0), .008, 1e-12, "softest: 8 ms");
close(s.modeWeight(2, .5), 0, 1e-12, "centre strike leaves out mode 2");
// Partials: strike modes at the material's ratios, T60 = T60 r^-alpha.
const strike = s.partials({ model: 1, material: 0, decay: 6, damping: 50, hardness: 100, position: 13, body: 0, release: 250, velocity: 1, tone: 0, tune: 0 }, 60);
assert.deepEqual(strike.map((x) => x.ratio), [1, 4, 10]);
close(strike[1].t60, 6 / 4, 1e-9, "tuned bar mode 2 rings a quarter as long at damping 50 %");
close(Math.max(...strike.map((x) => x.level)), 1, 1e-12, "levels are relative to the loudest");
const pluck = s.partials({ model: 0, material: 0, decay: 4, damping: 40, hardness: 100, position: 25, body: 0, release: 250, velocity: 1, tone: 0, tune: 0 }, 60);
assert.equal(pluck.length, 16); close(pluck[3].level, 0, 1e-12, "the string screen shows the missing 4th harmonic");
// Body: three resonances; at 98 Hz the first one alone almost triples the level.
close(s.bodyGain(1000, 0), 1, 1e-12, "body 0 is transparent");
assert.ok(s.bodyGain(98, 1) > 2.8 && s.bodyGain(98, 1) < 3.3, `body peak near 3x at 98 Hz: ${s.bodyGain(98, 1)}`);
const shape = s.pluckShape(.2, 1, 100);
assert.ok(Math.abs((shape.indexOf(Math.max(...shape)) + .5) / 100 - .2) <= .01, "the pluck's apex sits at the pluck position");

// Preview tables.
assert.equal(PHYSMOD_SPECS.length, 13);
for (const [id, , min, max, initial, step, , choices] of PHYSMOD_SPECS) {
  assert.ok(min <= initial && initial <= max, `${id} default in range`);
  if (choices) { assert.equal(choices.split("|").length, max - min + 1, `${id} choices`); assert.equal(step, 1); }
}
assert.deepEqual(PHYSMOD_MATERIALS.map((m) => m.modes.length), [3, 5, 7, 7]);
assert.deepEqual(PHYSMOD_MATERIALS[0].modes.map(([r]) => r), [1, 4, 10]);
assert.equal(PHYSMOD_BODY.length, 3);
assert.equal(PHYSMOD_PRESETS.length, 10);
assert.equal(PHYSMOD_HIGH - PHYSMOD_LOW + 1, 61);
const { mockPhysModTelemetry } = await bundle("../src/bridge/mockPhysMod.ts");
const t = mockPhysModTelemetry("x");
assert.ok(t.notes.length >= 1 && t.scope.length === 192);
console.log("builtin-physmod ok");
