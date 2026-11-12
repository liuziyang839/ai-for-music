const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, message: string): asserts value { if (!value) throw new Error(message); }
const bridge = (window as any).__JUCE__.backend;
const checks: string[] = [], calls: any[] = [], errors: string[] = [];
let nextId = -460000;
const pending = new Map<number, (value: any) => void>(), requests = new Map<number, any>();
const emit = bridge.emitEvent.bind(bridge);
bridge.emitEvent = (event: string, payload: any) => {
  if (event === "__juce__invoke" && payload.name === "afm_request") requests.set(payload.resultId, payload.params[0]);
  emit(event, payload);
};
bridge.addEventListener("__juce__complete", (payload: any) => {
  const request = requests.get(payload.promiseId);
  if (request?.method.startsWith("ara.")) calls.push({ method: request.method, params: request.params, ok: payload.result.ok });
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
  const end = performance.now() + 60000;
  while (!await test()) { check(performance.now() < end, message); await sleep(60); }
}
function button(label: string) {
  return [...document.querySelectorAll<HTMLButtonElement>("button")].find((node) => node.textContent?.trim() === label);
}
async function main() {
  await wait(() => document.querySelector(".lanes"), "Production App mounted");
  let config: any;
  await wait(async () => { config = await (await fetch("/config")).json(); return config.pluginPath; }, "ARA fixture configuration");
  const track = await read("track.add", { kind: "audio", name: "ARA vocal" });
  const imported = await read("audio.import", { trackId: track.trackId, path: config.sourcePath, startBeat: 0 });
  await wait(() => [...document.querySelectorAll(".track-head")].some((node) => node.querySelector(".tname")?.textContent === "ARA vocal"), "Audio track displayed");
  const head = [...document.querySelectorAll(".track-head")].find((node) => node.querySelector(".tname")?.textContent === "ARA vocal")!;
  const lanes = document.querySelector(".lanes")!, box = lanes.getBoundingClientRect(), row = head.getBoundingClientRect();
  for (let x = 12; x < box.width - 10; x += 24) {
    lanes.dispatchEvent(new MouseEvent("contextmenu", { bubbles: true, cancelable: true, button: 2, clientX: box.left + x, clientY: row.top + 15 }));
    await sleep(25);
    if ([...document.querySelectorAll(".mi")].some((node) => node.textContent?.includes("ARA 插件"))) break;
  }
  const entry = [...document.querySelectorAll(".mi")].find((node) => node.textContent?.includes("ARA 插件")) as HTMLElement;
  check(entry, "ARA context-menu entry"); entry.click();
  await wait(() => document.querySelector('[data-testid="ara-editor"]') && button("启用 ARA"), "ARA dock opened");
  check(document.querySelector('[data-testid="ara-editor"]')!.textContent?.includes("ARA 插件在主进程中运行"), "Main-process warning");
  check(button("启用 ARA")!.disabled, "Missing ARA plugins cannot be selected");
  checks.push("Production context menu, empty catalog and main-process warning");

  const job = await read("plugins.scan", { path: config.pluginPath });
  await wait(async () => !(await read("jobs.get", job)).running, "ARA fixture scanned");
  await wait(() => button("启用 ARA") && !button("启用 ARA")!.disabled, "ARA catalog refreshed");
  const before = calls.filter((call) => call.method === "ara.enable").length;
  button("启用 ARA")!.click();
  await wait(async () => (await read("ara.get", { clipId: imported.clipId })).ready && button("停用 ARA") && !button("停用 ARA")!.disabled, "ARA enabled from UI");
  check(calls.filter((call) => call.method === "ara.enable").length === before + 1, "One native enable per click");
  check(button("打开插件界面")!.disabled && button("关闭插件界面")!.disabled, "Editor availability follows the processor");
  await wait(() => document.querySelector('[data-testid="ara-editor"]')!.textContent?.includes("插件尚未报告分析完成"), "Analysis status follows actual plugin reports");
  checks.push("Scanned capability, actual binding, single command and analysis feedback");

  await read("edit.undo");
  await wait(() => button("启用 ARA") && !button("启用 ARA")!.disabled, "Single undo disables ARA");
  await read("edit.redo");
  await wait(() => button("停用 ARA") && !button("停用 ARA")!.disabled, "Redo restores ARA");
  button("停用 ARA")!.click();
  await wait(async () => !(await read("ara.get", { clipId: imported.clipId })).enabled
    && button("启用 ARA") && !button("启用 ARA")!.disabled, "UI disable completes");
  checks.push("One-step undo/redo and UI disable");
  const panel = document.querySelector('[data-testid="ara-editor"]')!;
  const controls = [...panel.querySelectorAll("button, select")].map((node) => node.getBoundingClientRect());
  check(controls.every((rect) => rect.width > 0 && rect.height > 0 && rect.right <= window.innerWidth && rect.bottom <= window.innerHeight), "Controls fit the dock");
  check(!errors.length, errors.join("\n"));
  return { ok: true, checks, calls, errors };
}
main().catch((error) => ({ ok: false, error: String(error.stack || error), checks, calls, errors }))
  .then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }));
