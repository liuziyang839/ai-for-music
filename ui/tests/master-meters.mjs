import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const load = async (path) => {
  const built = await build({ entryPoints: [fileURLToPath(new URL(path, import.meta.url))], bundle: true, write: false, platform: "node", format: "cjs" });
  const module = { exports: {} };
  new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
};
const m = await load("../src/lib/masterMeters.ts");

// K-System: 0 sits at -K dBFS RMS, amber above 0, red above +4.
assert.equal(m.kReading(-14, 14), 0);
assert.equal(m.kReading(-20, 14), -6);
assert.equal(m.kReading(-10, 12), 2);
assert.equal(m.kReading(-120, 14), null, "silence has no reading");
assert.equal(m.kReading(undefined, 20), null);
assert.equal(m.kZone(-6), "ok");
assert.equal(m.kZone(2), "hot");
assert.equal(m.kZone(5), "over");
assert.equal(m.kZone(-30), "low");
assert.equal(m.kPosition(-24, 14), 0);
assert.equal(m.kPosition(14, 14), 1, "the top of a K-14 meter is 0 dBFS");
assert.ok(Math.abs(m.kPosition(0, 20) - 24 / 44) < 1e-9);

// Correlation wording.
assert.equal(m.correlationText(.6, false).tone, "ok");
assert.equal(m.correlationText(.05, false).tone, "warn");
assert.equal(m.correlationText(-.5, false).tone, "over");
assert.equal(m.correlationText(.99, false).label, "接近单声道");
assert.equal(m.correlationText(.6, true).tone, "idle", "stopped transport reads as idle");

// History window keeps the newest rows.
const rows = Array.from({ length: 100 }, (_, i) => [i, -20, -18, -16]);
const window = m.historyWindow(rows, 30);
assert.equal(window[0][0], 69);
assert.equal(window.at(-1)[0], 99);
assert.deepEqual(m.historyWindow(undefined, 60), []);
assert.equal(m.levelText(-14.04, " LUFS"), "-14.0 LUFS");
assert.equal(m.levelText(-120), "—");
console.log("Master meters: K-System, correlation wording and loudness history passed");
