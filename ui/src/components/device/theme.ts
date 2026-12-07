import { paintingCanvas } from "../../lib/canvas";

// Canvas painters read the same CSS tokens as the DOM so displays follow the
// host theme. Values are cached briefly; outside a browser the fallbacks apply.
const FALLBACK: Record<string, string> = {
  "--dev-display": "#111214", "--dev-grid": "rgba(230,232,235,.06)", "--dev-grid-strong": "rgba(230,232,235,.13)",
  "--dev-axis": "#6d7178", "--dev-curve": "#ff7a2f", "--dev-curve-fill": "rgba(255,122,47,.14)",
  "--dev-signal": "rgba(230,232,235,.2)", "--dev-signal-peak": "rgba(230,232,235,.42)", "--dev-gr": "#ffb347",
  "--dev-ok": "#3fd17a", "--dev-warn": "#e3b842", "--dev-over": "#ff4d4f", "--text": "#e6e8eb", "--text-2": "#a4a8ae",
  "--band-1": "#ff7a2f", "--band-2": "#f2c94c", "--band-3": "#7bd88f", "--band-4": "#3fc7c0",
  "--band-5": "#4fb3ff", "--band-6": "#8f8cff", "--band-7": "#d77bff", "--band-8": "#ff6fa8",
};
let cache: { at: number; style?: CSSStyleDeclaration } = { at: -Infinity };
const resolved = new Map<string, string>();
const scoped = new WeakMap<Element, { at: number; style: CSSStyleDeclaration; resolved: Map<string, string> }>();

export function token(name: string) {
  if (typeof document === "undefined" || typeof getComputedStyle === "undefined") return FALLBACK[name] ?? "#888";
  const now = performance.now();
  // While a canvas paints, read the token where the canvas sits: skinned windows redefine --dev-* for their displays.
  const element = paintingCanvas();
  if (element?.isConnected) {
    let entry = scoped.get(element);
    if (!entry || now - entry.at > 1000) { entry = { at: now, style: getComputedStyle(element), resolved: new Map() }; scoped.set(element, entry); }
    let value = entry.resolved.get(name);
    if (value === undefined) {
      value = entry.style.getPropertyValue(name).trim() || FALLBACK[name] || "#888";
      if (value.startsWith("color-mix") || value.startsWith("var(")) value = probe(value) ?? FALLBACK[name] ?? "#888";
      entry.resolved.set(name, value);
    }
    return value;
  }
  if (now - cache.at > 1000) { cache = { at: now, style: getComputedStyle(document.documentElement) }; resolved.clear(); }
  let value = resolved.get(name);
  if (value === undefined) {
    value = cache.style?.getPropertyValue(name).trim() || FALLBACK[name] || "#888";
    // color-mix() is not accepted by canvas everywhere; resolve it through a probe element.
    if (value.startsWith("color-mix") || value.startsWith("var(")) value = probe(value) ?? FALLBACK[name] ?? "#888";
    resolved.set(name, value);
  }
  return value;
}

let probeElement: HTMLSpanElement | undefined;
function probe(css: string) {
  if (typeof document === "undefined") return undefined;
  probeElement ??= Object.assign(document.createElement("span"), { hidden: true });
  if (!probeElement.isConnected) document.body.appendChild(probeElement);
  probeElement.style.color = "";
  probeElement.style.color = css;
  return getComputedStyle(probeElement).color || undefined;
}

export const bandColor = (index: number) => token(`--band-${(index % 8) + 1}`);
export const bandVar = (index: number) => `var(--band-${(index % 8) + 1})`;

export const FONT_AXIS = '9px "JetBrains Mono", Consolas, monospace';

/** Figure text never sits on the data: value ticks live in a left gutter, the x axis in a bottom gutter, and the
 *  display's caption band (CSS) holds its tag and readouts above the plot. */
export const AXIS_LEFT = 30, AXIS_BOTTOM = 14;

/** Axis text on a small plate of the display colour: for the few labels that must sit at a plot edge (dB rows of
 *  frequency figures whose x axis spans the whole width), so a curve passing behind never runs through the text. */
export function axisText(ctx: CanvasRenderingContext2D, text: string, x: number, y: number, align: "left" | "right" = "left") {
  ctx.font = FONT_AXIS; ctx.textBaseline = "alphabetic";
  const width = ctx.measureText(text).width, left = align === "right" ? x - width : x;
  ctx.fillStyle = token("--dev-display"); ctx.globalAlpha = .9;
  ctx.fillRect(left - 2, y - 8, width + 4, 11);
  ctx.globalAlpha = 1; ctx.fillStyle = token("--dev-axis");
  ctx.fillText(text, left, y);
}

/** Shared grid for frequency displays: decades and octave hairlines, dB rows. The frequency labels sit in the bottom
 *  AXIS_BOTTOM gutter (the hairlines stop above it), so callers keep their curves above `height - AXIS_BOTTOM`. */
export function drawFrequencyGrid(ctx: CanvasRenderingContext2D, width: number, height: number,
  x: (frequency: number) => number, maximum: number, rows: { y: number; label?: string; strong?: boolean }[] = []) {
  ctx.lineWidth = 1;
  const plot = height - AXIS_BOTTOM;
  for (const frequency of [30, 40, 50, 60, 70, 80, 90, 200, 300, 400, 500, 600, 700, 800, 900, 2000, 3000, 4000, 5000, 6000, 7000, 8000, 9000, 20000]) {
    if (frequency > maximum) continue;
    ctx.strokeStyle = token("--dev-grid");
    const at = Math.round(x(frequency)) + .5;
    ctx.beginPath(); ctx.moveTo(at, 0); ctx.lineTo(at, plot); ctx.stroke();
  }
  for (const frequency of [100, 1000, 10000]) {
    if (frequency > maximum) continue;
    const at = Math.round(x(frequency)) + .5;
    ctx.strokeStyle = token("--dev-grid-strong");
    ctx.beginPath(); ctx.moveTo(at, 0); ctx.lineTo(at, plot); ctx.stroke();
  }
  for (const row of rows) {
    const y = Math.round(row.y) + .5;
    ctx.strokeStyle = token(row.strong ? "--dev-grid-strong" : "--dev-grid");
    ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(width, y); ctx.stroke();
  }
  // Labels go on top of everything: the caller draws its curves, then calls the returned function.
  return () => {
    for (const [frequency, label] of [[50, "50"], [100, "100"], [200, "200"], [500, "500"], [1000, "1k"], [2000, "2k"], [5000, "5k"], [10000, "10k"]] as const) {
      if (frequency > maximum) continue;
      axisText(ctx, label, Math.round(x(frequency)) + 3, height - 3);
    }
    for (const row of rows) if (row.label) axisText(ctx, row.label, width - 4, Math.round(row.y) - 2, "right");
  };
}

/** Polyline helper that skips non-finite points. */
export function tracePath(ctx: CanvasRenderingContext2D, points: Iterable<[number, number]>) {
  let first = true;
  ctx.beginPath();
  for (const [x, y] of points) {
    if (!Number.isFinite(x) || !Number.isFinite(y)) continue;
    if (first) { ctx.moveTo(x, y); first = false; } else ctx.lineTo(x, y);
  }
  return !first;
}
