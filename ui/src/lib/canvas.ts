import { useEffect, useRef } from "react";

/** The canvas being painted right now, so theme tokens can be read from its own CSS scope (a skinned window can
 *  redefine --dev-* for its displays). Null outside a paint. */
let painting: Element | null = null;
export const paintingCanvas = () => painting;

type CanvasOptions = {
  signature?: () => readonly unknown[] | null;
  pauseOffscreen?: boolean;
  /** Draw in the element's own (unzoomed) CSS pixels: under an ancestor's CSS zoom (a floating window's corner zoom)
   *  the drawing, text included, then scales with the rest of the window instead of keeping its on-screen size. */
  followZoom?: boolean;
};

/** DPR-aware canvas. A signature lets a painter skip frames with the same contents. */
export function useCanvas(draw: (ctx: CanvasRenderingContext2D, w: number, h: number) => void, {
  signature, pauseOffscreen = false, followZoom = false,
}: CanvasOptions = {}) {
  const ref = useRef<HTMLCanvasElement>(null);
  const painter = useRef({ draw, signature, followZoom });
  painter.current = { draw, signature, followZoom };
  const observeSize = !!signature || pauseOffscreen;
  useEffect(() => {
    const canvas = ref.current!;
    const ctx = canvas.getContext("2d")!;
    let raf = 0;
    let w = 0, h = 0, dpr = 0;
    let needsMeasure = true;
    // A CSS zoom on an ancestor (the floating windows' corner zoom) changes the drawn size without a ResizeObserver
    // callback, so canvases that rely on the observer also re-measure every ~15 frames.
    let framesSinceMeasure = 0;
    let lastSignature: readonly unknown[] | null | undefined;
    let lastDraw: typeof draw | undefined;
    const resize = observeSize && typeof ResizeObserver !== "undefined"
      ? new ResizeObserver(() => { needsMeasure = true; }) : null;
    resize?.observe(canvas);

    const frame = () => {
      raf = requestAnimationFrame(frame);
      const d = window.devicePixelRatio || 1;
      let resized = false;
      if (!resize || needsMeasure || d !== dpr || ++framesSinceMeasure >= 15) {
        framesSinceMeasure = 0;
        const rect = canvas.getBoundingClientRect();
        resized = rect.width !== w || rect.height !== h || d !== dpr;
        if (resized) {
          w = rect.width; h = rect.height; dpr = d;
          canvas.width = Math.max(1, Math.round(w * d));
          canvas.height = Math.max(1, Math.round(h * d));
        }
        needsMeasure = false;
      }
      const current = painter.current;
      const key = current.signature?.();
      if (!resized && lastDraw === current.draw && key && lastSignature && key.length === lastSignature.length
        && key.every((part, index) => Object.is(part, lastSignature![index]))) return;
      lastSignature = key;
      lastDraw = current.draw;
      if (w <= 0 || h <= 0) return;
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, w, h);
      const zoom = current.followZoom && canvas.offsetWidth > 0 ? w / canvas.offsetWidth : 1;
      if (zoom !== 1) ctx.scale(zoom, zoom);
      painting = canvas;
      try { current.draw(ctx, w / zoom, h / zoom); } finally { painting = null; }
    };
    const intersection = pauseOffscreen && typeof IntersectionObserver !== "undefined"
      ? new IntersectionObserver(([entry]) => {
        if (entry.isIntersecting && !raf) raf = requestAnimationFrame(frame);
        if (!entry.isIntersecting && raf) { cancelAnimationFrame(raf); raf = 0; }
      }) : null;
    if (intersection) intersection.observe(canvas);
    else raf = requestAnimationFrame(frame);
    return () => {
      cancelAnimationFrame(raf);
      resize?.disconnect();
      intersection?.disconnect();
    };
  }, [observeSize, pauseOffscreen]);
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
  return onCancel;
}
