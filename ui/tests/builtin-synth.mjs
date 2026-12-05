// afm_synth panel maths and preview tables: the curves the panel draws must
// match the engine's documented responses, and the preview spec table must
// match the parameter table the native host reports.
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
async function bundle(path) {
  const result = await build({ entryPoints: [fileURLToPath(new URL(path, import.meta.url))], bundle: true, write: false,
    platform: "node", format: "cjs" });
  const module = { exports: {} };
  new Function("require", "module", "exports", result.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
}

const shapes = await bundle("../src/components/device/synthShapes.ts");
const { SYNTH_SPECS } = await bundle("../src/bridge/synthSpecs.ts");
const close = (actual, expected, tolerance, label) => assert.ok(Math.abs(actual - expected) <= tolerance, `${label}: ${actual} vs ${expected}`);

// Filter curves: Butterworth 12/24 dB at resonance 0, ladder slope, band-pass peak, notch.
close(shapes.filterResponseDb(0, 1000, 0, 1000), -3, .2, "LP12 at cutoff");
close(shapes.filterResponseDb(0, 1000, 0, 4000), -24, .6, "LP12 two octaves up");
close(shapes.filterResponseDb(1, 1000, 0, 1000), -3, .2, "LP24 at cutoff");
close(shapes.filterResponseDb(1, 1000, 0, 4000), -48, 1, "LP24 two octaves up");
close(shapes.filterResponseDb(3, 1000, 0, 250), -48, 1, "HP24 two octaves down");
close(shapes.filterResponseDb(7, 500, 0, 16000) - shapes.filterResponseDb(7, 500, 0, 8000), -24, 1, "ladder slope");
close(shapes.filterResponseDb(4, 1000, .5, 1000), 0, .1, "band-pass peak");
assert.ok(shapes.filterResponseDb(5, 1000, .5, 1000) < -40, "notch at cutoff");
assert.ok(shapes.filterResponseDb(0, 1000, .9, 1000) > 12, "resonance peak");

// Wavetables: basic table keyframes, peak normalisation, warp modes keep the length.
const sine = shapes.tableFrame(0, 0, 64);
close(sine[16], 1, 1e-6, "sine quarter cycle");
const square = shapes.tableFrame(0, 1, 64);
assert.ok(square.slice(1, 31).every((v) => v > .99) && square.slice(33, 63).every((v) => v < -.99), "square at position 1");
for (let table = 0; table < 10; table++) for (const x of [0, .5, 1]) {
  const frame = shapes.tableFrame(table, x, 96);
  close(Math.max(...frame.map(Math.abs)), 1, 1e-9, `table ${table} at ${x} peak`);
}
for (let warp = 0; warp < 9; warp++) {
  const shape = shapes.warpedShape(2, .5, warp, .6, 128);
  assert.equal(shape.length, 128);
  assert.ok(shape.every(Number.isFinite), `warp ${warp} finite`);
}
assert.deepEqual(shapes.warpedShape(0, 0, 4, 0, 32), shapes.warpedShape(0, 0, 0, 0, 32), "squeeze at amount 0 is the plain table");
assert.ok(shapes.warpedShape(0, 0, 4, 1, 32).slice(4).every((v) => v === 0), "full squeeze silences the rest of the cycle");

// Envelope: reaches 1, holds sustain, releases to 0.
const env = shapes.envelopeCurve(10, 0, 100, .5, 200, .5, .5, 400);
close(Math.max(...env.map(([, l]) => l)), 1, .01, "attack peak");
close(env.find(([t]) => t >= .45)[1], .5, .01, "sustain level");
close(env[env.length - 1][1], 0, .02, "release end");
close(shapes.lfoValue(0, .25), 1, 1e-9, "sine LFO quarter");
close(shapes.lfoValue(3, 0), 1, 1e-9, "saw down starts high");

// Preview spec table mirrors the native one: 236 unique ids, defaults in range, choice counts.
assert.equal(SYNTH_SPECS.length, 251);
assert.equal(new Set(SYNTH_SPECS.map((s) => s[0])).size, 251);
for (const [id, , min, max, initial, step, , choices] of SYNTH_SPECS) {
  assert.ok(min <= initial && initial <= max, `${id} default in range`);
  if (choices) assert.equal(choices.split("|").length, max - min + 1, `${id} choice count`);
  if (choices) assert.equal(step, 1, `${id} choice step`);
}
const byId = Object.fromEntries(SYNTH_SPECS.map((s) => [s[0], s]));
assert.equal(byId["m1.target"][7].split("|").length, 48);
assert.equal(byId["m16.source"][7].split("|").length, 19);
assert.equal(byId["f1.type"][7].split("|")[7], "梯形低通");
// Drawn LFO curves: same maths as LfoCurve::fromPoints (straight, bend, hard steps).
close(shapes.curveValue([[0, -1], [1, 1]], .5), 0, 1e-9, "curve ramp midpoint");
close(shapes.curveValue([[0, -1, .5], [1, 1]], .5), -1 + 2 * .5 ** 3, 1e-9, "curve bend +0.5");
close(shapes.curveValue([[0, -1, -.5], [1, 1]], .5), -1 + 2 * (1 - .5 ** 3), 1e-9, "curve bend -0.5");
close(shapes.curveValue([[0, -1], [.5, -1], [.5, 1], [1, 1]], .5), 1, 1e-9, "repeated x is a step");
close(shapes.curveValue([[0, -1], [.5, -1], [.5, 1], [1, 1]], .49), -1, 1e-9, "before the step");
console.log("builtin-synth ok");
// EQ display = the engine's RBJ biquads; OTT curve = the engine's gain computer.
const flatEq = { lowFreq: 120, lowGain: 0, midFreq: 1000, midGain: 0, midQ: .9, highFreq: 6000, highGain: 0 };
close(shapes.eqResponseDb(flatEq, 500), 0, 1e-9, "flat EQ");
close(shapes.eqResponseDb({ ...flatEq, midGain: 12, midQ: 1.5 }, 1000), 12, .01, "EQ peak gain at its frequency");
close(shapes.eqResponseDb({ ...flatEq, lowGain: 9 }, 20), 9, .3, "low shelf plateau");
close(shapes.eqResponseDb({ ...flatEq, highGain: -12 }, 20000), -12, .6, "high shelf plateau");
close(shapes.ottCurveDb(-30, 1, 1, 0), -30, 1e-9, "OTT depth 0 is the identity");
close(shapes.ottCurveDb(-12, 0, 1, 1, 0), -24 + 12 / 30, 1e-6, "OTT downward 30:1 above -24 dBFS");
close(shapes.ottCurveDb(-44, 1, 0, 1, 0), -44 + 8 * .75, 1e-6, "OTT upward 4:1 below -36 dBFS");
assert.equal(SYNTH_SPECS.length, 251);
console.log("builtin-synth eq/ott ok");
// CRT glass maths (the window currently uses flat glass, CRT_BARREL = 0): the barrel keeps the centre and edge
// midpoints, bulges the middle, and with k = 0 pointer mapping is the identity.
const crt = await bundle("../src/components/device/crt.ts");
const k = .035;
assert.deepEqual(crt.crtWarp(0, 0, k), [0, 0]);
close(crt.crtWarp(1, 0, k)[0], 1, 1e-12, "edge midpoint stays on the edge");
close(crt.crtWarp(.5, 0, k)[0], .5 * (1 + k * (.25 - 1)), 1e-12, "centre region is magnified (samples nearer the middle)");
assert.ok(crt.crtWarp(1, 1, k)[0] > 1, "corners fall outside the source");
assert.equal(crt.CRT_BARREL, 0, "fisheye is off");
assert.deepEqual(crt.crtSource(60, 50, 300, 100), [60, 50], "flat glass: pointer positions are unchanged");
console.log("builtin-synth crt ok");
