import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const built = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/latency.ts", import.meta.url))], bundle: true,
  write: false, platform: "node", format: "cjs" });
const module = { exports: {} };
new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
const l = module.exports;

const plugin = (instanceId, latencySamples, extra = {}) => ({ instanceId, name: instanceId, latencySamples, bypassed: false,
  startSamples: 0, waitSamples: 0, sidechainSources: [], ...extra });
const track = (trackId, outputId, ownSamples, pathSamples, plugins = [], extra = {}) => ({ trackId, name: trackId, outputId,
  inputSamples: 0, ownSamples, outputSamples: ownSamples, outputDelaySamples: 0, pathSamples, compensationSamples: 1200 - pathSamples,
  critical: pathSamples === 1200, plugins, joins: [], ...extra });
// Drums bus (200) fed by kick (1000, the slowest) and snare (0); vocals straight to the master; master limiter 0.
const report = {
  sampleRate: 48000, totalSamples: 1200, totalMs: 25, engineSamples: 1200,
  tracks: [
    track("vox", "master", 64, 64, [plugin("deesser", 64)]),
    track("kick", "bus", 1000, 1200, [plugin("linear-eq", 1000)]),
    track("bus", "master", 200, 200, [plugin("glue", 200, { bypassed: true })]),
    track("snare", "bus", 0, 200),
  ],
  master: { inputSamples: 1200, ownSamples: 0, outputSamples: 1200, plugins: [], joins: [] },
  device: { name: "Virtual", blockSamples: 256, inputSamples: 0, outputSamples: 0, monitorRoundTripMs: 35.7 },
};

const rows = l.latencyRows(report);
assert.deepEqual(rows.map((r) => [r.trackId, r.depth]), [["vox", 0], ["bus", 0], ["kick", 1], ["snare", 1]],
  "buses are followed by the tracks feeding them, in mixer order");
const kick = rows.find((r) => r.trackId === "kick");
assert.deepEqual(kick.bar, { own: 1000 / 1200, downstream: 200 / 1200, compensation: 0 }, "the critical path has no compensation");
const snare = rows.find((r) => r.trackId === "snare");
assert.deepEqual(snare.bar, { own: 0, downstream: 200 / 1200, compensation: 1000 / 1200 }, "snare waits for the kick's EQ");
for (const row of rows) assert.ok(Math.abs(row.bar.own + row.bar.downstream + row.bar.compensation - 1) < 1e-9, `${row.trackId} bar fills the total`);

assert.deepEqual(l.largestPlugins(report).map((p) => [p.instanceId, p.trackName]), [["linear-eq", "kick"], ["glue", "bus"], ["deesser", "vox"]]);
assert.equal(l.samplesText(1200, 48000, "ms"), "25.0");
assert.equal(l.samplesText(64, 48000, "ms"), "1.33");
assert.equal(l.samplesText(64.4, 48000, "samples"), "64");
assert.equal(l.engineMismatch(report), false);
assert.equal(l.engineMismatch({ ...report, engineSamples: 1100 }), true, "host model and engine disagree");
assert.equal(l.engineMismatch({ ...report, engineSamples: null }), false, "no running engine: nothing to compare");
assert.equal(l.engineMismatch({ ...report, engineSamples: 0 }), false, "graph not prepared: nothing to compare");
assert.deepEqual(l.latencyRows(null), []);
console.log("Latency view: bus nesting, bar segments, largest plugins, units and engine cross-check passed");
