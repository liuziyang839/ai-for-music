// afm_granular panel maths and preview tables: the screens must follow the engine's laws (src/GranularDSP.h), and the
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
const s = await bundle("../src/components/device/granularShapes.ts");
const T = await bundle("../src/bridge/granularSpecs.ts");

// Tukey window: Hann at 100 %, flat at 0, flat middle with tapered edges in between.
for (const x of [.1, .3, .5, .8]) close(s.tukey(x, 1), .5 - .5 * Math.cos(2 * Math.PI * x), 1e-12, `Hann at ${x}`);
close(s.tukey(.5, 0), 1, 0, "rectangle"); close(s.tukey(0, .5), 0, 0, "window starts at 0");
close(s.tukey(.5, .4), 1, 0, "Tukey 40 %: flat middle"); close(s.tukey(.1, .4), .5, 1e-12, "Tukey 40 %: half way up at 10 %");
// Overlap and its gain.
close(s.overlap(24, 120), 2.88, 1e-12, "24 grains/s x 120 ms overlap 2.88");
close(s.grainGain(24, 120), 1 / Math.sqrt(2.88), 1e-12, "gain 1 / sqrt(overlap)");
close(s.grainGain(4, 100), 1, 0, "sparse grains are not boosted");
const [early, late] = s.intervalRange(10, 100);
close(early, .05, 1e-12, "jitter 100 %: half the interval"); close(late, .15, 1e-12, "... to one and a half");
assert.deepEqual(s.grainTimes(4, 1), [0, .25, .5, .75]);
// Reading and pitch.
close(s.readCentre(90, 25, 1), .15, 1e-12, "scan wraps around the source");
close(s.readCentre(30, -50, 1), .8, 1e-12, "scan backwards wraps too");
close(s.playbackRate(72, 0), 2, 1e-12, "an octave up plays twice as fast");
close(s.playbackRate(60, -12, 0), .5, 1e-12, "pitch -12");
close(s.sweepHz(0), T.GRANULAR_SWEEP_LOW, 1e-9, "sweep starts at C3"); close(s.sweepHz(1), T.GRANULAR_SWEEP_LOW * 8, 1e-9, "and ends at C6");
close(T.GRANULAR_SWEEP_LOW * 2, T.GRANULAR_ROOT_HZ, 1e-9, "the sweep's low end is an octave under the root");

// Preview tables.
assert.equal(T.GRANULAR_SPECS.length, 16);
for (const [id, , min, max, initial, step, , choices] of T.GRANULAR_SPECS) {
  assert.ok(min <= initial && initial <= max, `${id} default in range`);
  if (choices) { assert.equal(choices.split("|").length, max - min + 1, `${id} choices`); assert.equal(step, 1); }
}
assert.deepEqual(T.GRANULAR_SPECS[0][7].split("|"), [...T.GRANULAR_SOURCES]);
assert.equal(T.GRANULAR_SOURCES.length, T.GRANULAR_LATIN.length);
assert.equal(T.GRANULAR_PRESETS.length, 10);
assert.equal(T.GRANULAR_HIGH - T.GRANULAR_LOW + 1, 61);
const { mockGranularTelemetry } = await bundle("../src/bridge/mockGranular.ts");
const t = mockGranularTelemetry("x");
assert.ok(t.grains.length > 0 && t.overview.length === 256 && t.scope.length === 192);
assert.ok(t.grains.every(([head, rate, pan]) => head >= 0 && head < 1 && rate > 0 && Math.abs(pan) <= 1));
console.log("builtin-granular ok");
