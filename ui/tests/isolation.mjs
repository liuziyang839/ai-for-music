// Render only the isolation controls, with command capture and no native bridge.
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
import React from "react";
import { renderToStaticMarkup } from "react-dom/server";
import * as zustand from "zustand";

globalThis.__isolationCalls = [];
globalThis.__isolationState = { session: { playing: false, recording: false, tracks: [] } };
globalThis.__isolationZustand = zustand;
const bundle = await build({
  stdin: { contents: `export * from "./src/components/PluginIsolation";
    export { pluginCatalog } from "./src/lib/pluginGroups";
    export { addPlugin } from "./src/plugins";`,
    resolveDir: fileURLToPath(new URL("..", import.meta.url)), loader: "ts" },
  bundle: true, write: false, platform: "node", format: "cjs", jsx: "automatic",
  external: ["react", "react-dom"],
  plugins: [{ name: "isolated-store", setup(builder) {
    builder.onResolve({ filter: /^(\.\.\/|\.\/)store$/ }, () => ({ path: "store", namespace: "test" }));
    builder.onResolve({ filter: /^\.\/lib\/music$/ }, () => ({ path: "music", namespace: "test" }));
    builder.onResolve({ filter: /^zustand$/ }, () => ({ path: "zustand", namespace: "test" }));
    builder.onLoad({ filter: /^zustand$/, namespace: "test" }, () => ({ contents: `
      export const create = (init) => {
        const api = globalThis.__isolationZustand.create(init);
        // SSR normally uses the initial snapshot. This harness renders the
        // current client snapshot after choosing a plugin, without a browser.
        api.getInitialState = api.getState;
        return Object.assign((selector) => globalThis.__isolationZustand.useStore(api, selector), api);
      };` }));
    builder.onLoad({ filter: /^store$/, namespace: "test" }, () => ({ contents: `
      export const cmd = async (method, params) => { globalThis.__isolationCalls.push({method, params}); };
      export const useStore = { getState: () => globalThis.__isolationState };
      export const backend = { native: false };
      export const openDrums = () => {};` }));
    builder.onLoad({ filter: /^music$/, namespace: "test" }, () => ({ contents: `export const trackColors = () => [];` }));
  } }],
});
const module = { exports: {} };
new Function("require", "module", "exports", bundle.outputFiles[0].text)(createRequire(import.meta.url), module, module.exports);
const { PluginFault, PluginIsolationSuggestion, choosePluginIsolation, isolationMenuItems, pluginCatalog, addPlugin } = module.exports;
const plugin = { id: "test", name: "Fixture", builtin: false, isolation: { mode: "per_instance", status: "running", name: "Fixture", version: "1.0" } };
const render = (p, compact = true) => renderToStaticMarkup(React.createElement(PluginFault, { plugin: p, compact }));
assert.equal(render(plugin), "");
assert.equal(render({ ...plugin, isolation: undefined }), "");
assert.equal(render({ ...plugin, isolation: { ...plugin.isolation, mode: "in_process", status: "crashed" } }), "");
for (const [status, text] of [["crashed", "已崩溃"], ["unresponsive", "无响应"]]) {
  const html = render({ ...plugin, isolation: { ...plugin.isolation, status } });
  assert.ok(html.includes(text) && html.includes("Fixture") && html.includes("1.0"));
  assert.ok(html.includes("<button") && html.includes("重新载入"));
  assert.ok(html.includes("建议保持在主进程运行") && html.includes("建议主进程"));
  assert.equal((html.match(/<button/g) ?? []).length, 1);
}
for (const [reason, text] of [["process_exited", "插件进程已退出"], ["deadline_exceeded", "插件处理超过截止时间"],
  ["native_state_rejected", "插件拒绝恢复已保存的状态"], ["recovery_failed", "插件恢复失败"]]) {
  const html = render({ ...plugin, isolation: { ...plugin.isolation, status: "crashed", reason } }, false);
  assert.ok(html.includes(`<span>${text}</span>`));
  assert.ok(html.includes("建议保持在主进程运行，可在插件菜单切换。"));
}
const failedLoad = { ...plugin, ready: false, error: "Plugin cannot expose a stereo main bus",
  isolation: { ...plugin.isolation, status: "crashed" } };
assert.ok(render(failedLoad, false).includes("载入失败"));
assert.ok(render(failedLoad, false).includes(`<span>${failedLoad.error}</span>`));
assert.ok(render(failedLoad).includes(failedLoad.error));
assert.equal(render({ ...failedLoad, isolation: { ...failedLoad.isolation, mode: "in_process" } }), "");
assert.equal(render({ ...plugin, ready: false, isolation: { ...plugin.isolation, status: "loading" } }), "");
assert.deepEqual(isolationMenuItems({ ...plugin, builtin: true }), []);
// Five run modes as one checked list (Bitwig-style): main process plus four ways to share child processes.
const pick = (items, text) => items.find((item) => "action" in item && item.label.includes(text));
let items = isolationMenuItems(plugin);
assert.ok(items.some((item) => item.header === "运行方式"));
assert.equal(items.filter((item) => "action" in item && item.label !== "查看插件进程…").length, 5);
assert.equal(pick(items, "单独一个").checked, true, "per-instance without a grouping is the single-process mode");
assert.equal(pick(items, "单独一个").disabled, true, "the current mode is not re-selectable");
pick(items, "主进程").action();
assert.deepEqual(globalThis.__isolationCalls.pop(), { method: "plugin.isolation.set", params: { instanceId: "test", mode: "in_process" } });
items = isolationMenuItems({ ...plugin, isolation: { ...plugin.isolation, grouping: "track" } });
assert.equal(pick(items, "同轨共用").checked, true);
globalThis.__isolationState.session.recording = true;
assert.ok(isolationMenuItems(plugin).filter((item) => "action" in item && item.label !== "查看插件进程…").every((item) => item.disabled));
globalThis.__isolationState.session.recording = false;
items = isolationMenuItems({ ...plugin, isolation: undefined });
assert.equal(pick(items, "主进程").checked, true);
pick(items, "同厂家共用").action();
assert.deepEqual(globalThis.__isolationCalls.pop().params, { instanceId: "test", mode: "per_instance", grouping: "manufacturer" });
void choosePluginIsolation({ name: "Fixture", version: "1.0", instrument: false, isolationSuggested: true });
const suggestion = renderToStaticMarkup(React.createElement(PluginIsolationSuggestion));
assert.ok(suggestion.includes("之前发生过崩溃") && suggestion.includes("Fixture") && suggestion.includes("1.0"));
assert.ok(suggestion.includes('type="checkbox"') && !suggestion.includes("checked="));
assert.ok(suggestion.includes("取消") && suggestion.includes("载入插件"));
const mainProcessChoice = pluginCatalog([{ id: "known", name: "Known plugin", version: "2.0", instrument: true,
  mainProcessReason: "此版本在隔离模式下无法恢复状态。" }]).find((entry) => entry.id === "known");
assert.equal(mainProcessChoice.mainProcessReason, "此版本在隔离模式下无法恢复状态。");
const pendingInsert = addPlugin(mainProcessChoice, null);
const mainProcessSuggestion = renderToStaticMarkup(React.createElement(PluginIsolationSuggestion));
assert.ok(mainProcessSuggestion.includes("建议保持在主进程运行") && mainProcessSuggestion.includes(mainProcessChoice.mainProcessReason));
assert.ok(mainProcessSuggestion.includes("Known plugin") && mainProcessSuggestion.includes("2.0"));
assert.ok(!mainProcessSuggestion.includes("之前发生过崩溃") && !mainProcessSuggestion.includes("checked="));
// Starting another selection dismisses this pending insertion before any edit.
void choosePluginIsolation({ name: "Next", instrument: false });
await pendingInsert;
assert.deepEqual(globalThis.__isolationCalls, []);
await addPlugin(mainProcessChoice, null, undefined, "in_process");
assert.equal(globalThis.__isolationCalls.pop().params.isolationMode, "in_process");
console.log("Isolation UI render checks passed: fault states, load errors, reasons, native-mode advice, identity, reload control, modes, recording lock, opt-in suggestion.");
