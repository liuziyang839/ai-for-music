// Served only by the private native WebView2 test host.
import React from "../ui/node_modules/react";
import { createRoot } from "../ui/node_modules/react-dom/client";
import { App } from "../ui/src/App";
import { backend, cmd, refreshSession, useStore } from "../ui/src/store";
import { waveformGestures } from "./sampler_waveform_gestures";

const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, message: string): asserts value { if (!value) throw new Error(message); }
async function request(method: string, params: Record<string, unknown> = {}) {
  const response = await backend.request<any>(method, params);
  check(response.ok, method + " " + JSON.stringify(response));
  return response.result;
}
async function waitFor(test: () => unknown | Promise<unknown>, message: string) {
  const deadline = performance.now() + 25000;
  for (;;) {
    const result = await test();
    if (result) return result;
    check(performance.now() < deadline, message);
    await sleep(35);
  }
}
const calls: { method: string; params: any; ok: boolean; bytes: number }[] = [];
const actualRequest = backend.request;
backend.request = async (...args) => {
  const response = await actualRequest(...args);
  if (["sampler.upload", "sampler.load", "parameter.live", "drum.kit_load"].includes(args[0]))
    calls.push({ method: args[0], params: args[1], ok: response.ok, bytes: JSON.stringify(args[1]).length });
  return response;
};
const checks: string[] = [];
const errors: string[] = [];
window.addEventListener("error", (event) => errors.push(String(event.error?.stack ?? event.message)));
window.addEventListener("unhandledrejection", (event) => errors.push(String(event.reason?.stack ?? event.reason)));
const passed = (message: string) => checks.push(message);
function button(label: string) {
  const element = [...document.querySelectorAll<HTMLButtonElement>("button")].find((entry) => entry.textContent?.trim() === label);
  check(element && !element.disabled, "Enabled button " + label);
  return element;
}
function drop(element: Element, file: File, x?: number, y?: number) {
  const transfer = new DataTransfer(); transfer.items.add(file);
  const rect = element.getBoundingClientRect();
  element.dispatchEvent(new DragEvent("drop", { bubbles: true, cancelable: true, dataTransfer: transfer,
    clientX: x ?? rect.left + rect.width / 2, clientY: y ?? rect.top + rect.height / 2 }));
}
async function main() {
  await refreshSession();
  const original = await request("plugin.builtin", { newTrack: true, type: "4osc", name: "Drop target" });
  await refreshSession();
  useStore.setState({ selectedTrackId: original.trackId, dock: "devices", dockOpen: true,
    dockHeight: 520, browserOpen: false, inspectorOpen: false });
  createRoot(document.getElementById("root")!).render(<App />);
  await waitFor(() => document.querySelector(".lanes"), "Arranger mounted");
  const source = new File([await (await fetch("/audio")).arrayBuffer()], "Browser-drop.wav", { type: "audio/wav" });
  check(source.size > 2 * 1024 * 1024, "Sample exceeds a single native request");
  const lanes = document.querySelector(".lanes")!;
  const bounds = lanes.getBoundingClientRect();
  const ruler = document.querySelector(".ruler-pad")!.getBoundingClientRect().height;
  drop(lanes, source, bounds.left + 120, bounds.top + ruler + 20);
  await waitFor(() => useStore.getState().session?.tracks.find((track) => track.id === original.trackId)?.plugins[0]?.builtinType === "afm_sampler",
    "Real audio File drop replaces the instrument");
  await waitFor(() => document.querySelector(".sampler-wave canvas"), "Embedded sampler panel");
  const plugin = useStore.getState().session!.tracks.find((track) => track.id === original.trackId)!.plugins[0];
  const sampler = await request("sampler.get", { instanceId: plugin.id });
  check(sampler.pads.length === 1 && sampler.pads[0].waveform.length === 256, "Copied sample and waveform");
  const upload = calls.filter((call) => call.method === "sampler.upload");
  const chunks = upload.filter((call) => call.params.phase === "chunk");
  check(chunks.length > 8 && chunks.every((call, index) => call.ok && call.params.offset === index * 256 * 1024 && call.bytes < 2 * 1024 * 1024),
    "Ordered bounded upload chunks");
  await cmd("edit.undo"); await refreshSession();
  check(useStore.getState().session!.tracks.find((track) => track.id === original.trackId)!.plugins[0].id === original.instanceId,
    "One undo restores the previous instrument");
  await cmd("edit.redo"); await refreshSession();
  await waitFor(() => document.querySelector(".sampler-wave canvas"), "Sampler redo panel");
  passed("Audio File drop uses bounded chunks and one undo restores the instrument");
  const canvas = document.querySelector<HTMLCanvasElement>(".sampler-wave canvas")!;
  const rect = canvas.getBoundingClientRect();
  const gestures = await waveformGestures(request, plugin.id, calls);
  passed("Start, end, loop boundaries and crossfade each update live with one undo, redo and cancellation");
  // The mode control is a segmented switch (shared device design system); "单次" is one-shot.
  const mode = [...document.querySelectorAll<HTMLButtonElement>("[aria-label='采样模式'] button")].find((entry) => entry.textContent?.trim() === "单次")!;
  check(mode && !mode.disabled, "One-shot mode button"); mode.click();
  await waitFor(async () => (await request("sampler.get", { instanceId: plugin.id })).pads[0].mode === 1, "One-shot UI mode");
  passed("Sampler mode selector writes the automatable parameter");
  // Drop on the production sampler panel as a second normal browser File path.
  drop(document.querySelector(".sampler-wave")!, source);
  await waitFor(() => calls.filter((call) => call.method === "sampler.load" && call.ok).length >= 2, "Drop onto sampler");
  await waitFor(() => !document.querySelector(".sampler-panel [role='status']"), "Sampler upload completed");
  passed("Audio File drop onto the sampler loads project Assets");
  const machine = await request("plugin.builtin", { newTrack: true, type: "afm_drum_machine", name: "UI drum machine" });
  await refreshSession();
  useStore.setState({ selectedTrackId: machine.trackId });
  await waitFor(() => document.querySelectorAll("[data-sampler-slot]").length === 16, "Sixteen embedded drum pads");
  check((await request("sampler.get", { instanceId: machine.instanceId })).pads.length === 16, "Factory kit loaded");
  button("909 风格").click();
  await waitFor(() => calls.some((call) => call.method === "drum.kit_load" && call.params.kit === 909 && call.ok), "909 kit button");
  await waitFor(() => !document.querySelector(".sampler-panel [role='status']"), "Kit switch completed");
  button("17–32").click();
  await waitFor(() => document.querySelector("[data-sampler-slot='16']"), "Second pad bank");
  drop(document.querySelector("[data-sampler-slot='16']")!, source);
  await waitFor(async () => (await request("sampler.get", { instanceId: machine.instanceId })).pads.some((pad: any) => pad.slot === 16), "Sample loaded on pad 17");
  await waitFor(() => !document.querySelector(".sampler-panel [role='status']"), "Pad drop completed");
  button("展开鼓垫输出").click();
  await waitFor(() => useStore.getState().session!.tracks.some((track) => track.kind === "instrument_output"), "Managed output mixer channels");
  button("步进音序").click();
  await waitFor(() => useStore.getState().dock === "drums" && useStore.getState().drumTab === "patterns", "Existing step-pattern panel");
  passed("Drum kit buttons, 32-pad banks, output activation and existing step editor");
  const device = document.querySelector(".sampler-panel");
  const beforeAudio = await (await fetch("/metrics")).json();
  await request("drum.pad_audition", { trackId: machine.trackId, note: 36, velocity: 127 });
  await sleep(500);
  const afterAudio = await (await fetch("/metrics")).json();
  check(afterAudio.callbackOverruns - beforeAudio.callbackOverruns === 0, "No callback overrun during UI audition");
  check(errors.length === 0, "No browser callback errors " + JSON.stringify(errors));
  return { ok: true, checks, uploadedBytes: source.size, uploadChunks: chunks.length,
    maximumUploadRequestBytes: Math.max(...upload.map((call) => call.bytes)), waveformWidth: rect.width,
    waveformHeight: rect.height, callbackOverruns: 0, gestureRequests: calls.filter((call) => call.method === "parameter.live"),
    samplerPanelMountedBeforeStepNavigation: !!device, gestures, errors };
}
main().catch((error) => ({ ok: false, error: String(error?.stack ?? error), checks,
  calls: calls.map((call) => ({ ...call, params: { ...call.params, dataBase64: undefined } })),
  errors, toasts: useStore.getState().toasts })).then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }));
