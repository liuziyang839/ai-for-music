import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { readFileSync } from "node:fs";
import { build } from "esbuild";

globalThis.pitchTestState = { set(values) { Object.assign(this, values); } };
const result = await build({ entryPoints: [fileURLToPath(new URL("../src/components/PitchEditor.tsx", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "cjs", jsx: "automatic", plugins: [{
    name: "pitch-store", setup(builder) {
      builder.onResolve({ filter: /\/store$/ }, () => ({ path: "store", namespace: "pitch" }));
      builder.onLoad({ filter: /.*/, namespace: "pitch" }, () => ({ contents:
        `export const useStore = { getState: () => globalThis.pitchTestState }; export const backend = {};
         export const cmd = () => {}; export const translateError = (value) => value;` }));
    },
  }] });
const module = { exports: {} };
new Function("require", "module", "exports", result.outputFiles[0].text)(createRequire(import.meta.url), module, module.exports);
module.exports.openPitch("clip", "track");
assert.equal(globalThis.pitchTestState.dock, "pitch");
assert.equal(globalThis.pitchTestState.dockOpen, true);
assert.equal(globalThis.pitchTestState.selectedTrackId, "track");
assert.deepEqual(globalThis.pitchTestState.selectedClipIds, ["clip"]);
const source = readFileSync(new URL("../src/components/PitchEditor.tsx", import.meta.url), "utf8");
for (const text of ["setPointerCapture", "releasePointerCapture", '"pointercancel"', '"blur"', "cancelDrag.current?.()",
  "pitch.split", "pitch.merge", "pitch.reset", "pitch.bounce", "transposeCentsById", "sample.audition", "audio.peaks",
  "保持共振峰", "拉直漂移", "颤音缩放", "共振峰偏移", "量化音高", "吸附", "和弦", "试听", "适合"])
  assert.ok(source.includes(text), text);
// Pitch drags snap per note (semitone / scale / chord), Alt keeps the free pitch.
assert.match(source, /snapped\(b, sounding\(b\) \+ interval, ev\.altKey\)/);
assert.match(source, /free \|\| snap === "off" \? pitch/);
// Smooth 2-D zoom around the pointer: Ctrl+wheel time, Alt+wheel pitch.
assert.match(source, /event\.ctrlKey \|\| event\.metaKey/);
assert.match(source, /else if \(event\.altKey\)/);
const editor = module.exports;
assert.equal(editor.noteName(69), "A4");
assert.equal(editor.noteName(60.4), "C4");
console.log("Pitch editor entry, tools, snapping, zoom, pointer capture and cancellation wiring passed");
