// Exercise the deployed application and the native player commands in WebView2.
const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, text: string): asserts value { if (!value) throw new Error(text); }
const calls: any[] = [], checks: string[] = [], errors: string[] = [];
const bridge = (window as any).__JUCE__.backend;
const pending = new Map<number, (value: any) => void>(), requests = new Map<number, any>();
let nextId = -620000;
const emit = bridge.emitEvent.bind(bridge);
bridge.emitEvent = (event: string, payload: any) => {
  if (event === "__juce__invoke" && payload.name === "afm_request") requests.set(payload.resultId, payload.params[0]);
  emit(event, payload);
};
bridge.addEventListener("__juce__complete", (payload: any) => {
  const request = requests.get(payload.promiseId);
  if (request?.method.startsWith("players.")) calls.push({ method: request.method, params: request.params, ok: payload.result.ok });
  requests.delete(payload.promiseId);
  pending.get(payload.promiseId)?.(payload.result); pending.delete(payload.promiseId);
});
window.addEventListener("error", (event) => errors.push(String(event.error?.stack || event.message)));
window.addEventListener("unhandledrejection", (event) => errors.push(String(event.reason)));
async function read(method: string, params: Record<string, unknown> = {}): Promise<any> {
  const response: any = await new Promise((resolve) => {
    const resultId = nextId--; pending.set(resultId, resolve);
    bridge.emitEvent("__juce__invoke", { name: "afm_request", params: [{ id: crypto.randomUUID(), method, params }], resultId });
  });
  check(response.ok, method + JSON.stringify(response)); return response.result;
}
async function wait(test: () => unknown | Promise<unknown>, message: string) {
  const end = performance.now() + 45000;
  while (!await test()) { check(performance.now() < end, message); await sleep(30); }
}
function button(label: string, root: ParentNode = document) {
  return [...root.querySelectorAll<HTMLButtonElement>("button")].find((entry) => entry.textContent?.trim() === label && !entry.disabled);
}
async function main() {
  await wait(() => document.querySelector(".lanes"), "Production App mounted");
  button("AI 演奏员")!.click();
  await wait(() => document.querySelector(".player-create"), "Creation panel opened");
  const names = ["鼓手", "贝斯", "键盘"], kinds = ["drummer", "bass", "keyboard"];
  for (let index = 0; index < names.length; ++index) {
    if (index) { button("新建", document.querySelector(".ai-player")!)!.click(); await wait(() => document.querySelector(".player-create"), "New player chooser"); }
    button(names[index], document.querySelector(".player-create")!)!.click();
    // React 18 renders the chosen kind in a microtask; wait for the relabelled button.
    await wait(() => button(`新建 8 小节${names[index]}`), "Player kind selection reflected");
    button(`新建 8 小节${names[index]}`)!.click();
    await wait(() => document.querySelector("[aria-label='" + names[index] + "演奏员编辑器']"), "Player editor opened");
    const player = (await read("players.list")).players.find((entry: any) => entry.kind === kinds[index]);
    check(player && player.noteCount > 0 && player.lengthBeats === 32, "Native eight-bar player created");
    const editor = document.querySelector<HTMLElement>(".ai-player")!;
    const rect = editor.getBoundingClientRect();
    check(rect.height >= 200 && rect.left >= 0 && rect.right <= innerWidth + 1, "Editor fits dock");
    check(editor.querySelector(".player-xy")?.getBoundingClientRect().height! >= 152, "XY surface usable");
    for (const style of ["流行", "摇滚", "R&B", "Lo-fi", "电子", "爵士", "Funk", "Bossa"]) {
      button(style, editor)!.click();
      await wait(() => button(style, editor)?.getAttribute("aria-pressed") === "true", "Style selection reflected");
    }
    if (!index) {
      const before = (await read("players.list")).players.find((entry: any) => entry.clipId === player.clipId);
      const enabled = before.pieces.kick;
      button("底鼓", editor)!.click();
      await wait(async () => (await read("players.list")).players.find((entry: any) => entry.clipId === player.clipId).pieces.kick !== enabled, "Drum piece switch");
      button("底鼓", editor)!.click();
    }
    if (index === 1) {
      button("跟随底鼓", editor)!.click();
      await wait(async () => (await read("players.list")).players.find((entry: any) => entry.clipId === player.clipId).followKick, "Bass follows drummer");
    }
    if (index === 2) {
      button("分解", editor)!.click();
      await wait(async () => (await read("players.list")).players.find((entry: any) => entry.clipId === player.clipId).texture === "arpeggio", "Keyboard texture changed");
    }
    checks.push(`Production ${kinds[index]} creation, eight presets and controls`);
  }
  const editor = document.querySelector<HTMLElement>(".ai-player")!;
  const xy = editor.querySelector<HTMLElement>(".player-xy")!;
  const rect = xy.getBoundingClientRect();
  const before = await read("session.get"), keyboard = (await read("players.list")).players.find((entry: any) => entry.kind === "keyboard");
  await read("transport.play");
  const revision = (await read("session.get")).revision;
  // Synthetic PointerEvents do not register a hardware pointer with the browser.
  const capturePointer = xy.setPointerCapture;
  xy.setPointerCapture = () => {};
  xy.dispatchEvent(new PointerEvent("pointerdown", { bubbles: true, button: 0, pointerId: 41, clientX: rect.left + rect.width * .2, clientY: rect.top + rect.height * .7 }));
  for (let i = 0; i < 40; ++i) {
    xy.dispatchEvent(new PointerEvent("pointermove", { bubbles: true, buttons: 1, pointerId: 41,
      clientX: rect.left + rect.width * (.2 + .6 * i / 39), clientY: rect.top + rect.height * (.7 - .55 * i / 39) }));
    await sleep(17);
  }
  xy.dispatchEvent(new PointerEvent("pointerup", { bubbles: true, button: 0, pointerId: 41 }));
  xy.setPointerCapture = capturePointer;
  await wait(async () => (await read("session.get")).revision === revision + 1, "One revision per XY drag");
  const final = (await read("players.list")).players.find((entry: any) => entry.clipId === keyboard.clipId);
  check(Math.abs(final.complexity - .8) < .01 && Math.abs(final.energy - .85) < .01, "XY exact values");
  await read("edit.undo");
  const undone = (await read("players.list")).players.find((entry: any) => entry.clipId === keyboard.clipId);
  check(undone.complexity === keyboard.complexity && undone.energy === keyboard.energy, "One undo restores both axes");
  await read("edit.redo"); await read("transport.stop");
  await sleep(200);
  const metrics = await fetch("/metrics").then((response) => response.json());
  check(metrics.callbackOverruns === 0 && metrics.captureOverflows === 0, "Playback drag has no callback overruns");
  checks.push("Production playback XY drag, exact values and one-step history");
  const seed = final.seed;
  button("重新生成", editor)!.click();
  await wait(async () => (await read("players.list")).players.find((entry: any) => entry.clipId === keyboard.clipId).seed !== seed, "Regeneration changes seed");
  button("转为 MIDI", editor)!.click();
  await wait(async () => !(await read("players.list")).players.some((entry: any) => entry.clipId === keyboard.clipId), "Conversion removes player link");
  const converted = (await read("session.get")).tracks.flatMap((track: any) => track.clips).find((clip: any) => clip.id === keyboard.clipId);
  check(converted.notes.length > 0 && !converted.player, "Converted MIDI remains editable");
  check(!errors.length, errors.join("\n"));
  checks.push("Production regeneration and conversion");
  const canvas = document.querySelector<HTMLCanvasElement>("canvas.lanes, .lanes canvas");
  return { ok: true, checks, calls, errors, metrics, tracks: before.tracks.length,
    arrangerPng: canvas?.toDataURL("image/png"), updatedValues: { complexity: final.complexity, energy: final.energy } };
}
main().then((result) => fetch("/result", { method: "POST", body: JSON.stringify(result) }))
  .catch((error) => fetch("/result", { method: "POST", body: JSON.stringify({ ok: false, error: String(error.stack || error), calls, checks, errors }) }));
