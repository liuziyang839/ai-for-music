import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
import { selectShim } from "./select-shim.mjs";
const require = createRequire(import.meta.url);
const data = { bank: 16, controllers: [
  { id: "main", name: "MCU", input: "in1", output: "out1", enabled: true, extender: false, inputConnected: true, outputConnected: true },
  { id: "ext", name: "XT", input: "in2", output: "out2", enabled: true, extender: true },
], inputs: [{ id: "in1", name: "输入一", enabled: true }, { id: "in2", name: "输入二", enabled: true }],
outputs: [{ id: "out1", name: "输出一" }, { id: "out2", name: "输出二" }],
templates: [{ id: "eight_knobs_transport", name: "通用 8 旋钮 + 走带" }, { id: "eight_faders", name: "通用 8 推子" }] };
const states = [data, data.controllers, "in1", false], calls = [];
let cursor = 0;
globalThis.controllerHook = initial => {
  const index = cursor++;
  if (!(index in states)) states[index] = typeof initial === "function" ? initial() : initial;
  return [states[index], patch => { states[index] = typeof patch === "function" ? patch(states[index]) : patch; }];
};
globalThis.controllerCalls = calls;
globalThis.controllerData = data;
const built = await build({ entryPoints: [fileURLToPath(new URL("../src/components/MidiControllers.tsx", import.meta.url))],
  bundle: true, write: false, format: "cjs", platform: "node", jsx: "automatic", external: ["react/jsx-runtime"],
  plugins: [selectShim, { name: "controller-fixture", setup(b) {
    b.onResolve({ filter: /^react$/ }, () => ({ path: "react", namespace: "fixture" }));
    b.onResolve({ filter: /^\.\.\/store$/ }, () => ({ path: "store", namespace: "fixture" }));
    b.onLoad({ filter: /.*/, namespace: "fixture" }, ({ path }) => ({ contents: path === "react"
      ? "export const useState = globalThis.controllerHook; export const useEffect = () => {};"
      : `export const backend = {native:true, request:async(method,payload)=>{globalThis.controllerCalls.push([method,payload]);return {ok:true,result:globalThis.controllerData}}};
         export const cmd = async(method,payload)=>{globalThis.controllerCalls.push([method,payload]);return true};
         export const useStore = {getState:()=>({toast:()=>{}})};` }));
  } }] });
const module = { exports: {} };
new Function("require", "module", "exports", built.outputFiles[0].text)(require, module, module.exports);
const render = () => { cursor = 0; return module.exports.MidiControllerSettings(); };
const text = node => node == null ? "" : typeof node !== "object" ? String(node) : Array.isArray(node) ? node.map(text).join("") : text(node.props?.children);
const find = (node, predicate) => node == null || typeof node !== "object" ? [] : Array.isArray(node)
  ? node.flatMap(n => find(n, predicate)) : [...(predicate(node) ? [node] : []), ...find(node.props?.children, predicate)];
const buttons = (tree, label) => find(tree, n => n.type === "button" && text(n) === label);
let tree = render();
const { renderToStaticMarkup } = require("react-dom/server");
const markup = renderToStaticMarkup(tree);
for (const label of ["控制器设置", "内置模板", "Mackie Control", "扩展器", "输入一", "输出二", "当前起始通道：17"]) assert.ok(markup.includes(label), label);
buttons(tree, "添加 MCU / 扩展器")[0].props.onClick();
assert.equal(states[1].length, 3); assert.equal(states[1][2].extender, true);
tree = render(); assert.equal(buttons(tree, "保存控制器")[0].props.disabled, true);
buttons(tree, "移除").at(-1).props.onClick();
tree = render(); assert.equal(buttons(tree, "保存控制器")[0].props.disabled, false);
buttons(tree, "保存控制器")[0].props.onClick();
await new Promise(r => setTimeout(r, 0));
assert.deepEqual(calls.find(c => c[0] === "midi_controller.configure")[1].controllers, data.controllers);
tree = render(); buttons(tree, "通用 8 推子")[0].props.onClick();
await new Promise(r => setTimeout(r, 0));
assert.deepEqual(calls.find(c => c[0] === "midi_controller.apply_template")[1], { templateId: "eight_faders", input: "in1" });
console.log("Chinese controller settings, port choices, extender editing, save and editable global templates passed");
