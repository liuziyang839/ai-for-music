// Multisample player (afm_multisample) UI, in two forms:
// * MultisamplePanel: the docked device panel (300 px dock), pages on vertical tabs so it never overflows the dock.
// * MultisampleWindow: the floating instrument window (opened like a plugin editor, scaled as a whole by its corner):
//   a nameplate header (instrument, library, SF2 program, playing style, output), a key x velocity zone map in the
//   manner of hardware/software samplers' mapping views, the playing-style cards and a playable keyboard that shows
//   which keys have samples, the keyswitches and the sounding notes.
// Colours come from the theme tokens (parchment by default): terracotta accent, ochre keyswitches, brick release.
import { useCallback, useEffect, useMemo, useState } from "react";
import type { BuiltinTelemetry, MultisampleInfo, Plugin, SoundPreset } from "../../bridge/types";
import { MULTISAMPLE_PRESETS } from "../../bridge/multisampleSpecs";
import { useCanvas } from "../../lib/canvas";
import { LiveScope } from "./instrumentLcd";
import { leafPlugins } from "../../plugins";
import { backend, cmd, useStore } from "../../store";
import type { Param } from "../Devices";
import * as I from "../Icons";
import { openMenu, type MenuItem } from "../Menu";
import { Select } from "../Select";
import { choiceIndex, DeviceKnob, formatDb, paramMap, Segmented, Toggle, valueOf, type DeviceContext } from "./kit";
import { envelopeCurve, hostFilterDb, isBlack, keyboardLayout, keyRange, noteName, zoneAt, zoneBox } from "./multisampleShapes";
import { FONT_AXIS, token, tracePath } from "./theme";

export const MULTISAMPLE_WIDTH = "max-content";
type Lookup = (id: string) => Param | undefined;
type LibraryItem = { path: string; name: string; format: string; relativePath: string };
type Zone = [number, number, number, number, number, number];

// ---------------- data ----------------
/** plugin.telemetry: polled in the browser preview, pushed by the host meters in the app (any built-in instrument). */
export function useMultisampleTelemetry(plugin: Plugin) {
  const [live, setLive] = useState<BuiltinTelemetry | null>(null);
  useEffect(() => {
    let active = true;
    const poll = backend.native ? undefined : setInterval(() => void backend.request<BuiltinTelemetry>("plugin.telemetry",
      { instanceId: plugin.id }).then((r) => { if (active && r.ok && r.result) setLive(r.result); }), 100);
    const unsubscribe = backend.on("afm_meters", (meters) => { const latest = meters.plugins?.[plugin.id]; if (latest) setLive(latest); });
    return () => { active = false; unsubscribe(); if (poll) clearInterval(poll); };
  }, [plugin.id]);
  return live;
}

/** Telemetry plus multisample.get (refreshed when the status or file changes, and every second while loading). */
function useMultisample(plugin: Plugin) {
  const telemetry = useMultisampleTelemetry(plugin);
  const [info, setInfo] = useState<MultisampleInfo | null>(null);
  const refresh = useCallback(() => void backend.request<MultisampleInfo>("multisample.get", { instanceId: plugin.id })
    .then((r) => { if (r.ok && r.result) setInfo(r.result); }), [plugin.id]);
  const status = telemetry?.status, path = telemetry?.instrument?.path, program = telemetry?.instrument?.program;
  useEffect(() => { refresh(); }, [refresh, status, path, program]);
  useEffect(() => {
    if (status !== "loading") return;
    const timer = setInterval(refresh, 1000);
    return () => clearInterval(timer);
  }, [status, refresh]);
  return { telemetry, info, refresh };
}

function useLibrary() {
  const [library, setLibrary] = useState<LibraryItem[] | null>(null);
  useEffect(() => {
    let active = true;
    void backend.request<{ instruments: LibraryItem[] }>("multisample.library", { limit: 500 })
      .then((r) => { if (active) setLibrary(r.ok ? r.result?.instruments ?? [] : []); });
    return () => { active = false; };
  }, []);
  return library;
}

export function useTrackId(plugin: Plugin) {
  return useStore((s) => s.session?.tracks.find((t) => leafPlugins(t.plugins).some((p) => p.id === plugin.id))?.id);
}

async function loadInstrument(ctx: DeviceContext, refresh: () => void, path: string, program?: number) {
  await cmd("multisample.load", { instanceId: ctx.plugin.id, path, ...(program ? { program } : {}) });
  refresh(); void ctx.reload();
}
async function browseInstrument(ctx: DeviceContext, refresh: () => void) {
  const path = await backend.dialog("open_instrument", "选择 SFZ / SF2 乐器");
  if (path) await loadInstrument(ctx, refresh, path);
}

/** Note preview through the instrument's track (the piano roll's audition path); one note at a time. */
export function usePreview(trackId: string | undefined) {
  const [held, setHeld] = useState<number | null>(null);
  const play = useCallback((note: number | null, velocity = 100) => {
    if (!trackId) return;
    if (note === null) { void cmd("note.preview", { trackId, on: false }); setHeld(null); return; }
    void cmd("note.preview", { trackId, on: false }).then(() => cmd("note.preview", { trackId, on: true, pitch: note, velocity }));
    setHeld(note);
  }, [trackId]);
  /** Starts a note on pointer down and ends it on release anywhere. */
  const press = (note: number, velocity: number) => {
    play(note, velocity);
    const up = () => { play(null); window.removeEventListener("pointerup", up); window.removeEventListener("pointercancel", up); };
    window.addEventListener("pointerup", up); window.addEventListener("pointercancel", up);
  };
  return { held, play, press };
}

const instrumentOf = (telemetry: BuiltinTelemetry | null, info: MultisampleInfo | null) => {
  const status = telemetry?.status ?? info?.status ?? "empty";
  return { status, instrument: (status === "ready" ? telemetry?.instrument ?? info?.instrument : null) ?? null };
};
export const peakDbOf = (telemetry: BuiltinTelemetry | null) => (telemetry?.peak ?? 0) > 0 ? 20 * Math.log10(telemetry!.peak!) : -120;
function problemSummary(info: MultisampleInfo | null) {
  const count = info?.problems?.length ?? 0;
  const text = [...(info?.problems ?? []).slice(0, 8),
    ...(info?.unsupported?.length ? ["未支持的 opcode：" + info.unsupported.slice(0, 12).map((u) => `${u.opcode}×${u.count}`).join("、")] : [])].join("\n");
  const unsupported = info?.unsupported?.length ?? 0;
  const label = count ? `${count} 个问题` : `${unsupported} 种未支持的 opcode`;
  return { count, text, label, any: count > 0 || unsupported > 0 };
}

/** A colour variable resolved at the canvas (so the window's CRT screens can redefine the palette), cached for 1 s. */
const resolvedColours = new WeakMap<Element, { at: number; values: Map<string, string> }>();
export function paint(g: CanvasRenderingContext2D, name: string) {
  // An offscreen draw (shared crt helper) leaves the visible display as afmScope; otherwise the canvas's own parent.
  const element = (g as CanvasRenderingContext2D & { afmScope?: Element | null }).afmScope ?? g.canvas.parentElement;
  if (!element) return token(name);
  const now = performance.now();
  let entry = resolvedColours.get(element);
  if (!entry || now - entry.at > 1000) { entry = { at: now, values: new Map() }; resolvedColours.set(element, entry); }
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

/** Scale text on a screen: fine Latin monospace in the screen's axis colour, on a strip of its own (never over a curve). */
export function scaleText(g: CanvasRenderingContext2D, text: string, x: number, y: number, align: CanvasTextAlign = "center", strong = false) {
  g.font = `${strong ? 700 : 600} 8.5px "JetBrains Mono", Consolas, monospace`;
  (g as CanvasRenderingContext2D & { letterSpacing?: string }).letterSpacing = ".6px";
  g.textAlign = align;
  // A backing in the screen's paper colour: where a label has to share room with a curve, grid line or marker, the
  // label reads cleanly and the drawing stops at its edge (the header LCD keeps a strip of its own and skips it).
  if (!g.canvas.closest(".ms-scope")) {
    const width = g.measureText(text).width, left = align === "left" || align === "start" ? x : align === "right" || align === "end" ? x - width : x - width / 2;
    g.save();
    g.shadowColor = "transparent"; g.globalAlpha = .9; g.fillStyle = paint(g, "--dev-display");
    g.fillRect(left - 2, y - 7.5, width + 4, 10);
    g.restore();
  }
  g.fillStyle = paint(g, strong ? "--ms-env" : "--dev-axis");
  g.fillText(text, x, y);
  g.textAlign = "left"; (g as CanvasRenderingContext2D & { letterSpacing?: string }).letterSpacing = "0px";
}

// ---------------- small parts ----------------
export function Card({ title, children, className, extra }: { title: string; children: React.ReactNode; className?: string; extra?: React.ReactNode }) {
  return <section className={"ms-card" + (className ? " " + className : "")} aria-label={title}>
    <header className="ms-card-head"><strong>{title}</strong>{extra}</header>
    {children}
  </section>;
}

function Choice({ ctx, param, label }: { ctx: DeviceContext; param?: Param; label?: string }) {
  if (!param) return null;
  const options = param.choices ?? [];
  return <label className="ms-choice" title={param.name} onContextMenu={(event) => ctx.menu?.(event, param)}>
    {label && <span>{label}</span>}
    <Select className="input builtin-choice" aria-label={param.name} value={choiceIndex(param)} disabled={!!param.macroId}
      data-midi-target={JSON.stringify({ method: "plugin.parameter_set", params: { instanceId: ctx.plugin.id, parameterId: param.id } })}
      onChange={(event) => void ctx.set(param, Number(event.target.value) / Math.max(1, options.length - 1))}>
      {options.map((option, index) => <option key={option + index} value={index}>{option}</option>)}
    </Select>
  </label>;
}

const samePath = (a?: string | null, b?: string | null) => !!a && !!b && a.replace(/\\/g, "/").toLowerCase() === b.replace(/\\/g, "/").toLowerCase();
const menuBelow = (event: React.MouseEvent, items: MenuItem[]) => {
  const rect = (event.currentTarget as HTMLElement).getBoundingClientRect();
  openMenu({ clientX: rect.left, clientY: rect.bottom + 2 }, items);
};

/** The instrument name display is the browser: click for the library (grouped by folder) or a file; ‹ › step the library. */
function InstrumentBrowser({ ctx, refresh, telemetry, info, className }: {
  ctx: DeviceContext; refresh: () => void; telemetry: BuiltinTelemetry | null; info: MultisampleInfo | null; className: string;
}) {
  const library = useLibrary();
  const { status, instrument } = instrumentOf(telemetry, info);
  const current = instrument?.path ?? ctx.plugin.multisample?.path ?? "";
  const items = library ?? [];
  const index = items.findIndex((item) => samePath(item.path, current));
  const step = (delta: number) => {
    if (!items.length) return;
    const from = index < 0 ? (delta > 0 ? -1 : 0) : index;
    void loadInstrument(ctx, refresh, items[(from + delta + items.length) % items.length].path);
  };
  const browse = (event: React.MouseEvent) => {
    const entries: MenuItem[] = [{ label: "打开文件…", icon: <I.Folder size={12} />, action: () => void browseInstrument(ctx, refresh) }];
    if (library === null) entries.push({ header: "正在读取资源库…" });
    else if (!items.length) entries.push({ header: "资源库为空：把 .sfz / .sf2 放到 .runtime/instruments" });
    let folder: string | null = null;
    for (const item of items) {
      const parts = item.relativePath.split("/");
      const group = parts.length > 1 ? parts.slice(0, -1).join(" / ") : "资源库";
      if (group !== folder) { entries.push({ sep: true }, { header: group }); folder = group; }
      entries.push({ label: `${item.name}${item.format === "sf2" ? "  (SF2)" : ""}`, checked: samePath(item.path, current), action: () => void loadInstrument(ctx, refresh, item.path) });
    }
    menuBelow(event, entries);
  };
  const name = instrument?.name ?? (status === "loading" ? "正在载入…" : status === "error" ? "载入失败" : "选择乐器…");
  return <div className={className} role="group" aria-label="乐器">
    <button type="button" className="ms-pick-step" aria-label="上一个乐器" disabled={!items.length} onClick={() => step(-1)}>‹</button>
    <button type="button" className="ms-pick-name" onClick={browse} title={`${current || "未载入乐器"}\n点击选择乐器（资源库或打开文件）`}>
      {instrument?.format && <em>{instrument.format.toUpperCase()}</em>}
      <strong>{name}</strong>
      <I.Chevron size={10} style={{ transform: "rotate(90deg)" }} />
    </button>
    <button type="button" className="ms-pick-step" aria-label="下一个乐器" disabled={!items.length} onClick={() => step(1)}>›</button>
  </div>;
}

/** SF2 program: ‹ bank:program name › with a menu grouped by bank. */
function ProgramPicker({ ctx, refresh, info, path, program, className }: {
  ctx: DeviceContext; refresh: () => void; info: MultisampleInfo | null; path: string; program: number; className: string;
}) {
  const presets = info?.presets ?? [];
  if (!presets.length) return null;
  const go = (index: number) => void loadInstrument(ctx, refresh, path, (index + presets.length) % presets.length);
  const label = (preset: typeof presets[number]) => `${String(preset.program).padStart(3, "0")}  ${preset.name}`;
  const current = presets.find((preset) => preset.index === program);
  const browse = (event: React.MouseEvent) => {
    const entries: MenuItem[] = [];
    let bank = -1;
    for (const preset of presets) {
      if (preset.bank !== bank) { if (entries.length) entries.push({ sep: true }); entries.push({ header: preset.bank === 128 ? "Bank 128 · 鼓组" : `Bank ${preset.bank}` }); bank = preset.bank; }
      entries.push({ label: label(preset), checked: preset.index === program, action: () => go(preset.index) });
    }
    menuBelow(event, entries);
  };
  return <div className={className} role="group" aria-label="SF2 音色">
    <button type="button" className="ms-pick-step" aria-label="上一个 SF2 音色" onClick={() => go(program - 1)}>‹</button>
    <button type="button" className="ms-pick-name" onClick={browse} title="点击选择 SF2 音色">
      <em>{current ? (current.bank === 128 ? "鼓组" : `B${current.bank}`) : "SF2"}</em>
      <strong>{current ? label(current) : `音色 ${program}`}</strong>
      <I.Chevron size={10} style={{ transform: "rotate(90deg)" }} />
    </button>
    <button type="button" className="ms-pick-step" aria-label="下一个 SF2 音色" onClick={() => go(program + 1)}>›</button>
  </div>;
}

// ---------------- playing styles (factory and saved presets) ----------------
type StyleEntry = { id: string; category: string; name: string };
const lastStyle = new Map<string, string>();
function useStyles(plugin: Plugin, fallback: [string, string][]) {
  const revision = useStore((s) => s.session?.presetLibraryRevision ?? 0);
  const [styles, setStyles] = useState<StyleEntry[]>(() => fallback.map(([category, name], i) => ({ id: `factory-${i}`, category, name })));
  useEffect(() => {
    if (!backend.native) return;
    let active = true;
    void backend.request<{ presets: SoundPreset[] }>("preset.list", { includeFactory: true }).then((r) => {
      if (!active || !r.ok || !r.result) return;
      const own = r.result.presets.filter((preset) => preset.kind === "device" && preset.devices[0]?.key === plugin.presetKey);
      setStyles(own.map((preset) => {
        const [category, ...rest] = preset.name.split(" · ");
        return rest.length ? { id: preset.id, category, name: rest.join(" · ") } : { id: preset.id, category: "我的预设", name: preset.name };
      }));
    });
    return () => { active = false; };
  }, [plugin.presetKey, revision]);
  return styles;
}

/** Preset screen: ‹ name › with a menu of factory and saved presets (preset.list for this device), "caption · category · n/N". */
export function StyleBar({ ctx, fallback = MULTISAMPLE_PRESETS, caption = "演奏风格", initial = "原样", hint = "演奏风格：出厂与已保存的预设（只改演奏参数，不换乐器文件）", scope }: {
  ctx: DeviceContext; fallback?: [string, string][]; caption?: string; initial?: string; hint?: string; scope?: React.ReactNode;
}) {
  const styles = useStyles(ctx.plugin, fallback);
  const [, rerender] = useState(0);
  const current = lastStyle.get(ctx.plugin.id) ?? initial;
  const index = styles.findIndex((style) => style.name === current);
  const apply = async (style: StyleEntry) => {
    if (!backend.native) useStore.getState().toast(`预览：在桌面程序中套用 ${style.name}`);
    else if (!await cmd("preset.apply", { presetId: style.id, instanceId: ctx.plugin.id })) return;
    lastStyle.set(ctx.plugin.id, style.name);
    rerender((n) => n + 1);
    await ctx.reload();
  };
  const step = (delta: number) => { if (styles.length) void apply(styles[((index < 0 ? 0 : index + delta) + styles.length) % styles.length]); };
  const browse = (event: React.MouseEvent) => {
    const items: MenuItem[] = [];
    let category = "";
    for (const style of styles) {
      if (style.category !== category) { if (items.length) items.push({ sep: true }); category = style.category; items.push({ header: category }); }
      items.push({ label: style.name, checked: style.name === current, action: () => void apply(style) });
    }
    const rect = (event.currentTarget as HTMLElement).getBoundingClientRect();
    openMenu({ clientX: rect.left, clientY: rect.bottom + 2 }, items);
  };
  return <div className={"ms-style" + (scope ? " has-scope" : "")} role="group" aria-label={`${caption}预设`}>
    <div className="ms-plate-pick">
      <button type="button" className="ms-pick-step" aria-label="上一个风格" onClick={() => step(-1)}>‹</button>
      <button type="button" className="ms-pick-name" onClick={browse} title={hint}>
        <strong>{current}</strong>
        <I.Chevron size={10} style={{ transform: "rotate(90deg)" }} />
      </button>
      <button type="button" className="ms-pick-step" aria-label="下一个风格" onClick={() => step(1)}>›</button>
    </div>
    <div className="ms-plate-line"><span className="ms-plate-meta">{caption} · {index >= 0 ? styles[index].category : "未保存"}{index >= 0 ? ` · ${index + 1}/${styles.length}` : ""}</span></div>
    {scope}
  </div>;
}

// ---------------- cards ----------------
function LevelCard({ ctx, p, size = "s" }: { ctx: DeviceContext; p: Lookup; size?: "s" | "m" }) {
  return <Card title="音量与音高" className="ms-level">
    <div className="ms-knobs">
      <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size={size} />
      <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size={size} />
      <DeviceKnob ctx={ctx} param={p("pan")} label="声像" size={size} bipolar />
      <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size={size} />
      <DeviceKnob ctx={ctx} param={p("transpose")} label="移调" size={size} bipolar />
      <DeviceKnob ctx={ctx} param={p("tune")} label="微调" size={size} bipolar />
      <DeviceKnob ctx={ctx} param={p("bendRange")} label="弯音" size={size} />
    </div>
  </Card>;
}

function EnvelopeCard({ ctx, p, size = "s" }: { ctx: DeviceContext; p: Lookup; size?: "s" | "m" }) {
  const custom = choiceIndex(p("ampMode")) >= 1;
  const ms = (id: string) => valueOf(p(id)) / 1000;
  const canvas = useCanvas((g, w, h) => {
    const [a, hold, d, s, r] = custom ? [ms("attack"), ms("hold"), ms("decay"), valueOf(p("sustain")) / 100, ms("release")]
      : [.005 * valueOf(p("attackScale"), 1), 0, 1.5 * valueOf(p("decayScale"), 1), .5, .4 * valueOf(p("releaseScale"), 1)];
    const holdFor = Math.max(a + hold + Math.min(d, 1.2), .3);
    const curve = envelopeCurve(a, hold, d, s, r, holdFor);
    const total = curve[curve.length - 1][0] || 1;
    const strip = 14, plot = h - strip;  // the curve above, the stage scale (A H D S R) on a strip below
    const points = curve.map(([t, level]): [number, number] => [t / total * w, 5 + (1 - level) * (plot - 9)]);
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (let i = 1; i < 4; i++) { const y = Math.round(plot * i / 4) + .5; g.beginPath(); g.moveTo(0, y); g.lineTo(w, y); g.stroke(); }
    const xr = holdFor / total * w;
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.setLineDash([3, 3]); g.beginPath(); g.moveTo(xr, 2); g.lineTo(xr, plot); g.stroke(); g.setLineDash([]);
    g.fillStyle = paint(g, "--ms-env"); g.globalAlpha = .14;
    g.beginPath(); g.moveTo(0, plot); for (const [x, y] of points) g.lineTo(x, y); g.lineTo(w, plot); g.closePath(); g.fill(); g.globalAlpha = 1;
    g.strokeStyle = paint(g, "--ms-env"); g.lineWidth = 2;
    if (tracePath(g, points)) g.stroke();
    // stage boundaries: attack, hold, decay to sustain (100 dB per decay time), sustain until the key is released, release
    const decayEnd = Math.min(holdFor, a + hold + (s > 0 ? d * -20 * Math.log10(s) / 100 : d));
    const marks = [0, a, a + hold, decayEnd, holdFor, total].map((t) => t / total * w);
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    for (const x of marks.slice(1, -1)) { const px = Math.round(x) + .5; g.beginPath(); g.moveTo(px, plot); g.lineTo(px, plot + 4); g.stroke(); }
    ["A", "H", "D", "S", "R"].forEach((stage, i) => {
      const left = marks[i], right = marks[i + 1];
      if (right - left >= 9) scaleText(g, stage, (left + right) / 2, h - 3.5, "center", stage === "R");
    });
  }, { followZoom: true, signature: () => [custom, ...["attack", "hold", "decay", "sustain", "release", "attackScale", "decayScale", "releaseScale"].map((id) => p(id)?.normalized.toFixed(4))] });
  return <Card title="音量包络" className="ms-env" extra={<Segmented ctx={ctx} param={p("ampMode")} />}>
    <div className="dev-display ms-env-display" title={custom ? "自定义 ADSR" : "乐器文件的包络 × 倍率（示意曲线）"}><canvas ref={canvas} /></div>
    <div className="ms-knobs">{custom ? <>
      <DeviceKnob ctx={ctx} param={p("attack")} label="启动" size={size} scale="log" />
      <DeviceKnob ctx={ctx} param={p("hold")} label="保持" size={size} scale="log" />
      <DeviceKnob ctx={ctx} param={p("decay")} label="衰减" size={size} scale="log" />
      <DeviceKnob ctx={ctx} param={p("sustain")} label="持续" size={size} />
      <DeviceKnob ctx={ctx} param={p("release")} label="释放" size={size} scale="log" />
    </> : <>
      <DeviceKnob ctx={ctx} param={p("attackScale")} label="启动×" size={size} scale="log" />
      <DeviceKnob ctx={ctx} param={p("decayScale")} label="衰减×" size={size} scale="log" />
      <DeviceKnob ctx={ctx} param={p("releaseScale")} label="释放×" size={size} scale="log" />
    </>}</div>
  </Card>;
}

function FilterCard({ ctx, p, size = "s" }: { ctx: DeviceContext; p: Lookup; size?: "s" | "m" }) {
  const mode = choiceIndex(p("filter"));
  const cutoff = valueOf(p("cutoff"), 1000) * 2 ** (valueOf(p("brightness")) / 12), resonance = valueOf(p("resonance"));
  const canvas = useCanvas((g, w, h) => {
    const strip = 14, plot = h - strip;  // response above, the frequency scale on a strip below
    const top = 18, bottom = -42, y = (db: number) => (top - Math.max(bottom, Math.min(top, db))) / (top - bottom) * plot;
    const x = (f: number) => Math.log(f / 20) / Math.log(1000) * w;
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (const f of [100, 1000, 10000]) { const px = Math.round(x(f)) + .5; g.beginPath(); g.moveTo(px, 0); g.lineTo(px, plot); g.stroke(); }
    const zero = Math.round(y(0)) + .5; g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(0, zero); g.lineTo(w, zero); g.stroke();
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    for (const [f, label] of [[100, "100"], [1000, "1k"], [10000, "10k"]] as const) scaleText(g, label, x(f), h - 3.5);
    if (mode < 2) {
      // The file's own filter (or none): a flat line and a tag, no prose on the screen.
      g.strokeStyle = paint(g, "--ms-curve"); g.globalAlpha = mode === 0 ? .8 : .35; g.lineWidth = 2; g.setLineDash(mode === 0 ? [6, 5] : []);
      g.beginPath(); g.moveTo(0, zero); g.lineTo(w, zero); g.stroke(); g.setLineDash([]); g.globalAlpha = 1;
      const shift = valueOf(p("brightness"));
      scaleText(g, mode === 0 ? (shift ? `FILE  ${shift > 0 ? "+" : ""}${shift.toFixed(1)} st` : "FILE") : "BYPASS", 9, 13, "left", true);
      return;
    }
    const points: [number, number][] = [];
    for (let i = 0; i <= 160; i++) { const f = 20 * 1000 ** (i / 160); points.push([x(f), y(hostFilterDb(mode, cutoff, resonance, f))]); }
    g.fillStyle = paint(g, "--ms-curve"); g.globalAlpha = .14;
    g.beginPath(); g.moveTo(0, plot); for (const [px, py] of points) g.lineTo(px, py); g.lineTo(w, plot); g.closePath(); g.fill(); g.globalAlpha = 1;
    g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 2;
    if (tracePath(g, points)) g.stroke();
    const cx = x(Math.max(20, Math.min(20000, cutoff)));
    g.fillStyle = paint(g, "--ms-curve"); g.beginPath(); g.arc(cx, y(hostFilterDb(mode, cutoff, resonance, cutoff)), 3.5, 0, Math.PI * 2); g.fill();
  }, { followZoom: true, signature: () => [mode, cutoff.toFixed(2), resonance.toFixed(2), valueOf(p("brightness")).toFixed(2)] });
  return <Card title="滤波" className="ms-filter" extra={<Choice ctx={ctx} param={p("filter")} />}>
    <div className="dev-display ms-filter-display" title={mode === 0 ? "使用乐器文件自带的滤波；亮度整体移动它的截止频率" : mode === 1 ? "滤波关闭（包括文件自带的滤波）" : "内置滤波的频率响应"}><canvas ref={canvas} /></div>
    <div className="ms-knobs">
      {mode >= 2 && <DeviceKnob ctx={ctx} param={p("cutoff")} label="截止" size={size} scale="log" />}
      {mode >= 2 && <DeviceKnob ctx={ctx} param={p("resonance")} label="谐振" size={size} />}
      {mode >= 2 && <DeviceKnob ctx={ctx} param={p("keytrack")} label="键盘跟随" size={size} />}
      {mode !== 1 && <DeviceKnob ctx={ctx} param={p("brightness")} label="亮度" size={size} bipolar />}
      {mode !== 1 && <DeviceKnob ctx={ctx} param={p("filterVelocity")} label="触键" size={size} bipolar />}
    </div>
  </Card>;
}

function PlayCard({ ctx, p, size = "s", full }: { ctx: DeviceContext; p: Lookup; size?: "s" | "m"; full?: boolean }) {
  return <Card title="演奏" className="ms-play">
    <div className="ms-switches-row" role="group" aria-label="演奏开关">
      <Toggle ctx={ctx} param={p("pedal")} label="延音踏板" />
      <Toggle ctx={ctx} param={p("releaseTriggers")} label="释放采样" />
      <Toggle ctx={ctx} param={p("interpolation")} label="三次插值" />
    </div>
    <div className="ms-rr"><span>轮换</span><Segmented ctx={ctx} param={p("roundRobin")} ariaLabel="轮换采样方式" /></div>
    <div className={"ms-knobs ms-knob-row" + (full ? " six" : "")}>
      <DeviceKnob ctx={ctx} param={p("releaseGain")} label="释放音量" size={size} />
      <DeviceKnob ctx={ctx} param={p("startOffset")} label="起点" size={size} />
      <DeviceKnob ctx={ctx} param={p("polyphony")} label="复音" size={size} />
      {full && <>
        <DeviceKnob ctx={ctx} param={p("transpose")} label="移调" size={size} bipolar />
        <DeviceKnob ctx={ctx} param={p("bendRange")} label="弯音" size={size} />
        <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size={size} />
      </>}
    </div>
  </Card>;
}

// ---------------- docked: instrument + key overview ----------------
function InstrumentCard({ ctx, info, telemetry, refresh }: { ctx: DeviceContext; info: MultisampleInfo | null; telemetry: BuiltinTelemetry | null; refresh: () => void }) {
  const { status, instrument } = instrumentOf(telemetry, info);
  const progress = Math.round((telemetry?.progress ?? 0) * 100);
  const problems = problemSummary(info);
  return <Card title="乐器" className="ms-instrument" extra={<button type="button" className="ms-button" onClick={() => void browseInstrument(ctx, refresh)}>打开…</button>}>
    <InstrumentBrowser ctx={ctx} refresh={refresh} telemetry={telemetry} info={info} className="ms-pick" />
    <div className="ms-meta">
      {instrument ? <>{instrument.regions} 区域 · {instrument.samples} 采样
        · {instrument.memoryMB.toFixed(instrument.memoryMB < 10 ? 1 : 0)} MB</>
        : status === "error" ? <span className="ms-error" title={telemetry?.error ?? info?.error}>{telemetry?.error ?? info?.error}</span>
        : status === "loading" ? `${progress}%` : "SFZ / SF2，可从资源库选择"}
    </div>
    {status === "loading" && <div className="ms-progress" role="progressbar" aria-valuenow={progress} aria-valuemin={0} aria-valuemax={100}><i style={{ width: `${progress}%` }} /></div>}
    {instrument?.format === "sf2" && <ProgramPicker ctx={ctx} refresh={refresh} info={info} path={instrument.path} program={instrument.program} className="ms-pick" />}
    <div className="ms-foot">
      <span>发声 {telemetry?.voices ?? 0}</span>
      <span>{formatDb(peakDbOf(telemetry))} dB</span>
      {!!telemetry?.underruns && <span className="ms-warn" title="硬盘流没有及时读到数据（缓冲不足）">欠载 {telemetry.underruns}</span>}
      {problems.any && <span className="ms-warn" title={problems.text}>⚠ {problems.label}</span>}
    </div>
  </Card>;
}

function KeyOverview({ info, telemetry }: { info: MultisampleInfo | null; telemetry: BuiltinTelemetry | null }) {
  const map = info?.keyMap ?? telemetry?.keyMap ?? [];
  const switches = info?.keyswitches ?? [];
  const mapped = map.flatMap(([layers, regions, release], key) => layers || regions || release ? [key] : []).concat(switches.map((s) => s.key));
  const [low, high] = keyRange(mapped);
  const keys = telemetry?.keys ?? [];
  const current = telemetry?.keyswitch ?? -1;
  const maxLayers = Math.max(1, ...map.map(([layers]) => layers));
  const canvas = useCanvas((g, w, h) => {
    const layout = keyboardLayout(low, high, w);
    const keyboard = 28, plot = h - keyboard - 10;
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (let i = 1; i < 4; i++) { const y = Math.round(plot * i / 4) + .5; g.beginPath(); g.moveTo(0, y); g.lineTo(w, y); g.stroke(); }
    for (const { key, x, width, black } of layout) {
      const [layers = 0, , release = 0] = map[key] ?? [];
      if (layers) {
        g.fillStyle = paint(g, "--ms-zone"); g.globalAlpha = black ? .45 : .7;
        const height = Math.max(3, layers / maxLayers * (plot - 4));
        g.fillRect(x + 1, plot - height, Math.max(1, width - 2), height);
        g.globalAlpha = 1;
      }
      if (release) { g.fillStyle = paint(g, "--ms-release"); g.fillRect(x + width * .25, plot + 3, width * .5, 3); }
    }
    const y0 = h - keyboard;
    for (const pass of [false, true]) for (const { key, x, width, black } of layout) {
      if (black !== pass) continue;
      const state = keys[key] ?? 0, isSwitch = switches.some((s) => s.key === key);
      g.fillStyle = state & 2 ? paint(g, "--ms-zone") : state & 1 ? paint(g, "--ms-curve") : isSwitch ? paint(g, "--ms-switch")
        : black ? paint(g, "--text-2") : paint(g, "--panel");
      g.globalAlpha = isSwitch && key !== current && !(state & 3) ? .45 : 1;
      g.fillRect(x + .5, y0, width - 1, black ? keyboard * .62 : keyboard);
      g.globalAlpha = 1;
      if (!black) { g.strokeStyle = paint(g, "--dev-grid-strong"); g.strokeRect(x + .5, y0 + .5, width - 1, keyboard - 1); }
    }
    g.font = FONT_AXIS; g.fillStyle = paint(g, "--dev-axis");
    for (const { key, x } of layout) if (key % 12 === 0) g.fillText(noteName(key), x + 2, h - 2);
  }, { followZoom: true, signature: () => [low, high, keys.join(), current, map.length, maxLayers] });
  const label = switches.find((s) => s.key === current)?.label;
  return <div className="ms-keymap-wrap">
    <div className="dev-display ms-keymap" aria-label="键位图：柱高为力度层数，下方红线为释放采样，高亮键正在发声" title={`柱高 = 力度层数（最多 ${maxLayers} 层）；红线 = 释放采样`}><canvas ref={canvas} /></div>
    {switches.length > 0 && <div className="ms-switches" title="按键盘上的键位切换键选择演奏法">
      键位切换：{switches.map((s) => <span key={s.key} className={s.key === current ? "on" : ""}>{noteName(s.key)} {s.label || ""}</span>)}
      {label === undefined && current >= 0 && <span>{noteName(current)}</span>}
    </div>}
  </div>;
}

// ---------------- docked panel ----------------
const PAGES = [["inst", "乐器"], ["tone", "音色"], ["play", "演奏"]] as const;
type Page = typeof PAGES[number][0];

export function MultisamplePanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const { telemetry, info, refresh } = useMultisample(ctx.plugin);
  const [page, setPage] = useState<Page>("inst");
  return <div className="ms-panel">
    <nav className="ms-tabs" role="tablist" aria-label="多采样乐器页面" aria-orientation="vertical">
      {PAGES.map(([id, label]) => <button key={id} role="tab" type="button" aria-selected={page === id} onClick={() => setPage(id)}>{label}</button>)}
      <span className="ms-status" aria-live="off">发声 {telemetry?.voices ?? 0}<br />{formatDb(peakDbOf(telemetry))}<small> dB</small></span>
    </nav>
    <div className="ms-page" role="tabpanel">
      {page === "inst" && <>
        <InstrumentCard ctx={ctx} info={info} telemetry={telemetry} refresh={refresh} />
        <Card title="键位" className="ms-keys"><KeyOverview info={info} telemetry={telemetry} /></Card>
        <LevelCard ctx={ctx} p={p} />
      </>}
      {page === "tone" && <><EnvelopeCard ctx={ctx} p={p} /><FilterCard ctx={ctx} p={p} /></>}
      {page === "play" && <PlayCard ctx={ctx} p={p} />}
    </div>
  </div>;
}

// ---------------- window: header ----------------
function WindowHeader({ ctx, info, telemetry, refresh }: { ctx: DeviceContext; info: MultisampleInfo | null; telemetry: BuiltinTelemetry | null; refresh: () => void }) {
  const { status, instrument } = instrumentOf(telemetry, info);
  const progress = Math.round((telemetry?.progress ?? 0) * 100);
  const problems = problemSummary(info);
  const peakDb = peakDbOf(telemetry);
  return <div className="ms-top">
    <div className="ms-brand" aria-hidden><b>AFM</b><span>SAMPLER</span><i className="ms-stripes"><em /><em /><em /></i></div>
    <div className="ms-plate has-scope">
      <InstrumentBrowser ctx={ctx} refresh={refresh} telemetry={telemetry} info={info} className="ms-plate-pick" />
      <div className="ms-plate-line">
        {instrument?.format === "sf2"
          ? <ProgramPicker ctx={ctx} refresh={refresh} info={info} path={instrument.path} program={instrument.program} className="ms-plate-pick program" />
          : <span className="ms-plate-meta">{instrument ? <>{instrument.regions} 区域 · {instrument.samples} 采样 · {instrument.memoryMB.toFixed(instrument.memoryMB < 10 ? 1 : 0)} MB
              {instrument.streamedSamples ? ` · 硬盘流 ${instrument.streamedSamples}` : ""}{(info?.keyswitches?.length ?? 0) > 0 ? ` · ${info!.keyswitches!.length} 种演奏法` : ""}</>
              : status === "error" ? <span className="ms-error" title={telemetry?.error ?? info?.error}>{telemetry?.error ?? info?.error}</span>
              : status === "loading" ? `载入 ${progress}%` : "点击名称选择乐器"}</span>}
        {(problems.any || !!telemetry?.underruns) && <span className="ms-plate-alert" title={[problems.any ? problems.text : "", telemetry?.underruns ? `硬盘流欠载 ${telemetry.underruns} 次（缓冲不足）` : ""].filter(Boolean).join(String.fromCharCode(10))}>
          ⚠ {problems.any ? problems.label : `欠载 ${telemetry!.underruns}`}</span>}
      </div>
      {status === "loading" && <div className="ms-progress" role="progressbar" aria-valuenow={progress} aria-valuemin={0} aria-valuemax={100}><i style={{ width: `${progress}%` }} /></div>}
      <LiveScope trace={telemetry?.scope} hz={telemetry?.scopeHz} />
    </div>
    <StyleBar ctx={ctx} />
    <div className="ms-out" aria-live="off">
      <div className="ms-out-meter" role="meter" aria-label="输出峰值" aria-valuemin={-60} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
        <i style={{ height: `${Math.max(0, Math.min(1, (peakDb + 60) / 66)) * 100}%` }} className={peakDb >= 0 ? "over" : ""} />
      </div>
      <div><b>{formatDb(peakDb)}</b><small>dB</small><br /><b>{telemetry?.voices ?? 0}</b><small>发声</small></div>
    </div>
  </div>;
}

// ---------------- window: zone map ----------------
function useKeySpan(info: MultisampleInfo | null, telemetry: BuiltinTelemetry | null, minimumOctaves: number) {
  return useMemo(() => {
    const zones = info?.zones ?? [];
    const keys = zones.flatMap(([lo, hi]) => [lo, hi]);
    const map = info?.keyMap ?? telemetry?.keyMap ?? [];
    map.forEach(([layers, regions, release], key) => { if (layers || regions || release) keys.push(key); });
    for (const s of info?.keyswitches ?? []) keys.push(s.key);
    return keyRange(keys, minimumOctaves);
  }, [info, telemetry?.keyMap, minimumOctaves]);
}

function ZoneMap({ info, telemetry, low, high, preview }: {
  info: MultisampleInfo | null; telemetry: BuiltinTelemetry | null; low: number; high: number; preview: ReturnType<typeof usePreview>;
}) {
  const zones: Zone[] = info?.zones ?? [];
  const current = telemetry?.keyswitch ?? -1;
  const keys = telemetry?.keys ?? [];
  const [hover, setHover] = useState<{ key: number; velocity: number } | null>(null);
  const attack = zones.filter((z) => z[4] === 0), release = zones.filter((z) => z[4] !== 0);
  const active = (z: Zone) => z[5] < 0 || z[5] === current;
  const lane = 14, gutter = 30;  // release lane below; velocity scale in a gutter on the left, off the zones
  const canvas = useCanvas((g, full, h) => {
    const plot = h - lane - 4, w = full - gutter;
    // velocity scale
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(gutter - .5, 0); g.lineTo(gutter - .5, plot); g.stroke();
    for (const v of [127, 96, 64, 32, 1]) {
      const y = Math.round((1 - v / 127) * plot);
      g.beginPath(); g.moveTo(gutter - 4, y + .5); g.lineTo(gutter, y + .5); g.stroke();
      // In the window the panel letter sits in the gutter's top corner, so the top label drops below it.
      scaleText(g, String(v), gutter - 6, Math.min(plot - 2, Math.max(g.canvas.closest(".ms-window") ? 22 : 9, y + 3)), "right");
    }
    scaleText(g, "REL", gutter - 6, plot + 4 + lane - 3, "right");
    g.save(); g.translate(gutter, 0);
    const semitone = w / (high - low + 1);
    // Octave columns and velocity rows.
    for (let key = low; key <= high; key++) {
      if (isBlack(key)) { g.fillStyle = paint(g, "--dev-grid"); g.globalAlpha = .45; g.fillRect(Math.round((key - low) * semitone), 0, Math.ceil(semitone), plot); g.globalAlpha = 1; }
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    for (let key = low; key <= high + 1; key += 12) { const x = Math.round((key - low) * semitone) + .5; g.beginPath(); g.moveTo(x, 0); g.lineTo(x, h); g.stroke(); }
    g.strokeStyle = paint(g, "--dev-grid");
    for (const v of [32, 64, 96]) { const y = Math.round((1 - v / 127) * plot) + .5; g.beginPath(); g.moveTo(0, y); g.lineTo(w, y); g.stroke(); }
    // Zones: inactive articulations faint, active ones in the accent, alternate shades per velocity layer.
    const sorted = [...attack].sort((a, b) => Number(active(a)) - Number(active(b)));
    const layers = [...new Set(attack.map((z) => z[2]))].sort((a, b) => a - b);  // velocity bands, soft to loud
    for (const z of sorted) {
      const box = zoneBox(z, low, high, w, plot);
      const on = active(z);
      const rank = layers.indexOf(z[2]) / Math.max(1, layers.length - 1);
      g.fillStyle = on ? paint(g, "--ms-zone") : paint(g, "--text-3");
      g.globalAlpha = on ? .42 + .5 * rank : .12;  // louder layers stronger, like a velocity heat map
      g.fillRect(box.x, box.y, Math.max(1, box.width), Math.max(1, box.height));
      g.globalAlpha = 1;
      if (on && box.width > 2 && box.height > 2) { g.strokeStyle = paint(g, "--dev-display"); g.lineWidth = 1; g.strokeRect(box.x + .5, box.y + .5, box.width - 1, box.height - 1); }
    }
    // Hovered zones outlined.
    if (hover) {
      g.strokeStyle = paint(g, "--text"); g.lineWidth = 1.5;
      for (const z of attack) if (active(z) && hover.key >= z[0] && hover.key <= z[1] && hover.velocity >= z[2] && hover.velocity <= z[3]) {
        const box = zoneBox(z, low, high, w, plot);
        g.strokeRect(box.x + 1, box.y + 1, box.width - 2, box.height - 2);
      }
      const x = (hover.key - low + .5) * semitone, y = (1 - hover.velocity / 127) * plot;
      g.strokeStyle = paint(g, "--text-2"); g.lineWidth = 1; g.setLineDash([2, 3]);
      g.beginPath(); g.moveTo(0, y + .5); g.lineTo(w, y + .5); g.moveTo(x, 0); g.lineTo(x, plot); g.stroke(); g.setLineDash([]);
    }
    // Release (and CC-triggered) samples on their own lane.
    g.fillStyle = paint(g, "--panel-2"); g.fillRect(0, plot + 4, w, lane);
    for (const z of release) {
      const box = zoneBox(z, low, high, w, plot);
      g.fillStyle = z[4] === 1 ? paint(g, "--ms-release") : paint(g, "--ms-switch"); g.globalAlpha = active(z) ? .75 : .2;
      g.fillRect(box.x + .5, plot + 6, Math.max(1, box.width - 1), lane - 4);
      g.globalAlpha = 1;
    }
    // Sounding keys.
    for (let key = low; key <= high; key++) if ((keys[key] ?? 0) & 3) {
      g.fillStyle = paint(g, "--ms-zone"); g.globalAlpha = (keys[key] & 2) ? .28 : .14;
      g.fillRect((key - low) * semitone, 0, semitone, plot); g.globalAlpha = 1;
    }
    if (!zones.length) scaleText(g, info?.instrument ? "NO ZONE DATA" : "NO INSTRUMENT", w / 2, plot / 2 + 3, "center", true);
    g.restore();
  }, { followZoom: true, signature: () => [zones.length, low, high, current, keys.join(), hover?.key, hover?.velocity, info?.instrument?.path] });
  const locate = (event: React.PointerEvent<HTMLElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    // The canvas draws in CSS pixels of the unzoomed window; rect is the zoomed size, so scale the fixed sizes alike.
    const zoom = rect.height / Math.max(1, event.currentTarget.offsetHeight);
    const x = event.clientX - rect.left - gutter * zoom, y = event.clientY - rect.top;
    const plot = rect.height - (lane + 4) * zoom, width = rect.width - gutter * zoom;
    if (y > plot || x < 0 || x > width) return null;
    return zoneAt(x, y, low, high, width, plot);
  };
  const under = hover ? attack.filter((z) => active(z) && hover.key >= z[0] && hover.key <= z[1] && hover.velocity >= z[2] && hover.velocity <= z[3]) : [];
  const switches = info?.keyswitches ?? [];
  const articulation = switches.find((s) => s.key === current);
  return <section className="ms-card ms-zones" aria-label="采样区域图">
    <header className="ms-card-head">
      <strong>采样区域</strong>
      <span className="ms-legend"><i className="zone" />力度层 <i className="release" />释放采样{switches.length > 0 && <><i className="switch" />键位切换</>}</span>
      <span className="ms-zone-info" aria-live="polite">
        {hover ? `${noteName(hover.key)} · 力度 ${hover.velocity} · ${under.length ? `${under.length} 个区域：力度 ${under.map((z) => `${z[2]}–${z[3]}`).join("、")}` : "无采样"}`
          : articulation ? `演奏法：${articulation.label || noteName(articulation.key)}` : zones.length ? `${zones.length} 个区域 · 点击试听（越高越响）` : ""}
      </span>
    </header>
    <div className="dev-display ms-zone-display" onPointerMove={(event) => setHover(locate(event))} onPointerLeave={() => setHover(null)}
      onPointerDown={(event) => {
        const at = locate(event);
        if (!at || event.button !== 0) return;
        event.preventDefault();
        preview.press(at.key, at.velocity);
      }}>
      <canvas ref={canvas} />
    </div>
  </section>;
}

// ---------------- window: keyboard ----------------
function KeyboardStrip({ ctx, p, info, telemetry, low, high, preview, trackId }: {
  ctx: DeviceContext; p: Lookup; info: MultisampleInfo | null; telemetry: BuiltinTelemetry | null; low: number; high: number;
  preview: ReturnType<typeof usePreview>; trackId?: string;
}) {
  const keys = Array.from({ length: high - low + 1 }, (_, i) => low + i);
  const whites = keys.filter((n) => !isBlack(n));
  const whiteWidth = 100 / whites.length;
  const map = info?.keyMap ?? telemetry?.keyMap ?? [];
  const zones = info?.zones ?? [];
  const sampled = useMemo(() => {
    const set = new Set<number>();
    map.forEach(([layers, regions], key) => { if (layers || regions) set.add(key); });
    for (const z of zones) if (z[4] === 0) for (let k = z[0]; k <= z[1]; k++) set.add(k);
    return set;
  }, [map, zones]);
  const switches = new Map((info?.keyswitches ?? []).map((s) => [s.key, s.label]));
  const current = telemetry?.keyswitch ?? -1;
  const live = telemetry?.keys ?? [];
  const velocityAt = (event: React.PointerEvent<HTMLElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    return Math.max(20, Math.min(127, Math.round(30 + 97 * (event.clientY - rect.top) / rect.height)));
  };
  const down = (note: number) => (event: React.PointerEvent<HTMLElement>) => {
    if (event.button !== 0) return;
    event.preventDefault();
    preview.press(note, velocityAt(event));
  };
  const enter = (note: number) => (event: React.PointerEvent<HTMLElement>) => {
    if (preview.held !== null && event.buttons & 1 && note !== preview.held) preview.play(note, velocityAt(event));
  };
  const classes = (note: number, black: boolean) => {
    const state = live[note] ?? 0;
    return "ms-key " + (black ? "black" : "white") + (sampled.has(note) ? " sampled" : "") + (switches.has(note) ? " switch" : "")
      + (note === current ? " current" : "") + (preview.held === note || state & 2 ? " down" : state & 1 ? " held" : "");
  };
  const title = (note: number) => switches.has(note) ? `${noteName(note)} 键位切换：${switches.get(note) || "演奏法"}` : sampled.has(note) ? noteName(note) : `${noteName(note)}（无采样）`;
  return <div className="ms-keyboard" aria-label="试音键盘">
    <div className="ms-perform" role="group" aria-label="演奏面板">
      <div className="ms-perform-knobs">
        <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size="m" />
        <DeviceKnob ctx={ctx} param={p("pan")} label="声像" size="m" bipolar />
        <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="m" />
        <DeviceKnob ctx={ctx} param={p("tune")} label="微调" size="m" bipolar />
      </div>
      <small title={trackId ? "点键越靠下越响" : "放到乐器轨上才能试音"}>{noteName(low)}–{noteName(high)}{trackId ? "" : " · 需放在乐器轨上"}</small>
    </div>
    <div className="ms-keybed">
      <div className="ms-leds" aria-hidden>{keys.map((note) => {
        const black = isBlack(note), before = whites.filter((w) => w < note).length;
        const centre = black ? before * whiteWidth : (before + .5) * whiteWidth;
        const lit = (live[note] ?? 0) & 3 || preview.held === note;
        return <i key={note} style={{ left: `${centre}%` }} className={(black ? "b" : "") + (sampled.has(note) ? " on" : "")
          + (switches.has(note) ? " sw" : "") + (note === current ? " cur" : "") + (lit ? " hot" : "")} />;
      })}</div>
      <div className="ms-keys-row">
      {whites.map((note, index) => <button key={note} type="button" className={classes(note, false)} title={title(note)}
        style={{ left: `${index * whiteWidth}%`, width: `${whiteWidth}%` }} aria-label={title(note)}
        onPointerDown={down(note)} onPointerEnter={enter(note)}>
        {note % 12 === 0 && <span>{noteName(note)}</span>}
      </button>)}
      {keys.filter((n) => isBlack(n)).map((note) => {
        const before = whites.filter((w) => w < note).length;
        return <button key={note} type="button" className={classes(note, true)} title={title(note)} aria-label={title(note)}
          style={{ left: `${(before - .32) * whiteWidth}%`, width: `${whiteWidth * .64}%` }}
          onPointerDown={down(note)} onPointerEnter={enter(note)} />;
      })}
      </div>
    </div>
  </div>;
}

// ---------------- window ----------------
export function MultisampleWindow({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const { telemetry, info, refresh } = useMultisample(ctx.plugin);
  const trackId = useTrackId(ctx.plugin);
  const preview = usePreview(trackId);
  const [low, high] = useKeySpan(info, telemetry, 5);
  return <div className="ms-window">
    <WindowHeader ctx={ctx} info={info} telemetry={telemetry} refresh={refresh} />
    <div className="ms-window-main">
      <ZoneMap info={info} telemetry={telemetry} low={low} high={high} preview={preview} />
      <div className="ms-window-row">
        <EnvelopeCard ctx={ctx} p={p} size="m" />
        <FilterCard ctx={ctx} p={p} size="m" />
        <PlayCard ctx={ctx} p={p} size="m" full />
      </div>
    </div>
    <KeyboardStrip ctx={ctx} p={p} info={info} telemetry={telemetry} low={low} high={high} preview={preview} trackId={trackId} />
  </div>;
}
