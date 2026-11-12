// Exercise the deployed App using a separate request-ID range.
const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, text: string): asserts value { if (!value) throw new Error(text); }
const checks: string[] = [], calls: any[] = [], errors: string[] = [];
const bridge = (window as any).__JUCE__.backend;
let nextId = -200000;
const pending = new Map<number, (value: any) => void>(), requests = new Map<number, any>();
const emit = bridge.emitEvent.bind(bridge);
bridge.emitEvent = (event: string, payload: any) => {
  if (event === "__juce__invoke" && payload.name === "afm_request") requests.set(payload.resultId, payload.params[0]);
  emit(event, payload);
};
bridge.addEventListener("__juce__complete", (payload: any) => {
  const request = requests.get(payload.promiseId);
  if (request?.method.startsWith("analysis.")) calls.push({method: request.method, params: request.params, ok: payload.result.ok});
  requests.delete(payload.promiseId);
  pending.get(payload.promiseId)?.(payload.result); pending.delete(payload.promiseId);
});
window.addEventListener("error", (e) => errors.push(String(e.error?.stack || e.message)));
async function read(method: string, params: Record<string, unknown> = {}): Promise<any> {
  const r: any = await new Promise((resolve) => {
    const resultId = nextId--; pending.set(resultId, resolve);
    bridge.emitEvent("__juce__invoke", {name: "afm_request", params: [{id: crypto.randomUUID(), method, params}], resultId});
  });
  check(r.ok, method + JSON.stringify(r)); return r.result;
}
async function wait(test: () => unknown | Promise<unknown>, text: string) {
  const end = performance.now() + 60000;
  while (!await test()) { check(performance.now() < end, text); await sleep(40); }
}
function button(label: string) {
  return [...document.querySelectorAll<HTMLButtonElement>("button")].find((b) => b.textContent?.trim() === label && !b.disabled);
}
async function main() {
  await wait(() => document.querySelector(".lanes"), "Production App mounted");
  const instrument = await read("plugin.builtin", {type: "4osc", newTrack: true});
  await read("midi.add", {trackId: instrument.trackId, startBeat: 0, lengthBeats: 12,
    notes: [60,64,67,72,69,65].map((pitch,i) => ({pitch,startBeat:.4+i*1.5,lengthBeats:1,velocity:100}))});
  const render = await read("render.start", {seconds: 6});
  let rendered: any;
  await wait(async () => { const s = await read("jobs.get", render); if (!s.running) rendered = s.result; return !s.running; }, "Rendered fixture");
  check(rendered.ok, "Render result");
  const track = await read("track.add", {kind:"audio",name:"Analyze this"});
  await read("audio.import", {trackId:track.trackId,path:rendered.path,startBeat:4});
  await wait(() => [...document.querySelectorAll(".track-head")].some((h) => h.querySelector(".tname")?.textContent === "Analyze this"), "Audio track displayed");
  const head = [...document.querySelectorAll(".track-head")].find((h) => h.querySelector(".tname")?.textContent === "Analyze this")!;
  const lanes = document.querySelector(".lanes")!, box = lanes.getBoundingClientRect(), row = head.getBoundingClientRect();
  await sleep(200);
  for(let x=12;x<box.width-10;x+=24) {
    lanes.dispatchEvent(new MouseEvent("contextmenu", {bubbles:true,cancelable:true,button:2,clientX:box.left+x,clientY:row.top+15}));
    await sleep(20);
    if([...document.querySelectorAll(".mi")].some((e) => e.textContent?.includes("分析音频 / 转为 MIDI"))) break;
  }
  check([...document.querySelectorAll(".mi")].some((e) => e.textContent?.includes("分析音频 / 转为 MIDI")), "Audio context menu: "+JSON.stringify({box:box.toJSON(),row:row.toJSON(),menus:[...document.querySelectorAll('.mi')].map(e=>e.textContent)}));
  ([...document.querySelectorAll(".mi")].find((e) => e.textContent?.includes("分析音频 / 转为 MIDI")) as HTMLElement).click();
  await wait(() => document.querySelector("[aria-label='分析音频']") && button("转换为 MIDI"), "Analysis recommendation completed");
  check(document.querySelector("option[value='harmony']"), "Three conversion modes"); checks.push("Production context menu, recommendation and modes");
  button("转换为 MIDI")!.click(); await wait(() => button("创建新的 MIDI 轨道"), "Transcription preview");
  const count = (await read("session.get")).tracks.length;
  button("创建新的 MIDI 轨道")!.click();
  await wait(async () => (await read("session.get")).tracks.length === count+1, "MIDI applied");
  check(calls.filter((c) => c.method === "analysis.apply_midi" && c.ok).length === 1, "One MIDI application");
  checks.push("MIDI preview and explicit application");
  await read("edit.undo"); check((await read("session.get")).tracks.length === count, "Single undo"); checks.push("UI application single undo");
  const mode = document.querySelector<HTMLSelectElement>("option[value='harmony']")!.parentElement as HTMLSelectElement;
  mode.value = "harmony"; mode.dispatchEvent(new Event("change", {bubbles:true}));
  await wait(() => document.querySelector("input[aria-label='灵敏度']"), "Harmony sensitivity control");
  const sensitivity = document.querySelector<HTMLInputElement>("input[aria-label='灵敏度']")!;
  check(Number(sensitivity.value) === .5, "Tuned default sensitivity");
  Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value")!.set!.call(sensitivity, ".72");
  sensitivity.dispatchEvent(new Event("input", {bubbles:true}));
  sensitivity.dispatchEvent(new Event("change", {bubbles:true}));
  await wait(() => document.body.textContent?.includes("72%"), "Sensitivity updated in React");
  button("转换为 MIDI")!.click();
  await wait(() => button("创建新的 MIDI 轨道"), "Native harmony preview");
  check(calls.some((c) => c.method === "analysis.audio_to_midi" && c.params.mode === "harmony" && c.params.sensitivity === .72 && c.ok), "Harmony sensitivity reaches native worker");
  checks.push("Harmony preview with adjustable sensitivity and tuned default");
  button("检测 BPM")!.click(); await wait(() => button("设为工程速度"), "Tempo candidates");
  check(document.body.textContent?.includes("备选"), "Half/double alternative"); checks.push("Tempo candidates with both application actions");
  button("检测调式")!.click(); await wait(() => button("设为工程调式"), "Key candidates");
  check([...document.querySelectorAll("button")].filter((b) => b.textContent === "设为工程调式").length === 3, "Three keys");
  button("设为工程调式")!.click(); await wait(() => document.body.textContent?.includes("已应用"), "Key applied");
  checks.push("Three keys and explicit project key application"); check(!errors.length, errors.join("\n"));
  return {ok:true,checks,calls};
}
main().catch((e) => ({ok:false,error:String(e.stack || e),checks,calls,errors}))
  .then((result) => fetch("/result", {method:"POST",body:JSON.stringify(result)}));
