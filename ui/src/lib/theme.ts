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

/** How the score page is coloured. Kept apart from the preset so it survives switching presets. */
export type ScoreMode = "theme" | "paper" | "custom";
export interface ScoreLook { mode: ScoreMode; paper: string; ink: string }
export const SCORE_DEFAULT: ScoreLook = { mode: "theme", paper: "#efe3c8", ink: "#3b2a1c" };
/** Classic engraving: warm off-white page, near-black ink (Dorico/Sibelius default look). */
export const SCORE_PAPER = { paper: "#f7f4ec", ink: "#1d1c1a" };

/** Score page colours: paper, ink, secondary ink (rests, ledger hints), selection and playhead. */
export function scoreColors(t: { dark: boolean; lane: string; text: string; accent: string; playhead: string }, look: ScoreLook) {
  if (look.mode === "theme") {
    return { paper: t.lane, ink: t.text, dim: mix(t.text, t.lane, 0.42), accent: t.accent, playhead: t.playhead, dark: t.dark };
  }
  const { paper, ink } = look.mode === "paper" ? SCORE_PAPER : look;
  const dark = luminance(paper) < 0.25;
  // Selection must read on the page: push the accent toward the ink side until it has contrast.
  let accent = t.accent;
  for (let i = 0; i < 4 && Math.abs(luminance(accent) - luminance(paper)) < 0.28; i++) accent = mix(accent, dark ? "#ffffff" : "#000000", 0.22);
  return { paper, ink, dim: mix(ink, paper, 0.42), accent, playhead: accent, dark };
}

const VIVID = ["#ff8a3d", "#f5c542", "#9bd14b", "#36c9a0", "#3fb2ef", "#5c7cfa", "#a275f5", "#ec6fb9", "#f2555a", "#a7afba"];
const SOFT = ["#e0915a", "#d9bf5c", "#93bb63", "#55b79b", "#5aa6d6", "#6f86d9", "#9a82d4", "#cf7fae", "#d66a6a", "#9aa1ab"];

const EARTH = ["#c97b4f", "#c9a24f", "#7fa35a", "#4f9c86", "#4f8fb8", "#6a78c2", "#8b72b8", "#b8708f", "#c45c5c", "#8a8f86"];

// Defaults first, then palettes in the spirit of the major hosts, then eye-care ones.
export const PRESETS: Preset[] = [
  { id: "graphite", name: "石墨", note: "中性深灰 · 蓝色强调", base: {
    bg: "#17181a", panel: "#212225", text: "#e6e8eb", accent: "#4d8dff", playhead: "#f1f3f5", cycle: "#e3b842",
    mute: "#5aa9e6", solo: "#f2c94c", record: "#ff4d4f", trackColors: VIVID } },
  { id: "mist", name: "雾灰", note: "浅灰 · 适合白天", base: {
    bg: "#b9bcc1", panel: "#cfd2d6", text: "#1c1e21", accent: "#2f74e0", playhead: "#111214", cycle: "#c9971a",
    mute: "#1f7ae0", solo: "#d9a400", record: "#e0282e", trackColors: VIVID } },
  { id: "steel", name: "钢蓝", note: "冷灰蓝 · 亮蓝强调 · 灵感来自 Cubase", base: {
    bg: "#1c2025", panel: "#292e35", text: "#d9dee5", accent: "#3fa2ff", playhead: "#ffffff", cycle: "#c9a64b",
    mute: "#5d8fd8", solo: "#f2c94c", record: "#ff4f4f", trackColors: VIVID } },
  { id: "slate", name: "石板", note: "灰绿蓝 · 杏色强调 · 灵感来自 FL Studio", base: {
    bg: "#252c30", panel: "#343d42", text: "#dfe6e9", accent: "#f7a35b", playhead: "#ffffff", cycle: "#98d06a",
    mute: "#5aa9e6", solo: "#f5d05c", record: "#ff5c5c", trackColors: SOFT } },
  { id: "carbon", name: "碳黑", note: "深炭黑 · 天蓝强调 · 灵感来自 Logic Pro", base: {
    bg: "#19191b", panel: "#29292c", text: "#e8e8ea", accent: "#2f95ff", playhead: "#ffffff", cycle: "#f2c94c",
    mute: "#5aa9e6", solo: "#ffd84d", record: "#ff453a", trackColors: VIVID } },
  { id: "sand", name: "沙岩", note: "中性浅灰 · 琥珀强调 · 灵感来自 Ableton Live", base: {
    bg: "#a3a5a7", panel: "#bfc1c3", text: "#141516", accent: "#e8892c", playhead: "#111111", cycle: "#3f7fd0",
    mute: "#2f6fbf", solo: "#c99400", record: "#d93232", trackColors: VIVID } },
  { id: "dusk", name: "暮色", note: "黑灰 · 橙红强调 · 灵感来自 Bitwig Studio", base: {
    bg: "#18181a", panel: "#232326", text: "#e3e3e6", accent: "#ff6b35", playhead: "#ffffff", cycle: "#f3c74b",
    mute: "#5aa9e6", solo: "#f3c74b", record: "#ff4747", trackColors: VIVID } },
  { id: "eyecare", name: "护眼绿", note: "豆沙绿底色 · 低亮度对比 · 长时间使用", base: {
    bg: "#b5d3ba", panel: "#c9e4cd", text: "#1d2b22", accent: "#2b7a5e", playhead: "#14211a", cycle: "#a8822a",
    mute: "#2d6fbf", solo: "#b88a00", record: "#c9363b", trackColors: EARTH } },
  { id: "parchment", name: "羊皮纸", note: "暖米色 · 陶土强调 · 柔和不刺眼（默认）", base: {
    bg: "#ded6c6", panel: "#eee7da", text: "#2d2822", accent: "#bf5f3a", playhead: "#231f1a", cycle: "#a77d2a",
    mute: "#3a6ea5", solo: "#b88a00", record: "#c23b32", trackColors: EARTH } },
  { id: "solarized", name: "夜读", note: "低对比深青 · 护眼深色 · 类似 Solarized Dark", base: {
    bg: "#002b36", panel: "#073642", text: "#c3cfd0", accent: "#2aa198", playhead: "#eee8d5", cycle: "#b58900",
    mute: "#268bd2", solo: "#b58900", record: "#dc322f", trackColors: SOFT } },
  { id: "night", name: "深夜蓝", note: "柔和深灰 · 淡蓝强调 · 晚上用", base: {
    bg: "#1b1c1e", panel: "#26272a", text: "#dcdde0", accent: "#8ab4f8", playhead: "#f1f3f4", cycle: "#fdd663",
    mute: "#8ab4f8", solo: "#fdd663", record: "#f28b82", trackColors: SOFT } },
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
/** Default look for new installs. */
export const DEFAULT_PRESET = "parchment";
/** v2: the default moved from graphite to parchment. */
interface Saved { preset: string; overrides: Partial<ThemeBase>; score?: ScoreLook; v?: 2 }
function load(): Saved {
  try {
    const raw = localStorage.getItem(STORAGE);
    if (raw) {
      const saved: Saved = JSON.parse(raw);
      // Every start used to save the theme, so an untouched v1 "graphite" is just the old default: move it to
      // the new default once. A preset or colour tweak the user picked stays as it is.
      if (saved.v !== 2 && saved.preset === "graphite" && !Object.keys(saved.overrides ?? {}).length)
        return { ...saved, preset: DEFAULT_PRESET, overrides: {}, v: 2 };
      return { ...saved, overrides: saved.overrides ?? {}, v: 2 };
    }
  } catch { /* storage unavailable */ }
  return { preset: DEFAULT_PRESET, overrides: {}, v: 2 };
}
const defaultPreset = () => PRESETS.find((x) => x.id === DEFAULT_PRESET) ?? PRESETS[0];

/** Live tokens for canvas code (read every frame, no React render needed). */
export let T: Tokens = derive(defaultPreset().base);

function applyCss(t: Tokens, look: ScoreLook = SCORE_DEFAULT) {
  const r = document.documentElement.style;
  const vars: Record<string, string> = {
    app: t.app, panel: t.panel, "panel-2": t.panel2, "panel-3": t.panel3, raised: t.raised, inset: t.inset,
    lane: t.lane, "lane-end": t.laneEnd, seam: t.seam, text: t.text, "text-2": t.text2, "text-3": t.text3,
    accent: t.accent, "accent-text": t.accentText, "accent-soft": t.accentSoft,
    playhead: t.playhead, cycle: t.cycle, mute: t.mute, solo: t.solo, rec: t.record,
  };
  const sc = scoreColors(t, look);
  Object.assign(vars, { "score-paper": sc.paper, "score-ink": sc.ink, "score-dim": sc.dim, "score-accent": sc.accent, "score-playhead": sc.playhead });
  for (const [k, v] of Object.entries(vars)) r.setProperty("--" + k, v);
  document.documentElement.style.colorScheme = t.dark ? "dark" : "light";
}

interface ThemeState extends Saved {
  base: ThemeBase;
  score: ScoreLook;
  setScore: (p: Partial<ScoreLook>) => void;
  setPreset: (id: string) => void;
  override: (p: Partial<ThemeBase>) => void;
  reset: () => void;
}

function resolve(s: Saved): ThemeBase {
  const p = PRESETS.find((x) => x.id === s.preset) ?? defaultPreset();
  return { ...p.base, ...s.overrides };
}

export const useTheme = create<ThemeState>((set, get) => {
  const saved = load();
  const commit = (s: Saved) => {
    const base = resolve(s);
    const score = { ...SCORE_DEFAULT, ...s.score };
    T = derive(base);
    applyCss(T, score);
    // Preset-specific styling hooks (e.g. the parchment theme's amber LCD in lcd.css).
    // (The node test harness stubs documentElement with only `style`, so dataset may be missing.)
    const dataset = document.documentElement.dataset as DOMStringMap | undefined;
    if (dataset) dataset.themePreset = (PRESETS.find((x) => x.id === s.preset) ?? defaultPreset()).id;
    try { localStorage.setItem(STORAGE, JSON.stringify(s)); } catch { /* ignore */ }
    set({ ...s, base, score });
  };
  queueMicrotask(() => commit(saved));
  return {
    ...saved,
    base: resolve(saved),
    score: { ...SCORE_DEFAULT, ...saved.score },
    setPreset: (id) => commit({ preset: id, overrides: {}, score: get().score, v: 2 }),
    override: (p) => commit({ preset: get().preset, overrides: { ...get().overrides, ...p }, score: get().score, v: 2 }),
    reset: () => commit({ preset: get().preset, overrides: {}, score: get().score, v: 2 }),
    setScore: (p) => commit({ preset: get().preset, overrides: get().overrides, score: { ...get().score, ...p }, v: 2 }),
  };
});

// Apply immediately at import time so the first paint uses the saved theme.
{
  const s = load();
  T = derive(resolve(s));
  if (typeof document !== "undefined") applyCss(T, { ...SCORE_DEFAULT, ...s.score });
}
