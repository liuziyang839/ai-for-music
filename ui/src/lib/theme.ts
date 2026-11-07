import { create } from "zustand";
import { luminance, mix, onColor } from "./color";

/** The handful of colours a theme is defined by; everything else is derived. */
export interface ThemeBase {
  bg: string;        // window background / lanes
  panel: string;     // panels, headers
  text: string;
  accent: string;    // selection, active tools, focus
  playhead: string;
  cycle: string;     // loop range
  mute: string;
  solo: string;
  record: string;
  trackColors: string[];
}

export interface Preset { id: string; name: string; note: string; base: ThemeBase }

const VIVID = ["#ff8a3d", "#f5c542", "#9bd14b", "#36c9a0", "#3fb2ef", "#5c7cfa", "#a275f5", "#ec6fb9", "#f2555a", "#a7afba"];
const SOFT = ["#e0915a", "#d9bf5c", "#93bb63", "#55b79b", "#5aa6d6", "#6f86d9", "#9a82d4", "#cf7fae", "#d66a6a", "#9aa1ab"];

export const PRESETS: Preset[] = [
  { id: "graphite", name: "石墨", note: "中性深灰 · 橙色强调（默认）", base: {
    bg: "#17181a", panel: "#212225", text: "#e6e8eb", accent: "#ff7a2f", playhead: "#f1f3f5", cycle: "#e3b842",
    mute: "#3b9eff", solo: "#f2c94c", record: "#ff4d4f", trackColors: VIVID } },
  { id: "midnight", name: "午夜", note: "深蓝黑 · 青色强调", base: {
    bg: "#0f131a", panel: "#171c25", text: "#e3e9f2", accent: "#2ec7ff", playhead: "#ffffff", cycle: "#2ec7ff",
    mute: "#5a8cff", solo: "#ffd166", record: "#ff5470", trackColors: VIVID } },
  { id: "moss", name: "苔原", note: "墨绿灰 · 青柠强调", base: {
    bg: "#151815", panel: "#1e221e", text: "#e4eae2", accent: "#b5e04a", playhead: "#f4f7ef", cycle: "#b5e04a",
    mute: "#4aa8ff", solo: "#f2c94c", record: "#ff5a4a", trackColors: SOFT } },
  { id: "studio", name: "经典", note: "暖灰 · 琥珀显示屏", base: {
    bg: "#1a1c1f", panel: "#26292d", text: "#dde1e6", accent: "#ff9a2e", playhead: "#ffffff", cycle: "#d9b440",
    mute: "#4aa8ff", solo: "#f2c94c", record: "#ff4a4a", trackColors: SOFT } },
  { id: "mist", name: "雾灰", note: "浅色 · 适合白天", base: {
    bg: "#b9bcc1", panel: "#cfd2d6", text: "#1c1e21", accent: "#ff6a14", playhead: "#111214", cycle: "#c9971a",
    mute: "#1f7ae0", solo: "#d9a400", record: "#e0282e", trackColors: VIVID } },
];

/** Fully derived tokens used by CSS (as variables) and canvases. */
export function derive(b: ThemeBase) {
  const dark = luminance(b.bg) < 0.25;
  const shade = dark ? "#000000" : "#000000";
  const lift = b.text;
  const lane = mix(b.bg, b.panel, 0.35);
  const t = {
    dark,
    app: b.bg,
    panel: b.panel,
    panel2: mix(b.panel, lift, 0.04),
    panel3: mix(b.panel, lift, 0.085),
    raised: mix(b.panel, lift, 0.13),
    inset: dark ? mix(b.bg, shade, 0.28) : mix(b.bg, "#ffffff", 0.35),
    lane,
    laneAlt: dark ? mix(lane, shade, 0.14) : mix(lane, shade, 0.05),
    laneEnd: dark ? mix(b.bg, shade, 0.2) : mix(b.bg, shade, 0.06),
    seam: dark ? mix(b.bg, shade, 0.55) : mix(b.bg, shade, 0.22),
    text: b.text,
    text2: mix(b.text, b.panel, 0.32),
    text3: mix(b.text, b.panel, 0.56),
    accent: b.accent,
    accentText: onColor(b.accent),
    accentSoft: mix(b.panel, b.accent, 0.18),
    playhead: b.playhead,
    cycle: b.cycle,
    cycleText: onColor(b.cycle),
    mute: b.mute, solo: b.solo, record: b.record,
    gridBar: mix(lane, lift, dark ? 0.15 : 0.22),
    gridBeat: mix(lane, lift, dark ? 0.075 : 0.11),
    gridSub: mix(lane, lift, dark ? 0.035 : 0.06),
    ruler: mix(b.panel, lift, 0.03),
    rulerText: mix(b.text, b.panel, 0.2),
    rulerTick: mix(b.text, b.panel, 0.6),
    rowWhite: mix(lane, lift, dark ? 0.035 : 0.12),
    rowBlack: dark ? mix(lane, shade, 0.18) : mix(lane, shade, 0.06),
    keyWhite: dark ? "#e9ebee" : "#f7f8f9",
    keyBlack: dark ? "#1b1c1f" : "#2a2c30",
    regionBody: (c: string, sel: boolean) => (sel ? mix(c, "#ffffff", dark ? 0.16 : 0.3) : mix(c, lane, dark ? 0.3 : 0.12)),
    regionHead: (c: string, sel: boolean) => (sel ? mix(c, "#ffffff", dark ? 0.34 : 0.5) : mix(c, "#000000", dark ? 0.14 : 0.05)),
    regionInk: "rgba(10, 11, 12, 0.72)",
    trackColors: b.trackColors,
  };
  return t;
}
export type Tokens = ReturnType<typeof derive>;

const STORAGE = "afm.theme.v1";
interface Saved { preset: string; overrides: Partial<ThemeBase> }
function load(): Saved {
  try {
    const raw = localStorage.getItem(STORAGE);
    if (raw) return JSON.parse(raw);
  } catch { /* storage unavailable */ }
  return { preset: "graphite", overrides: {} };
}

/** Live tokens for canvas code (read every frame, no React render needed). */
export let T: Tokens = derive(PRESETS[0].base);

function applyCss(t: Tokens) {
  const r = document.documentElement.style;
  const vars: Record<string, string> = {
    app: t.app, panel: t.panel, "panel-2": t.panel2, "panel-3": t.panel3, raised: t.raised, inset: t.inset,
    lane: t.lane, "lane-end": t.laneEnd, seam: t.seam, text: t.text, "text-2": t.text2, "text-3": t.text3,
    accent: t.accent, "accent-text": t.accentText, "accent-soft": t.accentSoft,
    playhead: t.playhead, cycle: t.cycle, mute: t.mute, solo: t.solo, rec: t.record,
  };
  for (const [k, v] of Object.entries(vars)) r.setProperty("--" + k, v);
  document.documentElement.style.colorScheme = t.dark ? "dark" : "light";
}

interface ThemeState extends Saved {
  base: ThemeBase;
  setPreset: (id: string) => void;
  override: (p: Partial<ThemeBase>) => void;
  reset: () => void;
}

function resolve(s: Saved): ThemeBase {
  const p = PRESETS.find((x) => x.id === s.preset) ?? PRESETS[0];
  return { ...p.base, ...s.overrides };
}

export const useTheme = create<ThemeState>((set, get) => {
  const saved = load();
  const commit = (s: Saved) => {
    const base = resolve(s);
    T = derive(base);
    applyCss(T);
    try { localStorage.setItem(STORAGE, JSON.stringify(s)); } catch { /* ignore */ }
    set({ ...s, base });
  };
  queueMicrotask(() => commit(saved));
  return {
    ...saved,
    base: resolve(saved),
    setPreset: (id) => commit({ preset: id, overrides: {} }),
    override: (p) => commit({ preset: get().preset, overrides: { ...get().overrides, ...p } }),
    reset: () => commit({ preset: get().preset, overrides: {} }),
  };
});

// Apply immediately at import time so the first paint uses the saved theme.
{
  const s = load();
  T = derive(resolve(s));
  if (typeof document !== "undefined") applyCss(T);
}
