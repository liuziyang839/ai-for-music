import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const stubs = {
  store: `export const useStore = Object.assign((selector) => selector({}), { getState: () => ({ toast() {} }) });
    export const backend = { native: false, request: async () => ({ ok: true }), dialog: async () => null };
    export const refreshSession = async () => {}; export const cmd = async () => undefined;`,
  canvas: `export const useCanvas = () => ({ current: null }); export const dragPointer = () => () => {}; export const paintingCanvas = () => null;`,
};
async function bundle(path) {
  const result = await build({ entryPoints: [fileURLToPath(new URL(path, import.meta.url))], bundle: true, write: false,
    platform: "node", format: "cjs", jsx: "automatic", plugins: [{ name: "kit-host", setup(builder) {
      builder.onResolve({ filter: /\/store$/ }, () => ({ path: "store", namespace: "kit" }));
      builder.onResolve({ filter: /\/lib\/canvas$/ }, () => ({ path: "canvas", namespace: "kit" }));
      builder.onLoad({ filter: /.*/, namespace: "kit" }, (args) => ({ contents: stubs[args.path] }));
    } }] });
  const module = { exports: {} };
  new Function("require", "module", "exports", result.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
}

const kit = await bundle("../src/components/device/kit.tsx");
const param = (minimum, maximum, unit = "", extra = {}) => ({ id: "x", name: "x", normalized: 0, text: "", minimum, maximum, unit, ...extra });

// Value formatting follows the unit, keeps signs only for bipolar ranges and switches to k/s units.
assert.equal(kit.formatValue(param(20, 20000, "Hz"), 440), "440 Hz");
assert.equal(kit.formatValue(param(20, 20000, "Hz"), 2500), "2.5 kHz");
assert.equal(kit.formatValue(param(20, 20000, "Hz"), 12000), "12 kHz");
assert.equal(kit.formatValue(param(5, 2000, "ms"), 4.5), "4.5 ms");
assert.equal(kit.formatValue(param(5, 2000, "ms"), 1500), "1.5 s");
assert.equal(kit.formatValue(param(-24, 24, "dB"), 3), "+3.0 dB");
assert.equal(kit.formatValue(param(0, 120, "dB"), 80), "80.0 dB", "unipolar dB ranges have no plus sign");
assert.equal(kit.formatValue(param(0, 1), .25), "25%");
assert.equal(kit.formatValue(param(0, 2, "", { choices: ["关闭", "2 倍", "4 倍"] }), 1.2), "2 倍");
assert.equal(kit.formatValue(param(1, 64, "", { step: 1 }), 16.4), "16");

// Log knobs: position and value round-trip across the range and clamp outside it.
for (const value of [20, 63, 1000, 8000, 20000]) assert.ok(Math.abs(kit.logValue(kit.logPosition(value, 20, 20000), 20, 20000) - value) < 1e-6);
assert.equal(kit.logPosition(10, 20, 20000), 0);
assert.equal(kit.logValue(2, 20, 20000), 20000);
assert.ok(Math.abs(kit.logPosition(632.46, 20, 20000) - .5) < 1e-4, "geometric midpoint sits at half travel");

// Normalisation and helpers.
const gain = param(-24, 24, "dB", { normalized: .75 });
assert.equal(kit.valueOf(gain), 12);
assert.equal(kit.normalize(gain, 0), .5);
assert.equal(kit.normalize(gain, 99), 1);
assert.equal(kit.choiceIndex(param(0, 4, "", { normalized: .5 })), 2);
assert.equal(kit.formatDb(-130), "−∞");
assert.equal(kit.formatDb(1.234), "+1.2");

const panels = await bundle("../src/components/device/DynamicsPanels.tsx");
for (const type of ["afm_limiter", "afm_gate", "afm_saturator", "afm_multiband", "afm_compressor", "afm_deesser", "afm_transient", "afm_imager", "afm_reverb", "afm_delay", "afm_modulation", "afm_utility", "afm_dynamic_eq",
  "afm_convolution", "afm_amp", "afm_tape", "afm_auto_filter", "afm_tremolo", "afm_lofi"]) {
  assert.ok(panels.isDynamicsType(type), type);
  assert.ok(panels.DYNAMICS_WIDTH[type] > 0, `${type} has a docked width`);
}
assert.equal(panels.isDynamicsType("afm_spectral_eq"), false);

// The compressor display's transfer curve must match CompressorDSP::staticGainDb.
const mixing = await bundle("../src/components/device/MixingPanels.tsx");
const curve = mixing.compressorGainDb;
assert.equal(curve(-30, -18, 4, 0), 0, "below threshold: no reduction");
assert.equal(curve(-6, -18, 4, 0), -9, "12 dB over at 4:1 leaves 3 dB");
assert.ok(Math.abs(curve(-18, -18, 4, 6) - -.5625) < 1e-9, "soft knee at threshold: (1/R-1)(W/2)^2/(2W)");
assert.equal(curve(-21, -18, 4, 6), 0, "knee starts W/2 below threshold");
assert.ok(Math.abs(curve(-15, -18, 4, 6) - -2.25) < 1e-9, "knee meets the straight line W/2 above threshold");
assert.equal(curve(0, -18, 1, 6), 0, "ratio 1 never reduces");

// Dynamic EQ display curve must match the DSP's Simper SVF bands; delay time must match DelayDSP::delayMs.
const effects = await bundle("../src/components/device/EffectsPanels.tsx");
const near = (a, b, tolerance, message) => assert.ok(Math.abs(a - b) < tolerance, `${message}: ${a} vs ${b}`);
const deq = (type, gain, f, q = 1) => effects.dynamicEqBandDb({ enabled: true, type, frequency: 1000, q, gain }, f);
near(deq(0, 6, 1000), 6, 1e-9, "bell peaks at its gain");
near(deq(0, -9, 1000), -9, 1e-9, "bell cut");
near(deq(1, 6, 1000, Math.SQRT1_2), 3, 1e-9, "low shelf is half its gain at the corner");
near(deq(1, 6, 20, Math.SQRT1_2), 6, .01, "low shelf reaches its gain far below");
near(deq(2, -6, 1000, Math.SQRT1_2), -3, 1e-9, "high shelf is half its gain at the corner");
near(deq(2, -6, 20000, Math.SQRT1_2), -6, .05, "high shelf reaches its gain far above");
assert.equal(effects.dynamicEqBandDb({ enabled: false, type: 0, frequency: 1000, q: 1, gain: 12 }, 1000), 0);
assert.equal(effects.delayMs(true, 100, 8, 120), 500, "1/4 at 120 bpm");
near(effects.delayMs(true, 100, 6, 120), 375, 1e-9, "1/8 dotted at 120 bpm");
assert.equal(effects.delayMs(false, 333, 8, 120), 333, "free time ignores tempo");
assert.equal(effects.delayMs(true, 0, 11, 30), 4000, "clamped to 4 s");
// Display curves for the batch-2 panels: RBJ biquads and the auto filter's SVF.
near(effects.biquadDb("peak", 1000, 1, 6, 1000), 6, 1e-6, "RBJ peak reaches its gain at f0");
near(effects.biquadDb("lowShelf", 1000, Math.SQRT1_2, 12, 20), 12, .1, "RBJ low shelf reaches its gain far below");
near(effects.biquadDb("lowPass", 1000, Math.SQRT1_2, 0, 1000), -3.0103, .01, "RBJ Butterworth low-pass is -3 dB at f0");
near(effects.svfDb(0, 1000, Math.SQRT1_2, 1000), -3.0103, 1e-6, "SVF low-pass -3 dB at the cutoff (Q 0.707)");
near(effects.svfDb(2, 1000, 4, 1000), 0, 1e-9, "SVF band-pass unity at the centre");
assert.ok(effects.svfDb(3, 1000, 2, 1000) < -100, "SVF notch nulls the centre");
near(effects.lfoValue(0, .25), 1, 1e-12, "sine LFO peaks at a quarter cycle");
near(effects.lfoValue(1, 0), -1, 1e-12, "triangle starts at -1");
assert.ok([0, 1, 2, 3, 4].every((cycle) => Math.abs(effects.lfoValue(3, cycle + .3)) <= 1), "sample-and-hold stays in range");
console.log("Device kit formatting, log scaling, normalisation and dynamics panel registry passed");
