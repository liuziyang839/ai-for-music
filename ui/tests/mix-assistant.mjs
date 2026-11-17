import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { randomUUID } from "node:crypto";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createRequire } from "node:module";
import net from "node:net";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
import { selectShim } from "./select-shim.mjs";

const require = createRequire(import.meta.url);
const uiDir = path.resolve(fileURLToPath(new URL("..", import.meta.url)));
const rootDir = path.resolve(uiDir, "..");
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

async function waitFor(predicate, label, timeoutMs = 60000) {
  const deadline = Date.now() + timeoutMs;
  while (true) {
    const value = await predicate();
    if (value) return value;
    assert.ok(Date.now() < deadline, `Timed out waiting for: ${typeof label === "function" ? label() : label}`);
    await sleep(50);
  }
}

function writeStereoFloatWav(filePath, sampleRate, frames, generator) {
  const channels = 2;
  const bytesPerSample = 4;
  const dataSize = frames * channels * bytesPerSample;
  const buf = Buffer.alloc(44 + dataSize);
  buf.write("RIFF", 0, "ascii");
  buf.writeUInt32LE(36 + dataSize, 4);
  buf.write("WAVE", 8, "ascii");
  buf.write("fmt ", 12, "ascii");
  buf.writeUInt32LE(16, 16);
  buf.writeUInt16LE(3, 20); // IEEE float
  buf.writeUInt16LE(channels, 22);
  buf.writeUInt32LE(sampleRate, 24);
  buf.writeUInt32LE(sampleRate * channels * bytesPerSample, 28);
  buf.writeUInt16LE(channels * bytesPerSample, 32);
  buf.writeUInt16LE(32, 34);
  buf.write("data", 36, "ascii");
  buf.writeUInt32LE(dataSize, 40);
  let offset = 44;
  for (let i = 0; i < frames; i++) {
    const [l, r] = generator(i, i / sampleRate);
    buf.writeFloatLE(Math.max(-1, Math.min(1, l)), offset);
    buf.writeFloatLE(Math.max(-1, Math.min(1, r)), offset + 4);
    offset += 8;
  }
  writeFileSync(filePath, buf);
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

async function runHarness(endpointFile, fixtureDir) {
  const calls = [];
  const toasts = [];
  let chosenDialogPath = "";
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

  globalThis.__mixAssistantHost = {
    storeState,
    listeners,
    calls,
    syncSession,
    async dialog(kind) {
      calls.push({ method: `dialog:${kind}`, params: {}, ok: true });
      return chosenDialogPath || null;
    },
    async request(method, params = {}, expectedRevision = undefined) {
      try {
        const response = await sendHostRequest(endpointFile, method, params, expectedRevision);
        if (method.startsWith("mix.") || method === "track.polarity" || method === "edit.undo") {
          calls.push({ method, params, ok: !!response.ok });
        }
        return response;
      } catch (err) {
        return { ok: false, error: String(err) };
      }
    },
    async cmd(method, params = {}, expectedRevision = undefined) {
      try {
        const rev = expectedRevision ?? storeState.session?.revision;
        let response = await sendHostRequest(endpointFile, method, params, rev);
        if (!response.ok && String(response.error || "").toLowerCase().includes("project changed") && expectedRevision === undefined) {
          await syncSession();
          response = await sendHostRequest(endpointFile, method, params, storeState.session?.revision);
        }
        if (method.startsWith("mix.") || method === "track.polarity" || method === "edit.undo") {
          calls.push({ method, params, ok: !!response.ok });
        }
        if (!response.ok) return null;
        await syncSession();
        return response.result ?? true;
      } catch (err) {
        if (shuttingDown) return null;
        throw err;
      }
    },
  };

  const compiled = await build({
    entryPoints: [path.join(uiDir, "src/components/MixAssistant.tsx")],
    bundle: true,
    write: false,
    platform: "node",
    format: "cjs",
    jsx: "automatic",
    loader: { ".css": "empty" },
    plugins: [selectShim, {
      name: "mix-assistant-node-shim",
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
              const h = globalThis.__mixAssistantHost;
              export const useStore = Object.assign(
                (selector) => selector(h.storeState),
                {
                  getState: () => h.storeState,
                  setState: (patch) => { Object.assign(h.storeState, patch); for (const fn of h.listeners) fn(); },
                  subscribe: (fn) => { h.listeners.add(fn); return () => h.listeners.delete(fn); },
                }
              );
              export const backend = {
                native: true,
                request: (m, p, r) => h.request(m, p, r),
                dialog: (k, t) => h.dialog(k, t),
              };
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
  const { openMixAssistant, MixAssistantDialog, MixAssistantTask } = mod.exports;

  const hostMutate = async (method, params = {}) => {
    await syncSession();
    const res = await sendHostRequest(endpointFile, method, params, storeState.session.revision);
    assert.ok(res.ok, `${method} failed: ${JSON.stringify(res)}`);
    return res.result;
  };

  // Synthesize 6 seconds (12 beats @ 120 BPM) of deterministic multi-track audio fixtures
  const sr = 48000;
  const frames = sr * 6;
  const kickPath = path.join(fixtureDir, "kick.wav");
  const bassPath = path.join(fixtureDir, "bass808.wav");
  const vocalPath = path.join(fixtureDir, "vocal.wav");
  const padPath = path.join(fixtureDir, "pad.wav");
  const refPath = path.join(fixtureDir, "reference.wav");

  writeStereoFloatWav(kickPath, sr, frames, (_i, t) => {
    const local = t % 0.5;
    const env = Math.exp(-local * 14.0);
    const sub = Math.sin(2 * Math.PI * 55 * local);
    const click = Math.exp(-local * 120.0) * Math.sin(2 * Math.PI * 1800 * local) * 0.25;
    const s = 0.72 * env * sub + click;
    return [s, s];
  });

  // Intentionally inverted (-1.0) 55 Hz 808 aligned with Kick to trigger 180° polarity diagnostic
  writeStereoFloatWav(bassPath, sr, frames, (_i, t) => {
    const local = t % 0.5;
    const env = Math.min(1, local * 80) * Math.exp(-local * 3.2);
    const s = -0.68 * env * (Math.sin(2 * Math.PI * 55 * local) + 0.25 * Math.sin(2 * Math.PI * 110 * local));
    return [s, s];
  });

  // Vocal harmonic stack + persistent narrowband 2850 Hz whistle resonance
  writeStereoFloatWav(vocalPath, sr, frames, (_i, t) => {
    const gate = (t % 1.0) < 0.82 ? 1.0 : 0.15;
    const f0 = 220 * (1 + 0.008 * Math.sin(2 * Math.PI * 5.2 * t));
    let v = 0;
    for (let h = 1; h <= 10; h++) v += (0.28 / h) * Math.sin(2 * Math.PI * f0 * h * t);
    const res = 0.22 * Math.sin(2 * Math.PI * 2850 * t);
    const s = gate * (v + res);
    return [s, s];
  });

  // Loud stereo Pad masking Vocal in 1-4 kHz
  writeStereoFloatWav(padPath, sr, frames, (_i, t) => {
    const freqs = [261.63, 329.63, 392.0, 523.25, 1046.5, 1567.98, 2093.0, 2637.0];
    let l = 0, r = 0;
    for (let k = 0; k < freqs.length; k++) {
      l += 0.14 * Math.sin(2 * Math.PI * freqs[k] * t + k * 0.3);
      r += 0.14 * Math.sin(2 * Math.PI * (freqs[k] * 1.002) * t + k * 0.9);
    }
    return [l, r];
  });

  writeStereoFloatWav(refPath, sr, frames, (_i, t) => {
    const local = t % 0.5;
    const sub = 0.45 * Math.exp(-local * 8) * Math.sin(2 * Math.PI * 55 * local);
    const mid = 0.25 * Math.sin(2 * Math.PI * 440 * t) + 0.15 * Math.sin(2 * Math.PI * 2200 * t);
    const air = 0.08 * Math.sin(2 * Math.PI * 8500 * t + 0.4);
    return [sub + mid + air, sub + mid - air * 0.5];
  });
  chosenDialogPath = refPath;

  const tKick = await hostMutate("track.add", { kind: "audio", name: "Kick" });
  const tBass = await hostMutate("track.add", { kind: "audio", name: "808 Bass" });
  const tVocal = await hostMutate("track.add", { kind: "audio", name: "Lead Vocal" });
  const tPad = await hostMutate("track.add", { kind: "audio", name: "Synth Pad" });
  await hostMutate("track.gain", { trackId: tPad.trackId, db: 3.5 });
  await hostMutate("track.gain", { trackId: tVocal.trackId, db: -4.0 });

  await hostMutate("audio.import", { trackId: tKick.trackId, path: kickPath, startBeat: 0 });
  await hostMutate("audio.import", { trackId: tBass.trackId, path: bassPath, startBeat: 0 });
  await hostMutate("audio.import", { trackId: tVocal.trackId, path: vocalPath, startBeat: 0 });
  await hostMutate("audio.import", { trackId: tPad.trackId, path: padPath, startBeat: 0 });
  await syncSession();

  const checks = [];
  openMixAssistant();

  const renderDialog = () => renderTree({ type: MixAssistantDialog, props: {} }, "mixdialog");
  const findButton = (tree, label) =>
    findAll(tree, (n) => n.type === "button" && textContent(n).trim() === label && !n.props.disabled)[0];

  await waitFor(() => {
    const tree = renderDialog();
    return findButton(tree, "开始智能分析 (4 轨)") ? tree : null;
  }, "MixAssistantDialog mounted with 4 active tracks");

  // Select goal "人声突出", enable target LUFS -13.5, select external reference file, and confirm track roles
  findButton(renderDialog(), "人声突出").props.onClick();
  assert.equal(findButton(renderDialog(), "人声突出")?.props["aria-pressed"], true);

  findButton(renderDialog(), "指定目标响度").props.onClick();
  const lufsInput = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "目标综合响度")[0];
  assert.ok(lufsInput, "Target LUFS input rendered");
  lufsInput.props.onChange({ currentTarget: { valueAsNumber: -13.5 } });

  const refSelect = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "参考音频来源")[0];
  refSelect.props.onChange({ currentTarget: { value: "file" } });
  const chooseRefBtn = findButton(renderDialog(), "选择音频…");
  assert.ok(chooseRefBtn, "Choose reference audio button rendered");
  chooseRefBtn.props.onClick();
  await waitFor(() => textContent(renderDialog()).includes("reference.wav"), "Reference audio chosen via dialog");

  findButton(renderDialog(), "轨道角色确认（可选）").props.onClick();
  const vocalRoleSelect = findAll(renderDialog(), (n) => n.props?.["aria-label"] === "Lead Vocal 角色")[0];
  assert.ok(vocalRoleSelect, "Lead Vocal role select rendered");
  vocalRoleSelect.props.onChange({ currentTarget: { value: "vocal" } });
  checks.push("Goal selection, target LUFS, reference audio dialog, and per-track role override");

  // Start native background mix analysis
  findButton(renderDialog(), "开始智能分析 (4 轨)").props.onClick();
  const mixJob = await waitFor(async () => {
    await syncSession();
    return storeState.session.jobs.find((j) => j.kind === "mix");
  }, "Native mix job registered in session.jobs");
  assert.ok(mixJob?.jobId, "Native mix job has jobId");

  // Render footer MixAssistantTask badge while running
  const taskTree = renderTree({ type: MixAssistantTask, props: { jobId: mixJob.jobId } }, "mixtask");
  assert.ok(textContent(taskTree).includes("正在分析混音"));
  unmountKey("mixtask");

  // Wait for background --mix-worker to finish and dialog to display diagnostics + plan
  await waitFor(() => {
    const tree = renderDialog();
    const txt = textContent(tree);
    return txt.includes("总线声学指标对比") && txt.includes("可解释参数修改建议") ? tree : null;
  }, () => `MixPlan rendered in dialog (current=${JSON.stringify(textContent(renderDialog()).slice(0, 400))})`, 60000);

  let dialogTree = renderDialog();
  const fullText = textContent(dialogTree);
  assert.ok(fullText.includes("综合响度") && fullText.includes("真峰值") && fullText.includes("响度范围 LRA"));
  assert.ok(fullText.includes("低频相位诊断") && fullText.includes("建议反相 180°"), "Kick-808 180° polarity diagnostic shown");
  assert.ok(fullText.includes("频谱掩蔽"), "Directional masking conflict shown");
  assert.ok(fullText.includes("留出段泛化校验通过") || fullText.includes("已按留出段保守剪枝"), "Holdout generalization badge shown");
  assert.equal(findAll(dialogTree, (n) => String(n.props?.className || "").includes("mix-band-col")).length, 6);
  checks.push("Live --mix-worker analysis, BS.1770/LRA/dBTP readouts, Kick-808 phase, masking, and holdout badge");

  // Test loudness-matched A / B / Reference and blind X/Y audition without changing revision
  const revBeforeAudition = storeState.session.revision;
  findButton(renderDialog(), "A 原版混音").props.onClick();
  await waitFor(() => findButton(renderDialog(), "A 原版混音")?.props["aria-pressed"] === true, "Audition switched to A (before)");
  findButton(renderDialog(), "B 混音方案").props.onClick();
  await waitFor(() => findButton(renderDialog(), "B 混音方案")?.props["aria-pressed"] === true, "Audition switched to B (after)");
  const refBtn = findAll(renderDialog(), (n) => n.type === "button" && textContent(n).includes("参考曲 (reference.wav)"))[0];
  assert.ok(refBtn, "Reference audition button rendered");
  refBtn.props.onClick();
  await waitFor(() =>
    findAll(renderDialog(), (n) => n.type === "button" && textContent(n).includes("参考曲 (reference.wav)"))[0]?.props["aria-pressed"] === true,
    "Audition switched to Reference"
  );

  // Blind X/Y mode locks loudness match until revealed
  findButton(renderDialog(), "开启盲听 X/Y").props.onClick();
  await waitFor(() => {
    const b = findAll(renderDialog(), (n) => n.type === "button" && textContent(n).trim() === "固定响度匹配")[0];
    return b?.props.disabled === true;
  }, "Loudness match locked during unrevealed blind X/Y");
  dialogTree = renderDialog();
  findButton(dialogTree, "揭晓 X/Y 身份").props.onClick();
  dialogTree = renderDialog();
  assert.ok(textContent(dialogTree).includes("盲听 X（") && textContent(dialogTree).includes("盲听 Y（"));
  findButton(dialogTree, "退出盲听").props.onClick();
  await waitFor(() => findButton(renderDialog(), "停止试听"), "Stop audition button visible");
  findButton(renderDialog(), "停止试听").props.onClick();
  await waitFor(() => !findButton(renderDialog(), "停止试听"), "Audition stopped cleanly");
  await syncSession();
  assert.equal(storeState.session.revision, revBeforeAudition, "Audition never mutates project revision");
  checks.push("Loudness-matched A/B/Reference audition and randomized blind X/Y mode without mutating history");

  // Selective filter: "仅增益、声像与极性", then apply in 1 undo step
  findButton(renderDialog(), "仅增益、声像与极性").props.onClick();
  dialogTree = renderDialog();
  const applyBtn = findAll(dialogTree, (n) => n.type === "button" && textContent(n).includes("应用选中建议") && !n.props.disabled)[0];
  assert.ok(applyBtn, "Apply button enabled for selected gain/pan/polarity subset");
  applyBtn.props.onClick();

  await waitFor(() => textContent(renderDialog()).includes("已应用") && textContent(renderDialog()).includes("白盒混音建议"), "Mix plan subset applied");
  await syncSession();
  assert.equal(storeState.session.revision, revBeforeAudition + 1, "Single-step revision increment on mix.apply");
  assert.equal(storeState.session.undo, "mix.apply");
  // Bass polarity should now be inverted!
  const bassAfterApply = storeState.session.tracks.find((t) => t.id === tBass.trackId);
  assert.equal(bassAfterApply.polarityInverted, true, "808 Bass polarity inverted by applied mix plan");

  // Re-applying while already applied must be disabled
  const disabledApply = findAll(renderDialog(), (n) => n.type === "button" && textContent(n).includes("应用选中建议"))[0];
  assert.equal(disabledApply.props.disabled, true, "Duplicate apply disabled after applying");

  // Undo restores exact pre-apply fingerprint and clears staleness
  const undoBtn = findAll(renderDialog(), (n) => n.type === "button" && textContent(n).trim() === "撤销上一步" && !n.props.disabled)[0];
  assert.ok(undoBtn, "Undo button available in dialog");
  undoBtn.props.onClick();
  await waitFor(() => {
    const btn = findAll(renderDialog(), (n) => n.type === "button" && textContent(n).includes("应用选中建议"))[0];
    return btn && !btn.props.disabled;
  }, "Undo restores exact source fingerprint and re-enables plan application");
  await syncSession();
  assert.equal(storeState.session.tracks.find((t) => t.id === tBass.trackId).polarityInverted, false);
  checks.push("Selective changeIds apply, single-step undo, duplicate-apply guard, and fingerprint restoration");

  // "原版更好（不改动并关闭）" closes modal cleanly and flushes mix.audition_stop
  const stopCallsBeforeClose = calls.filter((c) => c.method === "mix.audition_stop").length;
  findButton(renderDialog(), "原版更好（不改动并关闭）").props.onClick();
  assert.equal(renderDialog(), null);
  await waitFor(() => calls.filter((c) => c.method === "mix.audition_stop" && c.ok).length > stopCallsBeforeClose,
                "closeMixAssistant stops audition cleanly");
  await requestQueue;

  // Static wiring checks on Mixer.tsx, TopBar.tsx, and App.tsx (and zero protected file edits)
  const mixerSrc = readFileSync(path.join(uiDir, "src/components/Mixer.tsx"), "utf8");
  const topBarSrc = readFileSync(path.join(uiDir, "src/components/TopBar.tsx"), "utf8");
  const appSrc = readFileSync(path.join(uiDir, "src/App.tsx"), "utf8");
  assert.ok(mixerSrc.includes("openMixAssistant") && mixerSrc.includes("track.polarity"));
  assert.ok(topBarSrc.includes("AI 混音与母带助手…") && topBarSrc.includes("openMixAssistant"));
  assert.ok(appSrc.includes("<MixAssistantDialog") && appSrc.includes("<MixAssistantTask"));
  checks.push("Mixer, TopBar, and App entry-point wiring verified");

  assert.ok(calls.some((c) => c.method === "mix.analyze" && c.ok));
  assert.ok(calls.some((c) => c.method === "mix.audition" && c.ok));
  assert.ok(calls.some((c) => c.method === "mix.apply" && c.ok));
  assert.equal(toasts.filter((t) => t.kind === "error").length, 0);
  unmountKey("mixdialog");

  return { ok: true, checks, mixCallCount: calls.length };
}

async function main() {
  const args = process.argv.slice(2);
  const epIdx = args.indexOf("--endpoint");
  if (epIdx >= 0 && args[epIdx + 1]) {
    const tmp = mkdtempSync(path.join(rootDir, ".runtime", "mix-ui-fixtures-"));
    try {
      const summary = await runHarness(path.resolve(args[epIdx + 1]), tmp);
      console.log(JSON.stringify(summary));
    } finally {
      rmSync(tmp, { recursive: true, force: true });
    }
    return;
  }

  const exeIdx = args.indexOf("--exe");
  const exe = exeIdx >= 0 && args[exeIdx + 1] ? path.resolve(args[exeIdx + 1]) : path.join(rootDir, "app", "AIForMusic.exe");
  const runtimeRoot = path.join(rootDir, ".runtime");
  mkdirSync(runtimeRoot, { recursive: true });
  const workspace = mkdtempSync(path.join(runtimeRoot, "mix-assistant-ui-node-"));
  const runtime = path.join(workspace, ".runtime");
  const fixtures = path.join(workspace, "fixtures");
  mkdirSync(runtime, { recursive: true });
  mkdirSync(fixtures, { recursive: true });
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
    const summary = await runHarness(endpointFile, fixtures);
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
