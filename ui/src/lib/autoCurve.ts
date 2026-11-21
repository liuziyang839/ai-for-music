// Automation segment curvature, matching the engine (Tracktion AutomationCurve with the
// range-automation patch): curve 0 is a straight line; |curve| <= 0.5 is one quadratic Bezier;
// beyond 0.5 the curve flattens onto the start/end value for part of the segment.

function bezierPoint(y1: number, y2: number, c: number): [number, number] {
  const xc = 0.5;
  if (y2 > y1) { const rise = y2 - y1; return [xc + 0.5 * c, y1 + rise / 2 - (rise / 2) * c]; }
  const rise = y1 - y2;
  return [xc + 0.5 * c, y2 + rise / 2 + (rise / 2) * c];
}

function bezierYFromX(x: number, x1: number, y1: number, xb: number, yb: number, x2: number, y2: number) {
  if (x1 === x2 || y1 === y2) return y1;
  if (x <= x1) return y1;
  if (x >= x2) return y2;
  const a = x1 - 2 * xb + x2, b = -2 * x1 + 2 * xb, c = x1 - x;
  let t: number;
  if (a === 0) t = -c / b;
  else {
    const d = Math.sqrt(Math.max(0, b * b - 4 * a * c));
    t = (-b + d) / (2 * a);
    if (t < 0 || t > 1) t = (-b - d) / (2 * a);
  }
  return (1 - t) ** 2 * y1 + 2 * t * (1 - t) * yb + t * t * y2;
}

/** Value at alpha (0..1) between `from` and `to` with curvature `curve` (-1..1). */
export function curveValue(alpha: number, from: number, to: number, curve = 0): number {
  if (alpha <= 0 || from === to) return from;
  if (alpha >= 1) return to;
  if (!curve) return from + (to - from) * alpha;
  const [x, y] = bezierPoint(from, to, curve);
  if (Math.abs(curve) <= 0.5) return bezierYFromX(alpha, 0, from, x, y, 1, to);
  const minic = (Math.abs(curve) - 0.5) * 2;
  const run = minic, rise = minic * Math.abs(to - from);
  let x1 = 0, y1 = from, x2 = 1, y2 = to;
  if (curve > 0) { x1 = run; y2 = from < to ? to - rise : to + rise; }
  else { y1 = from < to ? from + rise : from - rise; x2 = 1 - run; }
  if (alpha <= x1) return from;
  if (alpha >= x2) return to;
  return bezierYFromX(alpha, x1, y1, x, y, x2, y2);
}

/**
 * Curvature after dragging the segment's handle by `dy` screen pixels (up is negative):
 * dragging up always bows the curve upward, whichever way the segment slopes.
 */
export function dragCurve(start: number, from: number, to: number, dy: number, pixels = 60): number {
  const sign = to > from ? -1 : 1;
  return Math.max(-1, Math.min(1, Math.round((start + sign * (-dy / pixels)) * 100) / 100));
}

export type CurveWindow = { start: number; end: number; from: number; to: number };
/** Like curveValue, but for a segment that keeps only a window of an original curved segment (after a range edit). */
export function segmentValue(alpha: number, from: number, to: number, curve = 0, window?: CurveWindow | null): number {
  if (!window) return curveValue(alpha, from, to, curve);
  if (alpha <= 0) return from;
  if (alpha >= 1) return to;
  return curveValue(window.start + (window.end - window.start) * alpha, window.from, window.to, curve);
}
