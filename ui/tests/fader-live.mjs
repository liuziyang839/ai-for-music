import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const settle = async () => { for (let i = 0; i < 12; i++) await Promise.resolve(); };
const deferred = () => {
  let resolve;
  const promise = new Promise((done) => { resolve = done; });
  return { promise, resolve };
};
const frames = new Map();
let nextFrame = 0;
const frame = (fn) => { frames.set(++nextFrame, fn); return nextFrame; };
const cancelFrame = (id) => frames.delete(id);
const tick = async (time) => {
  const callbacks = [...frames.values()]; frames.clear();
  callbacks.forEach((fn) => fn(time)); await settle();
};
async function bundle(entry, plugins = []) {
  const result = await build({ entryPoints: [fileURLToPath(new URL(entry, import.meta.url))],
    bundle: true, write: false, platform: "node", format: "cjs", jsx: "automatic",
    external: ["react/jsx-runtime"], plugins });
  const module = { exports: {} };
  new Function("require", "module", "exports", result.outputFiles[0].text)(require, module, module.exports);
  return module.exports;
}
const { LiveParameterGesture } = await bundle("../src/lib/liveParameter.ts");
const requests = [];
let refreshes = 0;
let blocked;
const transport = { frame, cancelFrame,
  send: async (params) => { requests.push(params); if (blocked && params.phase === "update") await blocked.promise; },
  refresh: async () => { refreshes++; } };
const target = { method: "track.gain", params: { trackId: "fixture" } };
const gesture = new LiveParameterGesture(target, transport, "gesture");
await settle();
gesture.update(-1); gesture.update(-2); gesture.update(-3);
await tick(0);
assert.deepEqual(requests.map((x) => [x.phase, x.value]), [["begin", undefined], ["update", -3]]);
gesture.update(-4); await tick(8);
assert.equal(requests.length, 2, "120 Hz frames must retain the 60 Hz throttle");
await tick(17);
assert.equal(requests.at(-1).value, -4);
blocked = deferred(); gesture.update(-5); await tick(34);
for (let i = 6; i <= 120; i++) { gesture.update(-i); await tick(34 + i * 17); }
assert.equal(requests.length, 4, "slow transport must have one in-flight update");
blocked.resolve(); blocked = undefined; await settle(); await tick(2200);
assert.equal(requests.at(-1).value, -120, "only the newest queued value survives backpressure");
gesture.update(-2);
await gesture.finish(-1);
assert.equal(requests.at(-1).phase, "end");
assert.equal(requests.at(-1).value, -1);
await tick(2300);
assert.equal(requests.at(-1).phase, "end", "no delayed update after gesture end");
assert.equal(refreshes, 1, "one synchronization at the gesture boundary");
const cancelled = new LiveParameterGesture(target, transport, "cancelled");
await cancelled.finish(0, true);
assert.equal(requests.at(-1).phase, "cancel");
const converted = new LiveParameterGesture({ ...target, toValue: (v) => v * 2 }, transport, "converted");
await converted.finish(-6);
assert.equal(requests.at(-1).value, -12);

// Exercise the production Fader and Knob hooks with a small deterministic React
// hook runner. This lets stale state and delayed replies be injected explicitly.
const slots = [];
let cursor = 0;
let effects = [];
const listeners = new Map();
const element = { clientHeight: 114, addEventListener: (name, fn) => listeners.set(name, fn),
  removeEventListener: (name) => listeners.delete(name) };
globalThis.__faderHooks = {
  useState(initial) {
    const index = cursor++;
    if (!(index in slots)) slots[index] = initial;
    return [slots[index], (value) => { slots[index] = value; }];
  },
  useRef(initial) {
    const index = cursor++;
    if (!(index in slots)) slots[index] = { current: initial === null ? element : initial };
    return slots[index];
  },
  useEffect(effect, dependencies) {
    const index = cursor++;
    if (!(index in slots) || dependencies.some((value, i) => value !== slots[index][i])) {
      slots[index] = dependencies; effects.push(effect);
    }
  },
};
// Browser scheduling methods require a Window receiver or a bare global call.
// Calling a saved method as transport.frame(...) causes Illegal invocation.
globalThis.requestAnimationFrame = function (callback) {
  assert.ok(this === undefined || this === globalThis, "requestAnimationFrame receiver");
  return frame(callback);
};
globalThis.cancelAnimationFrame = function (id) {
  assert.ok(this === undefined || this === globalThis, "cancelAnimationFrame receiver");
  return cancelFrame(id);
};
globalThis.window = { addEventListener() {}, removeEventListener() {}, setTimeout, devicePixelRatio: 1 };
const calls = [];
let releaseEnd;
globalThis.__faderStore = Object.assign((selector) => selector({ session: { projectPath: "fixture" } }), {
  getState: () => ({ session: { projectPath: "fixture" }, toast: (error) => { throw new Error(error); } }),
});
globalThis.__faderBackend = { native: true, async request(method, params) {
  calls.push({ method, params });
  if (params.phase === "end" && releaseEnd) await releaseEnd.promise;
  return { ok: true };
} };
const { Fader, Knob } = await bundle("../src/components/Controls.tsx", [{ name: "hook-runner", setup(builder) {
  builder.onResolve({ filter: /^react$/ }, () => ({ path: "react", namespace: "test" }));
  builder.onResolve({ filter: /\.\.\/store$/ }, () => ({ path: "store", namespace: "test" }));
  builder.onResolve({ filter: /\.\.\/lib\/canvas$/ }, () => ({ path: "canvas", namespace: "test" }));
  builder.onResolve({ filter: /^\.\/theme$/ }, () => ({ path: "theme", namespace: "test" }));
  builder.onLoad({ filter: /.*/, namespace: "test" }, ({ path }) => ({ contents: path === "react"
    ? "export const { useState, useRef, useEffect } = globalThis.__faderHooks;"
    : path === "store" ? `export const useStore = globalThis.__faderStore;
      export const backend = globalThis.__faderBackend;
      export const refreshSession = async () => {};
      export const getMeters = () => ({}); export const transportRef = {};`
      : path === "theme" ? "export const T = {};"
      : "export const dragPointer = (_, move, up, cancel) => { globalThis.__faderDrag = {move, up, cancel}; }; export const useCanvas = () => {};" }));
} }]);
const render = (Component, props) => {
  cursor = 0;
  const result = Component(props);
  const pendingEffects = effects; effects = []; pendingEffects.forEach((effect) => effect());
  return result;
};
const cap = (view) => view.props.children.flat().find((child) => child?.props?.className === "cap").props.style.bottom;
let props = { db: 0, live: target, automated: true, onCommit: () => assert.fail("live gesture used the heavy commit") };
let view = render(Fader, props);
view.props.onPointerDown({ button: 0, clientX: 0, clientY: 0 });
globalThis.__faderDrag.move(0, 25, { shiftKey: false });
view = render(Fader, props);
const touched = cap(view);
view = render(Fader, { ...props, db: -1 });
assert.equal(cap(view), touched, "stale state must not pull a touched fader back");
releaseEnd = deferred();
globalThis.__faderDrag.up(); await settle();
view = render(Fader, { ...props, db: -2 });
assert.equal(cap(view), touched, "keep the local final value while end is unacknowledged");
releaseEnd.resolve(); releaseEnd = undefined; await settle();
assert.equal(calls.filter((call) => call.params.phase === "end").length, 1);
assert.ok(view.props.title.includes("自动化"), "automation is visible on the fader");

slots.length = 0; calls.length = 0;
const knobProps = { value: 0, min: -1, max: 1, live: { method: "track.pan", params: target.params },
  onCommit: () => assert.fail("live wheel used the heavy commit") };
render(Knob, knobProps);
const wheel = listeners.get("wheel");
for (let i = 0; i < 10; i++) wheel({ deltaY: -100, deltaX: 0, deltaMode: 0,
  preventDefault() {}, stopPropagation() {} });
await settle(); await tick(2400);
assert.equal(calls.filter((call) => call.params.phase === "begin").length, 1);
assert.equal(calls.filter((call) => call.params.phase === "update").length, 1);
await new Promise((resolve) => setTimeout(resolve, 150)); await settle();
assert.equal(calls.filter((call) => call.params.phase === "end").length, 1, "wheel burst is one gesture");
for (const maximumDb of [6, 12]) {
  slots.length = 0; calls.length = 0;
  view = render(Fader, { ...props, maximumDb });
  view.props.onPointerDown({ button: 0 });
  globalThis.__faderDrag.move(0, -1000, { shiftKey: false });
  await settle(); await tick(2600);
  assert.equal(calls.findLast((call) => call.params.phase === "update").params.value, maximumDb);
  globalThis.__faderDrag.up(); await settle();
  slots.length = 0; calls.length = 0;
  render(Fader, { ...props, db: maximumDb - 1, maximumDb });
  listeners.get("wheel")({ deltaY: -1000, deltaX: 0, deltaMode: 0, preventDefault() {}, stopPropagation() {} });
  await settle(); await tick(2800);
  assert.equal(calls.findLast((call) => call.params.phase === "update").params.value, maximumDb);
  await new Promise((resolve) => setTimeout(resolve, 150)); await settle();
}
console.log("PASS live scheduler, backpressure, end/cancel, conversion, stale drag state, delayed acknowledgment, automation indicator, wheel gesture");
