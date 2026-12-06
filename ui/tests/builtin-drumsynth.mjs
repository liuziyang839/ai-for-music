// afm_drumsynth panel maths and preview tables: the curves the screens draw must follow the engine's laws
// (src/DrumSynthDSP.h), and the preview spec table must mirror the native parameter table.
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

const shapes = await bundle("../src/components/device/drumSynthShapes.ts");
const { DRUMSYNTH_SPECS, DRUMSYNTH_DRUMS, DRUMSYNTH_FIELDS, DRUMSYNTH_PRESETS } = await bundle("../src/bridge/drumSynthSpecs.ts");

// Pitch law f0 * 2^(sweep/12 * exp(-t/tau)): the full sweep at t = 0, 1/e of it after one sweep time, f0 when settled.
close(shapes.pitchAt(50, 24, 40, 0), 200, 1e-9, "full sweep at the hit (two octaves up)");
close(shapes.pitchAt(50, 24, 40, .04), 50 * 2 ** (2 * Math.exp(-1)), 1e-9, "one sweep time later");
close(shapes.pitchAt(50, 24, 40, 2), 50, 1e-6, "settles on f0");
close(shapes.pitchAt(80, 0, 40, .01), 80, 1e-12, "no sweep");
// T60 envelope and the velocity law.
close(shapes.amplitudeAt(500, .5), .001, 1e-12, "-60 dB at the decay time");
close(20 * Math.log10(shapes.amplitudeAt(500, .1)), -12, 1e-9, "-12 dB after a fifth of it");
close(shapes.ringSeconds(600), 1, 1e-12, "a hit rings to -100 dB at 5/3 of its decay");
close(20 * Math.log10(shapes.velocityGain(.5, 1)), -12.0412, 1e-3, "velocity 0.5, sensitivity 1: -12 dB");
close(shapes.velocityGain(.5, 0), 1, 0, "sensitivity 0 ignores velocity");
// The body preview wave starts at zero phase and follows the envelope.
const wave = shapes.bodyWave(100, 0, 40, 500, .5, 5000);
close(wave[0][1], 0, 1e-12, "body starts at a zero crossing");
assert.ok(Math.max(...wave.filter(([t]) => t > .4).map(([, y]) => Math.abs(y))) <= shapes.amplitudeAt(500, .4) + 1e-9, "body stays inside its envelope");

// Preview tables mirror the native ones: 4 globals + 8 drums x 9 fields, ids drum + field, GM notes, 11 kits.
assert.equal(DRUMSYNTH_SPECS.length, 76);
assert.equal(new Set(DRUMSYNTH_SPECS.map((s) => s[0])).size, 76);
for (const [id, , min, max, initial, step, , choices] of DRUMSYNTH_SPECS) {
  assert.ok(min <= initial && initial <= max, `${id} default in range`);
  if (choices) assert.equal(choices.split("|").length, max - min + 1, `${id} choice count`);
  if (choices) assert.equal(step, 1, `${id} choice step`);
}
const ids = new Set(DRUMSYNTH_SPECS.map((s) => s[0]));
for (const drum of DRUMSYNTH_DRUMS) for (const field of DRUMSYNTH_FIELDS) assert.ok(ids.has(drum.id + field), `${drum.id}${field} exists`);
assert.deepEqual(DRUMSYNTH_DRUMS.map((d) => d.note), [36, 38, 39, 42, 46, 41, 45, 48]);
assert.deepEqual(DRUMSYNTH_DRUMS.filter((d) => !d.sweep).map((d) => d.id), ["clap", "hatClosed", "hatOpen"]);
assert.equal(DRUMSYNTH_PRESETS.length, 11);

// Mock telemetry has one light per drum.
const { mockDrumSynthTelemetry } = await bundle("../src/bridge/mockDrumSynth.ts");
const t = mockDrumSynthTelemetry("x");
assert.equal(t.drumLevels.length, 8);
assert.ok(t.drumLevels.every((l) => l >= 0 && l <= 1));
console.log("builtin-drumsynth ok");
