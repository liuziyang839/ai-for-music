const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, message: string): asserts value { if (!value) throw new Error(message); }
const bridge = (window as any).__JUCE__.backend;
const checks: string[] = [], calls: any[] = [], errors: string[] = [];
let nextId = -450000;
const pending = new Map<number, (value: any) => void>(), requests = new Map<number, any>();
const emit = bridge.emitEvent.bind(bridge);
bridge.emitEvent = (event: string, payload: any) => {
  if (event === "__juce__invoke" && payload.name === "afm_request") requests.set(payload.resultId, payload.params[0]);
  emit(event, payload);
};
bridge.addEventListener("__juce__complete", (payload: any) => {
  const request = requests.get(payload.promiseId);
  if (request?.method.startsWith("pitch.")) calls.push({ method: request.method, params: request.params, ok: payload.result.ok });
  requests.delete(payload.promiseId);
  pending.get(payload.promiseId)?.(payload.result); pending.delete(payload.promiseId);
});
window.addEventListener("error", (event) => errors.push(String(event.error?.stack || event.message)));
async function read(method: string, params: Record<string, unknown> = {}): Promise<any> {
  const response: any = await new Promise((resolve) => {
    const resultId = nextId--; pending.set(resultId, resolve);
    bridge.emitEvent("__juce__invoke", { name: "afm_request", params: [{ id: crypto.randomUUID(), method, params }], resultId });
  });
  check(response.ok, method + JSON.stringify(response));
  return response.result;
}
async function wait(test: () => unknown | Promise<unknown>, message: string) {
  const end = performance.now() + 90000;
  while (!await test()) { check(performance.now() < end, message); await sleep(60); }
}
function button(label: string) {
  return [...document.querySelectorAll<HTMLButtonElement>("button")].find((node) => node.textContent?.trim() === label && !node.disabled);
}
async function complete(job: { jobId: string }) {
  let result: any;
  await wait(async () => {
    const status = await read("jobs.get", job);
    if (!status.running) result = status.result;
    return !status.running;
  }, "Native job completed");
  check(result.ok, JSON.stringify(result));
  return result;
}
async function openEditor(name: string) {
  await wait(() => [...document.querySelectorAll(".track-head")].some((node) => node.querySelector(".tname")?.textContent === name), "Audio track displayed");
  const head = [...document.querySelectorAll(".track-head")].find((node) => node.querySelector(".tname")?.textContent === name)!;
  const lanes = document.querySelector(".lanes")!, box = lanes.getBoundingClientRect(), row = head.getBoundingClientRect();
  for (let x = 12; x < box.width - 10; x += 24) {
    lanes.dispatchEvent(new MouseEvent("contextmenu", { bubbles: true, cancelable: true, button: 2, clientX: box.left + x, clientY: row.top + 15 }));
    await sleep(25);
    if ([...document.querySelectorAll(".mi")].some((node) => node.textContent?.includes("编辑人声音高"))) break;
  }
  const entry = [...document.querySelectorAll(".mi")].find((node) => node.textContent?.includes("编辑人声音高")) as HTMLElement;
  check(entry, "Pitch context-menu entry"); entry.click();
  await wait(() => button("检测音符"), "Pitch dock opened"); button("检测音符")!.click();
  await wait(() => document.querySelector(".pitch-blob") && button("检测音符"), "Detected blobs in production dock");
}
function pointer(target: EventTarget, type: string, x: number, y: number, options: PointerEventInit = {}) {
  target.dispatchEvent(new PointerEvent(type, { bubbles: true, cancelable: true, pointerId: 81, button: 0, buttons: type === "pointerup" ? 0 : 1,
    clientX: x, clientY: y, ...options }));
}
async function main() {
  await wait(() => document.querySelector(".lanes"), "Production App mounted");
  const instrument = await read("plugin.builtin", { type: "4osc", newTrack: true });
  await read("midi.add", { trackId: instrument.trackId, startBeat: 0, lengthBeats: 8,
    notes: [{ pitch: 48, startBeat: 1, lengthBeats: 4, velocity: 90 }] });
  const rendered = await complete(await read("render.start", { seconds: 4 }));
  await read("track.mute", { trackId: instrument.trackId, enabled: true });
  const track = await read("track.add", { kind: "audio", name: "Pitch vocal" });
  const imported = await read("audio.import", { trackId: track.trackId, path: rendered.path, startBeat: 0 });
  await openEditor("Pitch vocal");
  const clipId = imported.clipId;
  const initial = await read("pitch.get", { clipId });
  check(initial.model.blobs.length === 1, "One sustained note");
  checks.push("Production context menu, background detection and note curve");
  let blob = document.querySelector<HTMLElement>(".pitch-blob")!, rect = blob.getBoundingClientRect();
  const x = rect.left + rect.width / 2, y = rect.top + 9;
  const count = calls.filter((call) => call.method === "pitch.edit").length;
  pointer(blob, "pointerdown", x, y);
  for (const dy of [-7, -15, -27, -40]) pointer(window, "pointermove", x, y + dy);
  pointer(window, "pointerup", x, y - 40);
  await wait(async () => (await read("pitch.get", { clipId })).ready && button("检测音符"), "Dragged cache ready");
  const edited = await read("pitch.get", { clipId });
  check(edited.model.blobs[0].transpose === 2, "Snapped two semitones");
  check(calls.filter((call) => call.method === "pitch.edit").length === count + 1, "One native edit per pointer gesture");
  await read("edit.undo");
  check((await read("pitch.get", { clipId })).model.blobs[0].transpose === 0, "Single undo restores complete gesture");
  await read("edit.redo");
  check((await read("pitch.get", { clipId })).model.blobs[0].transpose === 2, "Gesture redo");
  await sleep(200);
  blob = document.querySelector<HTMLElement>(".pitch-blob")!; rect = blob.getBoundingClientRect();
  pointer(blob, "pointerdown", rect.left + 12, rect.top + 9, { altKey: true });
  pointer(window, "pointermove", rect.left + 12, rect.top + 2, { altKey: true });
  pointer(window, "pointerup", rect.left + 12, rect.top + 2, { altKey: true });
  await wait(async () => (await read("pitch.get", { clipId })).ready && button("检测音符"), "Alt cache ready");
  check((await read("pitch.get", { clipId })).model.blobs[0].transpose === 2.35, "Alt preserves free cents");
  const cancelledCount = calls.filter((call) => call.method === "pitch.edit").length;
  blob = document.querySelector<HTMLElement>(".pitch-blob")!; rect = blob.getBoundingClientRect();
  pointer(blob, "pointerdown", rect.left + 12, rect.top + 9);
  pointer(window, "pointermove", rect.left + 12, rect.top - 31);
  pointer(window, "pointercancel", rect.left + 12, rect.top - 31);
  await sleep(200);
  check(calls.filter((call) => call.method === "pitch.edit").length === cancelledCount, "Cancelled gesture leaves native state unchanged");
  checks.push("Semitone and Alt dragging, one-step undo/redo and cancellation");
  const beforeTime = (await read("pitch.get", { clipId })).model.blobs[0].time;
  blob = document.querySelector<HTMLElement>(".pitch-blob")!; rect = blob.getBoundingClientRect();
  const width = document.querySelector(".pitch-map")!.getBoundingClientRect().width;
  pointer(blob, "pointerdown", rect.left + 12, rect.top + 9, { shiftKey: true });
  pointer(window, "pointermove", rect.left + 12 + width * .02, rect.top + 9, { shiftKey: true });
  pointer(window, "pointerup", rect.left + 12 + width * .02, rect.top + 9, { shiftKey: true });
  await wait(async () => (await read("pitch.get", { clipId })).ready && button("检测音符"), "Moved note cache");
  const movedTime = (await read("pitch.get", { clipId })).model.blobs[0].time;
  check(Math.abs(movedTime[0].target - beforeTime[0].target - .08) < .002, "Shift time movement");
  const handle = document.querySelector<HTMLElement>(".pitch-resize")!, handleBox = handle.getBoundingClientRect();
  pointer(handle, "pointerdown", handleBox.left + 3, handleBox.top + 9);
  pointer(window, "pointermove", handleBox.left + 3 + width * .01, handleBox.top + 9);
  pointer(window, "pointerup", handleBox.left + 3 + width * .01, handleBox.top + 9);
  await wait(async () => (await read("pitch.get", { clipId })).ready && button("检测音符"), "Stretched note cache");
  const stretchedTime = (await read("pitch.get", { clipId })).model.blobs[0].time;
  check(Math.abs(stretchedTime.at(-1).target - movedTime.at(-1).target - .04) < .002, "Time stretch handle");
  checks.push("Source-relative movement and stretch handles");
  for (const [label, value, field, expected] of [["拉直漂移", "50", "drift", .5], ["颤音缩放", "50", "vibrato", .5], ["共振峰偏移", "1.2", "formant", 1.2]] as const) {
    const input = document.querySelector<HTMLInputElement>(`input[aria-label='${label}']`)!;
    check(input && !input.disabled, label); input.focus(); input.value = value; input.blur();
    await wait(async () => { const state = await read("pitch.get", { clipId }); return state.ready && state.model.blobs[0][field] === expected && button("检测音符"); }, label + " native state");
  }
  await read("project.key", { root: 0, mode: "major" });
  button("量化到工程调式")!.click();
  await wait(async () => { const state = await read("pitch.get", { clipId }); return state.ready && state.model.blobs[0].quantize === 1 && button("检测音符"); }, "Project-scale quantization");
  button("切开")!.click();
  await wait(async () => (await read("pitch.get", { clipId })).model.blobs.length === 2 && button("检测音符"), "Split blobs");
  const pieces = [...document.querySelectorAll<HTMLElement>(".pitch-blob")];
  for (const piece of pieces) {
    if (piece.classList.contains("selected")) continue;
    const box = piece.getBoundingClientRect(); pointer(piece, "pointerdown", box.left + 12, box.top + 9, { ctrlKey: true, shiftKey: true });
  }
  await wait(() => button("粘合"), "Multiple note selection"); button("粘合")!.click();
  await wait(async () => (await read("pitch.get", { clipId })).model.blobs.length === 1 && button("检测音符"), "Merged blob");
  checks.push("Drift, vibrato, formant, project quantization, split and merge controls");
  button("全部重置")!.click();
  await wait(async () => (await read("pitch.get", { clipId })).playbackPath === initial.playbackPath && button("检测音符"), "Reset original audio");
  button("固化为新音频")!.click();
  await wait(async () => !(await read("pitch.get", { clipId })).model && button("检测音符"), "Solidified new audio");
  checks.push("Complete reset and new managed audio");
  check(!errors.length, errors.join("\n"));
  return { ok: true, checks, calls, errors };
}
main().catch((error) => ({ ok: false, error: String(error.stack || error), checks, calls, errors }))
  .then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }));
