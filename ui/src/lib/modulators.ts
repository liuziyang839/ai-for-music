// Track modulators (LFO / envelope follower / step): shared model, defaults,
// ranges, Chinese descriptions and a reference evaluator used for the shape
// preview in the editor and by the browser mock. The host is authoritative.

export type ModulatorType = "lfo" | "envelope" | "step";
export type LfoShape = "sine" | "triangle" | "saw_up" | "saw_down" | "square" | "sample_hold" | "smooth_random";
export type ModulatorTarget =
  | { instanceId: string; parameterId: string; depth: number; macroId?: undefined }
  | { macroId: string; depth: number; instanceId?: undefined; parameterId?: undefined };

export interface ModulatorSettings {
  bipolar: boolean;
  shape: LfoShape; sync: "tempo" | "free"; rate: number; phase: number; retrigger: "transport" | "note"; smooth: number;
  source: string; attackMs: number; releaseMs: number; gainDb: number;
  steps: number[]; stepBeats: number; glide: number;
}
export interface Modulator extends Partial<ModulatorSettings> {
  id: string; type: ModulatorType; name: string; enabled: boolean;
  targets: ModulatorTarget[]; value?: number;
}
export interface ModulatorBank { trackId: string; modulators: Modulator[]; revision: number }
export interface ModulatorValues {
  values: Record<string, number>;
  targets: { instanceId?: string; parameterId?: string; macroId?: string; base: number; modulated: number }[];
}

export const MAX_MODULATORS = 8;
export const MAX_TARGETS = 32;
export const MAX_STEPS = 32;

export const TYPE_LABEL: Record<ModulatorType, string> = { lfo: "LFO", envelope: "包络跟随", step: "步进" };
export const TYPE_HINT: Record<ModulatorType, string> = {
  lfo: "按节拍或频率周期性摆动参数",
  envelope: "跟随音量起伏推动参数，可用其他轨道做侧链",
  step: "按格子一步一步改变参数，像步进音序器",
};
export const SHAPES: { id: LfoShape; label: string }[] = [
  { id: "sine", label: "正弦" }, { id: "triangle", label: "三角" }, { id: "saw_up", label: "上升锯齿" },
  { id: "saw_down", label: "下降锯齿" }, { id: "square", label: "方波" },
  { id: "sample_hold", label: "随机阶梯" }, { id: "smooth_random", label: "平滑随机" },
];

export const DEFAULTS: Record<ModulatorType, Partial<ModulatorSettings>> = {
  lfo: { shape: "sine", sync: "tempo", rate: 1, phase: 0, bipolar: true, retrigger: "transport", smooth: 0 },
  envelope: { source: "", attackMs: 10, releaseMs: 150, gainDb: 0, bipolar: false },
  step: { steps: [1, .5, .75, .25, 1, 0, .5, .25], stepBeats: .25, glide: 0, bipolar: false },
};

/** Inclusive ranges, mirrored from the host's validation. */
export const RANGES = {
  rateBeats: [0.0625, 64], rateHz: [0.01, 40], phase: [0, 1], smooth: [0, 1],
  attackMs: [0.1, 500], releaseMs: [5, 5000], gainDb: [-24, 24],
  stepBeats: [0.0625, 4], glide: [0, 1], depth: [-1, 1],
} as const;

/** Tempo-synced rate choices (beats per cycle), shown as note values. */
export const BEAT_RATES: { beats: number; label: string }[] = [
  { beats: 0.0625, label: "1/64" }, { beats: 0.125, label: "1/32" }, { beats: 1 / 6, label: "1/16T" }, { beats: 0.25, label: "1/16" },
  { beats: 1 / 3, label: "1/8T" }, { beats: 0.375, label: "1/16." }, { beats: 0.5, label: "1/8" }, { beats: 2 / 3, label: "1/4T" },
  { beats: 0.75, label: "1/8." }, { beats: 1, label: "1/4" }, { beats: 1.5, label: "1/4." }, { beats: 2, label: "1/2" },
  { beats: 3, label: "1/2." }, { beats: 4, label: "1 小节" }, { beats: 8, label: "2 小节" }, { beats: 16, label: "4 小节" },
  { beats: 32, label: "8 小节" }, { beats: 64, label: "16 小节" },
];
export const STEP_LENGTHS = BEAT_RATES.filter((r) => r.beats >= 0.0625 && r.beats <= 4);

export const clamp = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, v));
const near = (a: number, b: number) => Math.abs(a - b) < 1e-6;

export function beatLabel(beats: number) {
  return BEAT_RATES.find((r) => near(r.beats, beats))?.label ?? `${+beats.toFixed(3)} 拍`;
}
export function hzLabel(hz: number) { return hz >= 10 ? `${hz.toFixed(1)} Hz` : `${+hz.toFixed(2)} Hz`; }
export function msLabel(ms: number) { return ms >= 1000 ? `${+(ms / 1000).toFixed(2)} s` : `${ms >= 10 ? Math.round(ms) : +ms.toFixed(1)} ms`; }

export function withDefaults(m: Modulator): Modulator & ModulatorSettings {
  return { ...DEFAULTS.lfo, ...DEFAULTS.envelope, ...DEFAULTS.step, ...DEFAULTS[m.type], ...m } as Modulator & ModulatorSettings;
}

export function nextName(type: ModulatorType, existing: Modulator[]) {
  const base = TYPE_LABEL[type] === "包络跟随" ? "包络" : TYPE_LABEL[type];
  for (let n = 1; ; n++) if (!existing.some((m) => m.name === `${base} ${n}`)) return `${base} ${n}`;
}

export const targetKey = (t: { instanceId?: string; parameterId?: string; macroId?: string }) =>
  t.macroId ? `macro:${t.macroId}` : `${t.instanceId}:${t.parameterId}`;

// ---------- reference evaluation ----------

function hash01(n: number) {
  let x = (Math.floor(n) * 0x9E3779B1) ^ 0x85EBCA6B;
  x = Math.imul(x ^ (x >>> 16), 0x7FEB352D);
  x = Math.imul(x ^ (x >>> 15), 0x846CA68B);
  return ((x ^ (x >>> 16)) >>> 0) / 4294967296;
}

/** One LFO cycle position (0..1) -> unipolar output 0..1. */
export function lfoShape(shape: LfoShape, t: number, cycle = 0, smooth = 0) {
  const x = ((t % 1) + 1) % 1;
  switch (shape) {
    case "sine": return 0.5 - 0.5 * Math.cos(2 * Math.PI * x);
    case "triangle": return x < 0.5 ? x * 2 : 2 - x * 2;
    case "saw_up": return x;
    case "saw_down": return 1 - x;
    case "square": return x < 0.5 ? 1 : 0;
    case "sample_hold": {
      const a = hash01(cycle - 1), b = hash01(cycle);
      const s = clamp(smooth, 0, 1);
      return s > 0 && x < s ? a + (b - a) * (0.5 - 0.5 * Math.cos(Math.PI * x / s)) : b;
    }
    case "smooth_random": {
      const a = hash01(cycle), b = hash01(cycle + 1);
      return a + (b - a) * (0.5 - 0.5 * Math.cos(Math.PI * x));
    }
  }
}

/** Output of an LFO or step modulator at a song position, -1..1 when bipolar else 0..1. */
export function evaluate(m: Modulator, beat: number, bpm = 120) {
  const s = withDefaults(m);
  let u: number;
  if (m.type === "step") {
    const steps = s.steps.length ? s.steps : [0];
    const pos = beat / s.stepBeats;
    const i = Math.floor(pos), f = pos - i;
    const cur = steps[((i % steps.length) + steps.length) % steps.length];
    const next = steps[(((i + 1) % steps.length) + steps.length) % steps.length];
    const g = clamp(s.glide, 0, 1);
    u = g > 0 && f > 1 - g ? cur + (next - cur) * ((f - (1 - g)) / g) : cur;
  } else if (m.type === "lfo") {
    const cycles = s.sync === "tempo" ? beat / s.rate : (beat * 60 / bpm) * s.rate;
    const t = cycles + s.phase;
    u = lfoShape(s.shape, t, Math.floor(t), s.smooth);
  } else u = 0;
  return s.bipolar ? u * 2 - 1 : u;
}

/** Normalised parameter value after one modulation source. */
export const applyDepth = (base: number, output: number, depth: number) => clamp(base + output * depth, 0, 1);

/** Sample one display window for the shape preview: `count` points across `beats`. */
export function previewPoints(m: Modulator, beats: number, count: number, startBeat = 0, bpm = 120) {
  const out: number[] = [];
  for (let i = 0; i < count; i++) out.push(evaluate(m, startBeat + (beats * i) / (count - 1), bpm));
  return out;
}

/** How many beats to show so the preview contains a readable number of cycles. */
export function previewBeats(m: Modulator, bpm = 120) {
  const s = withDefaults(m);
  if (m.type === "step") return s.steps.length * s.stepBeats;
  const cycle = s.sync === "tempo" ? s.rate : (bpm / 60) / s.rate;
  return clamp(cycle * 2, 0.25, 64);
}

// ---------- descriptions ----------

export function describe(m: Modulator, trackName?: (id: string) => string | undefined) {
  const s = withDefaults(m);
  if (m.type === "lfo") {
    const rate = s.sync === "tempo" ? `每 ${beatLabel(s.rate)} 一圈` : hzLabel(s.rate);
    const shape = SHAPES.find((x) => x.id === s.shape)?.label ?? s.shape;
    return `${shape} · ${rate}${s.retrigger === "note" ? " · 每个音符重启" : ""}`;
  }
  if (m.type === "envelope") {
    const src = s.source ? `侧链：${trackName?.(s.source) ?? "其他轨道"}` : "跟随本轨";
    return `${src} · 起 ${msLabel(s.attackMs)} · 放 ${msLabel(s.releaseMs)}`;
  }
  return `${s.steps.length} 步 · 每步 ${beatLabel(s.stepBeats)}${s.glide > 0 ? " · 滑音" : ""}`;
}

export const depthLabel = (depth: number) => `${depth > 0 ? "+" : ""}${Math.round(depth * 100)}%`;
