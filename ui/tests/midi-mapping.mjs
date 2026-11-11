import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { readFileSync } from "node:fs";
import { build } from "esbuild";
const require = createRequire(import.meta.url);
const lib = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/midiMapping.ts", import.meta.url))], bundle: true, write: false, format: "cjs", platform: "node" });
const module = { exports: {} };
new Function("module", "exports", lib.outputFiles[0].text)(module, module.exports);
const { targetKey, midiProps, sourceLabel } = module.exports;
const a = { method: "plugin.parameter_set", params: { instanceId: "p", parameterId: "gain" } };
assert.equal(targetKey(a), targetKey({ method: a.method, params: { parameterId: "gain", instanceId: "p" } }));
assert.deepEqual(JSON.parse(midiProps(a)["data-midi-target"]), a);
assert.deepEqual(midiProps(undefined), {});
assert.match(sourceLabel({ type: "cc14", number: 3, channel: 2 }), /14 位 CC 3 · 通道 2/);
assert.match(sourceLabel({ type: "nrpn", number: 517, channel: 1 }), /NRPN 517/);
const built = await build({ entryPoints: [fileURLToPath(new URL("../src/components/MidiMapping.tsx", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "cjs", jsx: "automatic", external: ["react", "react/jsx-runtime"],
  plugins: [{ name: "private-store", setup(b) {
    b.onResolve({ filter: /^zustand$/ }, () => ({ path: "zustand", namespace: "midi-fixture" }));
    b.onLoad({ filter: /.*/, namespace: "midi-fixture" }, () => ({ contents: `
      export function create(init) {
        let state = init(); const hook = selector => selector ? selector(state) : state;
        hook.setState = patch => { state = {...state, ...(typeof patch === 'function' ? patch(state) : patch)}; };
        hook.getState = () => state; return hook;
      }` }));
    b.onResolve({ filter: /^\.\.\/store$/ }, () => ({ path: "store", namespace: "fixture" }));
    b.onLoad({ filter: /.*/, namespace: "fixture" }, () => ({ contents: `
      const state = { session: { tracks: [], markers: [] }, selectedTrackId: null };
      export const useStore = Object.assign(f => f(state), {getState: () => state});
      export const backend = {native: false}; export const cmd = async () => true;` }));
  } }] });
const ui = { exports: {} };
new Function("require", "module", "exports", built.outputFiles[0].text)(require, ui, ui.exports);
const { createElement } = require("react"), { renderToStaticMarkup } = require("react-dom/server");
ui.exports.useMidiMapping.setState({ rows: [{ id: "one", name: "滤波", source: { type: "cc", number: 7, channel: 1 },
  scope: "project", min: 0, max: 1, takeover: "pickup", missing: true, conflict: true, enabled: true, status: "目标缺失" }] });
const markup = renderToStaticMarkup(createElement(ui.exports.MidiMappingSettings));
for (const text of ["MIDI 映射", "来源冲突", "目标缺失", "选中轨道 · 宏 8", "选中插件 · 参数 8", "启用 滤波"]) assert.ok(markup.includes(text), text);
const controls = readFileSync(new URL("../src/components/Controls.tsx", import.meta.url), "utf8");
assert.ok(controls.includes("midiProps(live)"));
console.log("MIDI target identity, CC labels, mapping settings and shared control annotations passed");
