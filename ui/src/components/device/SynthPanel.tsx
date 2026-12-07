// Panel for the built-in synthesizer (afm_synth). Two layouts share one set of
// module cards:
//   * the docked device (254 px tall): a page rail, one section at a time;
//   * the synth window (打开界面, a draggable floating window like a plugin
//     editor): preset bar, AI tools, macros and output on top, then 合成 /
//     效果 / 调制 / 全局 pages with oscillators, filters, envelopes and LFOs on
//     one screen.
// Every display doubles as a control (drag the wavetable to scan it, drag the
// filter curve to move cutoff/resonance), like the other built-in panels. Each
// module keeps one theme-derived earth tone (A terracotta, B slate, C ochre,
// sub olive, noise sepia, filters teal-green, envelopes brick, LFOs umber).
import { useEffect, useMemo, useState } from "react";
import type { BuiltinTelemetry, Plugin, SoundPreset } from "../../bridge/types";
import { SYNTH_PRESETS } from "../../bridge/synthSpecs";
import { useCanvas } from "../../lib/canvas";
import { backend, cmd, useStore } from "../../store";
import { leafPlugins } from "../../plugins";
import { isAudioSampleFile, withUploadedSample } from "../../lib/sampleImport";
import type { Param } from "../Devices";
import * as I from "../Icons";
import { openMenu, type MenuItem } from "../Menu";
import { Select } from "../Select";
import { useDisplayDrag } from "./gesture";
import { choiceIndex, DeviceKnob, formatDb, logPosition, logValue, normalize, paramMap, Readout, Segmented, Toggle, valueOf,
  type DeviceContext } from "./kit";
import { curveValue, envelopeCurve, eqResponseDb, filterResponseDb, lfoValue, ottCurveDb, tableFrame, warpedShape,
  type CurvePoint } from "./synthShapes";
import { dragPointer } from "../../lib/canvas";
import { FONT_AXIS, token, tracePath } from "./theme";
import { crt, crtSource, isCrt } from "./crt";

/** Docked width: as wide as the page needs (the device dock scrolls), so no card is ever clipped. */
export const SYNTH_WIDTH = "max-content";
type Lookup = (id: string) => Param | undefined;
const PAGES = [["osc", "振荡器"], ["filter", "滤波器"], ["env", "包络"], ["lfo", "LFO"], ["matrix", "调制矩阵"], ["fx", "效果"], ["play", "全局"]] as const;
type Page = typeof PAGES[number][0];
const OSC = ["a", "b", "c"] as const;
const MACROS = [1, 2, 3, 4, 5, 6, 7, 8];
const ENVELOPES = [0, 1, 2, 3];
/** Module colours (device.css --synth-*): earth tones derived from the active theme (terracotta accent, slate, ochre,
 *  olive, sepia, teal-green, brick, umber), so the synth follows the parchment look and every other theme. */
const TONE = { a: "a", b: "b", c: "c", sub: "sub", noise: "noise", filter: "filter", env: "env", lfo: "lfo", fx: "fx", matrix: "lfo" } as const;
type Module = keyof typeof TONE;
const toneVar = (module: Module) => `var(--synth-${TONE[module]})`;
/** A colour token resolved where the canvas sits, so the synth window can restyle its displays (dark CRT screens)
 *  while the docked panel keeps the host look. Cached per element for a second, like theme.token(). */
const resolved = new WeakMap<Element, { at: number; values: Map<string, string> }>();
function paint(g: CanvasRenderingContext2D, name: string) {
  // CRT displays draw offscreen; crt() leaves the visible display on the context as afmScope.
  const element = (g as CanvasRenderingContext2D & { afmScope?: Element | null }).afmScope ?? g.canvas.parentElement;
  if (!element) return token(name);
  const now = performance.now();
  let entry = resolved.get(element);
  if (!entry || now - entry.at > 1000) { entry = { at: now, values: new Map() }; resolved.set(element, entry); }
  let value = entry.values.get(name);
  if (value === undefined) {
    const probe = document.createElement("span");
    probe.style.display = "none"; probe.style.color = `var(${name})`;
    element.appendChild(probe);
    value = getComputedStyle(probe).color || token(name);
    probe.remove();
    entry.values.set(name, value);
  }
  return value;
}
const toneHex = (g: CanvasRenderingContext2D, module: Module) => paint(g, `--synth-${TONE[module]}`);

// ---------------- telemetry ----------------
const CUSTOM_TABLE = 10;
const frameCache = new Map<string, number[][]>();
/** Frames of a table for the stacked 3-D view. Built-in tables are cached by index; a custom table by its oscillator and name. */
function useWavetableFrames(plugin: Plugin, table: number, oscillator: number, customName: string | null | undefined) {
  const key = table === CUSTOM_TABLE ? `${plugin.id}:${oscillator}:${customName ?? ""}` : String(table);
  const [frames, setFrames] = useState(() => frameCache.get(key));
  useEffect(() => {
    const cached = frameCache.get(key);
    if (cached) { setFrames(cached); return; }
    let active = true;
    void backend.request<{ frames: number[][] }>("plugin.telemetry", { instanceId: plugin.id, wavetable: table, oscillator, frames: 16, points: 96 }).then((r) => {
      const rows = r.ok && r.result?.frames?.length ? r.result.frames
        : Array.from({ length: 16 }, (_, f) => tableFrame(table === CUSTOM_TABLE ? 0 : table, f / 15, 96));
      frameCache.set(key, rows);
      if (active) setFrames(rows);
    });
    return () => { active = false; };
  }, [plugin.id, key]);
  return frames;
}

const report = (error: unknown) => useStore.getState().toast(error instanceof Error ? error.message : String(error), "error");
/** Turn an audio file into this oscillator's own wavetable (pitched import), from a dropped file or the import dialog. */
async function importWavetable(ctx: DeviceContext, oscillator: string, source: File | null) {
  try {
    if (source) {
      if (!isAudioSampleFile(source)) throw new Error("请拖入 WAV、AIFF、FLAC、MP3 或 OGG 音频");
      await withUploadedSample(source, ({ path }) => cmd("plugin.synth_wavetable", { instanceId: ctx.plugin.id, oscillator, action: "import", path }));
    } else {
      const path = await backend.dialog("import_audio", "导入音频为波表");
      if (!path) return;
      await cmd("plugin.synth_wavetable", { instanceId: ctx.plugin.id, oscillator, action: "import", path });
    }
    await ctx.reload();
  } catch (error) { report(error); }
}

function useSynthTelemetry(plugin: Plugin, params: Param[]) {
  const [full, setFull] = useState<BuiltinTelemetry | null>(null);
  const [live, setLive] = useState<BuiltinTelemetry | null>(null);
  const [tick, setTick] = useState(0);
  const shapeKey = params.filter((x) => /^[abc]\.(table|position|warp|warpAmount)$/.test(x.id)).map((x) => x.normalized.toFixed(4)).join();
  useEffect(() => {
    let active = true;
    void backend.request<BuiltinTelemetry>("plugin.telemetry", { instanceId: plugin.id }).then((r) => { if (active && r.ok && r.result) setFull(r.result); });
    return () => { active = false; };
  }, [plugin.id, shapeKey, tick]);
  useEffect(() => {
    let active = true;
    const poll = backend.native ? undefined : setInterval(() => void backend.request<BuiltinTelemetry>("plugin.telemetry",
      { instanceId: plugin.id }).then((r) => { if (active && r.ok && r.result) setLive(r.result); }), 66);
    const unsubscribe = backend.on("afm_meters", (meters) => { const latest = meters.plugins?.[plugin.id]; if (latest) setLive(latest); });
    return () => { active = false; unsubscribe(); if (poll) clearInterval(poll); };
  }, [plugin.id]);
  // A running sound match reports its progress through the full telemetry.
  const matching = !!full?.match?.running;
  useEffect(() => {
    if (!matching) return;
    const timer = setInterval(() => setTick((n) => n + 1), 400);
    return () => clearInterval(timer);
  }, [matching]);
  const merged = { ...full, ...live, oscillatorShapes: live?.oscillatorShapes?.length ? live.oscillatorShapes : full?.oscillatorShapes,
    fxOrder: full?.fxOrder, match: full?.match, userTables: full?.userTables ?? live?.userTables, lfoCurves: full?.lfoCurves ?? live?.lfoCurves,
    tuning: full ? full.tuning : live?.tuning } as BuiltinTelemetry;
  return { telemetry: merged, refresh: () => setTick((n) => n + 1) };
}

// ---------------- small controls ----------------
function Choice({ ctx, param, label, title, narrow }: { ctx: DeviceContext; param?: Param; label?: string; title?: string; narrow?: boolean }) {
  if (!param) return null;
  const options = param.choices ?? [];
  return <label className={"synth-choice" + (narrow ? " narrow" : "")} title={title ?? param.name} onContextMenu={(event) => ctx.menu?.(event, param)}>
    {label && <span>{label}</span>}
    <Select className="input builtin-choice" aria-label={param.name} value={choiceIndex(param)} disabled={!!param.macroId}
      data-midi-target={JSON.stringify({ method: "plugin.parameter_set", params: { instanceId: ctx.plugin.id, parameterId: param.id } })}
      onChange={(event) => void ctx.set(param, Number(event.target.value) / Math.max(1, options.length - 1))}>
      {options.map((option, index) => <option key={option + index} value={index}>{option}</option>)}
    </Select>
  </label>;
}

function Card({ title, on, ctx, children, wide, extra, className, tone }: {
  title: string; on?: Param; ctx: DeviceContext; children: React.ReactNode; wide?: boolean; extra?: React.ReactNode; className?: string; tone?: Module;
}) {
  const disabled = on && on.normalized < .5;
  return <section className={"synth-card" + (wide ? " wide" : "") + (className ? " " + className : "") + (disabled ? " off" : "") + (tone ? " toned" : "")}
    aria-label={title} style={tone ? { "--tone": toneVar(tone) } as React.CSSProperties : undefined}>
    <header className="synth-card-head">
      {on ? <Toggle ctx={ctx} param={on} label={title} /> : <strong>{title}</strong>}
      {extra}
    </header>
    {children}
  </section>;
}

function Knobs({ children }: { children: React.ReactNode }) { return <div className="synth-knobs">{children}</div>; }

/** Bipolar matrix amount: preview while dragging, one parameter write on release. */
function AmountSlider({ ctx, param }: { ctx: DeviceContext; param?: Param }) {
  const [draft, setDraft] = useState<number | null>(null);
  if (!param) return null;
  const value = draft ?? valueOf(param);
  const commit = () => { if (draft !== null) { void ctx.set(param, normalize(param, draft)); setDraft(null); } };
  return <div className="synth-amount" onContextMenu={(event) => ctx.menu?.(event, param)} title={`${param.name}：${Math.round(value * 100)}%（双击归零）`}>
    <div className="track">
      <i style={{ left: `${50 + Math.min(0, value) * 50}%`, width: `${Math.abs(value) * 50}%` }} className={value < 0 ? "neg" : ""} />
      <input type="range" min={-1} max={1} step={.005} value={value} aria-label={param.name} disabled={!!param.macroId}
        onChange={(event) => setDraft(Number(event.target.value))} onPointerUp={commit} onKeyUp={commit} onBlur={commit}
        onDoubleClick={() => { setDraft(null); void ctx.set(param, normalize(param, 0)); }} />
    </div>
    <output>{value > 0 ? "+" : ""}{Math.round(value * 100)}%</output>
  </div>;
}

/** The synth's displays (window and dock alike) are printed like journal figures (Nature-style panels): paper
 *  ground, thin ink strokes, a light flat fill, open markers, dotted grid, left/bottom axes, no glow. */
function figure(g: CanvasRenderingContext2D) {
  const element = (g as CanvasRenderingContext2D & { afmScope?: Element | null }).afmScope ?? g.canvas.parentElement;
  return !!element?.closest(".synth-window-body, .synth-panel");
}
/** Is this canvas on a small reflective LCD (the preset screen's scope) rather than a paper figure panel? */
function onLcd(g: CanvasRenderingContext2D) {
  const element = (g as CanvasRenderingContext2D & { afmScope?: Element | null }).afmScope ?? g.canvas.parentElement;
  return !!element?.closest(".synth-screen");
}
/** Reflective LCD: every dark segment casts a soft shadow onto the mirror backing behind the liquid crystal, down
 *  and to the right. Canvas shadow offsets ignore the transform, so they are scaled by the device pixel ratio here. */
function lcdShadow(g: CanvasRenderingContext2D, on = true) {
  const k = g.getTransform().a || 1;
  g.shadowColor = on ? paint(g, "--lcd-cast") : "transparent";
  g.shadowOffsetX = k; g.shadowOffsetY = 1.2 * k; g.shadowBlur = .7 * k;
}
/** Every synth display draws through this: the CRT hook, and in the window a dotted grid by default (curves,
 *  markers and axes switch back to solid lines themselves); on the preset LCD also the segment shadow. */
function plot(draw: (g: CanvasRenderingContext2D, w: number, h: number) => void) {
  return crt((g, w, h) => {
    const printed = figure(g);
    if (printed) { g.save(); g.setLineDash([1, 2.5]); g.lineWidth = 1; if (onLcd(g)) lcdShadow(g); }
    draw(g, w, h);
    if (printed) g.restore();
    g.setLineDash([]);
  });
}
/** Curve stroke: a soft glow in the docked panel, a crisp ink line in the window. */
function glowStroke(g: CanvasRenderingContext2D, colour: string, width = 2) {
  g.save();
  g.setLineDash([]); g.strokeStyle = colour; g.lineJoin = "round"; g.lineCap = "round";
  if (figure(g)) g.lineWidth = Math.max(1.2, width * .7);
  else { g.lineWidth = width; g.shadowColor = colour; g.shadowBlur = 6; }
  g.stroke();
  g.restore();
}
/** Area under a curve: a fade towards the baseline in the docked panel, a flat 8-12 % tint in the window. */
function fadeFill(g: CanvasRenderingContext2D, colour: string, top: number, bottom: number, alpha = .28) {
  g.save();
  if (figure(g)) { g.globalAlpha = alpha * .4; g.fillStyle = colour; }
  else {
    const gradient = g.createLinearGradient(0, top, 0, bottom);
    gradient.addColorStop(0, colour); gradient.addColorStop(1, "transparent");
    g.globalAlpha = alpha; g.fillStyle = gradient;
  }
  g.fill(); g.restore();
}
/** A point on a curve. Window: an open circle (solid = the value being edited or played, ringed in paper). */
function marker(g: CanvasRenderingContext2D, x: number, y: number, colour: string, { r = 3.5, solid = false } = {}) {
  g.save(); g.setLineDash([]);
  g.beginPath(); g.arc(x, y, r, 0, Math.PI * 2);
  if (figure(g)) {
    g.fillStyle = solid ? colour : paint(g, "--dev-display"); g.fill();
    g.lineWidth = solid ? 1.5 : 1.2; g.strokeStyle = solid ? paint(g, "--dev-display") : colour; g.stroke();
    if (solid) { g.beginPath(); g.arc(x, y, r + .9, 0, Math.PI * 2); g.lineWidth = .8; g.strokeStyle = colour; g.stroke(); }
  } else { g.fillStyle = colour; g.shadowColor = colour; g.shadowBlur = 8; g.fill(); }
  g.restore();
}
/** Left and bottom axes with ticks on the bottom one (window only). */
function axes(g: CanvasRenderingContext2D, w: number, h: number, ticks: number[] = [], x0 = 0) {
  if (!figure(g)) return;
  g.save(); g.setLineDash([]); g.strokeStyle = paint(g, "--dev-ink"); g.globalAlpha = .6; g.lineWidth = 1;
  g.beginPath(); g.moveTo(Math.round(x0) + .5, 0); g.lineTo(Math.round(x0) + .5, h - .5); g.lineTo(w, h - .5); g.stroke();
  for (const x of ticks) { g.beginPath(); g.moveTo(Math.round(x) + .5, h - .5); g.lineTo(Math.round(x) + .5, h - 4); g.stroke(); }
  g.restore();
}
/** Text on a display never sits on a curve or on other text: it is drawn on a small plate of the display's own
 *  ground (axis ticks along the bottom edge, titles and readouts in a corner of their own). */
function label(g: CanvasRenderingContext2D, text: string, x: number, y: number, align: CanvasTextAlign = "left") {
  g.save();
  g.setLineDash([]); g.shadowColor = "transparent";
  g.font = FONT_AXIS; g.textAlign = align;
  const width = g.measureText(text).width, left = align === "right" ? x - width : align === "center" ? x - width / 2 : x;
  g.globalAlpha = .9; g.fillStyle = paint(g, "--dev-display");
  g.beginPath(); g.roundRect(left - 2.5, y - 9, width + 5, 12, 2); g.fill();
  g.globalAlpha = 1; g.fillStyle = paint(g, "--dev-axis"); g.fillText(text, x, y);
  g.restore();
}
/** A thin dashed reference line (identity diagonal, cutoff, threshold). */
function guide(g: CanvasRenderingContext2D, x0: number, y0: number, x1: number, y1: number, colour: string, alpha = .5) {
  g.save(); g.setLineDash([3, 3]); g.strokeStyle = colour; g.globalAlpha = alpha; g.lineWidth = 1;
  g.beginPath(); g.moveTo(x0, y0); g.lineTo(x1, y1); g.stroke(); g.restore();
}

// ---------------- oscillators ----------------
function OscillatorCard({ ctx, p, index, telemetry, big }: { ctx: DeviceContext; p: Lookup; index: number; telemetry: BuiltinTelemetry; big?: boolean }) {
  const k = OSC[index];
  const drag = useDisplayDrag(ctx);
  const position = drag.view(p(`${k}.position`));
  const table = choiceIndex(p(`${k}.table`)), warp = choiceIndex(p(`${k}.warp`)), warp2 = choiceIndex(p(`${k}.warp2`));
  const x = valueOf(position), amount = valueOf(p(`${k}.warpAmount`));
  const customName = telemetry.userTables?.[index];
  const frames = useWavetableFrames(ctx.plugin, table, index, customName);
  const [dropping, setDropping] = useState(false);
  const hostShape = telemetry.oscillatorShapes?.[index];
  // The playing voice's scan position after modulation (LFO, envelope, macros ...), -1 when nothing sounds.
  const livePosition = telemetry.oscillatorPositions?.[index] ?? -1;
  const shape = useMemo(() => drag.dragging || !hostShape?.length ? warpedShape(table, x, warp, amount, 128) : hostShape,
    [drag.dragging, hostShape, table, x, warp, amount]);
  const canvas = useCanvas(plot((g, w, h) => {
    const colour = toneHex(g, k);
    const rows = frames ?? [];
    const depth = Math.min(big ? 46 : 28, h * .36), skew = Math.min(big ? 70 : 40, w * .16);
    if (figure(g)) {
      // Ridgeline (joy plot) of the table: frames back to front, each hiding the ones behind it with paper, in thin
      // ink; the sound being played (with warp) is drawn at the scan position in the oscillator's colour.
      const paper = paint(g, "--dev-display"), ink = paint(g, "--dev-ink");
      const row = (values: number[], t: number) => values.map((v, i): [number, number] =>
        [t * skew + 4 + i / (values.length - 1) * (w - skew - 12), (1 - t) * depth + (h - depth) / 2 + 2 - v * (h - depth) * .3]);
      const nearest = Math.round(x * Math.max(1, rows.length - 1));
      g.setLineDash([]);
      for (let f = rows.length - 1; f >= 0; f--) {
        const t = f / Math.max(1, rows.length - 1), points = row(rows[f], t);
        if (!tracePath(g, points)) continue;
        g.lineTo(points[points.length - 1][0], h); g.lineTo(points[0][0], h); g.closePath(); g.fillStyle = paper; g.fill();
        if (f === nearest || !tracePath(g, points)) continue;
        g.strokeStyle = ink; g.globalAlpha = .28 + .32 * (1 - t); g.lineWidth = .8; g.stroke(); g.globalAlpha = 1;
      }
      const live = row(shape, x);
      if (tracePath(g, live)) {
        const base = (1 - x) * depth + (h - depth) / 2 + 2;
        glowStroke(g, colour, 2.2);
        g.lineTo(live[live.length - 1][0], base); g.lineTo(live[0][0], base); g.closePath(); fadeFill(g, colour, 0, h, .3);
      }
      // Modulated scan position of the note being played: that frame traced in the accent, like Serum's moving table line.
      if (livePosition >= 0 && Math.abs(livePosition - x) > .004 && rows.length > 1) {
        const f = livePosition * (rows.length - 1), i0 = Math.min(rows.length - 2, Math.floor(f)), mix = f - i0;
        const frame = rows[i0].map((v, i) => v + (rows[i0 + 1][i] - v) * mix);
        const moved = row(frame, livePosition);
        if (tracePath(g, moved)) glowStroke(g, paint(g, "--dev-gr"), 1.6);
        const end = moved[moved.length - 1];
        marker(g, end[0], end[1], paint(g, "--dev-gr"), { r: 2.6, solid: true });
      }
      label(g, livePosition >= 0 && Math.abs(livePosition - x) > .004 ? `位置 ${Math.round(x * 100)}% → ${Math.round(livePosition * 100)}%`
        : `位置 ${Math.round(x * 100)}%`, w - 4, h - 4, "right");
      if (table === CUSTOM_TABLE) label(g, customName ? `自定义：${customName}` : "自定义：未载入，拖入音频", 20, 13);
      return;
    }
    // Stacked frames recede to the upper right; the ones near the scan position light up.
    rows.forEach((row, f) => {
      const t = f / Math.max(1, rows.length - 1), ox = t * skew, oy = (1 - t) * depth;
      const distance = Math.abs(t - x);
      g.strokeStyle = distance < .5 / Math.max(1, rows.length - 1) ? colour : paint(g, "--dev-grid-strong");
      g.globalAlpha = distance < .5 / Math.max(1, rows.length - 1) ? .9 : .35 + .35 * (1 - t);
      g.lineWidth = 1;
      if (tracePath(g, row.map((v, i): [number, number] => [ox + i / row.length * (w - skew - 6), oy + (h - depth) / 2 + 4 - v * (h - depth) * .3]))) g.stroke();
    });
    g.globalAlpha = 1;
    const top = 6, plot = h - 12, mid = top + plot / 2;
    const points = shape.map((v, i): [number, number] => [i / (shape.length - 1) * w, mid - v * plot * .42]);
    if (tracePath(g, points)) {
      glowStroke(g, colour, big ? 2.2 : 2);
      g.lineTo(w, mid); g.lineTo(0, mid); g.closePath(); fadeFill(g, colour, top, mid, .22);
    }
    g.font = FONT_AXIS; g.fillStyle = paint(g, "--dev-axis");
    label(g, `${Math.round(x * 100)}%`, w - 4, h - 4, "right");
    if (table === CUSTOM_TABLE) label(g, customName ? `自定义：${customName}` : "自定义：未载入，拖入音频", 4, 11);
  }), { signature: () => [shape, frames, x, table, customName, big, livePosition.toFixed(3)] });
  const dragPosition = (event: React.PointerEvent) => {
    const param = p(`${k}.position`); if (!param) return;
    const start = valueOf(param);
    drag.begin(event, [param], (_dx, dy, fine) => [normalize(param, start - dy / (fine ? 600 : 120))]);
  };
  const knob = (id: string, label: string, extra?: { scale?: "log"; bipolar?: boolean }) =>
    <DeviceKnob ctx={ctx} param={id === "position" ? position : p(`${k}.${id}`)} label={label} size="s" color={toneVar(k)} {...extra} />;
  return <Card title={`振荡器 ${k.toUpperCase()}`} on={p(`${k}.on`)} ctx={ctx} className={big ? "osc big" : "fixed"} tone={k}
    extra={<><Choice ctx={ctx} param={p(`${k}.table`)} title="波表" /><Choice ctx={ctx} param={p(`${k}.route`)} title="输出到" narrow /></>}>
    <div className={"dev-display synth-wave drag-y" + (dropping ? " dropping" : "")} onPointerDown={dragPosition}
      aria-label={`振荡器 ${k.toUpperCase()} 波表，上下拖动扫描位置，拖入音频生成自定义波表`}
      onDoubleClick={() => { const param = p(`${k}.position`); if (param?.defaultValue !== undefined) void ctx.set(param, normalize(param, param.defaultValue)); }}
      onDragOver={(event) => { if (event.dataTransfer.types.includes("Files")) { event.preventDefault(); setDropping(true); } }}
      onDragLeave={() => setDropping(false)}
      onDrop={(event) => { event.preventDefault(); setDropping(false); const file = event.dataTransfer.files[0]; if (file) void importWavetable(ctx, k, file); }}>
      <canvas ref={canvas} />
      {[warp, warp2].some((w) => w === 7 || w === 8) && <div className="synth-fm-source" onPointerDown={(event) => event.stopPropagation()}>
        <Choice ctx={ctx} param={p(`${k}.fmSource`)} label={[warp, warp2].includes(7) ? "调频来源" : "环调来源"} /></div>}
      <button type="button" className="synth-import" title="把一段音频转换成这个振荡器的自定义波表（也可以直接拖入）"
        onPointerDown={(event) => event.stopPropagation()} onClick={() => void importWavetable(ctx, k, null)}>导入</button>
    </div>
    {/* Two warp stages in series, like Serum 2's WARP 1 / WARP 2. */}
    <div className="synth-warps">
      <Choice ctx={ctx} param={p(`${k}.warp`)} label="扭曲 1" title="扭曲模式 1" narrow />
      <Choice ctx={ctx} param={p(`${k}.warp2`)} label="扭曲 2" title="扭曲模式 2（接在扭曲 1 之后）" narrow />
    </div>
    <Knobs>
      {knob("position", "位置")}{knob("warpAmount", "扭曲 1")}{knob("warp2Amount", "扭曲 2")}{knob("octave", "八度", { bipolar: true })}
      {knob("semi", "半音", { bipolar: true })}{knob("fine", "微调", { bipolar: true })}{knob("level", "音量")}
      {knob("unison", "齐奏")}{knob("detune", "失谐")}{knob("blend", "混合")}
      {knob("width", "宽度")}{knob("pan", "声像", { bipolar: true })}{knob("randomPhase", "随机相位")}
    </Knobs>
  </Card>;
}

/** Noise spectrum, from the engine's own recipe: white is flat, pink falls 3 dB per octave, crackle is sparse
 *  impulses (flat but 25 dB down), and 音色 tilts it with a one-pole low-pass (left) or high-pass (right). */
function noiseSpectrumDb(type: number, colour: number, f: number) {
  const base = type === 1 ? -10 * Math.log10(f / 1000) : type === 2 ? -25 : 0;
  if (colour === 0) return base;
  const corner = colour < 0 ? 20000 * Math.pow(.01, -colour) : 20 * Math.pow(250, colour);
  const r = (f / corner) ** 2;
  return base + 10 * Math.log10(colour < 0 ? 1 / (1 + r) : r / (1 + r));
}
function NoiseDisplay({ p }: { p: Lookup }) {
  const type = choiceIndex(p("noise.type")), colour = valueOf(p("noise.color"));
  const canvas = useCanvas(plot((g, w, h) => {
    const colourHex = toneHex(g, "noise"), left = figure(g) ? 18 : 2;
    const x = (f: number) => left + logPosition(f, 20, 20000) * (w - left - 3), y = (db: number) => 4 + (14 - db) / 62 * (h - 8);  // +14 .. -48 dB: flat white noise sits below the label
    for (const f of [100, 1000, 10000]) { g.strokeStyle = paint(g, "--dev-grid"); g.beginPath(); g.moveTo(Math.round(x(f)) + .5, 0); g.lineTo(Math.round(x(f)) + .5, h); g.stroke(); }
    const points = Array.from({ length: 97 }, (_, i): [number, number] => {
      const f = logValue(i / 96, 20, 20000);
      return [x(f), Math.min(h - 1, y(Math.max(-48, noiseSpectrumDb(type, colour, f))))];
    });
    if (tracePath(g, points)) {
      if (type === 2) { g.save(); g.setLineDash([2, 2]); glowStroke(g, colourHex, 1.6); g.restore(); } else glowStroke(g, colourHex, 1.8);
      g.lineTo(x(20000), h); g.lineTo(x(20), h); g.closePath(); fadeFill(g, colourHex, 0, h, .3);
    }
    axes(g, w, h, [100, 1000, 10000].map(x), left);
    label(g, ["白", "粉", "噼啪"][type] ?? "", w - 4, 12, "right");
  }), { signature: () => [type, colour] });
  return <div className="dev-display synth-noise-display" aria-label="噪声频谱"><canvas ref={canvas} /></div>;
}
function SubDisplay({ p }: { p: Lookup }) {
  const shape = choiceIndex(p("sub.shape")), octave = valueOf(p("sub.octave"), -1);
  const canvas = useCanvas(plot((g, w, h) => {
    const colour = toneHex(g, "sub"), left = figure(g) ? 18 : 2, mid = h / 2;
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(left, Math.round(mid) + .5); g.lineTo(w, Math.round(mid) + .5); g.stroke();
    const wave = (t: number) => shape === 0 ? Math.sin(2 * Math.PI * t) : shape === 1 ? (t < .25 ? 4 * t : t < .75 ? 2 - 4 * t : 4 * t - 4)
      : shape === 2 ? (t < .5 ? 2 * t : 2 * t - 2) : (t < .5 ? 1 : -1);
    const cycles = 2;
    const points = Array.from({ length: 121 }, (_, i): [number, number] => [left + i / 120 * (w - left - 3), mid - wave((i / 120 * cycles) % 1) * (h / 2 - 4)]);
    if (tracePath(g, points)) { glowStroke(g, colour, 1.8); g.lineTo(w - 3, mid); g.lineTo(left, mid); g.closePath(); fadeFill(g, colour, 0, h, .25); }
    label(g, `${octave} oct`, w - 4, 12, "right");
  }), { signature: () => [shape, octave] });
  return <div className="dev-display synth-sub-display" aria-label="次振荡器波形"><canvas ref={canvas} /></div>;
}

function SubNoiseCard({ ctx, p }: { ctx: DeviceContext; p: Lookup }) {
  return <div className="synth-stack">
    <Card title="次振荡器" on={p("sub.on")} ctx={ctx} tone="sub" className="sub"
      extra={<><Choice ctx={ctx} param={p("sub.shape")} title="波形" narrow /><Choice ctx={ctx} param={p("sub.route")} title="输出到" narrow /></>}>
      <SubDisplay p={p} />
      <Knobs>
        <DeviceKnob ctx={ctx} param={p("sub.octave")} label="八度" size="s" color={toneVar("sub")} />
        <DeviceKnob ctx={ctx} param={p("sub.level")} label="音量" size="s" color={toneVar("sub")} />
        <DeviceKnob ctx={ctx} param={p("sub.pan")} label="声像" size="s" bipolar color={toneVar("sub")} />
      </Knobs>
    </Card>
    <Card title="噪声" on={p("noise.on")} ctx={ctx} tone="noise" className="sub"
      extra={<><Choice ctx={ctx} param={p("noise.type")} title="噪声类型" narrow /><Choice ctx={ctx} param={p("noise.route")} title="输出到" narrow /></>}>
      <NoiseDisplay p={p} />
      <Knobs>
        <DeviceKnob ctx={ctx} param={p("noise.color")} label="音色" size="s" bipolar color={toneVar("noise")} />
        <DeviceKnob ctx={ctx} param={p("noise.level")} label="音量" size="s" color={toneVar("noise")} />
        <DeviceKnob ctx={ctx} param={p("noise.pan")} label="声像" size="s" bipolar color={toneVar("noise")} />
      </Knobs>
    </Card>
  </div>;
}

// ---------------- filters ----------------
function FilterCard({ ctx, p, index, big, live = 0 }: { ctx: DeviceContext; p: Lookup; index: number; big?: boolean;
  /** The playing voice's cutoff after key tracking, envelope 2 and the matrix (Hz, 0 = nothing sounding). */ live?: number }) {
  const k = `f${index + 1}`;
  const drag = useDisplayDrag(ctx);
  const cutoff = drag.view(p(`${k}.cutoff`)), resonance = drag.view(p(`${k}.resonance`));
  const type = choiceIndex(p(`${k}.type`)), fc = valueOf(cutoff, 1000), q = valueOf(resonance, .1);
  const canvas = useCanvas(plot((g, w, h) => {
    const colour = toneHex(g, "filter");
    const x = (f: number) => logPosition(f, 20, 20000) * w, y = (db: number) => h / 2 - db / 30 * (h / 2 - 6);
    for (const f of [100, 1000, 10000]) {
      g.strokeStyle = paint(g, "--dev-grid"); g.beginPath(); g.moveTo(Math.round(x(f)) + .5, 0); g.lineTo(Math.round(x(f)) + .5, h); g.stroke();
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(0, Math.round(y(0)) + .5); g.lineTo(w, Math.round(y(0)) + .5); g.stroke();
    const points: [number, number][] = [];
    for (let i = 0; i <= 200; i++) { const f = logValue(i / 200, 20, 20000); points.push([x(f), Math.max(2, Math.min(h - 2, y(filterResponseDb(type, fc, q, f))))]); }
    if (figure(g)) {
      guide(g, x(fc), 0, x(fc), h, paint(g, "--dev-gr"), .7);

    }
    if (tracePath(g, points)) { glowStroke(g, colour); g.lineTo(w, h); g.lineTo(0, h); g.closePath(); fadeFill(g, colour, 0, h, .3); }
    axes(g, w, h, [100, 1000, 10000].map(x));
    marker(g, x(fc), y(Math.min(24, filterResponseDb(type, fc, q, fc))), colour, { r: figure(g) ? 3.5 : 4.5, solid: true });
    // Where the cutoff actually is for the note being played (envelope, key tracking, LFOs): the curve's ghost there.
    if (live > 0 && Math.abs(Math.log2(live / fc)) > .02) {
      const accent = paint(g, "--dev-gr");
      const moved: [number, number][] = [];
      for (let i = 0; i <= 120; i++) { const f = logValue(i / 120, 20, 20000); moved.push([x(f), Math.max(2, Math.min(h - 2, y(filterResponseDb(type, live, q, f))))]); }
      g.save(); g.setLineDash([3, 2.5]); g.globalAlpha = .8;
      if (tracePath(g, moved)) { g.strokeStyle = accent; g.lineWidth = 1.1; g.stroke(); }
      g.restore();
      marker(g, x(live), y(Math.min(24, filterResponseDb(type, live, q, live))), accent, { r: 2.6, solid: true });
    }
    // Labels last, on plates: frequencies along the bottom edge, the dB scale at the left.
    for (const f of [100, 1000, 10000]) label(g, f >= 1000 ? `${f / 1000}k` : String(f), x(f) + 3, h - 3);
    if (figure(g)) for (const db of [24, -24]) label(g, `${db > 0 ? "+" : ""}${db} dB`, 20, y(db) + 3);
  }), { signature: () => [type, fc, q, Math.round(live)] });
  const dragCurve = (event: React.PointerEvent<HTMLDivElement>) => {
    const cp = p(`${k}.cutoff`), rp = p(`${k}.resonance`); if (!cp || !rp) return;
    const rect = event.currentTarget.getBoundingClientRect();
    const start = logPosition(valueOf(cp), 20, 20000), startQ = valueOf(rp);
    drag.begin(event, [cp, rp], (dx, dy, fine) => [normalize(cp, logValue(start + dx / rect.width * (fine ? .2 : 1), 20, 20000)),
      normalize(rp, startQ - dy / rect.height * (fine ? .2 : 1))]);
  };
  const colour = toneVar("filter");
  return <Card title={`滤波器 ${index + 1}`} on={p(`${k}.on`)} ctx={ctx} wide tone="filter" className={big ? "filter big" : undefined}
    extra={<>{index === 1 && <span className="synth-routing-inline" title="两个滤波器并联（各自处理后相加）或串联（滤波1 → 滤波2）">
        <Segmented ctx={ctx} param={p("filterRouting")} ariaLabel="滤波连接" /></span>}
      <Choice ctx={ctx} param={p(`${k}.fmSource`)} title="音频调制来源" narrow /><Choice ctx={ctx} param={p(`${k}.type`)} /></>}>
    <div className="synth-filter-body">
      <div className="dev-display synth-curve drag-x" onPointerDown={dragCurve} aria-label={`滤波器 ${index + 1} 响应：左右拖动截止频率，上下拖动共振`}>
        <canvas ref={canvas} />
        <span className="dev-tag">{fc >= 1000 ? `${(fc / 1000).toFixed(2)} kHz` : `${Math.round(fc)} Hz`} · 共振 {Math.round(q * 100)}%</span>
      </div>
      <Knobs>
        <DeviceKnob ctx={ctx} param={cutoff} label="截止" size="s" scale="log" color={colour} />
        <DeviceKnob ctx={ctx} param={resonance} label="共振" size="s" color={colour} />
        <DeviceKnob ctx={ctx} param={p(`${k}.drive`)} label="驱动" size="s" color={colour} />
        <DeviceKnob ctx={ctx} param={p(`${k}.envAmount`)} label="包络2" size="s" bipolar color={colour} />
        <DeviceKnob ctx={ctx} param={p(`${k}.keytrack`)} label="键位跟踪" size="s" color={colour} />
        <DeviceKnob ctx={ctx} param={p(`${k}.mix`)} label="混合" size="s" color={colour} />
        <DeviceKnob ctx={ctx} param={p(`${k}.fm`)} label="音频调制" size="s" bipolar color={colour} />
      </Knobs>
    </div>
  </Card>;
}

// ---------------- envelopes ----------------
/** Where the playing voice is on an envelope drawn with a gate at `gate` seconds: stage 1 attack .. 5 release, `time`
 *  seconds into it (synth telemetry). Sustain walks along the plateau up to the gate line. */
function envelopeSeconds(stage: number, time: number, a: number, hd: number, d: number, r: number, gate: number) {
  const A = a / 1000, H = hd / 1000, D = d / 1000;
  switch (stage) {
    case 1: return Math.min(time, A);
    case 2: return A + Math.min(time, H);
    case 3: return A + H + Math.min(time, D);
    case 4: return Math.min(gate, A + H + D + time);
    case 5: return gate + Math.min(time, r / 1000);
    default: return null;
  }
}

function EnvelopeCard({ ctx, p, index, level, stage = 0, time = 0, compact, tabs }: {
  ctx: DeviceContext; p: Lookup; index: number; level: number; stage?: number; time?: number; compact?: boolean;
  /** Window layout: one card switching between envelopes (e.g. 3 and 4). */ tabs?: { indices: number[]; select: (index: number) => void };
}) {
  const k = `env${index + 1}`;
  const v = (id: string, fallback: number) => valueOf(p(`${k}.${id}`), fallback);
  const a = v("attack", 2), hd = v("hold", 0), d = v("decay", 300), s = v("sustain", 1), r = v("release", 150), c = v("curve", .5);
  const gate = Math.max(.25, (a + hd + d) / 1000 * 1.3);
  const canvas = useCanvas(plot((g, w, h) => {
    const colour = toneHex(g, "env");
    const points = envelopeCurve(a, hd, d, s, r, c, gate, 160), total = points[points.length - 1][0];
    // In the window the plot starts right of the panel letter.
    const left = figure(g) ? 18 : 4;
    const X = (t: number) => t / total * (w - left - 4) + left, Y = (l: number) => left > 4 ? h - 1.5 - l * (h - 10) : h - 6 - l * (h - 14);
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.setLineDash([2, 3]); g.beginPath(); g.moveTo(X(gate), 0); g.lineTo(X(gate), h); g.stroke(); g.setLineDash([]);
    if (tracePath(g, points.map(([t, l]): [number, number] => [X(t), Y(l)]))) {
      glowStroke(g, colour); g.lineTo(X(total), Y(0)); g.lineTo(X(0), Y(0)); g.closePath(); fadeFill(g, colour, 0, h, .3);
    }
    if (figure(g)) {
      // Stage boundaries as open nodes: peak, end of hold, sustain, release.
      axes(g, w, h, [], left);
      const at = (seconds: number) => X(seconds);
      for (const [t, l] of [[a / 1000, 1], [(a + hd) / 1000, 1], [(a + hd + d) / 1000, s], [gate, s]] as const) marker(g, at(t), Y(l), colour, { r: 2.6 });
    }
    // The playing voice: a playhead line and a solid dot riding the curve (Serum-style), whether or not the project plays.
    const at = stage > 0 ? envelopeSeconds(stage, time, a, hd, d, r, gate) : null;
    if (at !== null && level > .0005) {
      const accent = paint(g, "--dev-gr");
      guide(g, X(at), 0, X(at), h, accent, .55);
      marker(g, X(at), Y(level), accent, { r: figure(g) ? 3.2 : 4, solid: true });
    }
  }), { signature: () => [a, hd, d, s, r, c, level.toFixed(3), stage, time.toFixed(3)] });
  const colour = toneVar("env");
  const title = tabs ? "包络" : index === 0 ? "包络 1 · 音量" : index === 1 ? "包络 2 · 滤波" : `包络 ${index + 1}`;
  return <Card title={title} ctx={ctx} tone="env" className={compact ? "env compact" : "env fixed"}
    extra={tabs && <div className="dev-seg synth-lfo-tabs" role="tablist" aria-label="选择包络">
      {tabs.indices.map((n) => <button key={n} type="button" role="tab" aria-pressed={n === index} aria-selected={n === index}
        onClick={() => tabs.select(n)}>{n + 1}</button>)}</div>}>
    <div className="dev-display synth-env" aria-label={`包络 ${index + 1} 形状`}><canvas ref={canvas} /></div>
    <Knobs>
      <DeviceKnob ctx={ctx} param={p(`${k}.attack`)} label="起音" size="s" scale="log" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.hold`)} label="保持" size="s" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.decay`)} label="衰减" size="s" scale="log" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.sustain`)} label="延音" size="s" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.release`)} label="释放" size="s" scale="log" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.curve`)} label="曲线" size="s" color={colour} />
    </Knobs>
  </Card>;
}

// ---------------- LFOs ----------------
const CUSTOM_LFO = 7;
const LFO_INDICES = [0, 1, 2, 3, 4, 5];
const STARTER: CurvePoint[] = [[0, 0, 0], [.25, 1, 0], [.75, -1, 0], [1, 0, 0]];

function LfoCard({ ctx, p, index, value, phase, stored, tabs }: {
  ctx: DeviceContext; p: Lookup; index: number; value: number; phase: number; stored: CurvePoint[] | null | undefined;
  /** Window layout: one card with LFO 1-4 tabs. */ tabs?: { select: (index: number) => void };
}) {
  const k = `lfo${index + 1}`;
  const shape = choiceIndex(p(`${k}.shape`)), synced = valueOf(p(`${k}.sync`)) >= .5;
  const custom = shape === CUSTOM_LFO;
  const [draft, setDraft] = useState<CurvePoint[] | null>(null);
  const points = draft ?? (stored?.length ? stored : STARTER);
  const at = (x: number) => custom ? curveValue(points, x) : lfoValue(shape, Math.min(.9999, x));
  const canvas = useCanvas(plot((g, w, h) => {
    const colour = toneHex(g, "lfo");
    const Y = (v: number) => h / 2 - v * (h / 2 - 6);
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(0, Math.round(h / 2) + .5); g.lineTo(w, Math.round(h / 2) + .5); g.stroke();
    if (tracePath(g, Array.from({ length: 241 }, (_, i): [number, number] => [i / 240 * w, Y(at(i / 240))]))) {
      glowStroke(g, colour); g.lineTo(w, h / 2); g.lineTo(0, h / 2); g.closePath(); fadeFill(g, colour, 0, h / 2, .2);
    }
    if (custom) for (const [x, y] of points) {
      if (figure(g)) marker(g, x * w, Y(y), colour, { r: 3 });
      else { g.fillStyle = colour; g.beginPath(); g.arc(x * w, Y(y), 3.5, 0, Math.PI * 2); g.fill(); }
    }
    marker(g, phase * w, Y(value), paint(g, "--dev-gr"), { r: figure(g) ? 3 : 4, solid: true });
  }), { signature: () => [shape, phase.toFixed(3), value.toFixed(3), JSON.stringify(points)] });
  const commit = (next: CurvePoint[]) => void cmd("plugin.synth_lfo_shape", { instanceId: ctx.plugin.id, lfo: index + 1,
    points: next.map(([x, y, bend = 0]) => [Math.round(x * 1e4) / 1e4, Math.round(y * 1e4) / 1e4, Math.round(bend * 1e4) / 1e4]) })
    .then(() => ctx.reload()).catch(report).finally(() => setDraft(null));
  const locate = (event: React.MouseEvent<HTMLDivElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    // On the window's convex CRT glass, map the pointer back through the barrel distortion.
    const [px, py] = isCrt(event.currentTarget) ? crtSource(event.clientX - rect.left, event.clientY - rect.top, rect.width, rect.height)
      : [event.clientX - rect.left, event.clientY - rect.top];
    const x = px / rect.width, y = 1 - 2 * (py - 6) / (rect.height - 12);
    const near = points.findIndex(([px, py]) => Math.abs(px - x) * rect.width < 7 && Math.abs(py - y) * (rect.height - 12) / 2 < 7);
    return { rect, x: Math.max(0, Math.min(1, x)), y: Math.max(-1, Math.min(1, y)), near };
  };
  /** Drag a point (x stays between its neighbours); Shift-drag a segment to bend it. */
  const edit = (event: React.PointerEvent<HTMLDivElement>) => {
    if (!custom || event.button !== 0) return;
    const { rect, x, near } = locate(event);
    const start = points.map((point) => [...point] as CurvePoint);
    if (near < 0 && !event.shiftKey) return;
    event.preventDefault();
    let latest = start;
    const segment = Math.max(0, start.findIndex((_point, i) => i + 1 < start.length && start[i + 1][0] >= x));
    dragPointer(event, (dx, dy) => {
      latest = start.map((point) => [...point] as CurvePoint);
      if (near >= 0) {
        const lo = near === 0 ? 0 : start[near - 1][0], hi = near === start.length - 1 ? 1 : start[near + 1][0];
        latest[near][0] = near === 0 ? 0 : near === start.length - 1 ? 1 : Math.max(lo, Math.min(hi, start[near][0] + dx / rect.width));
        latest[near][1] = Math.max(-1, Math.min(1, start[near][1] - dy / ((rect.height - 12) / 2)));
      } else {
        latest[segment][2] = Math.max(-1, Math.min(1, (start[segment][2] ?? 0) + dy / 60));
      }
      setDraft(latest);
    }, () => commit(latest), () => setDraft(null));
  };
  const toggle = (event: React.MouseEvent<HTMLDivElement>) => {
    if (!custom) return;
    const { x, y, near } = locate(event);
    if (near >= 0) { if (points.length > 2 && near > 0 && near < points.length - 1) commit(points.filter((_, i) => i !== near)); return; }
    const next = [...points, [x, y, 0] as CurvePoint].sort((a, b) => a[0] - b[0]);
    commit(next);
  };
  const colour = toneVar("lfo");
  const title = tabs ? "LFO" : `LFO ${index + 1}`;
  return <Card title={title} ctx={ctx} tone="lfo" className={tabs ? "lfo tabbed" : "narrow"}
    extra={<>{tabs && <div className="dev-seg synth-lfo-tabs" role="tablist" aria-label="选择 LFO">
      {LFO_INDICES.map((n) => <button key={n} type="button" role="tab" aria-pressed={n === index} aria-selected={n === index}
        onClick={() => tabs.select(n)}>{n + 1}</button>)}</div>}<Choice ctx={ctx} param={p(`${k}.shape`)} /></>}>
    <div className={"dev-display synth-lfo" + (custom ? " editable" : "")} onPointerDown={edit} onDoubleClick={toggle}
      aria-label={custom ? `LFO ${index + 1} 自定义波形：拖动点、双击添加或删除点、按住 Shift 上下拖动线段改变弯曲` : `LFO ${index + 1} 波形`}
      title={custom ? "拖动点 · 双击添加/删除点 · Shift+拖动线段改变弯曲" : undefined}><canvas ref={canvas} /></div>
    <div className="synth-row">
      <Segmented ctx={ctx} param={p(`${k}.mode`)} />
      <Toggle ctx={ctx} param={p(`${k}.sync`)} label="同步" />
      {synced && <Choice ctx={ctx} param={p(`${k}.division`)} narrow />}
    </div>
    <Knobs>
      {!synced && <DeviceKnob ctx={ctx} param={p(`${k}.rate`)} label="速率" size="s" scale="log" color={colour} />}
      <DeviceKnob ctx={ctx} param={p(`${k}.phase`)} label="相位" size="s" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.delay`)} label="延迟" size="s" scale="log" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.fade`)} label="渐入" size="s" scale="log" color={colour} />
      <DeviceKnob ctx={ctx} param={p(`${k}.smooth`)} label="平滑" size="s" color={colour} />
    </Knobs>
  </Card>;
}

// ---------------- matrix ----------------
function MatrixRow({ ctx, p, slot }: { ctx: DeviceContext; p: Lookup; slot: number }) {
  const k = `m${slot + 1}`;
  const active = choiceIndex(p(`${k}.source`)) > 0 && choiceIndex(p(`${k}.target`)) > 0 && Math.abs(valueOf(p(`${k}.amount`))) > 1e-4;
  return <div className={"synth-matrix-row" + (active ? " active" : "")}>
    <span className="n">{slot + 1}</span>
    <Choice ctx={ctx} param={p(`${k}.source`)} />
    <Choice ctx={ctx} param={p(`${k}.via`)} title="辅助来源（相乘）" />
    <span className="arrow">→</span>
    <Choice ctx={ctx} param={p(`${k}.target`)} />
    <AmountSlider ctx={ctx} param={p(`${k}.amount`)} />
  </div>;
}

// ---------------- tuning ----------------
function TuningCard({ ctx, tuning }: { ctx: DeviceContext; tuning: BuiltinTelemetry["tuning"] }) {
  const [dropping, setDropping] = useState(false);
  const apply = (params: Record<string, unknown>) => void cmd("plugin.synth_tuning", { instanceId: ctx.plugin.id, ...params })
    .then(() => ctx.reload()).catch(report);
  const drop = async (event: React.DragEvent) => {
    event.preventDefault(); setDropping(false);
    const file = event.dataTransfer.files[0];
    if (!file) return;
    if (!/\.scl$/i.test(file.name)) { report(new Error("请拖入 Scala 音阶文件（.scl）")); return; }
    apply({ scala: await file.text() });
  };
  const edo = tuning?.name?.match(/^(\d+)-EDO$/)?.[1];
  return <Card title="调律" ctx={ctx}>
    <div className={"synth-tuning" + (dropping ? " dropping" : "")} onDragOver={(event) => { event.preventDefault(); setDropping(true); }}
      onDragLeave={() => setDropping(false)} onDrop={(event) => void drop(event)} title="拖入 Scala 音阶文件（.scl）">
      <strong>{tuning ? tuning.name : "12 平均律"}</strong>
      <small>{tuning ? `${tuning.degrees} 级 · 根音 ${tuning.rootNote} = ${Number(tuning.rootFrequency).toFixed(2)} Hz` : "拖入 .scl 音阶文件或选择等分律"}</small>
    </div>
    <div className="dev-seg" role="group" aria-label="快速调律">
      {[12, 19, 24, 31, 53].map((n) => <button key={n} type="button" aria-pressed={n === 12 ? !tuning : edo === String(n)}
        onClick={() => apply(n === 12 ? { clear: true } : { edo: n })}>{n === 12 ? "12 平均" : `${n}-EDO`}</button>)}
    </div>
  </Card>;
}

// ---------------- FX chain ----------------
const FX_UNITS = { dist: "失真", comp: "多段压缩", eq: "均衡", chorus: "合唱", phaser: "移相", delay: "延迟", reverb: "混响" } as const;
type FxUnit = keyof typeof FX_UNITS;
const DEFAULT_ORDER: FxUnit[] = ["dist", "comp", "eq", "chorus", "phaser", "delay", "reverb"];

/** The processing order as draggable chips (drag one onto another to move it; arrows for the keyboard). */
function FxOrderStrip({ ctx, p, order, changed }: { ctx: DeviceContext; p: Lookup; order: FxUnit[]; changed: () => void }) {
  const [dragging, setDragging] = useState<number | null>(null);
  const save = (next: FxUnit[]) => void cmd("plugin.synth_fx_order", { instanceId: ctx.plugin.id, order: next })
    .then(changed).catch(report);
  const move = (from: number, to: number) => {
    if (from === to || to < 0 || to >= order.length) return;
    const next = [...order];
    const [unit] = next.splice(from, 1);
    next.splice(to, 0, unit);
    save(next);
  };
  return <div className="synth-fx-order" role="list" aria-label="效果顺序（拖动排序）">
    <span className="synth-fx-order-label">信号顺序</span>
    {order.map((unit, index) => {
      const on = valueOf(p(`${unit}.on`)) >= .5;
      return <span key={unit} role="listitem" className={"synth-fx-chip" + (on ? " on" : "") + (dragging === index ? " dragging" : "")}
        draggable onDragStart={(event) => { setDragging(index); event.dataTransfer.effectAllowed = "move"; event.dataTransfer.setData("text/plain", unit); }}
        onDragEnd={() => setDragging(null)} onDragOver={(event) => { if (dragging !== null) event.preventDefault(); }}
        onDrop={(event) => { event.preventDefault(); if (dragging !== null) move(dragging, index); setDragging(null); }}
        title="拖动改变处理顺序">
        <I.Grip size={10} />
        <button type="button" className="synth-fx-step" aria-label={`${FX_UNITS[unit]} 前移`} disabled={index === 0} onClick={() => move(index, index - 1)}>‹</button>
        <b>{index + 1}</b>{FX_UNITS[unit]}
        <button type="button" className="synth-fx-step" aria-label={`${FX_UNITS[unit]} 后移`} disabled={index === order.length - 1} onClick={() => move(index, index + 1)}>›</button>
        {index < order.length - 1 && <i className="synth-fx-arrow" aria-hidden>→</i>}
      </span>;
    })}
    {order.join() !== DEFAULT_ORDER.join() && <button type="button" className="btn flat small" onClick={() => void cmd("plugin.synth_fx_order",
      { instanceId: ctx.plugin.id, reset: true }).then(changed).catch(report)}>恢复默认顺序</button>}
  </div>;
}

function EqCard({ ctx, p, big }: { ctx: DeviceContext; p: Lookup; big?: boolean }) {
  const v = (id: string, fallback: number) => valueOf(p(`eq.${id}`), fallback);
  const eq = { lowFreq: v("lowFreq", 120), lowGain: v("lowGain", 0), midFreq: v("midFreq", 1000), midGain: v("midGain", 0), midQ: v("midQ", .9),
    highFreq: v("highFreq", 6000), highGain: v("highGain", 0) };
  const canvas = useCanvas(plot((g, w, h) => {
    const colour = toneHex(g, "filter");
    const x = (f: number) => logPosition(f, 20, 20000) * w, y = (db: number) => h / 2 - db / 20 * (h / 2 - 4);
    for (const f of [100, 1000, 10000]) { g.strokeStyle = paint(g, "--dev-grid"); g.beginPath(); g.moveTo(Math.round(x(f)) + .5, 0); g.lineTo(Math.round(x(f)) + .5, h); g.stroke(); }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(0, Math.round(y(0)) + .5); g.lineTo(w, Math.round(y(0)) + .5); g.stroke();
    const points = Array.from({ length: 161 }, (_, i): [number, number] => { const f = logValue(i / 160, 20, 20000); return [x(f), y(eqResponseDb(eq, f))]; });
    if (tracePath(g, points)) { glowStroke(g, colour); g.lineTo(w, y(0)); g.lineTo(0, y(0)); g.closePath(); fadeFill(g, colour, 0, h, .25); }
    axes(g, w, h, [100, 1000, 10000].map(x));
    for (const [f, gain] of [[eq.lowFreq, eq.lowGain], [eq.midFreq, eq.midGain], [eq.highFreq, eq.highGain]] as const) {
      if (figure(g)) marker(g, x(f), y(gain / (f === eq.midFreq ? 1 : 2)), colour);
      else { g.fillStyle = colour; g.beginPath(); g.arc(x(f), y(gain / (f === eq.midFreq ? 1 : 2)), 3.5, 0, Math.PI * 2); g.fill(); }
    }
  }), { signature: () => Object.values(eq) });
  return <Card title="均衡" on={p("eq.on")} ctx={ctx} tone="filter" className={"fx-unit eq" + (big ? " big" : "")}>
    <div className="dev-display synth-fx-display" aria-label="均衡响应"><canvas ref={canvas} /></div>
    <Knobs>
      <DeviceKnob ctx={ctx} param={p("eq.lowFreq")} label="低频" size="s" scale="log" />
      <DeviceKnob ctx={ctx} param={p("eq.lowGain")} label="低增益" size="s" bipolar />
      <DeviceKnob ctx={ctx} param={p("eq.midFreq")} label="中频" size="s" scale="log" />
      <DeviceKnob ctx={ctx} param={p("eq.midGain")} label="中增益" size="s" bipolar />
      <DeviceKnob ctx={ctx} param={p("eq.midQ")} label="中频 Q" size="s" scale="log" />
      <DeviceKnob ctx={ctx} param={p("eq.highFreq")} label="高频" size="s" scale="log" />
      <DeviceKnob ctx={ctx} param={p("eq.highGain")} label="高增益" size="s" bipolar />
    </Knobs>
  </Card>;
}

function CompressorCard({ ctx, p, big }: { ctx: DeviceContext; p: Lookup; big?: boolean }) {
  const up = valueOf(p("comp.upward"), .7), down = valueOf(p("comp.downward"), 1), depth = valueOf(p("comp.depth"), .7);
  const canvas = useCanvas(plot((g, w, h) => {
    const colour = toneHex(g, "fx");
    const X = (db: number) => (db + 72) / 72 * w, Y = (db: number) => h - (db + 72) / 72 * h;
    for (const db of [-24, -36]) {
      g.strokeStyle = paint(g, "--dev-grid-strong"); g.setLineDash([2, 3]);
      g.beginPath(); g.moveTo(X(db), 0); g.lineTo(X(db), h); g.stroke(); g.setLineDash([]);
    }
    if (figure(g)) guide(g, 0, h, w, 0, paint(g, "--dev-ink"), .35);  // identity: output = input
    else { g.strokeStyle = paint(g, "--dev-grid"); g.beginPath(); g.moveTo(0, h); g.lineTo(w, 0); g.stroke(); }
    const points = Array.from({ length: 145 }, (_, i): [number, number] => { const input = -72 + i * .5; return [X(input), Y(Math.max(-72, Math.min(0, ottCurveDb(input, up, down, depth))))]; });
    if (tracePath(g, points)) glowStroke(g, colour);
    axes(g, w, h);
    label(g, "输入 →", w - 4, h - 4, "right"); label(g, "下压", X(-24) + 4, 11); label(g, "上压", X(-36) - 4, 11, "right");
  }), { signature: () => [up, down, depth] });
  return <Card title="多段压缩" on={p("comp.on")} ctx={ctx} tone="fx" className={"fx-unit comp" + (big ? " big" : "")}>
    <div className="dev-display synth-fx-display" aria-label="三段压缩的静态曲线（单段）"><canvas ref={canvas} /></div>
    <Knobs>
      <DeviceKnob ctx={ctx} param={p("comp.depth")} label="深度" size="s" />
      <DeviceKnob ctx={ctx} param={p("comp.upward")} label="上压" size="s" />
      <DeviceKnob ctx={ctx} param={p("comp.downward")} label="下压" size="s" />
      <DeviceKnob ctx={ctx} param={p("comp.time")} label="时间" size="s" scale="log" />
      <DeviceKnob ctx={ctx} param={p("comp.gain")} label="输出" size="s" bipolar />
    </Knobs>
  </Card>;
}

function FxUnitCard({ unit, ctx, p, big }: { unit: FxUnit; ctx: DeviceContext; p: Lookup; big?: boolean }) {
  if (unit === "eq") return <EqCard ctx={ctx} p={p} big={big} />;
  if (unit === "comp") return <CompressorCard ctx={ctx} p={p} big={big} />;
  const knob = (id: string, label: string, scale?: "log") => <DeviceKnob ctx={ctx} param={p(`${unit}.${id}`)} label={label} size="s" scale={scale} />;
  const className = "fx-unit " + unit + (big ? " big" : "");
  if (unit === "dist") return <Card title="失真" on={p("dist.on")} ctx={ctx} className={className} extra={<Choice ctx={ctx} param={p("dist.type")} narrow />}>
    <Knobs>{knob("drive", "驱动")}{knob("mix", "混合")}</Knobs></Card>;
  if (unit === "chorus") return <Card title="合唱" on={p("chorus.on")} ctx={ctx} className={className}>
    <Knobs>{knob("rate", "速率", "log")}{knob("depth", "深度")}{knob("mix", "混合")}</Knobs></Card>;
  if (unit === "phaser") return <Card title="移相" on={p("phaser.on")} ctx={ctx} className={className}>
    <Knobs>{knob("rate", "速率", "log")}{knob("depth", "深度")}{knob("feedback", "反馈")}{knob("mix", "混合")}</Knobs></Card>;
  if (unit === "delay") return <Card title="延迟" on={p("delay.on")} ctx={ctx} className={className}
    extra={<><Toggle ctx={ctx} param={p("delay.sync")} label="同步" /><Toggle ctx={ctx} param={p("delay.pingPong")} label="乒乓" /></>}>
    <div className="synth-row">{valueOf(p("delay.sync")) >= .5 ? <Choice ctx={ctx} param={p("delay.division")} label="节拍" />
      : knob("time", "时间", "log")}</div>
    <Knobs>{knob("feedback", "反馈")}{knob("tone", "音色", "log")}{knob("mix", "混合")}</Knobs></Card>;
  return <Card title="混响" on={p("reverb.on")} ctx={ctx} className={className}>
    <Knobs>{knob("size", "大小")}{knob("decay", "衰减", "log")}{knob("damping", "阻尼")}{knob("mix", "混合")}</Knobs></Card>;
}

function FxPage({ ctx, p, telemetry, refresh, big }: { ctx: DeviceContext; p: Lookup; telemetry: BuiltinTelemetry; refresh: () => void; big?: boolean }) {
  const order = ((telemetry.fxOrder?.length === 7 ? telemetry.fxOrder : DEFAULT_ORDER) as FxUnit[]).filter((unit) => unit in FX_UNITS);
  return <div className={"synth-fx" + (big ? " big" : "")}>
    <FxOrderStrip ctx={ctx} p={p} order={order} changed={() => { refresh(); void ctx.reload(); }} />
    <div className="synth-fx-units">{order.map((unit) => <FxUnitCard key={unit} unit={unit} ctx={ctx} p={p} big={big} />)}</div>
  </div>;
}

// ---------------- FX rack (window) ----------------
// Like Vital's effects page and Serum's FX rack: the units are full-width rows stacked in processing order (top to
// bottom), each with its own small display and its knobs; drag a row by its grip (or use ▲▼) to reorder.
const softClip = (type: number, x: number) => type === 1 ? Math.max(-1, Math.min(1, x)) : type === 2 ? Math.sin(x * Math.PI / 2)
  : type === 3 ? Math.tanh(x + .2) - Math.tanh(.2) : Math.tanh(x);
function fxDisplay(unit: FxUnit, v: (id: string, fallback: number) => number) {
  const draw = fxPlot(unit, v);
  // In the window the plot sits right of the panel letter, like a figure panel with its label outside the axes.
  return (g: CanvasRenderingContext2D, w: number, h: number) => {
    const inset = figure(g) ? 18 : 0;
    g.save(); g.translate(inset, 0); draw(g, w - inset, h); g.restore();
  };
}
function fxPlot(unit: FxUnit, v: (id: string, fallback: number) => number) {
  return (g: CanvasRenderingContext2D, w: number, h: number) => {
    const colour = paint(g, unit === "eq" ? "--synth-filter" : unit === "reverb" || unit === "delay" ? "--synth-b" : "--synth-fx");
    const grid = paint(g, "--dev-grid"), strong = paint(g, "--dev-grid-strong");
    const line = (points: [number, number][], fill = true, base = h) => {
      if (!tracePath(g, points)) return;
      glowStroke(g, colour);
      if (fill) { g.lineTo(points[points.length - 1][0], base); g.lineTo(points[0][0], base); g.closePath(); fadeFill(g, colour, 0, h, .25); }
    };
    g.strokeStyle = grid; g.lineWidth = 1;
    for (let i = 1; i < 4; i++) { g.beginPath(); g.moveTo(Math.round(w * i / 4) + .5, 0); g.lineTo(Math.round(w * i / 4) + .5, h); g.stroke(); }
    g.strokeStyle = strong; g.beginPath(); g.moveTo(0, Math.round(h / 2) + .5); g.lineTo(w, Math.round(h / 2) + .5); g.stroke();
    const printed = figure(g);
    // Transfer curves get the identity diagonal; time and frequency plots get axes.
    if (printed && unit === "dist") guide(g, 0, h - 5, w, 5, paint(g, "--dev-ink"), .35);
    else if (printed && unit === "comp") guide(g, 0, h, w, 0, paint(g, "--dev-ink"), .35);
    if (printed && unit !== "dist" && unit !== "chorus") axes(g, w, h);
    if (printed && unit === "delay") {
      // Echo taps as stems (lollipops); ping-pong taps on the other side are open circles.
      const feedback = v("delay.feedback", .35), pingPong = v("delay.pingPong", 1) >= .5;
      for (let n = 0; n < 9; n++) {
        const level = n === 0 ? 1 : feedback ** n, x = 8 + n * (w - 18) / 8, top = h - 2 - level * (h - 12);
        g.save(); g.setLineDash([]); g.strokeStyle = colour; g.lineWidth = 1.2; g.globalAlpha = .4 + .6 * level;
        g.beginPath(); g.moveTo(x, h - 1); g.lineTo(x, top); g.stroke(); g.restore();
        marker(g, x, top, colour, { r: 2.6, solid: !(pingPong && n % 2) });
      }
      return;
    }
    if (unit === "dist") {
      const type = Math.round(v("dist.type", 0)), gain = 10 ** (v("dist.drive", 12) / 20), mix = v("dist.mix", 1), comp = gain ** -.4;
      line(Array.from({ length: 121 }, (_, i): [number, number] => {
        const x = i / 60 - 1;
        let y = type >= 4 ? (type === 4 ? Math.round(x * 2 ** (16 - v("dist.drive", 12) / 36 * 14) ) / 2 ** (16 - v("dist.drive", 12) / 36 * 14) : x)
          : softClip(type, x * gain) * comp;
        y = x + mix * (y - x);
        return [i / 120 * w, h / 2 - y * (h / 2 - 5)];
      }), false);
    } else if (unit === "comp") {
      const up = v("comp.upward", .7), down = v("comp.downward", 1), depth = v("comp.depth", .7);
      g.setLineDash([2, 3]); g.strokeStyle = strong;
      for (const db of [-24, -36]) { const x = (db + 72) / 72 * w; g.beginPath(); g.moveTo(x, 0); g.lineTo(x, h); g.stroke(); }
      g.setLineDash([]);
      line(Array.from({ length: 145 }, (_, i): [number, number] => { const input = -72 + i * .5;
        return [(input + 72) / 72 * w, h - (Math.max(-72, Math.min(0, ottCurveDb(input, up, down, depth))) + 72) / 72 * h]; }), false);
    } else if (unit === "eq") {
      const eq = { lowFreq: v("eq.lowFreq", 120), lowGain: v("eq.lowGain", 0), midFreq: v("eq.midFreq", 1000), midGain: v("eq.midGain", 0),
        midQ: v("eq.midQ", .9), highFreq: v("eq.highFreq", 6000), highGain: v("eq.highGain", 0) };
      line(Array.from({ length: 161 }, (_, i): [number, number] => { const f = logValue(i / 160, 20, 20000);
        return [i / 160 * w, h / 2 - eqResponseDb(eq, f) / 20 * (h / 2 - 4)]; }), true, h / 2);
    } else if (unit === "chorus" || unit === "phaser") {
      if (unit === "chorus") {
        const depth = v("chorus.depth", .5);
        for (const [offset, alpha] of [[0, 1], [.25, .55]] as const) {
          g.globalAlpha = alpha;
          line(Array.from({ length: 121 }, (_, i): [number, number] => [i / 120 * w, h / 2 - Math.sin(2 * Math.PI * (i / 120 * 2 + offset)) * depth * (h / 2 - 6)]), false);
        }
        g.globalAlpha = 1;
      } else {
        const depth = v("phaser.depth", .6), mix = v("phaser.mix", .5), f0 = 150 * 2 ** (depth * 3.5);
        line(Array.from({ length: 161 }, (_, i): [number, number] => {
          const f = logValue(i / 160, 20, 20000), phase = 6 * -2 * Math.atan(f / f0);
          const re = 1 - mix + mix * Math.cos(phase), im = mix * Math.sin(phase);
          return [i / 160 * w, 6 + (1 - Math.hypot(re, im)) * (h - 12)];
        }), true, 0);
      }
    } else if (unit === "delay") {
      const feedback = v("delay.feedback", .35), pingPong = v("delay.pingPong", 1) >= .5;
      g.fillStyle = colour;
      for (let n = 0; n < 9; n++) {
        const level = n === 0 ? 1 : feedback ** n, x = 8 + n * (w - 16) / 8, top = h - 6 - level * (h - 14);
        g.globalAlpha = .35 + .65 * level;
        g.fillRect(x - 3, pingPong && n % 2 ? (h + top) / 2 : top, 6, pingPong && n % 2 ? (h - 6 - top) / 2 : h - 6 - top);
      }
      g.globalAlpha = 1;
    } else {
      const decay = v("reverb.decay", 2.5), size = v("reverb.size", .6), seconds = Math.max(4, decay * 1.6);
      line(Array.from({ length: 161 }, (_, i): [number, number] => {
        const t = i / 160 * seconds, attack = Math.min(1, t / (.02 + size * .08));
        return [i / 160 * w, h - 4 - attack * 10 ** (-3 * t / decay) * (h - 10)];
      }));
    }
  };
}

function FxDisplay({ unit, p }: { unit: FxUnit; p: Lookup }) {
  const v = (id: string, fallback: number) => valueOf(p(id), fallback);
  const ids = { dist: ["dist.type", "dist.drive", "dist.mix"], comp: ["comp.upward", "comp.downward", "comp.depth"],
    eq: ["eq.lowFreq", "eq.lowGain", "eq.midFreq", "eq.midGain", "eq.midQ", "eq.highFreq", "eq.highGain"],
    chorus: ["chorus.depth"], phaser: ["phaser.depth", "phaser.mix"], delay: ["delay.feedback", "delay.pingPong"],
    reverb: ["reverb.decay", "reverb.size"] }[unit];
  const canvas = useCanvas(plot(fxDisplay(unit, v)), { signature: () => ids.map((id) => v(id, 0)) });
  return <div className="dev-display synth-fx-row-display" aria-label={`${FX_UNITS[unit]} 显示`}><canvas ref={canvas} /></div>;
}

function FxRowControls({ unit, ctx, p }: { unit: FxUnit; ctx: DeviceContext; p: Lookup }) {
  const knob = (id: string, label: string, extra?: { scale?: "log"; bipolar?: boolean }) =>
    <DeviceKnob ctx={ctx} param={p(`${unit}.${id}`)} label={label} size="m" {...extra} />;
  if (unit === "dist") return <><Choice ctx={ctx} param={p("dist.type")} label="类型" />{knob("drive", "驱动")}{knob("mix", "混合")}</>;
  if (unit === "comp") return <>{knob("depth", "深度")}{knob("upward", "上压")}{knob("downward", "下压")}{knob("time", "时间", { scale: "log" })}{knob("gain", "输出", { bipolar: true })}</>;
  if (unit === "eq") return <>{knob("lowFreq", "低频", { scale: "log" })}{knob("lowGain", "低增益", { bipolar: true })}{knob("midFreq", "中频", { scale: "log" })}
    {knob("midGain", "中增益", { bipolar: true })}{knob("midQ", "中频 Q", { scale: "log" })}{knob("highFreq", "高频", { scale: "log" })}{knob("highGain", "高增益", { bipolar: true })}</>;
  if (unit === "chorus") return <>{knob("rate", "速率", { scale: "log" })}{knob("depth", "深度")}{knob("mix", "混合")}</>;
  if (unit === "phaser") return <>{knob("rate", "速率", { scale: "log" })}{knob("depth", "深度")}{knob("feedback", "反馈")}{knob("mix", "混合")}</>;
  if (unit === "delay") return <><Toggle ctx={ctx} param={p("delay.sync")} label="同步" /><Toggle ctx={ctx} param={p("delay.pingPong")} label="乒乓" />
    {valueOf(p("delay.sync")) >= .5 ? <Choice ctx={ctx} param={p("delay.division")} label="节拍" /> : knob("time", "时间", { scale: "log" })}
    {knob("feedback", "反馈")}{knob("tone", "音色", { scale: "log" })}{knob("mix", "混合")}</>;
  return <>{knob("size", "大小")}{knob("decay", "衰减", { scale: "log" })}{knob("damping", "阻尼")}{knob("mix", "混合")}</>;
}

function FxRack({ ctx, p, telemetry, refresh }: { ctx: DeviceContext; p: Lookup; telemetry: BuiltinTelemetry; refresh: () => void }) {
  const order = ((telemetry.fxOrder?.length === 7 ? telemetry.fxOrder : DEFAULT_ORDER) as FxUnit[]).filter((unit) => unit in FX_UNITS);
  const [dragging, setDragging] = useState<number | null>(null);
  const save = (next: FxUnit[] | null) => void cmd("plugin.synth_fx_order", next ? { instanceId: ctx.plugin.id, order: next } : { instanceId: ctx.plugin.id, reset: true })
    .then(() => { refresh(); void ctx.reload(); }).catch(report);
  const move = (from: number, to: number) => {
    if (from === to || to < 0 || to >= order.length) return;
    const next = [...order];
    const [unit] = next.splice(from, 1);
    next.splice(to, 0, unit);
    save(next);
  };
  return <div className="synth-fx-rack" role="list" aria-label="效果架：从上到下依次处理，拖动排序">
    {order.map((unit, index) => {
      const on = p(`${unit}.on`);
      return <section key={unit} role="listitem" className={"synth-fx-row" + (valueOf(on) >= .5 ? " on" : " off") + (dragging === index ? " dragging" : "")}
        onDragOver={(event) => { if (dragging !== null) event.preventDefault(); }}
        onDrop={(event) => { event.preventDefault(); if (dragging !== null) move(dragging, index); setDragging(null); }}>
        <div className="synth-fx-row-head">
          <span className="synth-fx-grip" draggable title="拖动改变处理顺序"
            onDragStart={(event) => { setDragging(index); event.dataTransfer.effectAllowed = "move"; event.dataTransfer.setData("text/plain", unit); }}
            onDragEnd={() => setDragging(null)}><I.Grip size={12} /></span>
          <b className="synth-fx-index">{index + 1}</b>
          <Toggle ctx={ctx} param={on} label={FX_UNITS[unit]} />
          <span className="synth-fx-steps">
            <button type="button" aria-label={`${FX_UNITS[unit]} 上移`} disabled={index === 0} onClick={() => move(index, index - 1)}>▲</button>
            <button type="button" aria-label={`${FX_UNITS[unit]} 下移`} disabled={index === order.length - 1} onClick={() => move(index, index + 1)}>▼</button>
          </span>
        </div>
        <FxDisplay unit={unit} p={p} />
        <div className="synth-fx-row-controls"><FxRowControls unit={unit} ctx={ctx} p={p} /></div>
      </section>;
    })}
    {order.join() !== DEFAULT_ORDER.join() && <button type="button" className="synth-tool synth-fx-reset" onClick={() => save(null)}>恢复默认顺序</button>}
  </div>;
}

// ---------------- velocity / note curves and arpeggiator ----------------
/** Velocity and key curves (Serum 2's VELO / NOTE): the response each one feeds the 力度 / 音符 sources and the level. */
function VelocityCard({ ctx, p }: { ctx: DeviceContext; p: Lookup }) {
  const velocityBend = valueOf(p("velocityCurve")), noteBend = valueOf(p("noteCurve")), sensitivity = valueOf(p("velocity"), .5);
  const curve = (x: number, c: number) => { const m = Math.pow(Math.abs(x), Math.pow(2, c * 2)); return x < 0 ? -m : m; };
  const canvas = useCanvas(plot((g, w, h) => {
    const half = w / 2 - 6, ink = paint(g, "--dev-ink");
    for (const [x0, c, bipolar] of [[0, velocityBend, false], [w / 2 + 6, noteBend, true]] as const) {
      g.save(); g.translate(x0, 0);
      const X = (t: number) => 18 + t * (half - 22), Y = (v: number) => bipolar ? h / 2 - v * (h / 2 - 6) : h - 4 - v * (h - 10);
      guide(g, X(0), Y(bipolar ? -1 : 0), X(1), Y(1), ink, .3);
      const points = Array.from({ length: 49 }, (_, i): [number, number] => { const t = i / 48; return [X(t), Y(curve(bipolar ? t * 2 - 1 : t, c))]; });
      if (tracePath(g, points)) glowStroke(g, toneHex(g, bipolar ? "lfo" : "env"), 2);
      axes(g, half - 4, h, [], 18);
      label(g, bipolar ? "音符" : "力度", 22, 12);  // top-left of each half: the curves rise to the right
      g.restore();
    }
  }), { signature: () => [velocityBend, noteBend, sensitivity] });
  return <Card title="力度 / 音符曲线" ctx={ctx} className="velocity-curves">
    <div className="dev-display synth-curves"><canvas ref={canvas} /></div>
    <Knobs>
      <DeviceKnob ctx={ctx} param={p("velocity")} label="力度灵敏" size="s" color={toneVar("env")} />
      <DeviceKnob ctx={ctx} param={p("velocityCurve")} label="力度曲线" size="s" bipolar color={toneVar("env")} />
      <DeviceKnob ctx={ctx} param={p("noteCurve")} label="音符曲线" size="s" bipolar color={toneVar("lfo")} />
    </Knobs>
  </Card>;
}

/** Arpeggiator: plays the held keys in a pattern, in time with the project (or its own clock when stopped). */
function ArpCard({ ctx, p, note }: { ctx: DeviceContext; p: Lookup; note?: number }) {
  const on = valueOf(p("arp.on")) >= .5;
  const playing = on && note !== undefined && note >= 0 ? `${NOTE_NAMES[note % 12]}${Math.floor(note / 12) - 1}` : "—";
  return <Card title="琶音器" on={p("arp.on")} ctx={ctx} className="arp"
    extra={<span className="synth-arp-note" aria-live="off" title="琶音器正在弹的音">{playing}</span>}>
    <div className="synth-row">
      <Choice ctx={ctx} param={p("arp.mode")} label="模式" />
      <Choice ctx={ctx} param={p("arp.rate")} label="速率" narrow />
      <Toggle ctx={ctx} param={p("arp.latch")} label="保持" />
    </div>
    <Knobs>
      <DeviceKnob ctx={ctx} param={p("arp.octaves")} label="八度" size="s" />
      <DeviceKnob ctx={ctx} param={p("arp.gate")} label="时值" size="s" />
      <DeviceKnob ctx={ctx} param={p("arp.swing")} label="摇摆" size="s" />
    </Knobs>
  </Card>;
}

// ---------------- global page (window) ----------------
function GlobalPage({ ctx, p, telemetry }: { ctx: DeviceContext; p: Lookup; telemetry: BuiltinTelemetry }) {
  const voices = telemetry.voices ?? 0, peak = telemetry.peak ?? 0;
  const peakDb = peak > 0 ? 20 * Math.log10(peak) : -120;
  const leds = 24, lit = Math.round(Math.max(0, Math.min(1, (peakDb + 48) / 54)) * leds);
  const knob = (id: string, label: string, bipolar?: boolean) => <DeviceKnob ctx={ctx} param={p(id)} label={label} size="m" bipolar={bipolar} />;
  return <div className="synth-global">
    <Card title="发声" ctx={ctx} className="global-voice">
      <div className="synth-global-row"><span>模式</span><Segmented ctx={ctx} param={p("voiceMode")} /></div>
      <div className="synth-global-row"><span>滑音</span><Segmented ctx={ctx} param={p("glideMode")} /></div>
      <div className="synth-global-row"><span>MPE</span><Toggle ctx={ctx} param={p("mpe")} label={valueOf(p("mpe")) >= .5 ? "已开启" : "关闭"} /></div>
      <div className="synth-global-knobs">
        {knob("polyphony", "复音数")}{knob("glide", "滑音")}{knob("glideCurve", "滑音曲线", true)}
        {knob("bendRange", "弯音范围")}{knob("transpose", "移调", true)}{knob("mpeBendRange", "MPE 弯音")}
      </div>
    </Card>
    <div className="synth-global-stack">
      <VelocityCard ctx={ctx} p={p} />
      <ArpCard ctx={ctx} p={p} note={telemetry.arpNote} />
    </div>
    <TuningCard ctx={ctx} tuning={telemetry.tuning} />
    <Card title="输出" ctx={ctx} className="global-output">
      <div className="synth-global-output">
        <DeviceKnob ctx={ctx} param={p("master")} label="主音量" size="l" />
        <div className="synth-global-meter" role="meter" aria-label="输出峰值" aria-valuemin={-48} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
          {Array.from({ length: leds }, (_, i) => <i key={i} className={leds - 1 - i < lit ? (leds - 1 - i >= leds - 3 ? "on hot" : leds - 1 - i >= leds - 6 ? "on warm" : "on") : ""} />)}
        </div>
        <div className="synth-global-readouts">
          <Readout label="峰值" value={formatDb(peakDb)} unit="dB" tone={peak >= 1 ? "over" : peak > .7 ? "warn" : "ok"} />
          <Readout label="发声数" value={String(voices)} />
        </div>
      </div>
      <div className="synth-global-row"><span>音质</span><Segmented ctx={ctx} param={p("quality")} labels={["标准", "高品质 2x"]} /></div>
      <small className="synth-note">高品质让振荡器、扭曲和滤波器以两倍采样率运行：混叠更少，CPU 约翻倍；切换时正在发声的音符会重新开始。</small>
    </Card>
  </div>;
}

// ---------------- sound design: presets, random, AI match ----------------
const lastPreset = new Map<string, string>();
type PresetEntry = { id: string; category: string; name: string };
function useSynthPresets(plugin: Plugin) {
  const revision = useStore((s) => s.session?.presetLibraryRevision ?? 0);
  const [presets, setPresets] = useState<PresetEntry[]>(() => SYNTH_PRESETS.map(([category, name], i) => ({ id: `factory-${i}`, category, name })));
  useEffect(() => {
    if (!backend.native) return;
    let active = true;
    void backend.request<{ presets: SoundPreset[] }>("preset.list", { includeFactory: true }).then((r) => {
      if (!active || !r.ok || !r.result) return;
      const own = r.result.presets.filter((preset) => preset.kind === "device" && preset.devices[0]?.key === plugin.presetKey);
      setPresets(own.map((preset) => {
        const [category, ...rest] = preset.name.split(" · ");
        return rest.length ? { id: preset.id, category, name: rest.join(" · ") } : { id: preset.id, category: "我的预设", name: preset.name };
      }));
    });
    return () => { active = false; };
  }, [plugin.presetKey, revision]);
  return presets;
}

function PresetBar({ ctx }: { ctx: DeviceContext }) {
  const presets = useSynthPresets(ctx.plugin);
  const [, rerender] = useState(0);
  // Random sounds and matches rename the sound too; the parent re-renders after every reload.
  const current = lastPreset.get(ctx.plugin.id) ?? "初始化";
  const index = presets.findIndex((preset) => `${preset.category} · ${preset.name}` === current || preset.name === current);
  const load = async (preset: PresetEntry) => {
    if (!backend.native) { useStore.getState().toast(`预览：在桌面程序中载入 ${preset.name}`); }
    else if (!await cmd("preset.apply", { presetId: preset.id, instanceId: ctx.plugin.id })) return;
    lastPreset.set(ctx.plugin.id, preset.name);
    rerender((n) => n + 1);
    await ctx.reload();
  };
  const step = (delta: number) => { if (presets.length) void load(presets[((index < 0 ? 0 : index + delta) + presets.length) % presets.length]); };
  const browse = (event: React.MouseEvent) => {
    const items: MenuItem[] = [];
    let category = "";
    for (const preset of presets) {
      if (preset.category !== category) { if (items.length) items.push({ sep: true }); category = preset.category; items.push({ header: category } as MenuItem); }
      items.push({ label: preset.name, checked: preset.name === current, action: () => void load(preset) });
    }
    const rect = (event.currentTarget as HTMLElement).getBoundingClientRect();
    openMenu({ clientX: rect.left, clientY: rect.bottom + 2 }, items);
  };
  return <div className="synth-preset" role="group" aria-label="音色预设">
    <button type="button" className="synth-preset-step" aria-label="上一个预设" onClick={() => step(-1)}>‹</button>
    <button type="button" className="synth-preset-name" onClick={browse} title="浏览出厂与已保存的音色">
      <small>{index >= 0 ? presets[index].category : "音色"}</small>
      <span>{current}</span>
      <I.Chevron size={11} style={{ transform: "rotate(90deg)" }} />
    </button>
    <button type="button" className="synth-preset-step" aria-label="下一个预设" onClick={() => step(1)}>›</button>
  </div>;
}

const STYLES = [["any", "任意"], ["bass", "贝斯"], ["lead", "主音"], ["pad", "铺底"], ["pluck", "拨弦"], ["keys", "键盘"], ["fx", "音效"]] as const;
async function randomize(ctx: DeviceContext, params: Record<string, unknown>) {
  try {
    await cmd("plugin.synth_randomize", { instanceId: ctx.plugin.id, ...params });
    lastPreset.set(ctx.plugin.id, "随机音色");
    await ctx.reload();
  } catch (error) { report(error); }
}
function randomMenu(ctx: DeviceContext, event: React.MouseEvent) {
  const rect = (event.currentTarget as HTMLElement).getBoundingClientRect();
  openMenu({ clientX: rect.left, clientY: rect.bottom + 2 }, [
    { header: "随机生成（自动平衡音量）" } as MenuItem,
    ...STYLES.map(([style, label]): MenuItem => ({ label: `新的${label === "任意" ? "" : label}音色`, note: style === "any" ? "风格随机" : undefined,
      action: () => void randomize(ctx, { style }) })),
    { sep: true },
    { label: "轻微变化", note: "保留整体，微调参数（25%）", action: () => void randomize(ctx, { amount: .25 }) },
    { label: "只换振荡器", action: () => void randomize(ctx, { groups: ["osc"] }) },
    { label: "只换效果", action: () => void randomize(ctx, { groups: ["fx"] }) },
    { label: "只换调制", action: () => void randomize(ctx, { groups: ["lfo", "matrix"] }) },
  ]);
}

async function startMatch(ctx: DeviceContext, file: File | null, done: () => void) {
  try {
    if (file) {
      if (!isAudioSampleFile(file)) throw new Error("请拖入 WAV、AIFF、FLAC、MP3 或 OGG 音频");
      await withUploadedSample(file, ({ path }) => cmd("plugin.synth_match", { instanceId: ctx.plugin.id, action: "start", path }));
    } else {
      const path = await backend.dialog("import_audio", "选择要模仿的音频（单个音符，最多 3 秒）");
      if (!path) return;
      await cmd("plugin.synth_match", { instanceId: ctx.plugin.id, action: "start", path });
    }
    done();
  } catch (error) { report(error); }
}

function MatchButton({ ctx, telemetry, refresh }: { ctx: DeviceContext; telemetry: BuiltinTelemetry; refresh: () => void }) {
  const status = telemetry.match;
  const [dropping, setDropping] = useState(false);
  const [seen, setSeen] = useState<string | null>(null);
  const finished = status && !status.running ? `${status.source}:${status.distance}:${status.applied}` : null;
  useEffect(() => {
    if (!finished || finished === seen || !status) return;
    setSeen(finished);
    if (status.applied) { lastPreset.set(ctx.plugin.id, `匹配：${status.source}`); void ctx.reload(); }
  }, [finished]);
  const running = !!status?.running;
  const label = running ? `匹配中 ${Math.round((status?.progress ?? 0) * 100)}%` : "AI 匹配";
  const title = status?.error ? `上次匹配失败：${status.error}` : status && !status.running && status.startDistance !== undefined
    ? `上次：${status.source} · 距离 ${status.startDistance.toFixed(1)} → ${status.distance.toFixed(1)}（起点：${status.startedFrom}）`
    : "拖入或选择一段单音录音，自动搜索振荡器、滤波和包络来模仿它";
  return <button type="button" className={"synth-tool" + (running ? " busy" : "") + (dropping ? " dropping" : "")} title={title}
    style={running ? { "--progress": `${(status?.progress ?? 0) * 100}%` } as React.CSSProperties : undefined}
    onClick={() => running ? void cmd("plugin.synth_match", { instanceId: ctx.plugin.id, action: "cancel" }).then(refresh) : void startMatch(ctx, null, refresh)}
    onDragOver={(event) => { if (event.dataTransfer.types.includes("Files")) { event.preventDefault(); setDropping(true); } }}
    onDragLeave={() => setDropping(false)}
    onDrop={(event) => { event.preventDefault(); setDropping(false); const file = event.dataTransfer.files[0]; if (file) void startMatch(ctx, file, refresh); }}>
    <I.Wave size={13} />{label}{running && <small>点击取消</small>}
  </button>;
}

const NOTE_LETTERS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
/** Live output on the preset LCD, like the oscilloscope on a hardware synth's screen. The engine sends about two
 *  cycles of the output starting at the same rising zero crossing each time (BuiltinSynth.cpp scopeTrace), so a
 *  held note stands still and a sweep or LFO visibly reshapes it; the detected pitch is printed in the corner. */
function Scope({ trace, hz }: { trace?: number[]; hz?: number }) {
  const canvas = useCanvas(plot((g, w, h) => {
    // A printed strip on top for the pitch, the trace below it.
    const ink = paint(g, "--dev-ink"), top = 13, half = (h - top - 2) / 2, centre = top + half, mid = Math.round(centre) + .5;
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(0, mid); g.lineTo(w, mid); g.stroke();
    g.strokeStyle = paint(g, "--dev-grid");
    for (const f of [.25, .5, .75]) { g.beginPath(); g.moveTo(Math.round(f * w) + .5, top); g.lineTo(Math.round(f * w) + .5, h - 2); g.stroke(); }
    const values = trace ?? [];
    // Quiet signals are magnified up to 10 dB so a soft pad still shows its shape; louder ones are drawn true to level.
    const peak = values.reduce((m, v) => Math.max(m, Math.abs(v)), 0), gain = (half - 1) / Math.max(.3, peak);
    const points: [number, number][] = values.length > 1
      ? values.map((v, i) => [2 + i / (values.length - 1) * (w - 4), Math.max(top, Math.min(h - 1.5, centre - v * gain))])
      : [[2, centre], [w - 2, centre]];
    if (tracePath(g, points)) glowStroke(g, ink, 1.9);
    g.font = FONT_AXIS; g.fillStyle = paint(g, "--dev-axis");
    g.fillText("OUT", 2, 9);
    if (hz && hz >= 20 && values.length > 1) {
      const note = Math.round(69 + 12 * Math.log2(hz / 440));
      g.textAlign = "right";
      g.fillText(`${NOTE_LETTERS[(note % 12 + 12) % 12]}${Math.floor(note / 12) - 1} · ${hz < 1000 ? hz.toFixed(1) : (hz / 1000).toFixed(2) + "k"} Hz`, w - 3, 9);
      g.textAlign = "left";
    }
  }), { signature: () => [trace, hz] });
  return <div className="dev-display synth-scope" role="img" aria-label="输出波形（实时）"><canvas ref={canvas} /></div>;
}

/** Top bar of the synth window: brand plate, the amber preset screen (with voices and level), tools, macros, output. */
function SynthHeader({ ctx, p, telemetry, refresh }: { ctx: DeviceContext; p: Lookup; telemetry: BuiltinTelemetry; refresh: () => void }) {
  const voices = telemetry.voices ?? 0, peak = telemetry.peak ?? 0;
  const peakDb = peak > 0 ? 20 * Math.log10(peak) : -120;
  const leds = 14, lit = Math.round(Math.max(0, Math.min(1, (peakDb + 48) / 54)) * leds);
  return <div className="synth-top">
    <div className="synth-brand" aria-hidden>
      <b>AFM</b><span>SYNTHESIZER</span>
      <i className="synth-stripes"><em /><em /><em /></i>
    </div>
    <div className="synth-screen">
      <PresetBar ctx={ctx} />
      <div className="synth-screen-status" aria-live="off">
        <span>发声 <b>{voices}</b></span>
        <span className="synth-leds" role="meter" aria-label="输出峰值" aria-valuemin={-48} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
          {Array.from({ length: leds }, (_, i) => <i key={i} className={i < lit ? (i >= leds - 2 ? "on hot" : i >= leds - 4 ? "on warm" : "on") : ""} />)}
        </span>
        <span><b>{formatDb(peakDb)}</b> dB</span>
      </div>
      <Scope trace={telemetry.scope} hz={telemetry.scopeHz} />
    </div>
    <div className="synth-tools">
      <button type="button" className="synth-tool" onClick={(event) => randomMenu(ctx, event)} title="受约束的随机音色：选择风格或只换一部分">
        <I.Sparkle size={13} />随机<I.Chevron size={10} style={{ transform: "rotate(90deg)" }} />
      </button>
      <MatchButton ctx={ctx} telemetry={telemetry} refresh={refresh} />
      <div className="synth-history" role="group" aria-label="撤销与重做">
        <button type="button" className="synth-tool" title="撤销 (Ctrl+Z)" onClick={() => void cmd("edit.undo", { steps: 1 }).then(() => ctx.reload()).catch(report)}>
          <I.Undo size={12} />撤销</button>
        <button type="button" className="synth-tool" title="重做 (Ctrl+Shift+Z)" onClick={() => void cmd("edit.redo", { steps: 1 }).then(() => ctx.reload()).catch(report)}>
          <I.Redo size={12} />重做</button>
      </div>
    </div>
    <div className="synth-macros" role="group" aria-label="宏">
      {MACROS.map((m) => <DeviceKnob key={m} ctx={ctx} param={p(`macro${m}`)} label={`宏 ${m}`} size="s" />)}
    </div>
    <div className="synth-quality" title="高品质：振荡器、扭曲和滤波器以两倍采样率运行，混叠更少，CPU 约翻倍">
      <span>音质</span><Segmented ctx={ctx} param={p("quality")} labels={["标准", "高品质"]} vertical />
    </div>
    <DeviceKnob ctx={ctx} param={p("master")} label="主音量" size="l" />
  </div>;
}

// ---------------- keyboard ----------------
const BLACK = new Set([1, 3, 6, 8, 10]);
const NOTE_NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];

/** Ribbed performance wheel. value 0..1 (mod) or -1..1 (bend, springs back to the centre on release). */
function Wheel({ label, value, bipolar, onChange }: { label: string; value: number; bipolar?: boolean; onChange: (value: number) => void }) {
  const travel = 64;  // px of drag from end to end
  const position = bipolar ? (value + 1) / 2 : value;  // 0 bottom .. 1 top
  const grab = (event: React.PointerEvent<HTMLDivElement>) => {
    if (event.button !== 0) return;
    event.preventDefault();
    const start = value;
    dragPointer(event, (_dx, dy) => {
      const span = bipolar ? 2 : 1;
      onChange(Math.max(bipolar ? -1 : 0, Math.min(1, start - dy / travel * span)));
    }, () => { if (bipolar) onChange(0); }, () => { if (bipolar) onChange(0); });
  };
  return <div className="synth-wheel" role="slider" aria-label={label} aria-valuemin={bipolar ? -1 : 0} aria-valuemax={1}
    aria-valuenow={Number(value.toFixed(2))} title={`${label}：上下拖动${bipolar ? "（松手回中）" : ""}`}>
    <div className="synth-wheel-slot" onPointerDown={grab} onDoubleClick={() => onChange(0)}>
      <div className="synth-wheel-drum" style={{ backgroundPositionY: `${-position * 40}px` }}>
        <i style={{ top: `${(1 - position) * 78 + 6}%` }} />
      </div>
    </div>
    <span>{label}</span>
  </div>;
}

/** Keyboard with pitch/mod wheels and performance knobs, like a hardware synth. Keys play through the synth's
 *  track (note.preview); higher on a key = softer. Drag across keys to glide; ‹ › move the five-octave range. */
function SynthKeyboard({ ctx, p }: { ctx: DeviceContext; p: Lookup }) {
  const trackId = useStore((s) => s.session?.tracks.find((t) => leafPlugins(t.plugins).some((plugin) => plugin.id === ctx.plugin.id))?.id);
  const [low, setLow] = useState(() => Number(localStorage.getItem("afm.synthKeyboardLow")) || 36);  // C2..C7 by default
  const [held, setHeld] = useState<number | null>(null);
  const [bend, setBend] = useState(0), [wheel, setWheel] = useState(0);
  const octaves = 5;
  const keys = Array.from({ length: octaves * 12 + 1 }, (_, i) => low + i);
  const whites = keys.filter((n) => !BLACK.has(n % 12));
  // Live input goes straight to the host (no session refresh per message).
  const send = (method: string, params: Record<string, unknown>) => void backend.request(method, params);
  const play = (note: number | null, velocity = 100) => {
    if (!trackId) return;
    send("note.preview", { trackId, on: false });
    if (note !== null) send("note.preview", { trackId, on: true, pitch: note, velocity });
    setHeld(note);
  };
  const controls = (values: { bend?: number; modWheel?: number }) => send("plugin.synth_controls", { instanceId: ctx.plugin.id, ...values });
  const velocityAt = (event: React.PointerEvent<HTMLElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    return Math.max(20, Math.min(127, Math.round(30 + 97 * (event.clientY - rect.top) / rect.height)));
  };
  const down = (note: number) => (event: React.PointerEvent<HTMLElement>) => {
    if (event.button !== 0) return;
    event.preventDefault();
    play(note, velocityAt(event));
    const up = () => { play(null); window.removeEventListener("pointerup", up); window.removeEventListener("pointercancel", up); };
    window.addEventListener("pointerup", up); window.addEventListener("pointercancel", up);
  };
  const enter = (note: number) => (event: React.PointerEvent<HTMLElement>) => { if (held !== null && event.buttons & 1 && note !== held) play(note, velocityAt(event)); };
  const shift = (delta: number) => setLow((value) => {
    const next = Math.max(0, Math.min(127 - octaves * 12, value + delta));
    localStorage.setItem("afm.synthKeyboardLow", String(next));
    return next;
  });
  const whiteWidth = 100 / whites.length;
  return <div className="synth-keyboard" aria-label="试音键盘">
    <div className="synth-perform">
      <Wheel label="弯音" value={bend} bipolar onChange={(v) => { setBend(v); controls({ bend: v }); }} />
      <Wheel label="调制" value={wheel} onChange={(v) => { setWheel(v); controls({ modWheel: v }); }} />
      <div className="synth-perform-knobs">
        <DeviceKnob ctx={ctx} param={p("glide")} label="滑音" size="s" />
        <DeviceKnob ctx={ctx} param={p("bendRange")} label="弯音范围" size="s" />
        <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="s" />
        <DeviceKnob ctx={ctx} param={p("transpose")} label="移调" size="s" bipolar />
      </div>
      <div className="synth-octave" role="group" aria-label="键盘八度">
        <button type="button" aria-label="键盘升八度" disabled={low + octaves * 12 >= 127} onClick={() => shift(12)}>▲</button>
        <span>C{Math.floor(low / 12) - 1}</span>
        <button type="button" aria-label="键盘降八度" disabled={low <= 0} onClick={() => shift(-12)}>▼</button>
      </div>
    </div>
    <div className="synth-keybed">
      {!trackId && <small className="synth-keybed-note">放到乐器轨上才能试音</small>}
      <div className="synth-keys">
        {whites.map((note, index) => <button key={note} type="button" className={"synth-key white" + (held === note ? " down" : "")}
          style={{ left: `${index * whiteWidth}%`, width: `${whiteWidth}%` }} aria-label={`${NOTE_NAMES[note % 12]}${Math.floor(note / 12) - 1}`}
          onPointerDown={down(note)} onPointerEnter={enter(note)}>
          {note % 12 === 0 && <span>C{Math.floor(note / 12) - 1}</span>}
        </button>)}
        {keys.filter((n) => BLACK.has(n % 12)).map((note) => {
          const before = whites.filter((w) => w < note).length;
          return <button key={note} type="button" className={"synth-key black" + (held === note ? " down" : "")}
            style={{ left: `${(before - .31) * whiteWidth}%`, width: `${whiteWidth * .62}%` }} aria-label={`${NOTE_NAMES[note % 12]}${Math.floor(note / 12) - 1}`}
            onPointerDown={down(note)} onPointerEnter={enter(note)} />;
        })}
      </div>
    </div>
  </div>;
}

// ---------------- window layout ----------------
const WINDOW_PAGES = [["synth", "合成"], ["fx", "效果"], ["mod", "调制"], ["global", "全局"]] as const;
type WindowPage = typeof WINDOW_PAGES[number][0];

export function SynthWindow({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const [page, setPage] = useState<WindowPage>("synth");
  const [lfo, setLfo] = useState(0);
  const [envelope, setEnvelope] = useState(2);
  const { telemetry, refresh } = useSynthTelemetry(ctx.plugin, params);
  const envelopeCard = (index: number, extra?: { tabs?: { indices: number[]; select: (index: number) => void } }) =>
    <EnvelopeCard key={index} ctx={ctx} p={p} index={index} level={telemetry.envelopes?.[index] ?? 0} stage={telemetry.envelopeStages?.[index]}
      time={telemetry.envelopeTimes?.[index]} compact {...extra} />;
  return <div className="synth-window-body">
    <SynthHeader ctx={ctx} p={p} telemetry={telemetry} refresh={refresh} />
    <nav className="synth-window-tabs" role="tablist" aria-label="合成器页面">
      {WINDOW_PAGES.map(([id, label]) => <button key={id} role="tab" type="button" aria-selected={page === id} onClick={() => setPage(id)}>{label}</button>)}
    </nav>
    <div className="synth-window-page" role="tabpanel">
      {page === "synth" && <>
        <div className="synth-row-osc">
          {OSC.map((_, index) => <OscillatorCard key={index} ctx={ctx} p={p} index={index} telemetry={telemetry} big />)}
          <SubNoiseCard ctx={ctx} p={p} />
        </div>
        <div className="synth-row-filter">
          <FilterCard ctx={ctx} p={p} index={0} big live={telemetry.filterCutoffs?.[0]} />
          <FilterCard ctx={ctx} p={p} index={1} big live={telemetry.filterCutoffs?.[1]} />
        </div>
        <div className="synth-row-mod">
          {envelopeCard(0)}{envelopeCard(1)}{envelopeCard(envelope, { tabs: { indices: [2, 3], select: setEnvelope } })}
          <LfoCard key={lfo} ctx={ctx} p={p} index={lfo} value={telemetry.lfos?.[lfo] ?? 0} phase={telemetry.lfoPhases?.[lfo] ?? 0}
            stored={telemetry.lfoCurves?.[lfo] as CurvePoint[] | null | undefined} tabs={{ select: setLfo }} />
        </div>
      </>}
      {page === "fx" && <FxRack ctx={ctx} p={p} telemetry={telemetry} refresh={refresh} />}
      {page === "mod" && <div className="synth-mod-page">
        <div className="synth-matrix-grid">
          <div className="synth-matrix">{Array.from({ length: 8 }, (_, slot) => <MatrixRow key={slot} ctx={ctx} p={p} slot={slot} />)}</div>
          <div className="synth-matrix">{Array.from({ length: 8 }, (_, slot) => <MatrixRow key={slot} ctx={ctx} p={p} slot={slot + 8} />)}</div>
        </div>
        <div className="synth-lfo-grid">{LFO_INDICES.map((index) => <LfoCard key={index} ctx={ctx} p={p} index={index}
          value={telemetry.lfos?.[index] ?? 0} phase={telemetry.lfoPhases?.[index] ?? 0} stored={telemetry.lfoCurves?.[index] as CurvePoint[] | null | undefined} />)}</div>
      </div>}
      {page === "global" && <GlobalPage ctx={ctx} p={p} telemetry={telemetry} />}
    </div>
    <SynthKeyboard ctx={ctx} p={p} />
  </div>;
}

function PlayCards({ ctx, p, telemetry, voices, peak }: { ctx: DeviceContext; p: Lookup; telemetry: BuiltinTelemetry; voices: number; peak: number }) {
  return <>
    <Card title="发声" ctx={ctx}>
      <div className="synth-row"><Segmented ctx={ctx} param={p("voiceMode")} />
        <Toggle ctx={ctx} param={p("mpe")} label="MPE" /></div>
      <Knobs><DeviceKnob ctx={ctx} param={p("polyphony")} label="复音数" size="s" /><DeviceKnob ctx={ctx} param={p("glide")} label="滑音" size="s" />
        <DeviceKnob ctx={ctx} param={p("glideCurve")} label="滑音曲线" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("bendRange")} label="弯音范围" size="s" /><DeviceKnob ctx={ctx} param={p("velocity")} label="力度灵敏" size="s" />
        <DeviceKnob ctx={ctx} param={p("velocityCurve")} label="力度曲线" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("noteCurve")} label="音符曲线" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("transpose")} label="移调" size="s" bipolar />
        {valueOf(p("mpe")) >= .5 && <DeviceKnob ctx={ctx} param={p("mpeBendRange")} label="MPE 弯音" size="s" />}</Knobs>
      <div className="synth-row"><span className="synth-row-label">滑音</span><Segmented ctx={ctx} param={p("glideMode")} /></div>
    </Card>
    <Card title="音质" ctx={ctx}>
      <Segmented ctx={ctx} param={p("quality")} labels={["标准", "高品质 2x"]} />
      <small className="synth-note">高品质让振荡器、扭曲和滤波器以两倍采样率运行（混叠更少，CPU 约翻倍）。切换时正在发声的音符会重新开始。</small>
    </Card>
    <TuningCard ctx={ctx} tuning={telemetry.tuning} />
    <Card title="输出" ctx={ctx}>
      <div className="synth-row"><DeviceKnob ctx={ctx} param={p("master")} label="主音量" size="l" />
        <Readout label="发声数" value={String(voices)} /><Readout label="峰值" value={formatDb(peak > 0 ? 20 * Math.log10(peak) : -120)} unit="dB"
          tone={peak >= 1 ? "over" : peak > .7 ? "warn" : "ok"} /></div>
    </Card>
  </>;
}

// ---------------- docked panel ----------------
export function SynthPanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const [page, setPage] = useState<Page>("osc");
  const { telemetry, refresh } = useSynthTelemetry(ctx.plugin, params);
  const voices = telemetry.voices ?? 0, peak = telemetry.peak ?? 0;
  return <div className="synth-panel">
    <nav className="synth-tabs" role="tablist" aria-label="合成器页面" aria-orientation="vertical">
      {PAGES.map(([id, label]) => <button key={id} role="tab" type="button" aria-selected={page === id} onClick={() => setPage(id)}>{label}</button>)}
      <span className="synth-status" aria-live="off">发声 {voices}<br />{formatDb(peak > 0 ? 20 * Math.log10(peak) : -120)} dB</span>
    </nav>
    <div className="synth-page" role="tabpanel">
      {page === "osc" && <>{OSC.map((_, index) => <OscillatorCard key={index} ctx={ctx} p={p} index={index} telemetry={telemetry} />)}
        <SubNoiseCard ctx={ctx} p={p} /></>}
      {page === "filter" && <>
        <FilterCard ctx={ctx} p={p} index={0} live={telemetry.filterCutoffs?.[0]} />
        <FilterCard ctx={ctx} p={p} index={1} live={telemetry.filterCutoffs?.[1]} />
      </>}
      {page === "env" && ENVELOPES.map((index) => <EnvelopeCard key={index} ctx={ctx} p={p} index={index} level={telemetry.envelopes?.[index] ?? 0}
        stage={telemetry.envelopeStages?.[index]} time={telemetry.envelopeTimes?.[index]} />)}
      {page === "lfo" && LFO_INDICES.map((index) => <LfoCard key={index} ctx={ctx} p={p} index={index}
        value={telemetry.lfos?.[index] ?? 0} phase={telemetry.lfoPhases?.[index] ?? 0}
        stored={telemetry.lfoCurves?.[index] as CurvePoint[] | null | undefined} />)}
      {page === "matrix" && <>
        <div className="synth-matrix">{Array.from({ length: 8 }, (_, slot) => <MatrixRow key={slot} ctx={ctx} p={p} slot={slot} />)}</div>
        <div className="synth-matrix">{Array.from({ length: 8 }, (_, slot) => <MatrixRow key={slot} ctx={ctx} p={p} slot={slot + 8} />)}</div>
        <Card title="宏" ctx={ctx} className="macros"><Knobs>{MACROS.map((m) => <DeviceKnob key={m} ctx={ctx} param={p(`macro${m}`)} label={`宏 ${m}`} size="s" />)}</Knobs></Card>
      </>}
      {page === "fx" && <FxPage ctx={ctx} p={p} telemetry={telemetry} refresh={refresh} />}
      {page === "play" && <>
        <Card title="音色" ctx={ctx} className="tools">
          <PresetBar ctx={ctx} />
          <div className="synth-row">
            <button type="button" className="synth-tool" onClick={(event) => randomMenu(ctx, event)}><I.Sparkle size={13} />随机</button>
            <MatchButton ctx={ctx} telemetry={telemetry} refresh={refresh} />
          </div>
        </Card>
        <PlayCards ctx={ctx} p={p} telemetry={telemetry} voices={voices} peak={peak} />
        <ArpCard ctx={ctx} p={p} note={telemetry.arpNote} />
      </>}
    </div>
  </div>;
}
