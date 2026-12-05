// afm_multisample panel maths and preview tables: the envelope the panel draws must
// match the engine's documented response (linear attack, 100 dB per decay/release
// time), the keyboard geometry must be a piano, and the preview spec table must
// mirror the native parameter table.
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

const shapes = await bundle("../src/components/device/multisampleShapes.ts");
const { MULTISAMPLE_SPECS } = await bundle("../src/bridge/multisampleSpecs.ts");
const { mockMultisampleHandlers } = await bundle("../src/bridge/mockMultisample.ts");
const close = (actual, expected, tolerance, label) => assert.ok(Math.abs(actual - expected) <= tolerance, `${label}: ${actual} vs ${expected}`);
const at = (curve, t) => curve.reduce((best, point) => Math.abs(point[0] - t) < Math.abs(best[0] - t) ? point : best)[1];
const db = (x) => 20 * Math.log10(x);

// Envelope: attack 0.1 s linear, decay 1 s to 50 % (-6.02 dB reached after 60.2 ms), release 0.5 s.
const env = shapes.envelopeCurve(.1, 0, 1, .5, .5, .4, 4000);
close(at(env, .05), .5, .002, "attack is linear");
close(db(at(env, .13)), -3, .05, "decay: 100 dB per decay time (-3 dB after 30 ms)");
close(at(env, .3), .5, 1e-6, "sustain level");
close(db(at(env, .4 + .1)), db(.5) - 20, .1, "release: -20 dB after 0.1 s of a 0.5 s release");
close(env[env.length - 1][1], 0, 1e-6, "release ends at silence");
close(shapes.envelopeCurve(0, .2, 1, 1, .1, .1)[1][1], 1, 1e-9, "zero attack jumps to full level");

// Keyboard: note names, white/black layout, mapped range widened to whole octaves.
assert.equal(shapes.noteName(60), "C4");
assert.equal(shapes.noteName(21), "A0");
assert.deepEqual(shapes.keyRange([21, 108]), [12, 119]);
assert.deepEqual(shapes.keyRange([60]), [36, 83], "at least four octaves");
const layout = shapes.keyboardLayout(48, 59, 70);
assert.equal(layout.filter((k) => !k.black).length, 7, "seven white keys per octave");
close(layout.find((k) => k.key === 49).x, 10 - 3, 1e-9, "C# straddles C and D");
close(layout.find((k) => k.key === 49).width, 6, 1e-9, "black keys are 60% wide");

// Filter response drawn in the window: the engine's SVF magnitudes.
close(shapes.hostFilterDb(2, 1000, 0, 1000), -3.0103, .001, "LP12: -3 dB at cutoff (Q 0.707)");
close(shapes.hostFilterDb(2, 1000, 0, 4000), -24.1, .1, "LP12: -12 dB/oct");
close(shapes.hostFilterDb(3, 1000, 0, 1000), -3.0103, .001, "LP24: Butterworth -3 dB at cutoff");
close(shapes.hostFilterDb(3, 1000, 0, 4000), -48.2, .2, "LP24: -24 dB/oct");
close(shapes.hostFilterDb(4, 1000, 0, 250), -24.1, .1, "HP12 mirrors LP12");
close(shapes.hostFilterDb(2, 1000, 6, 1000), 20 * Math.log10(.70710678 * 10 ** (6 / 20)), .001, "resonance: |H(fc)| = Q");
close(shapes.hostFilterDb(6, 1000, 0, 1000), 0, 1e-9, "band-pass peaks at 0 dB");
assert.ok(shapes.hostFilterDb(7, 1000, 0, 1000) < -150, "notch nulls the cutoff");
close(shapes.hostFilterDb(1, 1000, 0, 5000), 0, 1e-9, "filter off is flat");

// Zone map: a semitone scale over whole octaves; boxes and hit-testing invert each other.
const box = shapes.zoneBox([60, 62, 1, 64], 48, 83, 360, 127);
close(box.x, 120, 1e-9, "C4 starts one octave (120 px) in"); close(box.width, 30, 1e-9, "three keys wide");
close(box.y, 63, 1e-9, "velocity 64 top edge"); close(box.height, 64, 1e-9, "64 velocities tall");
assert.deepEqual(shapes.zoneAt(box.x + 1, box.y + box.height - 1, 48, 83, 360, 127), { key: 60, velocity: 1 });
assert.deepEqual(shapes.zoneAt(359, 0, 48, 83, 360, 127), { key: 83, velocity: 127 });

// Preview spec table mirrors the native one: 29 unique ids, defaults in range, choice counts.
assert.equal(MULTISAMPLE_SPECS.length, 29);
assert.equal(new Set(MULTISAMPLE_SPECS.map((s) => s[0])).size, 29);
for (const [id, , min, max, initial, step, , choices] of MULTISAMPLE_SPECS) {
  assert.ok(min <= initial && initial <= max, `${id} default in range`);
  if (choices) assert.equal(choices.split("|").length, max - min + 1, `${id} choice count`);
  if (choices) assert.equal(step, 1, `${id} choice step`);
}
const byId = Object.fromEntries(MULTISAMPLE_SPECS.map((s) => [s[0], s]));
assert.equal(byId.filter[7].split("|")[0], "文件");
assert.equal(byId.roundRobin[7], "文件顺序|随机|关闭");

// Mock backend: loading an instrument switches status and exposes SF2 presets.
const mock = mockMultisampleHandlers();
assert.equal(mock.read["multisample.get"]({ instanceId: "x" }).status, "empty");
const gm = mock.read["multisample.library"]({ query: "fluid" }).instruments;
assert.equal(gm.length, 1);
mock.write["multisample.load"]({ instanceId: "x", path: gm[0].path, program: 2 });
const info = mock.read["multisample.get"]({ instanceId: "x" });
assert.equal(info.status, "loading");
assert.equal(info.presets.length, 8);
console.log("builtin-multisample ok");
