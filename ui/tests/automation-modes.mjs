import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { readFileSync } from "node:fs";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
const require = createRequire(import.meta.url);
globalThis.modeTestState = { session: { playing: false } };
globalThis.modeTestCalls = [];
const built = await build({ entryPoints: [fileURLToPath(new URL("../src/components/AutomationMode.tsx", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "cjs", jsx: "automatic", external: ["react/jsx-runtime"],
  plugins: [{ name: "store", setup(b) {
    b.onResolve({ filter: /^\.\.\/store$/ }, () => ({ path: "store", namespace: "fixture" }));
    b.onLoad({ filter: /.*/, namespace: "fixture" }, () => ({ contents:
      "export const useStore = s => s(globalThis.modeTestState); export const cmd = (...args) => globalThis.modeTestCalls.push(args);" }));
  } }] });
const module = { exports: {} };
new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
const { AutomationMode, GlobalAutomationModes, automationModeItems } = module.exports;
const { renderToStaticMarkup } = require("react-dom/server");
for (const mode of ["off", "read", "touch", "latch", "write"]) {
  const selector = AutomationMode({ track: { id: "track", name: "测试轨", automationMode: mode, automationWriting: true } });
  const markup = renderToStaticMarkup(selector);
  assert.match(markup, new RegExp(`mode-${mode} writing`));
  assert.match(markup, /正在写入自动化/);
  assert.match(markup, /测试轨 自动化模式/);
  // Every mode is offered in the menu and dispatches the mode change; the current one is checked.
  const items = automationModeItems({ id: "track", name: "测试轨", automationMode: mode === "read" ? "off" : "read" }).filter((item) => item.action);
  assert.equal(items.length, 5);
  items.find((item) => ({ off: "关闭", read: "读取", touch: "触碰", latch: "锁存", write: "写入" })[mode] === item.label).action();
  assert.deepEqual(globalThis.modeTestCalls.at(-1), ["track.automation_mode", { trackId: "track", mode }]);
  assert.equal(automationModeItems({ id: "track", name: "测试轨", automationMode: mode }).filter((item) => item.checked).length, 1);
}
globalThis.modeTestState.session.playing = true;
assert.equal(AutomationMode({ track: { id: "t", name: "轨" } }).props.disabled, true);
const buttons = GlobalAutomationModes().props.children;
assert.ok(buttons.every((b) => b.props.disabled));
globalThis.modeTestState.session.playing = false;
GlobalAutomationModes().props.children.forEach((b) => b.props.onClick());
assert.deepEqual(globalThis.modeTestCalls.slice(-2), [
  ["track.automation_mode", { all: true, mode: "read" }], ["track.automation_mode", { all: true, mode: "off" }],
]);
const css = readFileSync(new URL("../src/styles.css", import.meta.url), "utf8");
for (const [mode, color] of [["off", "#8d939c"], ["read", "#5aa9e6"], ["touch", "#e6c05a"], ["latch", "#e8955a"], ["write", "#ec5b62"]])
  assert.ok(css.includes(`.automation-mode.mode-${mode} { color: ${color}; }`));
console.log("Automation mode selector, global commands, playback lock and writing/color feedback passed");
