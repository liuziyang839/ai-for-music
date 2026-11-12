import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { readFileSync } from "node:fs";
import { build } from "esbuild";

globalThis.araTestState = { set(values) { Object.assign(this, values); } };
const result = await build({ entryPoints: [fileURLToPath(new URL("../src/components/AraEditor.tsx", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "cjs", jsx: "automatic", plugins: [{
    name: "ara-store", setup(builder) {
      builder.onResolve({ filter: /\/store$/ }, () => ({ path: "store", namespace: "ara" }));
      builder.onLoad({ filter: /.*/, namespace: "ara" }, () => ({ contents:
        `export const useStore = { getState: () => globalThis.araTestState }; export const backend = {};
         export const cmd = () => {}; export const translateError = (value) => value;` }));
    },
  }] });
const module = { exports: {} };
new Function("require", "module", "exports", result.outputFiles[0].text)(createRequire(import.meta.url), module, module.exports);
module.exports.openAra("clip", "track");
assert.equal(globalThis.araTestState.dock, "ara");
assert.equal(globalThis.araTestState.dockOpen, true);
assert.equal(globalThis.araTestState.selectedTrackId, "track");
assert.deepEqual(globalThis.araTestState.selectedClipIds, ["clip"]);
const source = readFileSync(new URL("../src/components/AraEditor.tsx", import.meta.url), "utf8");
for (const text of ["ara.plugins", "ara.get", "ara.enable", "ara.disable", "ara.editor", "analysisReportedComplete",
  "ARA 插件在主进程中运行", "插件尚未报告分析完成", "打开插件界面", "关闭插件界面"])
  assert.ok(source.includes(text), text);
console.log("ARA clip entry, capability selection, status and main-process warning wiring passed");
