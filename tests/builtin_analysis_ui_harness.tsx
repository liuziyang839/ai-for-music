// Runs in a private WebView2 with the production bridge, component and canvas.
import React from "../ui/node_modules/react";
import { createRoot } from "../ui/node_modules/react-dom/client";
import { BuiltinAnalysis } from "../ui/src/components/BuiltinAnalysis";
import { backend, refreshSession, useStore } from "../ui/src/store";
import type { Param } from "../ui/src/components/Devices";

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, message: string): asserts value { if (!value) throw new Error(message); }
async function request(method: string, params: Record<string, unknown> = {}) {
  const response = await backend.request<any>(method, params);
  check(response.ok, method + " " + JSON.stringify(response));
  return response.result;
}
let statsId = -1;
function nativeStats(): Promise<any> {
  return new Promise((resolve) => {
    const bridge = window.__JUCE__!.backend;
    const resultId = statsId--;
    const listener = bridge.addEventListener("__juce__complete", (payload: any) => {
      if (payload.promiseId !== resultId) return;
      bridge.removeEventListener(listener);
      resolve(payload.result);
    });
    bridge.emitEvent("__juce__invoke", { name: "afm_analysis_stats", params: [], resultId });
  });
}
const root = createRoot(document.getElementById("root")!);
let measure = false;
let canvases: Set<HTMLCanvasElement> | undefined;
const paints: { milliseconds: number; canvases: number }[] = [];
const realFrame = window.requestAnimationFrame.bind(window);
window.requestAnimationFrame = (callback) => realFrame((at) => {
  const started = performance.now();
  canvases = new Set();
  callback(at);
  if (measure && canvases.size) paints.push({ milliseconds: performance.now() - started, canvases: canvases.size });
  canvases = undefined;
});
const clear = CanvasRenderingContext2D.prototype.clearRect;
CanvasRenderingContext2D.prototype.clearRect = function (...args) { canvases?.add(this.canvas); clear.apply(this, args); };
const intervals: number[] = [];
let lastFrame: number | undefined;
function frame(at: number) {
  if (measure && lastFrame !== undefined) intervals.push(at - lastFrame);
  lastFrame = measure ? at : undefined;
  realFrame(frame);
}
realFrame(frame);

async function main() {
  await refreshSession();
  const source = await (await fetch("/source")).json();
  const trackId = (await request("track.add", { name: "Analysis UI gate", kind: "audio" })).trackId;
  await request("audio.import", { trackId, path: source.path, startBeat: 0 });
  const types = ["afm_spectral_eq", "afm_spectrum", "afm_lufs"];
  const devices: { plugin: any; params: Param[] }[] = [];
  for (const type of types) {
    const instanceId = (await request("plugin.builtin", { trackId, type })).instanceId;
    devices.push({ plugin: { id: instanceId, builtinType: type }, params: await request("plugin.parameters", { instanceId }) });
  }
  const eq = devices[0].plugin.id;
  await request("plugin.parameter_set", { instanceId: eq, parameterId: "b1.enabled", normalized: 1 });
  devices[0].params = await request("plugin.parameters", { instanceId: eq });
  await refreshSession();
  const mount = () => root.render(<>{devices.map(({ plugin, params }) => <BuiltinAnalysis key={plugin.id}
    plugin={plugin} params={params} selectBand={() => {}} reload={async () => {}}
    setParameter={(parameter, normalized) => request("plugin.parameter_set", { instanceId: plugin.id, parameterId: parameter.id, normalized })} />)}</>);
  mount();
  await sleep(700);
  const readXY = async () => (await request("plugin.parameters", { instanceId: eq })).filter((p: Param) =>
    p.id === "b1.frequency" || p.id === "b1.gain").map((p: Param) => p.normalized);
  const original = await readXY();
  const calls: any[] = [];
  const actualRequest = backend.request;
  backend.request = async (...args) => {
    const response = await actualRequest(...args);
    if (args[0] === "parameter.live") calls.push({ params: args[1], ok: response.ok });
    return response;
  };
  const drag = async (cancel: boolean) => {
    const node = document.querySelector<HTMLButtonElement>("[data-eq-band='0']")!;
    check(node, "EQ node is mounted");
    const rect = node.getBoundingClientRect();
    const pointer = { clientX: rect.left + rect.width / 2, clientY: rect.top + rect.height / 2,
      button: 0, buttons: 1, pointerId: 70, bubbles: true };
    node.dispatchEvent(new PointerEvent("pointerdown", pointer));
    for (let step = 1; step <= 5; ++step) {
      window.dispatchEvent(new PointerEvent("pointermove", { ...pointer, clientX: pointer.clientX + step * 15, clientY: pointer.clientY - step * 5 }));
      await sleep(25);
    }
    window.dispatchEvent(new PointerEvent(cancel ? "pointercancel" : "pointerup", { ...pointer,
      clientX: pointer.clientX + 75, clientY: pointer.clientY - 25 }));
    const deadline = performance.now() + 5000;
    while (!calls.some((call) => call.params.phase === (cancel ? "cancel" : "end"))) {
      check(performance.now() < deadline, "EQ drag did not finish"); await sleep(10);
    }
    check(calls.every((call) => call.ok), "Live gesture failed");
  };
  await drag(false);
  const changed = await readXY();
  check(changed.every((value: number, i: number) => Math.abs(value - original[i]) > .001), "Both XY parameters change");
  check(calls.filter((call) => call.params.phase === "begin").length === 1, "One XY begin");
  check(calls.filter((call) => call.params.phase === "end").length === 1, "One XY end");
  check(calls[0].params.targets.length === 2, "Two targets share one gesture");
  await request("edit.undo");
  const undone = await readXY();
  check(JSON.stringify(undone) === JSON.stringify(original), "One undo restores both XY values");
  await request("edit.redo");
  check(JSON.stringify(await readXY()) === JSON.stringify(changed), "One redo restores both XY values");
  await request("edit.undo");
  calls.length = 0;
  await drag(true);
  check(JSON.stringify(await readXY()) === JSON.stringify(original), "Pointer cancellation restores both XY values");
  backend.request = actualRequest;
  root.render(<></>);
  await sleep(200);
  await request("transport.play");
  await sleep(500);
  const sample = async (opened: boolean) => {
    paints.length = 0; intervals.length = 0; lastFrame = undefined;
    const before = await nativeStats();
    const metricsBefore = await (await fetch("/metrics")).json();
    let events = 0;
    let logarithmicTrace = false;
    const unsubscribe = backend.on("afm_meters", (meters) => {
      ++events;
      const spectrum = meters.plugins?.[eq]?.spectrum;
      if (spectrum?.frequenciesHz?.length === 256 && spectrum.channels.every((channel: any) =>
        channel.averageDb.length === 256 && channel.peakHoldDb.length === 256)) logarithmicTrace = true;
    });
    const started = performance.now();
    measure = true;
    await sleep(4000);
    measure = false;
    unsubscribe();
    const seconds = (performance.now() - started) / 1000;
    const after = await nativeStats();
    const metricsAfter = await (await fetch("/metrics")).json();
    const frames = after.frames.filter((row: any) => row.frame >= before.count);
    const orderedBusy = frames.map((row: any) => row.totalMicros).sort((a: number, b: number) => a - b);
    const busy = { medianMicros: orderedBusy[Math.floor(orderedBusy.length / 2)],
      p95Micros: orderedBusy[Math.floor(orderedBusy.length * .95)], maximumMicros: orderedBusy.at(-1) };
    const wallMicros = after.monotonicMicros - before.monotonicMicros;
    const threadCpuMicros = after.threadCpuMicros - before.threadCpuMicros;
    check(frames.length > 0 && events > 0 && intervals.length > 0,
      "Live frame counts " + JSON.stringify({ native: frames.length, events, animation: intervals.length, seconds, opened }));
    const overruns = metricsAfter.callbackOverruns - metricsBefore.callbackOverruns;
    check(overruns === 0, "Audio callback deadline misses " + overruns);
    if (opened) check(paints.length > 60, "Production canvas is painting spectrum data");
    const telemetry = await Promise.all(devices.map(({ plugin }) => request("plugin.telemetry", { instanceId: plugin.id })));
    check(telemetry.every((row) => row.droppedSamples === 0 && row.droppedPackets === 0), "Analysis queues remain lossless");
    if (opened) {
      check(logarithmicTrace, "Meter events use the logarithmic display grid");
      check(telemetry.filter((row) => row.spectrum).every((row) => row.spectrum.channels.every((channel: any) =>
        channel.averageDb.length === row.spectrum.fftSize / 2 + 1)), "Direct telemetry retains full FFT bins");
    }
    return { opened, seconds, eventHz: events / seconds, webviewFps: intervals.length * 1000 / intervals.reduce((a, b) => a + b, 0),
      callbackBusy: busy, wholeMessageThread: { wallMicros, threadCpuMicros,
        cpuBusyPercent: threadCpuMicros / wallMicros * 100, cpuIdlePercent: (1 - threadCpuMicros / wallMicros) * 100 },
      frameIntervalsMs: [...intervals], canvasCallbacks: [...paints], nativeFrames: frames, callbackOverruns: overruns,
      maxAudioProcessingMicros: metricsAfter.maxProcessingMicros,
      logarithmicTrace, analysisTimers: telemetry.map((row) => ({ meanMicros: row.messageThreadMeanMicros, maximumMicros: row.messageThreadMaximumMicros })) };
  };
  const closed = await sample(false);
  mount();
  await sleep(500);
  const opened = await sample(true);
  await fetch("/diagnostic", { method: "POST", body: JSON.stringify({ closed, opened }) });
  check(opened.callbackBusy.p95Micros < 4000, "Spectrum callback p95 exceeds 4 ms " + JSON.stringify(opened.callbackBusy));
  check(opened.eventHz > 20 && opened.eventHz < 40, "Open spectrum event frequency " + opened.eventHz);
  check(closed.eventHz > 20 && closed.eventHz < 40, "Closed spectrum event frequency " + closed.eventHz);
  root.render(<></>);
  await request("transport.stop");
  check(useStore.getState().toasts.length === 0, "No production UI errors");
  return { ok: true, xy: { before: original, after: changed, afterOneUndo: undone, redo: true, cancellation: true }, closed, opened };
}
main().then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }))
  .catch((error) => fetch("/result", { method: "POST", body: JSON.stringify({ ok: false, error: String(error.stack || error) }) }));
