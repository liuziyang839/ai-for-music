// Exercise the shipped React dialog and native workers through their real UI bridge.
const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, text: string): asserts value { if (!value) throw new Error(text); }
const checks: string[] = [], calls: any[] = [], errors: string[] = [];
const bridge = (window as any).__JUCE__.backend;
let nextId = -400000;
const pending = new Map<number, (value: any) => void>(), requests = new Map<number, any>();
const emit = bridge.emitEvent.bind(bridge);
bridge.emitEvent = (event: string, payload: any) => {
  if (event === "__juce__invoke" && payload.name === "afm_request") requests.set(payload.resultId, payload.params[0]);
  emit(event, payload);
};
bridge.addEventListener("__juce__complete", (payload: any) => {
  const request = requests.get(payload.promiseId);
  if (request?.method.startsWith("stems.")) calls.push({ method: request.method, params: request.params, ok: payload.result.ok });
  requests.delete(payload.promiseId);
  pending.get(payload.promiseId)?.(payload.result); pending.delete(payload.promiseId);
});
window.addEventListener("error", (e) => errors.push(String(e.error?.stack || e.message)));
window.addEventListener("unhandledrejection", (e) => errors.push(String(e.reason)));
async function read(method: string, params: Record<string, unknown> = {}): Promise<any> {
  const response: any = await new Promise((resolve) => {
    const resultId = nextId--; pending.set(resultId, resolve);
    bridge.emitEvent("__juce__invoke", { name: "afm_request", params: [{ id: crypto.randomUUID(), method, params }], resultId });
  });
  check(response.ok, method + JSON.stringify(response)); return response.result;
}
async function wait(test: () => unknown | Promise<unknown>, text: string) {
  const end = performance.now() + 120000;
  while (!await test()) { check(performance.now() < end, text); await sleep(50); }
}
function button(label: string) {
  return [...document.querySelectorAll<HTMLButtonElement>("button")].find((b) => b.textContent?.trim() === label && !b.disabled);
}
async function main() {
  await wait(() => document.querySelector(".lanes"), "Production App mounted");
  const instrument = await read("plugin.builtin", { type: "4osc", newTrack: true });
  await read("midi.add", { trackId: instrument.trackId, startBeat: 0, lengthBeats: 8,
    notes: [48,55,60,67].map((pitch,i) => ({ pitch, startBeat: .2+i*1.5, lengthBeats: 1, velocity: 90 })) });
  // Two segments let the same production flow observe a later GPU failure.
  const render = await read("render.start", { seconds: 12 });
  let rendered: any;
  await wait(async () => { const s = await read("jobs.get", render); if (!s.running) rendered = s.result; return !s.running; }, "Rendered fixture");
  check(rendered.ok, "Render result");
  const track = await read("track.add", { kind: "audio", name: "Separate this" });
  const clip = await read("audio.import", { trackId: track.trackId, path: rendered.path, startBeat: 4 });
  await wait(() => [...document.querySelectorAll(".track-head")].some((h) => h.querySelector(".tname")?.textContent === "Separate this"), "Audio track displayed");
  const head = [...document.querySelectorAll(".track-head")].find((h) => h.querySelector(".tname")?.textContent === "Separate this")!;
  const lanes = document.querySelector(".lanes")!, box = lanes.getBoundingClientRect(), row = head.getBoundingClientRect();
  for(let x=12;x<box.width-10;x+=24) {
    lanes.dispatchEvent(new MouseEvent("contextmenu", { bubbles:true, cancelable:true, button:2, clientX:box.left+x, clientY:row.top+15 }));
    await sleep(20);
    if([...document.querySelectorAll(".mi")].some((e) => e.textContent?.includes("分离音轨"))) break;
  }
  const entry = [...document.querySelectorAll(".mi")].find((e) => e.textContent?.includes("分离音轨")) as HTMLElement;
  check(entry, "Audio context menu contains separation"); entry.click();
  await wait(() => document.querySelector("[aria-label='分离音轨']"), "Separation dialog opened");
  const dialog = document.querySelector<HTMLElement>("[aria-label='分离音轨']")!;
  const bounds = dialog.getBoundingClientRect();
  check(bounds.left >= 0 && bounds.right <= innerWidth && bounds.bottom <= innerHeight, "Dialog fits viewport");
  check(button("快速")?.getAttribute("aria-pressed") === "true", "Default SCNet quality");
  check(button("无损重建")?.getAttribute("aria-pressed") === "true", "Default lossless reconstruction");
  check(button("只提取人声（人声 + 伴奏）") && button("去除人声（只保留伴奏）"), "Three separation modes");
  checks.push("Production context menu, design-system dialog and defaults");
  const count = (await read("session.get")).tracks.length;
  button("开始分离")!.click();
  await wait(() => document.querySelector("progress[aria-label='音轨分离进度']"), "Visible native progress");
  await wait(() => [...dialog.querySelectorAll("small[role='status']")].some((e) => /^GPU ·|^CPU$|^已改用 CPU$/.test(e.textContent || "")), "Actual CPU/GPU provider shown");
  check(dialog.textContent?.includes("预计剩余"), "Remaining time displayed while running");
  await wait(() => dialog.textContent?.includes("音轨已放入文件夹"), "Separation published");
  await wait(() => dialog.textContent?.includes("按本机实测估算"), "Completed task updates the local speed estimate");
  const estimate = await read("stems.estimate", { clipId: clip.clipId, quality: "fast" });
  check(estimate.measured && estimate.estimatedSeconds > 0, "Native measured estimate available");
  const completedJob = (await read("session.get")).jobs.find((j:any) => j.kind === "separation");
  const completedStatus = await read("stems.status", { jobId: completedJob.jobId });
  const cpuFallback = !!completedStatus.fallbackReason;
  if (cpuFallback) check(dialog.textContent?.includes("已改用 CPU"), "Persistent CPU fallback notice");
  checks.push("Actual CPU/GPU provider, remaining time and local measured estimate");
  let state = await read("session.get");
  check(state.tracks.length === count+5, "Four result tracks in one folder");
  check(state.tracks.flatMap((t:any) => t.clips).find((c:any) => c.id === clip.clipId).muted, "Original muted");
  await read("edit.undo");check((await read("session.get")).tracks.length === count, "Single undo");
  checks.push("Native completion, folder/original state and one undo");
  button("只提取人声（人声 + 伴奏）")!.click();
  await wait(() => button("只提取人声（人声 + 伴奏）")?.getAttribute("aria-pressed") === "true", "Mode selection committed");
  button("高质量")!.click();
  await wait(() => button("高质量")?.getAttribute("aria-pressed") === "true", "Quality selection committed");
  button("无损重建")!.click();
  await wait(() => button("无损重建")?.getAttribute("aria-pressed") === "false", "Lossless selection committed");
  button("开始分离")!.click();
  await wait(() => calls.filter((c) => c.method === "stems.separate" && c.ok).length === 2, "High-quality request sent");
  await wait(() => dialog.querySelector("progress"), "High-quality progress");
  await wait(() => button("取消分离"), "Cancel control");button("取消分离")!.click();
  await wait(() => calls.some((c) => c.method === "stems.cancel" && c.ok), "Native cancellation");
  await wait(async () => !(await read("session.get")).jobs.some((j:any) => j.kind === "separation" && j.running), "Worker cancelled");
  state = await read("session.get");check(state.tracks.length === count, "Cancel leaves project unchanged");
  check(calls.some((c) => c.method === "stems.separate" && c.params.mode === "vocals" && c.params.quality === "high" && c.params.lossless === false), "Options map to bridge");
  check(!errors.length, "JavaScript errors: " + errors.join(";"));
  checks.push("Both quality options, lossless-off mapping and cancellation");
  return { ok:true, checks, calls, errors, cpuFallback, viewport:{ width:innerWidth, height:innerHeight }, dialogBounds:bounds.toJSON() };
}
main().catch((error) => ({ ok:false, error:String(error.stack || error),checks,calls,errors }))
  .then((result) => fetch("/result", { method:"POST",body:JSON.stringify(result) }));
