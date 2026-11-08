import { useEffect, useRef } from "react";

/**
 * DPR-aware canvas that redraws every animation frame while mounted.
 * `draw` receives a context already scaled to CSS pixels.
 */
export function useCanvas(draw: (ctx: CanvasRenderingContext2D, w: number, h: number) => void) {
  const ref = useRef<HTMLCanvasElement>(null);
  const drawRef = useRef(draw);
  drawRef.current = draw;
  useEffect(() => {
    const canvas = ref.current!;
    const ctx = canvas.getContext("2d")!;
    let raf = 0;
    let w = 0, h = 0, dpr = 0;
    const frame = () => {
      const rect = canvas.getBoundingClientRect();
      const d = window.devicePixelRatio || 1;
      if (rect.width !== w || rect.height !== h || d !== dpr) {
        w = rect.width; h = rect.height; dpr = d;
        canvas.width = Math.max(1, Math.round(w * d));
        canvas.height = Math.max(1, Math.round(h * d));
      }
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, w, h);
      drawRef.current(ctx, w, h);
      raf = requestAnimationFrame(frame);
    };
    raf = requestAnimationFrame(frame);
    return () => cancelAnimationFrame(raf);
  }, []);
  return ref;
}

export function roundRect(ctx: CanvasRenderingContext2D, x: number, y: number, w: number, h: number, r: number) {
  r = Math.max(0, Math.min(r, w / 2, h / 2));
  ctx.beginPath();
  ctx.moveTo(x + r, y);
  ctx.arcTo(x + w, y, x + w, y + h, r);
  ctx.arcTo(x + w, y + h, x, y + h, r);
  ctx.arcTo(x, y + h, x, y, r);
  ctx.arcTo(x, y, x + w, y, r);
  ctx.closePath();
}

/** Track a pointer drag on window after pointerdown. */
export function dragPointer(
  e: { clientX: number; clientY: number; pointerId?: number },
  move: (dx: number, dy: number, ev: PointerEvent) => void,
  up?: (dx: number, dy: number, ev: PointerEvent) => void,
  cancel?: () => void,
) {
  const x0 = e.clientX, y0 = e.clientY;
  const onMove = (ev: PointerEvent) => move(ev.clientX - x0, ev.clientY - y0, ev);
  const remove = () => {
    window.removeEventListener("pointermove", onMove);
    window.removeEventListener("pointerup", onUp);
    window.removeEventListener("pointercancel", onCancel);
  };
  const onUp = (ev: PointerEvent) => {
    remove();
    up?.(ev.clientX - x0, ev.clientY - y0, ev);
  };
  const onCancel = () => { remove(); cancel?.(); };
  window.addEventListener("pointermove", onMove);
  window.addEventListener("pointerup", onUp);
  if (cancel) window.addEventListener("pointercancel", onCancel);
}
