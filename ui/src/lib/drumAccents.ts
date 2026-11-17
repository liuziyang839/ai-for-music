// Drum row helpers: paint strokes across steps and one-click velocity shapes ("力度型"),
// in the spirit of Live 12's velocity shaping and the TR-style accent row.
import type { DrumLane, DrumStep } from "../bridge/types";

export const ACCENT_STRONG = 115;
export const ACCENT_MEDIUM = 85;
export const ACCENT_SOFT = 65;

export type AccentShape = "beat" | "alternate" | "downbeat" | "crescendo" | "decrescendo" | "humanize" | "flat";

export const ACCENT_SHAPES: { id: AccentShape; label: string; note: string }[] = [
  { id: "beat", label: "拍位重音", note: "正拍重、反拍中、其余轻，16 分镲片的常用律动" },
  { id: "alternate", label: "重轻交替", note: "按点亮的顺序一重一轻" },
  { id: "downbeat", label: "每拍首下重", note: "每拍第一下重，其余轻" },
  { id: "crescendo", label: "渐强", note: "从轻到重" },
  { id: "decrescendo", label: "渐弱", note: "从重到轻" },
  { id: "humanize", label: "人性化", note: "在现有力度上做 ±10 的细小变化，每次结果相同" },
  { id: "flat", label: "统一力度", note: "全部设为 100" },
];

const clampVel = (v: number) => Math.max(1, Math.min(127, Math.round(v)));
const EPS = 1e-6;

/** Deterministic 0..1 noise per (note, index) so humanize is repeatable and undo-friendly. */
function noise(note: number, index: number) {
  let x = (note * 73856093) ^ (index * 19349663) ^ 0x5bd1e995;
  x = Math.imul(x ^ (x >>> 15), 0x2c1b3c6d);
  x = Math.imul(x ^ (x >>> 12), 0x297a2d39);
  return ((x ^ (x >>> 15)) >>> 0) / 4294967296;
}

/** Apply a velocity shape to the lit steps of one row. `rate` is the row's step length in beats. */
export function shapeVelocities(lane: DrumLane, rate: number, shape: AccentShape): DrumLane {
  const lit = [...lane.steps].sort((a, b) => a.index - b.index);
  const n = lit.length;
  const velocity = (step: DrumStep, order: number): number => {
    const beat = step.index * rate;
    const frac = beat - Math.floor(beat + EPS);
    const onBeat = Math.abs(frac) < EPS || Math.abs(frac - 1) < EPS;
    switch (shape) {
      case "beat": return onBeat ? ACCENT_STRONG : Math.abs(frac - 0.5) < EPS ? ACCENT_MEDIUM : ACCENT_SOFT;
      case "alternate": return order % 2 ? ACCENT_SOFT : ACCENT_STRONG;
      case "downbeat": return onBeat ? ACCENT_STRONG : ACCENT_SOFT;
      case "crescendo": return n < 2 ? step.velocity : 50 + (70 * order) / (n - 1);
      case "decrescendo": return n < 2 ? step.velocity : 120 - (70 * order) / (n - 1);
      case "humanize": return step.velocity + Math.round((noise(lane.note, step.index) * 2 - 1) * 10);
      case "flat": return 100;
    }
  };
  const next = new Map(lit.map((step, order) => [step.index, clampVel(velocity(step, order))]));
  return { ...lane, steps: lane.steps.map((s) => ({ ...s, velocity: next.get(s.index) ?? s.velocity })) };
}

/** One cell of a paint stroke: light it (keeping an existing hit) or clear it. */
export function paintStep(lane: DrumLane, index: number, on: boolean, make: (index: number) => DrumStep): DrumLane {
  const has = lane.steps.some((s) => s.index === index);
  if (on === has) return lane;
  return { ...lane, steps: on ? [...lane.steps, make(index)].sort((a, b) => a.index - b.index) : lane.steps.filter((s) => s.index !== index) };
}
