// Injected alongside the deployed app/ui bundle. This imports no App or store.
import { waveformGestures } from "./sampler_waveform_gestures";

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, message: string): asserts value { if (!value) throw new Error(message); }
async function waitFor(test: () => unknown | Promise<unknown>, message: string) {
  const deadline = performance.now() + 25000;
  while (!(await test())) { check(performance.now() < deadline, message); await sleep(40); }
}
const bridge = window.__JUCE__!.backend;
let requestId = -100000;
const pending = new Map<number, (result: any) => void>();
const requests = new Map<number, any>();
const calls: any[] = [], errors: string[] = [];
let measureTelemetry = false, telemetryCalls = 0;
window.addEventListener("error", (event) => errors.push(String(event.error?.stack ?? event.message)));
window.addEventListener("unhandledrejection", (event) => errors.push(String(event.reason)));
const emit = bridge.emitEvent.bind(bridge);
bridge.emitEvent = (event, payload: any) => {
  if (event === "__juce__invoke" && payload.name === "afm_request") requests.set(payload.resultId, payload.params[0]);
  if (measureTelemetry && event === "__juce__invoke" && payload.name === "afm_request"
    && payload.params[0].method === "plugin.telemetry") ++telemetryCalls;
  emit(event, payload);
};
bridge.addEventListener("__juce__complete", (payload: any) => {
  const request = requests.get(payload.promiseId);
  if (request) {
    if (["parameter.live", "sampler.upload", "sampler.load", "drum.kit_load"].includes(request.method))
      calls.push({ method: request.method, params: { ...request.params, dataBase64: undefined }, ok: payload.result.ok });
    requests.delete(payload.promiseId);
  }
  pending.get(payload.promiseId)?.(payload.result); pending.delete(payload.promiseId);
});
function native(name: string, params: unknown[] = []): Promise<any> {
  return new Promise((resolve) => {
    const resultId = requestId--; pending.set(resultId, resolve);
    bridge.emitEvent("__juce__invoke", { name, params, resultId });
  });
}
async function request(method: string, params: Record<string, unknown> = {}) {
  const response = await native("afm_request", [{ id: crypto.randomUUID(), method, params }]);
  check(response.ok, method + " " + JSON.stringify(response)); return response.result;
}
function button(label: string) {
  const element = [...document.querySelectorAll<HTMLButtonElement>("button")].find((entry) => entry.textContent?.trim() === label);
  check(element && !element.disabled, "Enabled button " + label); return element;
}
async function selectTrack(name: string) {
  await waitFor(() => [...document.querySelectorAll(".track-head")].some((entry) => entry.querySelector(".tname")?.textContent === name), "Track header " + name);
  const head = [...document.querySelectorAll(".track-head")].find((entry) => entry.querySelector(".tname")?.textContent === name)!;
  head.dispatchEvent(new PointerEvent("pointerdown", { bubbles: true, button: 0 }));
  if (!document.querySelector(".dock")) document.body.dispatchEvent(new KeyboardEvent("keydown", { key: "F4", bubbles: true }));
  await waitFor(() => document.querySelector(".dock"), "Device dock mounted");
  document.querySelector<HTMLButtonElement>("button[title^='设备链：']")!.click();
  const resize = document.querySelector(".dock-resize")!.getBoundingClientRect();
  document.querySelector(".dock-resize")!.dispatchEvent(new PointerEvent("pointerdown", { bubbles: true, clientY: resize.top }));
  window.dispatchEvent(new PointerEvent("pointermove", { clientY: resize.top - 300 }));
  window.dispatchEvent(new PointerEvent("pointerup", { clientY: resize.top - 300 }));
}
function drop(element: Element, file: File) {
  const transfer = new DataTransfer(); transfer.items.add(file);
  const rect = element.getBoundingClientRect();
  element.dispatchEvent(new DragEvent("drop", { bubbles: true, cancelable: true, dataTransfer: transfer,
    clientX: rect.left + 100, clientY: rect.top + 20 }));
}
async function sampler() {
  const added = await request("plugin.builtin", { type: "afm_sampler", newTrack: true, name: "Production sampler" });
  await selectTrack("Production sampler");
  await waitFor(() => document.querySelector(".sampler-wave"), "Production sampler panel");
  const file = new File([await (await fetch("/audio")).arrayBuffer()], "Production.wav", { type: "audio/wav" });
  drop(document.querySelector(".sampler-wave")!, file);
  await waitFor(() => calls.some((call) => call.method === "sampler.load" && call.ok), "Production File drop");
  await waitFor(() => !document.querySelector(".sampler-panel [role='status']"), "Production upload completed");
  const gestures = await waveformGestures(request, added.instanceId, calls);
  await request("midi.add", { trackId: added.trackId, startBeat: 0, lengthBeats: 128,
    notes: Array.from({ length: 128 }, (_, index) => ({ pitch: 60, startBeat: index, lengthBeats: .9, velocity: 90 })) });
  await request("transport.play");
  let audibleEvents = 0;
  const token = bridge.addEventListener("afm_meters", (meters: any) => {
    if (meters.tracks[added.trackId]?.some((value: number) => value > .001)) ++audibleEvents;
  });
  const beforeAudio = await (await fetch("/metrics")).json();
  const playingGestures = await waveformGestures(request, added.instanceId, calls, [false]);
  const afterAudio = await (await fetch("/metrics")).json();
  bridge.removeEventListener(token);
  await request("transport.stop");
  check(audibleEvents > 10 && afterAudio.capturedFrames > beforeAudio.capturedFrames, "Playing drags render audible audio");
  check(afterAudio.callbackOverruns === beforeAudio.callbackOverruns, "Playing drags have no callback overruns");
  const machine = await request("plugin.builtin", { type: "afm_drum_machine", newTrack: true, name: "Production drums" });
  await selectTrack("Production drums");
  await waitFor(() => document.querySelectorAll("[data-sampler-slot]").length === 16, "Production sixteen pads");
  button("909 风格").click();
  await waitFor(() => calls.some((call) => call.method === "drum.kit_load" && call.params.kit === 909 && call.ok), "Production kit switch");
  await waitFor(() => !document.querySelector(".sampler-panel [role='status']"), "Kit completed");
  button("17–32").click();
  await waitFor(() => document.querySelector("[data-sampler-slot='16']"), "Production second bank");
  drop(document.querySelector("[data-sampler-slot='16']")!, file);
  await waitFor(async () => (await request("sampler.get", { instanceId: machine.instanceId })).pads.some((pad: any) => pad.slot === 16), "Production pad drop");
  await waitFor(() => !document.querySelector(".sampler-panel [role='status']"), "Pad completed");
  button("展开鼓垫输出").click();
  await waitFor(async () => (await request("session.get")).tracks.some((track: any) => track.kind === "instrument_output"), "Production output channels");
  button("步进音序").click();
  return { gestures, playingGestures, audibleEvents, callbackOverruns: afterAudio.callbackOverruns - beforeAudio.callbackOverruns,
    uploadedBytes: file.size, kitAndPadBanks: true, multiout: true };
}

async function fader(config: any) {
  await waitFor(async () => (await request("session.get")).tracks.some((track: any) => track.name === "Signal 1" && track.plugins.length >= 3), "Fader fixture prepared");
  await selectTrack("Signal 1");
  await waitFor(() => document.querySelectorAll(".analysis-panel").length === 2, "Production EQ and analyser");
  if (!config.opened) document.querySelector<HTMLButtonElement>("button[title='收起面板']")!.click();
  await sleep(1000);
  let events = 0, logarithmic = false, last = 0;
  const intervals: number[] = [];
  const frame = (at: number) => { if (last) intervals.push(at - last); last = at; frameId = requestAnimationFrame(frame); };
  let frameId = requestAnimationFrame(frame);
  const token = bridge.addEventListener("afm_meters", (meters: any) => {
    ++events;
    logarithmic ||= Object.values<any>(meters.plugins ?? {}).some((plugin) => plugin.spectrum?.frequenciesHz?.length === 256);
  });
  const before = await native("afm_analysis_stats");
  measureTelemetry = true;
  await fetch("/ready", { method: "POST", body: "{}" });
  let visible = config.opened;
  for (;;) {
    const status = await (await fetch("/config")).json();
    if (status.finished) break;
    if (status.opened !== visible) {
      if (status.opened) await selectTrack("Signal 1");
      else document.querySelector<HTMLButtonElement>("button[title='收起面板']")!.click();
      await sleep(1000);
      visible = status.opened;
      await fetch("/ready", { method: "POST", body: "{}" });
    }
    await sleep(100);
  }
  const after = await native("afm_analysis_stats");
  measureTelemetry = false;
  bridge.removeEventListener(token); cancelAnimationFrame(frameId);
  const frames = after.frames.filter((row: any) => row.frame >= before.count);
  const busy = frames.map((row: any) => row.totalMicros).sort((a: number, b: number) => a - b);
  check(busy.length > 30, "Measured native frame callbacks");
  if (config.opened) check(logarithmic, "Production spectrum is receiving live bins");
  const wallMicros = after.monotonicMicros - before.monotonicMicros;
  const threadCpuMicros = after.threadCpuMicros - before.threadCpuMicros;
  return { opened: config.opened, nativeFrames: frames, callbackBusyMedianMicros: busy[Math.floor(busy.length / 2)],
    callbackBusyP95Micros: busy[Math.floor(busy.length * .95)], cpuBusyPercent: threadCpuMicros / wallMicros * 100,
    cpuIdlePercent: (1 - threadCpuMicros / wallMicros) * 100, wallMicros, threadCpuMicros,
    eventHz: events * 1e6 / wallMicros, frameIntervalsMs: intervals, logarithmic, telemetryCalls };
}
async function main() {
  await waitFor(() => document.querySelector(".lanes"), "Deployed App loaded");
  const config = await (await fetch("/config")).json();
  const result = config.mode === "sampler" ? await sampler() : await fader(config);
  check(errors.length === 0, "Production JavaScript errors " + JSON.stringify(errors));
  return { ok: true, ...result, errors };
}
main().catch((error) => ({ ok: false, error: String(error.stack ?? error), errors, calls }))
  .then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }));
