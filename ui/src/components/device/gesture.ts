// Direct manipulation on device displays. A drag is one live gesture (one undo
// step), streamed through parameter.live exactly like a knob.
import { useEffect, useRef, useState } from "react";
import { dragPointer } from "../../lib/canvas";
import { LiveParameterGesture } from "../../lib/liveParameter";
import { backend, refreshSession, useStore } from "../../store";
import type { Param } from "../Devices";
import type { DeviceContext } from "./kit";

const report = (error: unknown) => useStore.getState().toast(error instanceof Error ? error.message : String(error), "error");

/**
 * Returns a pointer-down handler. `compute` maps the drag delta (px) to new
 * normalized values for `params`; while dragging, `preview` holds them so the
 * display can follow the hand before the host echoes the change.
 */
export function useDisplayDrag(ctx: DeviceContext) {
  const [preview, setPreview] = useState<Record<string, number>>({});
  const cancel = useRef<(() => void) | undefined>();
  useEffect(() => () => cancel.current?.(), []);
  const begin = (event: React.PointerEvent, params: (Param | undefined)[],
    compute: (dx: number, dy: number, fine: boolean) => number[]) => {
    if (event.button !== 0) return;
    const targets = params.filter((p): p is Param => !!p && !p.macroId);
    if (targets.length !== params.length || !targets.length) return;
    event.preventDefault(); event.stopPropagation();
    cancel.current?.();
    const live = backend.native ? new LiveParameterGesture(targets.map((p) => ({
      method: "plugin.parameter_set", params: { instanceId: ctx.plugin.id, parameterId: p.id } })), {
      send: async (payload) => {
        const response = await backend.request("parameter.live", payload);
        if (!response.ok) throw new Error(response.error ?? "参数调节失败");
      },
      refresh: async () => { await refreshSession(); await ctx.reload(); },
      frame: (callback) => requestAnimationFrame(callback),
      cancelFrame: (id) => cancelAnimationFrame(id),
    }) : undefined;
    let values = targets.map((p) => p.normalized);
    const move = (dx: number, dy: number, ev?: PointerEvent) => {
      values = compute(dx, dy, !!ev?.shiftKey).map((v) => Math.max(0, Math.min(1, v)));
      setPreview(Object.fromEntries(targets.map((p, i) => [p.id, values[i]])));
      live?.update(values);  // the gesture was opened with a list of targets, so it always takes a list (even of one)
    };
    const finish = (cancelled: boolean) => {
      cancel.current = undefined;
      const done = live ? live.finish(values, cancelled)
        : cancelled ? Promise.resolve() : Promise.all(targets.map((p, i) => ctx.set(p, values[i])));
      void Promise.resolve(done).catch(report).finally(() => setPreview({}));
    };
    cancel.current = dragPointer(event, move, () => finish(false), () => finish(true));
  };
  /** Param with any in-flight preview applied. */
  const view = (p: Param | undefined) => p && preview[p.id] !== undefined ? { ...p, normalized: preview[p.id] } : p;
  return { begin, view, dragging: Object.keys(preview).length > 0 };
}
