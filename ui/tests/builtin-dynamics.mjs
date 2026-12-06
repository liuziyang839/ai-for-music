import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
async function bundle(path, plugins = []) {
  const built = await build({ entryPoints: [fileURLToPath(new URL(path, import.meta.url))], bundle: true,
    write: false, platform: "node", format: "cjs", jsx: "automatic", plugins });
  const module = { exports: {} };
  new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
}
const { pluginCatalog, groupPlugins } = await bundle("../src/lib/pluginGroups.ts");
const catalog = pluginCatalog([]);
const types = ["afm_limiter", "afm_gate", "afm_saturator", "afm_multiband", "afm_compressor", "afm_deesser", "afm_transient", "afm_imager", "afm_reverb", "afm_delay", "afm_modulation", "afm_utility", "afm_dynamic_eq", "afm_convolution", "afm_amp", "afm_tape", "afm_auto_filter", "afm_tremolo", "afm_lofi"];
for (const type of types) {
  const entry = catalog.find((p) => p.builtin === type);
  assert.ok(entry && !entry.instrument && entry.manufacturer === "内置");
}
assert.deepEqual(groupPlugins(catalog, "function").find((g) => g.label === "经典").plugins.map((p) => p.builtin).sort(),
  ["eq", "compressor", "reverb", "delay", "chorus"].sort());

const plugin = { id: "limiter", builtinType: "afm_limiter", builtin: true, ready: true, hasEditor: true, name: "限制器" };
globalThis.builtinTestState = {
  floatingBuiltinIds: [], session: { tracks: [{ id: "track", plugins: [plugin] }] },
  selectTrack(id) { this.selectedTrackId = id; }, set(values) { Object.assign(this, values); },
};
globalThis.builtinTestCalls = [];
const storeStub = `export const useStore = { getState: () => globalThis.builtinTestState };
  export const backend = { native: true };
  export const cmd = (...args) => globalThis.builtinTestCalls.push(args);
  export const openDrums = () => {};`;
const { openPluginEditor, floatBuiltinEditor } = await bundle("../src/plugins.ts", [{ name: "host", setup(builder) {
  builder.onResolve({ filter: /^\.\/store$/ }, () => ({ path: "store", namespace: "builtin" }));
  builder.onLoad({ filter: /^store$/, namespace: "builtin" }, () => ({ contents: storeStub }));
  builder.onResolve({ filter: /PluginIsolation$/ }, () => ({ path: "isolation", namespace: "builtin" }));
  builder.onLoad({ filter: /^isolation$/, namespace: "builtin" }, () => ({ contents:
    `export const pluginFaultLabel = () => ""; export const choosePluginIsolation = async () => "in_process";` }));
  builder.onResolve({ filter: /lib\/music$/ }, () => ({ path: "music", namespace: "builtin" }));
  builder.onLoad({ filter: /^music$/, namespace: "builtin" }, () => ({ contents:
    `export const trackColors = () => ["#308090"];` }));
} }]);
openPluginEditor(plugin);
assert.equal(globalThis.builtinTestState.selectedTrackId, "track");
assert.equal(globalThis.builtinTestState.dock, "devices");
assert.equal(globalThis.builtinTestState.dockOpen, true);
assert.deepEqual(globalThis.builtinTestCalls, [], "Opening a built-in focuses its React device panel");
const masterPlugin = { ...plugin, id: "master-limiter" };
openPluginEditor(masterPlugin);
assert.equal(globalThis.builtinTestState.selectedTrackId, "master");
floatBuiltinEditor(plugin.id);
floatBuiltinEditor(plugin.id);
assert.deepEqual(globalThis.builtinTestState.floatingBuiltinIds, [plugin.id]);
const source = readFileSync(new URL("../src/components/Devices.tsx", import.meta.url), "utf8");
assert.match(source, /backend\.on\("afm_meters"/);
assert.match(source, /gainReductionDb\[band\]/);
// MIDI learn on generic choice parameters lives in the shared generic parameter panel.
assert.match(readFileSync(new URL("../src/components/device/GenericParams.tsx", import.meta.url), "utf8"), /data-midi-target=/);
assert.match(source, /plugin\.parameter_set/);
assert.match(source, /dragPointer\(event/);
assert.match(source, /floatingBuiltinIds\.filter/);
assert.match(source, /主输出设备链/);
console.log("Built-in catalog, classic group, embedded entry, detachable panel identity and telemetry wiring passed");
