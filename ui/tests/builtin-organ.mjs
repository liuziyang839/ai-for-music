// afm_organ panel maths and preview tables: the screens must follow the engine's laws (src/OrganDSP.h), and the
// preview tables must mirror the native ones (the wheel list is generated from the engine).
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

const s = await bundle("../src/components/device/organShapes.ts");
const { ORGAN_SPECS, ORGAN_DRAWBARS, ORGAN_WHEELS, ORGAN_PRESETS, ORGAN_REGISTRATIONS, ORGAN_LOWEST_NOTE, ORGAN_KEY_COUNT } = await bundle("../src/bridge/organSpecs.ts");

// Wheels: the screen's gear-ratio formula reproduces the engine's list exactly; A = 440, the top F# = 5924.6 Hz.
assert.equal(ORGAN_WHEELS.length, 91);
for (let w = 1; w <= 91; w++) close(s.wheelHz(w), ORGAN_WHEELS[w - 1], 1e-5, `wheel ${w}`);
close(s.wheelHz(46), 440, 1e-12, "A = 440");
close(s.wheelHz(91), 5924.571428571428, 1e-9, "F#8");
for (let w = 13; w <= 84; w++) assert.ok(Math.abs(s.centsFromEqual(w)) < 1, `wheel ${w} within a cent of equal temperament`);
// Foldback: the lowest C's 16' folds onto its 8'; the top C's upper drawbars fold below wheel 92.
assert.equal(s.wheelFor(0, 0), 13);
assert.deepEqual([...Array(9).keys()].map((b) => s.wheelFor(60, b)), [61, 80, 73, 85, 80, 85, 89, 80, 85]);
assert.ok(s.folded(0, 0) && !s.folded(12, 0) && s.folded(60, 8) && !s.folded(24, 8));
assert.equal(s.keyForNote(24), 0); assert.equal(s.keyForNote(108), 60); assert.equal(s.keyForNote(60), 24);
// Drawbars: 3 dB a step, 0 off; coinciding wheels add.
close(20 * Math.log10(s.drawbarGain(5)), -9, 1e-9, "drawbar 5 = -9 dB");
assert.equal(s.drawbarGain(0), 0);
const low = s.registrationSpectrum(0, [8, 0, 8, 0, 0, 0, 0, 0, 0]);
assert.equal(low.length, 1); close(low[0].amplitude, 2 * s.BUSBAR, 1e-12, "16' and 8' share a wheel at the bottom");
assert.ok(low[0].folded);
assert.equal(s.registrationSpectrum(24, [8, 8, 8, 8, 8, 8, 8, 8, 8]).length, 9, "C4: nine different wheels");
assert.equal(s.registrationSpectrum(24, [0, 0, 0, 0, 0, 0, 0, 0, 8], true).length, 0, "percussion silences the 1'");
// Leslie ramp law: 90 % of a change at the ramp time.
close(s.rotorSpeed(0.8, 6.667, 0.9, 0.9), 0.8 + 0.9 * (6.667 - 0.8), 1e-9, "horn ramp");

// Preview tables.
assert.equal(ORGAN_SPECS.length, 23);
for (const [id, , min, max, initial, step, , choices] of ORGAN_SPECS) {
  assert.ok(min <= initial && initial <= max, `${id} default in range`);
  if (choices) { assert.equal(choices.split("|").length, max - min + 1, `${id} choices`); assert.equal(step, 1); }
}
assert.deepEqual(ORGAN_DRAWBARS.map((b) => b.semitones), [...s.FOOTAGE_SEMITONES]);
assert.deepEqual(ORGAN_DRAWBARS.map((b) => b.tip), ["brown", "brown", "white", "white", "black", "white", "black", "black", "white"]);
assert.equal(ORGAN_LOWEST_NOTE, 36); assert.equal(ORGAN_KEY_COUNT, 61);
assert.equal(ORGAN_PRESETS.length, 10);
for (const [, name] of ORGAN_PRESETS) assert.match(ORGAN_REGISTRATIONS[name], /^[0-8]{9}$/);

const { mockOrganTelemetry } = await bundle("../src/bridge/mockOrgan.ts");
const t = mockOrganTelemetry("x");
assert.ok(t.keysHeld.length >= 3 && t.hornHz > 0 && t.drumHz > 0);
// Live scope (InstrumentScope.h): 192 points within full scale and a pitch, for every instrument window's header LCD.
const { mockScope } = await bundle("../src/bridge/mockScope.ts");
for (const kind of ["multisample", "drums", "epiano", "organ"]) {
  const { scope, scopeHz } = mockScope(kind);
  assert.equal(scope.length, 192, kind);
  assert.ok(scope.every((v) => Math.abs(v) <= 1) && scope.some((v) => Math.abs(v) > .05), `${kind} scope level`);
  assert.ok(kind === "drums" ? scopeHz === 0 : scopeHz > 20, `${kind} scope pitch`);
}
assert.equal(t.scope.length, 192);
console.log("builtin-organ ok");
