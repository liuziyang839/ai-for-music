import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { randomUUID } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import net from "node:net";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
import { selectShim } from "./select-shim.mjs";

const require = createRequire(import.meta.url);
const uiDir = path.resolve(fileURLToPath(new URL("..", import.meta.url)));
const rootDir = path.resolve(uiDir, "..");
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

async function waitFor(predicate, label, timeoutMs = 45000) {
  const deadline = Date.now() + timeoutMs;
  while (true) {
    const value = await predicate();
    if (value) return value;
    assert.ok(Date.now() < deadline, `Timed out waiting for: ${typeof label === "function" ? label() : label}`);
    await sleep(40);
  }
}

let shuttingDown = false;
let requestQueue = Promise.resolve();
function sendHostRequest(endpointFile, method, params = {}, expectedRevision = undefined) {
  const run = () => {
    if (shuttingDown) return Promise.resolve({ ok: false, error: "Shutting down" });
    const raw = readFileSync(endpointFile, "utf8").replace(/^\uFEFF/, "");
    const config = JSON.parse(raw);
    assert.equal(config.host, "127.0.0.1");
    assert.equal(config.protocol, 1);
    const envelope = {
      id: randomUUID(),
      method,
      params,
      token: config.token,
      ...(expectedRevision === undefined ? {} : { expectedRevision }),
    };
    const payload = Buffer.from(JSON.stringify(envelope) + "\n", "utf8");
    return new Promise((resolve, reject) => {
      let settled = false;
      const socket = net.createConnection({ host: config.host, port: Number(config.port) }, () => {
        socket.write(payload);
      });
      const chunks = [];
      socket.setTimeout(35000, () => {
        if (!settled) { settled = true; reject(new Error(`Host socket timeout on ${method}`)); }
        socket.destroy();
      });
      socket.on("data", (chunk) => {
        chunks.push(chunk);
        const merged = Buffer.concat(chunks);
        const newline = merged.indexOf(0x0a);
        if (newline >= 0 && !settled) {
          settled = true;
          socket.destroy();
          try {
            resolve(JSON.parse(merged.subarray(0, newline).toString("utf8")));
          } catch (err) {
            reject(err);
          }
        }
      });
      socket.on("error", (err) => {
        if (!settled) { settled = true; reject(err); }
      });
    });
  };
  const next = requestQueue.then(run, run);
  requestQueue = next.catch(() => {});
  return next;
}

// Lightweight stateful React + Zustand hook harness so SmartTempo.tsx, Group, Readout,
// and Zustand panel store execute their real compiled component trees and effects.
const instances = new Map();
let activeInstance = null;

function depsSame(a, b) {
  if (!a || !b || a.length !== b.length) return false;
  for (let i = 0; i < a.length; i++) if (!Object.is(a[i], b[i])) return false;
  return true;
}

const reactShim = {
  useState(initial) {
    const inst = activeInstance;
    const idx = inst.cursor++;
    if (!(idx in inst.states)) inst.states[idx] = typeof initial === "function" ? initial() : initial;
    const setter = (next) => {
      inst.states[idx] = typeof next === "function" ? next(inst.states[idx]) : next;
    };
    return [inst.states[idx], setter];
  },
  useEffect(fn, deps) {
    const inst = activeInstance;
    const idx = inst.cursor++;
    const prev = inst.effects[idx];
    if (!prev || !deps || !depsSame(prev.deps, deps)) {
      inst.pendingEffects.push(() => {
        prev?.cleanup?.();
        const cleanup = fn();
        inst.effects[idx] = { deps, cleanup: typeof cleanup === "function" ? cleanup : undefined };
      });
    }
  },
  useSyncExternalStore(subscribe, getSnapshot) {
    const inst = activeInstance;
    const idx = inst.cursor++;
    if (!inst.subs[idx]) {
      inst.subs[idx] = subscribe(() => {});
    }
    return getSnapshot();
  },
  useRef(initial) {
    const inst = activeInstance;
    const idx = inst.cursor++;
    if (!(idx in inst.states)) inst.states[idx] = { current: initial };
    return inst.states[idx];
  },
  useDebugValue() {},
  useCallback(fn) { return fn; },
  useMemo(fn) { return fn(); },
};

function renderTree(node, pathKey = "root") {
  if (node == null || typeof node === "boolean" || typeof node === "number" || typeof node === "string") return node;
  if (Array.isArray(node)) return node.map((child, index) => renderTree(child, `${pathKey}\u001f${index}`));
  if (typeof node.type === "function") {
    const prefix = `${pathKey}\u001f${node.type.name || "anon"}\u001e`;
    const instKey = `${prefix}${node.key ?? ""}`;
    for (const existingKey of [...instances.keys()]) {
      if (existingKey !== instKey && existingKey.startsWith(prefix)) {
        const rest = existingKey.slice(prefix.length);
        if (!rest.includes("\u001f")) {
          const old = instances.get(existingKey);
          for (const eff of Object.values(old.effects)) eff?.cleanup?.();
          for (const unsub of Object.values(old.subs)) unsub?.();
          instances.delete(existingKey);
        }
      }
    }
    let inst = instances.get(instKey);
    if (!inst) {
      inst = { states: [], effects: {}, subs: {}, cursor: 0, pendingEffects: [] };
      instances.set(instKey, inst);
    }
    inst.cursor = 0;
    inst.pendingEffects = [];
    const prev = activeInstance;
    activeInstance = inst;
    let out;
    try {
      out = node.type(node.props || {});
    } finally {
      activeInstance = prev;
    }
    const rendered = renderTree(out, instKey);
    for (const runEffect of inst.pendingEffects.splice(0)) runEffect();
    return rendered;
  }
  const props = node.props || {};
  const children = props.children !== undefined ? renderTree(props.children, `${pathKey}>${String(node.type)}`) : undefined;
  return { type: node.type, key: node.key ?? null, props: { ...props, ...(children !== undefined ? { children } : {}) } };
}

function unmountKey(prefix) {
  for (const [key, inst] of [...instances.entries()]) {
    if (key.startsWith(prefix)) {
      for (const eff of Object.values(inst.effects)) eff?.cleanup?.();
      for (const unsub of Object.values(inst.subs)) unsub?.();
      instances.delete(key);
    }
  }
}

function findAll(node, predicate) {
  if (node == null || typeof node !== "object") return [];
  if (Array.isArray(node)) return node.flatMap((item) => findAll(item, predicate));
  const matches = predicate(node) ? [node] : [];
  return [...matches, ...findAll(node.props?.children, predicate)];
}

function textContent(node) {
  if (node == null || typeof node === "boolean") return "";
  if (typeof node === "string" || typeof node === "number") return String(node);
  if (Array.isArray(node)) return node.map(textContent).join("");
  return textContent(node.props?.children);
}

globalThis.__afmReactShim = reactShim;
globalThis.window = { addEventListener() {}, removeEventListener() {} };
globalThis.document = { documentElement: { style: { setProperty() {} } } };

async function runHarness(endpointFile) {
  const calls = [];
  const toasts = [];
  const storeState = {
    session: null,
    snap: 0.25,
    toast(msg, kind) { toasts.push({ msg, kind }); },
  };
  const listeners = new Set();

  async function syncSession() {
    const res = await sendHostRequest(endpointFile, "session.get", {});
    assert.ok(res.ok, `session.get failed: ${JSON.stringify(res)}`);
    storeState.session = res.result;
    for (const fn of listeners) fn();
    return res.result;
  }

  globalThis.__smartTempoHost = {
    storeState,
    listeners,
    calls,
    syncSession,
    async request(method, params = {}, expectedRevision = undefined) {
      try {
        const response = await sendHostRequest(endpointFile, method, params, expectedRevision);
        if (method.startsWith("tempo.")) calls.push({ method, params, ok: !!response.ok });
        return response;
      } catch (err) {
        return { ok: false, error: String(err) };
      }
    },
    async cmd(method, params = {}, expectedRevision = undefined) {
      const rev = expectedRevision ?? storeState.session?.revision;
      let response = await sendHostRequest(endpointFile, method, params, rev);
      if (!response.ok && response.code === "revision_conflict") {
        await syncSession();
        response = await sendHostRequest(endpointFile, method, params, storeState.session?.revision);
      }
      if (method.startsWith("tempo.")) calls.push({ method, params, ok: !!response.ok });
      if (!response.ok) return null;
      await syncSession();
      return response.result ?? true;
    },
  };

  const compiled = await build({
    entryPoints: [path.join(uiDir, "src/components/SmartTempo.tsx")],
    bundle: true,
    write: false,
    platform: "node",
    format: "cjs",
    jsx: "automatic",
    loader: { ".css": "empty" },
    plugins: [selectShim, {
      name: "smart-tempo-node-shim",
      setup(builder) {
        builder.onResolve({ filter: /^react$/ }, () => ({ path: "react", namespace: "shim" }));
        builder.onResolve({ filter: /^react\/jsx-runtime$/ }, () => ({ path: "jsx", namespace: "shim" }));
        builder.onResolve({ filter: /\/store$/ }, () => ({ path: "store", namespace: "shim" }));
        builder.onResolve({ filter: /\/lib\/canvas$/ }, () => ({ path: "canvas", namespace: "shim" }));
        builder.onLoad({ filter: /.*/, namespace: "shim" }, ({ path: id }) => {
          if (id === "jsx") {
            return {
              contents: `
                export const jsx = (type, props, key) => ({ type, props: props || {}, key });
                export const jsxs = jsx;
                export const Fragment = ({ children }) => children;
              `,
            };
          }
          if (id === "react") {
            return {
              contents: `
                const r = globalThis.__afmReactShim;
                export const useState = r.useState;
                export const useEffect = r.useEffect;
                export const useSyncExternalStore = r.useSyncExternalStore;
                export const useRef = r.useRef;
                export const useDebugValue = r.useDebugValue;
                export const useCallback = r.useCallback;
                export const useMemo = r.useMemo;
                export default r;
              `,
            };
          }
          if (id === "canvas") {
            return { contents: `export const useCanvas = () => ({ current: null }); export const dragPointer = () => () => {};` };
          }
          return {
            contents: `
              const h = globalThis.__smartTempoHost;
              export const useStore = Object.assign(
                (selector) => selector(h.storeState),
                {
                  getState: () => h.storeState,
                  setState: (patch) => { Object.assign(h.storeState, patch); for (const fn of h.listeners) fn(); },
                  subscribe: (fn) => { h.listeners.add(fn); return () => h.listeners.delete(fn); },
                }
              );
              export const backend = { native: true, request: (m, p, r) => h.request(m, p, r) };
              export const cmd = (m, p, r) => h.cmd(m, p, r);
              export const refreshSession = () => h.syncSession();
            `,
          };
        });
      },
    }],
  });

  const mod = { exports: {} };
  new Function("require", "module", "exports", compiled.outputFiles[0].text)(require, mod, mod.exports);
  const { openSmartTempo, SmartTempoDialog, SmartTempoSettings, SmartTempoClipBeats } = mod.exports;

  const readHost = async (method, params = {}) => {
    let res = await sendHostRequest(endpointFile, method, params);
    if (!res.ok && res.error === "expectedRevision is required") {
      res = await sendHostRequest(endpointFile, method, params, res.revision);
    }
    assert.ok(res.ok, `${method} failed: ${JSON.stringify(res)}`);
    return res.result;
  };

  await syncSession();
  const checks = [];

  // 1. Settings preference: default off, toggle on/off persisted natively.
  const renderSettings = () => renderTree({ type: SmartTempoSettings, props: {} }, "settings");
  renderSettings();
  await waitFor(() => {
    const tree = renderSettings();
    const btn = findAll(tree, (n) => n.type === "button" && textContent(n).trim() === "自由录音后自动分析速度")[0];
    return btn && btn.props["aria-pressed"] === false && !btn.props.disabled ? btn : null;
  }, "SmartTempoSettings mounted with default off");

  let settingsBtn = findAll(renderSettings(), (n) => n.type === "button" && textContent(n).trim() === "自由录音后自动分析速度")[0];
  await settingsBtn.props.onClick();
  assert.equal((await readHost("tempo.settings")).autoAnalyzeRecording, true);
  settingsBtn = findAll(renderSettings(), (n) => n.type === "button" && textContent(n).trim() === "自由录音后自动分析速度")[0];
  assert.equal(settingsBtn.props["aria-pressed"], true);
  await settingsBtn.props.onClick();
  assert.equal((await readHost("tempo.settings")).autoAnalyzeRecording, false);
  unmountKey("settings");
  checks.push("Design-system recording preference, default off and native persistence");

  // 2. MIDI clip Smart Tempo dialog: affected clips, defaults, native detection, keyboard & pointer beat edits, downbeat, adapt, undo.
  const created = await readHost("plugin.builtin", { type: "4osc", newTrack: true });
  await readHost("track.rename", { trackId: created.trackId, name: "Free keyboard" });
  const times = Array.from({ length: 16 }, (_, index) => 0.2 + index * 0.55 + 0.015 * Math.sin(index * 0.6));
  const notes = times.map((seconds, index) => ({
    pitch: 60 + (index % 3) * 4,
    startBeat: seconds * 2,
    lengthBeats: 0.28,
    velocity: index % 4 === 0 ? 120 : 85,
  }));
  const midi = await readHost("midi.add", { trackId: created.trackId, startBeat: 0, lengthBeats: 20, notes });
  const other = await readHost("track.add", { kind: "instrument", name: "Other keyboard" });
  await readHost("midi.add", { trackId: other.trackId, startBeat: 8, lengthBeats: 8, notes: [{ pitch: 60, startBeat: 0, lengthBeats: 1, velocity: 90 }] });
  await syncSession();

  openSmartTempo(midi.clipId);
  const renderDialog = () => renderTree({ type: SmartTempoDialog, props: {} }, "dialog");
  const findButton = (tree, label) => findAll(tree, (n) => n.type === "button" && textContent(n).trim() === label && !n.props.disabled)[0];

  await waitFor(() => {
    const tree = renderDialog();
    const affected = findAll(tree, (n) => n.props?.["aria-label"] === "受影响的片段")[0];
    return affected && textContent(affected).includes("Other keyboard") ? tree : null;
  }, "Affected clips loaded in SmartTempoDialog");

  let dialogTree = renderDialog();
  assert.equal(findButton(dialogTree, "跟随演奏")?.props["aria-pressed"], true);
  assert.equal(findButton(dialogTree, "保持时间位置（不变声）")?.props["aria-pressed"], true);
  checks.push("MIDI dialog, affected clips and safe defaults");

  await findButton(dialogTree, "分析速度").props.onClick();
  await waitFor(() => {
    const tree = renderDialog();
    const beats = findAll(tree, (n) => String(n.props?.className || "").includes("smart-tempo-beat"));
    return beats.length === 16 ? tree : null;
  }, "Native MIDI beat analysis displayed in dialog");

  dialogTree = renderDialog();
  const fullText = textContent(dialogTree);
  assert.ok(fullText.includes("拍点置信度") && fullText.includes("第一拍置信度"));

  // Keyboard correction on beat 5
  const beat5 = findAll(dialogTree, (n) => n.props?.["aria-label"] === "拍点 5")[0];
  const oldSetCurveCount = calls.filter((c) => c.method === "tempo.set_curve" && c.ok).length;
  beat5.props.onKeyDown({ key: "ArrowRight", shiftKey: false, preventDefault() {} });
  await waitFor(() => calls.filter((c) => c.method === "tempo.set_curve" && c.ok).length > oldSetCurveCount, "Keyboard beat correction persisted");

  // Render SmartTempoClipBeats on arrangement clip and verify 16 markers + clip drag
  const renderClipBeats = () => {
    const currentClip = storeState.session.tracks.flatMap((t) => t.clips).find((c) => c.id === midi.clipId);
    return renderTree({ type: SmartTempoClipBeats, props: { clip: currentClip, session: storeState.session, top: 24, ppb: 40, scroll: 0 } }, "clipbeats");
  };
  await waitFor(() => {
    const tree = renderClipBeats();
    const markers = findAll(tree, (n) => n.type === "button" && String(n.props?.className || "").split(/\s+/).includes("smart-tempo-clip-beat"));
    return markers.length === 16 ? markers : null;
  }, "16 SmartTempoClipBeats markers rendered on arrangement clip");

  // Pointer drag directly on SmartTempoClipBeats marker 4 (with Shift unsnapped)
  let clipMarker4 = findAll(renderClipBeats(), (n) => n.type === "button" && n.props?.["aria-label"] === "片段拍点 4")[0];
  assert.ok(clipMarker4 && !clipMarker4.props.disabled);
  const beforeClipDragCalls = calls.filter((c) => c.method === "tempo.set_curve" && c.ok).length;
  clipMarker4.props.onPointerDown({ pointerId: 51, clientX: 200, stopPropagation() {}, currentTarget: { setPointerCapture() {} } });
  clipMarker4 = findAll(renderClipBeats(), (n) => n.type === "button" && n.props?.["aria-label"] === "片段拍点 4")[0];
  clipMarker4.props.onPointerMove({ clientX: 204, stopPropagation() {} });
  clipMarker4 = findAll(renderClipBeats(), (n) => n.type === "button" && n.props?.["aria-label"] === "片段拍点 4")[0];
  await clipMarker4.props.onPointerUp({ shiftKey: true, stopPropagation() {} });
  assert.ok(calls.filter((c) => c.method === "tempo.set_curve" && c.ok).length > beforeClipDragCalls);

  // Pointer drag on beat 6 inside dialog
  await waitFor(() => {
    const tree = renderDialog();
    const b6 = findAll(tree, (n) => n.props?.["aria-label"] === "拍点 6")[0];
    return b6 && !b6.props.disabled ? b6 : null;
  }, "Beat 6 enabled for pointer drag");
  let beat6 = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "拍点 6")[0];
  const beforeDragCalls = calls.filter((c) => c.method === "tempo.set_curve" && c.ok).length;
  beat6.props.onPointerDown({ button: 0, pointerId: 72, clientX: 100, currentTarget: { setPointerCapture() {}, parentElement: { clientWidth: 620 } } });
  beat6 = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "拍点 6")[0];
  beat6.props.onPointerMove({ clientX: 104, currentTarget: { parentElement: { clientWidth: 620 } } });
  beat6 = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "拍点 6")[0];
  beat6.props.onPointerUp();
  await waitFor(() => calls.filter((c) => c.method === "tempo.set_curve" && c.ok).length > beforeDragCalls, "Pointer beat correction persisted");

  // Downbeat select change to 1 and restore to 0
  let select = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "第一拍位置")[0];
  select.props.onChange({ target: { value: "1" } });
  await waitFor(async () => (await readHost("tempo.get_curve", { clipId: midi.clipId })).curve?.downbeatIndex === 1, "Downbeat correction 1 persisted");
  await waitFor(() => {
    const s = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "第一拍位置")[0];
    return s && s.props.value === 1 && !s.props.disabled;
  }, "Downbeat 1 reflected in UI");
  select = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "第一拍位置")[0];
  select.props.onChange({ target: { value: "0" } });
  await waitFor(async () => (await readHost("tempo.get_curve", { clipId: midi.clipId })).curve?.downbeatIndex === 0, "Downbeat restored to 0");
  await waitFor(() => {
    const s = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "第一拍位置")[0];
    return s && s.props.value === 0 && !s.props.disabled;
  }, "Downbeat 0 reflected in UI");
  checks.push("Native detection, confidence, keyboard & pointer beat correction, downbeat correction and clip markers");

  // Apply Adapt to Clip
  const otherBefore = storeState.session.tracks.find((t) => t.id === other.trackId).clips[0];
  const applyMidiBtn = await waitFor(() => findButton(renderDialog(), "应用智能速度"), "Apply enabled for MIDI adapt");
  applyMidiBtn.props.onClick();
  await waitFor(() => textContent(renderDialog()).includes("已应用智能速度"), "MIDI Smart Tempo applied");
  dialogTree = renderDialog();
  assert.ok(textContent(dialogTree).includes("已应用智能速度"));
  assert.ok(storeState.session.tempoMap.length >= 16);
  assert.equal(storeState.session.tracks.find((t) => t.id === other.trackId).clips[0].startSeconds, otherBefore.startSeconds);
  assert.equal(storeState.session.undo, "tempo.adapt_to_clip");

  await readHost("edit.undo");
  await syncSession();
  assert.equal(storeState.session.tempoMap.length, 1);
  checks.push("Adapt, exact other clip time and single undo");

  findButton(renderDialog(), "关闭").props.onClick();
  assert.equal(renderDialog(), null);
  unmountKey("clipbeats");

  // 3. Audio clip Smart Tempo dialog -> Conform to Project Tempo via Warp
  await readHost("track.mute", { trackId: created.trackId, enabled: true });
  await readHost("track.mute", { trackId: other.trackId, enabled: true });
  const drums = await readHost("plugin.builtin", { type: "afm_drum_machine", newTrack: true });
  await readHost("drum.kit_load", { trackId: drums.trackId, kit: 909 });
  await readHost("midi.add", {
    trackId: drums.trackId,
    startBeat: 0,
    lengthBeats: 20,
    notes: times.flatMap((seconds, index) => [
      {
        pitch: index % 2 === 0 ? 36 : 38,
        startBeat: seconds * 2,
        lengthBeats: 0.1,
        velocity: index % 4 === 0 ? 120 : 88,
      },
      {
        pitch: 42,
        startBeat: (seconds + 0.275) * 2,
        lengthBeats: 0.08,
        velocity: 28,
      },
    ]),
  });
  const rendered = await readHost("render.start", { seconds: 10 });
  let audioResult = null;
  await waitFor(async () => {
    const status = await readHost("jobs.get", rendered);
    if (!status.running) audioResult = status.result;
    return !status.running;
  }, "Rendered synthetic 909 audio fixture");
  assert.ok(audioResult?.ok, "Rendered drum audio ok");
  await readHost("track.mute", { trackId: drums.trackId, enabled: true });
  const audioTrack = await readHost("track.add", { kind: "audio", name: "Free audio" });
  const audioClip = await readHost("audio.import", { trackId: audioTrack.trackId, path: audioResult.path, startBeat: 4 });
  await syncSession();

  openSmartTempo(audioClip.clipId);
  await waitFor(() => renderDialog() !== null, "Audio SmartTempoDialog opened");
  findButton(renderDialog(), "对齐到工程速度").props.onClick();
  dialogTree = renderDialog();
  assert.equal(findButton(dialogTree, "对齐到工程速度")?.props["aria-pressed"], true);
  await findButton(dialogTree, "分析速度").props.onClick();
  await waitFor(() => {
    const tree = renderDialog();
    const beats = findAll(tree, (n) => String(n.props?.className || "").includes("smart-tempo-beat"));
    return beats.length >= 12 ? tree : null;
  }, () => `Audio native beat analysis displayed in dialog (dialog=${JSON.stringify(textContent(renderDialog()))}, audioResult=${JSON.stringify(audioResult)})`, 12000);

  const applyAudioBtn = await waitFor(() => findButton(renderDialog(), "应用智能速度"), "Apply enabled for audio conform");
  applyAudioBtn.props.onClick();
  await waitFor(() => textContent(renderDialog()).includes("已应用智能速度"), "Audio Smart Tempo applied");
  const warp = await readHost("warp.get", { clipId: audioClip.clipId });
  assert.equal(warp.enabled, true);
  checks.push("Audio dialog, native audio analysis and conform through pitch-preserving Warp");

  // 4. Static wiring verification on Arranger.tsx, Settings.tsx, and App.tsx
  const arrangerSrc = readFileSync(path.join(uiDir, "src/components/Arranger.tsx"), "utf8");
  const settingsSrc = readFileSync(path.join(uiDir, "src/components/Settings.tsx"), "utf8");
  const appSrc = readFileSync(path.join(uiDir, "src/App.tsx"), "utf8");
  assert.ok(arrangerSrc.includes('label: "智能速度…"') && arrangerSrc.includes("openSmartTempo(h.clip.id)"));
  assert.ok(arrangerSrc.includes("<SmartTempoClipBeats"));
  assert.ok(settingsSrc.includes("<SmartTempoSettings"));
  assert.ok(appSrc.includes("<SmartTempoDialog"));
  checks.push("Arranger context menu, clip marker overlay, Settings and App modal wiring");

  assert.ok(calls.some((c) => c.method === "tempo.adapt_to_clip" && c.ok));
  assert.ok(calls.some((c) => c.method === "tempo.conform_clip" && c.ok));
  assert.equal(toasts.filter((t) => t.kind === "error").length, 0);
  unmountKey("dialog");

  return { ok: true, checks, tempoCallCount: calls.length };
}

async function main() {
  const args = process.argv.slice(2);
  const epIdx = args.indexOf("--endpoint");
  if (epIdx >= 0 && args[epIdx + 1]) {
    const summary = await runHarness(path.resolve(args[epIdx + 1]));
    console.log(JSON.stringify(summary));
    return;
  }

  const exeIdx = args.indexOf("--exe");
  const exe = exeIdx >= 0 && args[exeIdx + 1] ? path.resolve(args[exeIdx + 1]) : path.join(rootDir, "app", "AIForMusic.exe");
  const runtimeRoot = path.join(rootDir, ".runtime");
  mkdirSync(runtimeRoot, { recursive: true });
  const workspace = mkdtempSync(path.join(runtimeRoot, "smart-tempo-ui-node-"));
  const runtime = path.join(workspace, ".runtime");
  mkdirSync(runtime, { recursive: true });
  writeFileSync(path.join(runtime, "test-audio.json"), "{}", "utf8");
  const endpointFile = path.join(runtime, "session.json");

  const child = spawn(
    exe,
    ["--headless", "--test-inputs", "--workspace", workspace, "--settings-dir", path.join(runtime, "settings")],
    {
      cwd: rootDir,
      env: { ...process.env, AFM_DISABLE_HARDWARE_MIDI: "1", OPENBLAS_NUM_THREADS: "1" },
      windowsHide: true,
      stdio: "ignore",
    }
  );
  try {
    await waitFor(() => existsSync(endpointFile), "Headless host session.json", 30000);
    const devices = await sendHostRequest(endpointFile, "audio.devices", {});
    assert.ok(devices.ok && devices.result.hardwareMidiInputs === 0 && devices.result.hardwareMidiOutputs === 0);
    const summary = await runHarness(endpointFile);
    console.log(JSON.stringify(summary));
  } finally {
    shuttingDown = true;
    unmountKey("");
    if (child.exitCode === null) {
      child.kill();
      await Promise.race([new Promise((resolve) => child.once("exit", resolve)), sleep(10000)]);
    }
    rmSync(workspace, { recursive: true, force: true });
  }
}

await main();
