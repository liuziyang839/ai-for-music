// Exercise the deployed App, context menus and native Smart Tempo commands.
const bridge = (window as any).__JUCE__.backend;
const pending = new Map<number, (value: any) => void>();
const requests = new Map<number, any>();
const calls: { method: string; params: any; ok: boolean }[] = [], errors: string[] = [], checks: string[] = [];
let nextId = -700000;
const emit = bridge.emitEvent.bind(bridge);
bridge.emitEvent = (event: string, payload: any) => {
  if (event === "__juce__invoke" && payload.name === "afm_request") requests.set(payload.resultId, payload.params[0]);
  emit(event, payload);
};
bridge.addEventListener("__juce__complete", (payload: any) => {
  const request = requests.get(payload.promiseId);
  if (request?.method.startsWith("tempo.")) calls.push({ method: request.method, params: request.params, ok: payload.result.ok });
  requests.delete(payload.promiseId);
  pending.get(payload.promiseId)?.(payload.result); pending.delete(payload.promiseId);
});
window.addEventListener("error", (event) => errors.push(String(event.error?.stack || event.message)));
window.addEventListener("unhandledrejection", (event) => errors.push(String(event.reason)));
function check(value: unknown, label: string): asserts value { if (!value) throw new Error(label); }
const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
async function wait(test: () => unknown | Promise<unknown>, label: string) {
  const end = performance.now() + 60000;
  while (!await test()) { check(performance.now() < end, label); await sleep(50); }
}
async function read(method: string, params: Record<string, unknown> = {}): Promise<any> {
  const response: any = await new Promise((resolve) => {
    const resultId = nextId--; pending.set(resultId, resolve);
    bridge.emitEvent("__juce__invoke", { name: "afm_request", params: [{ id: crypto.randomUUID(), method, params }], resultId });
  });
  check(response.ok, method + JSON.stringify(response)); return response.result;
}
function button(label: string) {
  return [...document.querySelectorAll<HTMLButtonElement>("button")].find((item) => item.textContent?.trim() === label && !item.disabled);
}
async function openContext(trackName: string) {
  await wait(() => [...document.querySelectorAll(".track-head")].some((head) => head.querySelector(".tname")?.textContent === trackName), "Track displayed");
  const head = [...document.querySelectorAll(".track-head")].find((item) => item.querySelector(".tname")?.textContent === trackName)!;
  const lanes = document.querySelector(".lanes")!, box = lanes.getBoundingClientRect(), row = head.getBoundingClientRect();
  for (let x = 12; x < box.width - 10; x += 24) {
    lanes.dispatchEvent(new MouseEvent("contextmenu", { bubbles: true, cancelable: true, button: 2, clientX: box.left + x, clientY: row.top + 18 }));
    await sleep(20);
    if ([...document.querySelectorAll(".mi")].some((item) => item.textContent?.includes("智能速度"))) break;
  }
  const entry = [...document.querySelectorAll<HTMLElement>(".mi")].find((item) => item.textContent?.includes("智能速度"));
  check(entry, "Clip menu exposes Smart Tempo"); entry.click();
  await wait(() => document.querySelector("[aria-label='智能速度']"), "Smart Tempo dialog opened");
}
async function main() {
  await wait(() => document.querySelector(".lanes"), "Production App mounted");
  document.querySelector<HTMLButtonElement>("button[title='播放与外观设置']")!.click();
  await wait(() => button("自由录音后自动分析速度"), "Smart Tempo recording preference displayed");
  check(button("自由录音后自动分析速度")!.getAttribute("aria-pressed") === "false", "Auto analysis defaults off");
  button("自由录音后自动分析速度")!.click();
  await wait(async () => (await read("tempo.settings")).autoAnalyzeRecording, "Recording preference enabled");
  await wait(() => button("自由录音后自动分析速度")?.getAttribute("aria-pressed") === "true", "Preference reflected in UI");
  button("自由录音后自动分析速度")!.click();
  await wait(async () => !(await read("tempo.settings")).autoAnalyzeRecording, "Recording preference disabled");
  document.querySelector<HTMLButtonElement>("button[aria-label='关闭设置']")!.click();
  checks.push("Design-system recording preference, default off and native persistence");
  const created = await read("plugin.builtin", { type: "4osc", newTrack: true });
  await read("track.rename", { trackId: created.trackId, name: "Free keyboard" });
  const times = Array.from({ length: 16 }, (_, index) => .2 + index * .55 + .015 * Math.sin(index * .6));
  const notes = times.map((seconds, index) => ({ pitch: 60 + index % 3 * 4, startBeat: seconds * 2,
    lengthBeats: .28, velocity: index % 4 === 0 ? 120 : 85 }));
  const midi = await read("midi.add", { trackId: created.trackId, startBeat: 0, lengthBeats: 20, notes });
  const other = await read("track.add", { kind: "instrument", name: "Other keyboard" });
  await read("midi.add", { trackId: other.trackId, startBeat: 8, lengthBeats: 8, notes: [{ pitch: 60, startBeat: 0, lengthBeats: 1, velocity: 90 }] });
  await openContext("Free keyboard");
  const dialog = document.querySelector<HTMLElement>("[aria-label='智能速度']")!;
  const bounds = dialog.getBoundingClientRect();
  check(bounds.left >= 0 && bounds.right <= innerWidth && bounds.bottom <= innerHeight, "Dialog fits viewport");
  check(button("跟随演奏")?.getAttribute("aria-pressed") === "true", "Adapt default");
  check(button("保持时间位置（不变声）")?.getAttribute("aria-pressed") === "true", "Default time policy");
  check(dialog.querySelector("[aria-label='受影响的片段']")?.textContent?.includes("Other keyboard"), "Affected clips listed before apply");
  checks.push("MIDI context entry, design-system dialog, affected clips and safe defaults");
  button("分析速度")!.click();
  await wait(() => dialog.querySelectorAll(".smart-tempo-beat").length === 16, "Native beat analysis displayed");
  check(dialog.textContent?.includes("拍点置信度") && dialog.textContent.includes("第一拍置信度"), "Both confidence values displayed");
  const point = dialog.querySelector<HTMLButtonElement>("[aria-label='拍点 5']")!;
  const oldCalls = calls.filter((call) => call.method === "tempo.set_curve").length;
  point.dispatchEvent(new KeyboardEvent("keydown", { bubbles: true, key: "ArrowRight" }));
  await wait(() => calls.filter((call) => call.method === "tempo.set_curve" && call.ok).length > oldCalls, "Beat correction persisted");
  await wait(() => document.querySelectorAll(".smart-tempo-clip-beat").length === 16, "Beat markers on arrangement clip");
  const dragPoint = dialog.querySelector<HTMLButtonElement>("[aria-label='拍点 6']")!;
  await wait(() => !dragPoint.disabled, "Beat correction UI synchronized");
  // DOM-generated pointers have no OS capture registration. Exercise the shipped handlers with a local capture shim.
  dragPoint.setPointerCapture = () => {};
  const rect = dragPoint.getBoundingClientRect();
  const beforeDrag = calls.filter((call) => call.method === "tempo.set_curve" && call.ok).length;
  const pointer = { bubbles: true, pointerId: 72, button: 0, buttons: 1, clientY: rect.top + 20 };
  dragPoint.dispatchEvent(new PointerEvent("pointerdown", { ...pointer, clientX: rect.left + 4 }));
  await sleep(50);
  dragPoint.dispatchEvent(new PointerEvent("pointermove", { ...pointer, clientX: rect.left + 6 }));
  await sleep(50);
  dragPoint.dispatchEvent(new PointerEvent("pointerup", { ...pointer, buttons: 0, clientX: rect.left + 6 }));
  await wait(() => calls.filter((call) => call.method === "tempo.set_curve" && call.ok).length > beforeDrag, "Pointer beat correction persisted");
  const first = dialog.querySelector<HTMLSelectElement>("[aria-label='第一拍位置']")!;
  first.value = "1"; first.dispatchEvent(new Event("change", { bubbles: true }));
  await wait(async () => (await read("tempo.get_curve", { clipId: midi.clipId })).curve?.downbeatIndex === 1, "Downbeat correction persisted");
  await wait(() => {
    const select = dialog.querySelector<HTMLSelectElement>("[aria-label='第一拍位置']");
    return select?.value === "1" && !select.disabled;
  }, "Corrected downbeat displayed");
  const restored = dialog.querySelector<HTMLSelectElement>("[aria-label='第一拍位置']")!;
  restored.value = "0"; restored.dispatchEvent(new Event("change", { bubbles: true }));
  await wait(async () => (await read("tempo.get_curve", { clipId: midi.clipId })).curve?.downbeatIndex === 0, "Downbeat restored");
  checks.push("Native detection, confidence, keyboard correction, downbeat correction and clip markers");
  const otherBefore = (await read("session.get")).tracks.find((track: any) => track.id === other.trackId).clips[0];
  button("应用智能速度")!.click();
  await wait(() => dialog.textContent?.includes("已应用智能速度"), "Adapt completed");
  const after = await read("session.get");
  check(after.tempoMap.length >= 16, "Variable tempo map published");
  check(after.tracks.find((track: any) => track.id === other.trackId).clips[0].startSeconds === otherBefore.startSeconds, "Other clip stays at exact absolute time");
  check(after.undo === "tempo.adapt_to_clip", "Single application undo step");
  await read("edit.undo");
  check((await read("session.get")).tempoMap.length === 1, "Single undo restores tempo map");
  checks.push("Adapt, exact other clip time and single undo");
  button("关闭")!.click();
  await read("track.mute", { trackId: created.trackId, enabled: true });
  await read("track.mute", { trackId: other.trackId, enabled: true });
  const drums = await read("plugin.builtin", { type: "afm_drum_machine", newTrack: true });
  await read("drum.kit_load", { trackId: drums.trackId, kit: 909 });
  await read("midi.add", { trackId: drums.trackId, startBeat: 0, lengthBeats: 20,
    notes: times.flatMap((seconds, index) => [
      { pitch: index % 2 === 0 ? 36 : 38, startBeat: seconds * 2, lengthBeats: .1, velocity: index % 4 === 0 ? 120 : 88 },
      { pitch: 42, startBeat: (seconds + .275) * 2, lengthBeats: .08, velocity: 28 },
    ]) });
  const rendered = await read("render.start", { seconds: 10 });
  let audio: any;
  await wait(async () => { const status = await read("jobs.get", rendered); if (!status.running) audio = status.result; return !status.running; }, "Rendered synthetic keyboard");
  check(audio.ok, "Rendered keyboard result");
  await read("track.mute", { trackId: drums.trackId, enabled: true });
  const audioTrack = await read("track.add", { kind: "audio", name: "Free audio" });
  const clip = await read("audio.import", { trackId: audioTrack.trackId, path: audio.path, startBeat: 4 });
  await openContext("Free audio");
  button("对齐到工程速度")!.click(); button("分析速度")!.click();
  await wait(() => document.querySelectorAll(".smart-tempo-beat").length >= 12, "Audio native analysis displayed");
  button("应用智能速度")!.click();
  await wait(async () => (await read("warp.get", { clipId: clip.clipId })).enabled, "Native pitch-preserving Warp enabled");
  checks.push("Audio context entry, native audio analysis and conform through Warp");
  check(errors.length === 0, errors.join("\n"));
  check(calls.some((call) => call.method === "tempo.adapt_to_clip" && call.ok) && calls.some((call) => call.method === "tempo.conform_clip" && call.ok), "Both application bridges exercised");
  return { ok: true, checks, calls, errors };
}
main().then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }))
  .catch((error) => fetch("/result", { method: "POST", body: JSON.stringify({ ok: false, error: String(error.stack || error), checks, calls, errors }) }));
