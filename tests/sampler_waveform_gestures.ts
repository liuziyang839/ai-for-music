type Request = (method: string, params?: Record<string, unknown>) => Promise<any>;
type Call = { method: string; params: any; ok: boolean };
const sleep = (ms: number) => new Promise((resolve) => setTimeout(resolve, ms));
function check(value: unknown, message: string): asserts value { if (!value) throw new Error(message); }

/** Exercise the production canvas handlers, including rerenders and cancellation. */
export async function waveformGestures(request: Request, instanceId: string, calls: Call[], endings = [false, true]) {
  const pads = (await request("sampler.get", { instanceId })).pads;
  const duration = pads[0].seconds;
  await request("plugin.parameter_set", { instanceId, parameterId: "p1.loop", normalized: 1 });
  await sleep(800);
  const read = async () => (await request("plugin.parameters", { instanceId })) as { id: string; normalized: number }[];
  const results: any[] = [];
  const cases = [
    { name: "start", from: 0, to: .1 },
    { name: "end", from: 1, to: .85 },
    { name: "loopStart", from: 0, to: .2, altKey: true },
    { name: "loopEnd", from: 1, to: .7, altKey: true },
    { name: "crossfade", from: 1 - .005 / duration, to: 1 - Math.min(.6, duration * .02) / duration, shiftKey: true },
  ];
  for (const operation of cases) {
    for (const cancelled of endings) {
      const before = await read();
      const original = before.find((parameter) => parameter.id === "p1." + operation.name)!.normalized;
      const firstCall = calls.length;
      const canvas = document.querySelector<HTMLCanvasElement>(".sampler-wave canvas")!;
      check(canvas, "Sampler canvas is mounted");
      const rect = canvas.getBoundingClientRect();
      check(rect.width > 500 && rect.height >= 60, "Usable waveform bounds");
      const pointer = { bubbles: true, button: 0, buttons: 1, pointerId: 71,
        clientY: rect.top + 30, altKey: operation.altKey, shiftKey: operation.shiftKey };
      canvas.dispatchEvent(new PointerEvent("pointerdown", { ...pointer, clientX: rect.left + rect.width * operation.from }));
      await sleep(60);
      for (let step = 1; step <= 4; ++step) {
        window.dispatchEvent(new PointerEvent("pointermove", { ...pointer,
          clientX: rect.left + rect.width * (operation.from + (operation.to - operation.from) * step / 4) }));
        await sleep(45);
      }
      // Device's normal 700 ms parameter polling must preserve the active drag.
      await sleep(750);
      const during = (await read()).find((parameter) => parameter.id === "p1." + operation.name)!.normalized;
      check(Math.abs(during - original) > .0001, operation.name + " updates before pointerup");
      window.dispatchEvent(new PointerEvent(cancelled ? "pointercancel" : "pointerup", { ...pointer,
        clientX: rect.left + rect.width * operation.to, buttons: 0 }));
      const deadline = performance.now() + 5000;
      while (!calls.slice(firstCall).some((call) => call.method === "parameter.live"
        && call.params.phase === (cancelled ? "cancel" : "end"))) {
        check(performance.now() < deadline, operation.name + " gesture finishes"); await sleep(20);
      }
      const gesture = calls.slice(firstCall).filter((call) => call.method === "parameter.live");
      check(gesture.every((call) => call.ok), operation.name + " native requests succeed");
      check(gesture.filter((call) => call.params.phase === "begin").length === 1, "Exactly one begin");
      check(gesture.some((call) => call.params.phase === "update"), "Live updates are emitted");
      check(gesture.filter((call) => ["end", "cancel"].includes(call.params.phase)).length === 1, "Exactly one finish");
      check(new Set(gesture.map((call) => call.params.gestureId)).size === 1, "One gesture survives rerenders");
      const after = await read();
      if (!cancelled) {
        check(after.find((parameter) => parameter.id === "p1." + operation.name)!.normalized === during, "Final value retained");
        await request("edit.undo");
      }
      check(JSON.stringify(await read()) === JSON.stringify(before), operation.name + " restores all parameters");
      if (!cancelled) {
        await request("edit.redo");
        check(JSON.stringify(await read()) === JSON.stringify(after), operation.name + " one redo restores the drag");
        await request("edit.undo");
      }
      results.push({ parameter: operation.name, cancelled, before: original, during, phases: gesture.map((call) => call.params.phase) });
      await sleep(800);
    }
  }
  return results;
}
