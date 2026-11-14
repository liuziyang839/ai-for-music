import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { readFileSync } from "node:fs";
import { webcrypto } from "node:crypto";
import { build } from "esbuild";
import { renderToStaticMarkup } from "react-dom/server";
import React from "react";

const require = createRequire(import.meta.url);
globalThis.crypto ??= webcrypto;
globalThis.playerCalls = [];
globalThis.playerRefreshes = 0;
globalThis.playerRequest = async () => ({ ok: true });
globalThis.playerState = { session: null };
const frames = new Map();
let frameId = 0;
globalThis.requestAnimationFrame = (callback) => { frames.set(++frameId, callback); return frameId; };
globalThis.cancelAnimationFrame = (id) => frames.delete(id);
const settle = async () => { for (let i = 0; i < 12; ++i) await Promise.resolve(); };
const frame = async (time) => {
  const queued = [...frames.values()]; frames.clear();
  for (const callback of queued) callback(time);
  await settle();
};
const store = { name: "player-host", setup(builder) {
  builder.onResolve({ filter: /\/theme$/ }, () => ({ path: "theme", namespace: "player-theme" }));
  builder.onLoad({ filter: /.*/, namespace: "player-theme" }, () => ({ contents: "export const T = {};" }));
  builder.onResolve({ filter: /\/store$/ }, () => ({ path: "store", namespace: "player" }));
  builder.onLoad({ filter: /.*/, namespace: "player" }, () => ({ contents: `
    export const useStore = Object.assign((selector)=>selector(globalThis.playerState), {
      getState:()=>globalThis.playerState, setState:(patch)=>Object.assign(globalThis.playerState,patch)});
    export const backend = { native:true, request:async(method,params)=>{
      globalThis.playerCalls.push({method,params}); return globalThis.playerRequest(method,params);
    }};
    export const refreshSession = async()=>{++globalThis.playerRefreshes;};
    export const cmd = async(method,params)=>{globalThis.playerCalls.push({method,params});};
    export const transportRef = {current:{}};
    export const translateError = (value)=>value;
  ` }));
  builder.onLoad({ filter: /\.css$/ }, () => ({ contents: "", loader: "js" }));
} };
async function load(entry) {
  const result = await build({ entryPoints: [fileURLToPath(new URL(entry, import.meta.url))],
    bundle: true, write: false, platform: "node", format: "cjs", external: ["react", "react/jsx-runtime"],
    plugins: [store], loader: { ".css": "empty" } });
  const module = { exports: {} };
  new Function("require", "module", "exports", result.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
}
const lib = await load("../src/lib/aiPlayers.ts");
assert.equal(lib.PLAYER_STYLES.length, 8);
assert.deepEqual(lib.PLAYER_KINDS, ["drummer", "bass", "keyboard"]);
assert.deepEqual(lib.playerPosition(120, 25, 100, 100), [1, .75]);
assert.deepEqual(lib.playerPosition(-10, 120, 100, 100), [0, 0]);
let release;
globalThis.playerRequest = async (_method, params) => {
  if (params.phase === "begin") await new Promise((resolve) => { release = resolve; });
  return { ok: true };
};
const gesture = lib.createPlayerGesture("clip");
for (let i = 0; i < 1000; ++i) gesture.update([i / 1000, 1 - i / 1000]);
await frame(0);
assert.equal(globalThis.playerCalls.length, 1);
release(); await settle(); await frame(20);
assert.equal(globalThis.playerCalls.length, 2);
gesture.update([.9, .8]);
await gesture.finish([.9, .8]);
assert.deepEqual(globalThis.playerCalls.map((call) => call.params.phase), ["begin", "update", "end"]);
assert.ok(globalThis.playerCalls.every((call) => call.method === "players.set" && call.params.clipId === "clip"));
assert.equal(globalThis.playerCalls.at(-1).params.complexity, .9);
assert.equal(globalThis.playerCalls.at(-1).params.energy, .8);
assert.equal(globalThis.playerRefreshes, 1);
globalThis.playerCalls = [];
globalThis.playerRequest = async (_method, params) => params.phase === "begin" ? { ok: false, error: "rejected" } : { ok: true };
const rejected = lib.createPlayerGesture("clip");
await assert.rejects(rejected.finish([.5, .5]), /rejected/);
assert.equal(globalThis.playerCalls.at(-1).params.phase, "cancel");
globalThis.playerCalls = [];
globalThis.playerRequest = async () => ({ ok: true });
const cancelled = lib.createPlayerGesture("clip");
await cancelled.finish([.3, .2], true);
assert.deepEqual(globalThis.playerCalls.map((call) => call.params.phase), ["begin", "cancel"]);

const player = { kind: "drummer", style: "pop", complexity: .5, energy: .6, fill: .5, swing: .5,
  humanize: .12, seed: 12345, pieces: Object.fromEntries(Object.keys(lib.DRUM_PIECES).map((key) => [key, true])),
  low: 36, high: 60, followKick: false, texture: "block", grooveTrackId: "", grooveId: "", grooveAmount: 1, kickTrackId: "" };
globalThis.playerState = { session: { projectPath: "test-project", revision: 1, positionBeats: 0, grooves: [],
  tracks: [{ id: "track", kind: "instrument", name: "Drums", clips: [{ id: "clip", name: "Player", player, notes: [] }] }] },
  selectedClipIds: ["clip"], editClipId: "clip", selectedTrackId: "track", toast: () => {},
  set: (patch) => Object.assign(globalThis.playerState, patch) };
const component = await load("../src/components/AiPlayers.tsx");
let html = renderToStaticMarkup(React.createElement(component.AiPlayers));
for (const text of ["复杂度与力度能量", "重新生成", "转为 MIDI", "随机种子", "律动参考轨", "流行", "Bossa", "底鼓", "拍手"])
  assert.ok(html.includes(text), text);
player.kind = "bass";
html = renderToStaticMarkup(React.createElement(component.AiPlayers));
assert.ok(html.includes("跟随底鼓") && html.includes("最低音") && html.includes("最高音"));
player.kind = "keyboard";
html = renderToStaticMarkup(React.createElement(component.AiPlayers));
for (const text of ["柱式", "分解", "切分"]) assert.ok(html.includes(text));
component.openPlayer();
assert.equal(globalThis.playerState.dock, "players");
assert.deepEqual(globalThis.playerState.selectedClipIds, []);
globalThis.playerState.session.tracks[0].clips = [];
html = renderToStaticMarkup(React.createElement(component.AiPlayers));
assert.ok(html.includes("新建 8 小节") && html.includes("鼓手") && html.includes("贝斯") && html.includes("键盘"));
const arranger = readFileSync(new URL("../src/components/Arranger.tsx", import.meta.url), "utf8");
assert.ok(arranger.includes("drawPlayerClip") && arranger.includes("编辑演奏员") && arranger.includes("players.convert"));
console.log("AI players controls, all styles and kinds, exact gesture values, coalescing, cancellation and arrangement integration passed");
