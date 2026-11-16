// Logical Editor: structured "find these notes, then do this" rules, see docs/bridge-protocol.md midi.logical.
// The evaluator here is the reference used by the browser mock and UI tests; the host is the source of truth.
import type { Note } from "../bridge/types";

export type LogicalMode = "select" | "transform" | "delete" | "copy";
export type CondProperty = "pitch" | "pitchClass" | "velocity" | "length" | "position" | "beatPosition" | "barBeat"
  | "chance" | "muted" | "inScale" | "chordRank" | "chordSize" | "index";
export type CondOp = "eq" | "ne" | "lt" | "le" | "gt" | "ge" | "inside" | "outside" | "in" | "every";
export interface LogicalCondition {
  property: CondProperty; op: CondOp; value?: number | boolean; value2?: number; values?: number[];
  not?: boolean; grid?: number; tolerance?: number;
}
export type ActProperty = "pitch" | "velocity" | "length" | "position" | "chance" | "muted";
export type ActOp = "set" | "add" | "mirror" | "random" | "toScale" | "multiply" | "compress" | "limit" | "toggle";
export interface LogicalAction { property: ActProperty; op: ActOp; value?: number | boolean; value2?: number }
export interface LogicalRule { mode: LogicalMode; conditions: LogicalCondition[]; actions: LogicalAction[] }
export interface LogicalPreset extends LogicalRule { name: string; description?: string }
export interface LogicalTarget { clipId: string; noteIndices?: number[] }
export interface LogicalClipResult { clipId: string; matched: number[]; noteIds?: string[]; notes?: Note[] }
export interface LogicalResult { changed: boolean; clips: LogicalClipResult[]; matchedCount: number; clamped: number }

export const MAX_CONDITIONS = 12;
export const TICK = 1 / 960;

export const MODES: { id: LogicalMode; label: string; hint: string; verb: string }[] = [
  { id: "select", label: "选中", hint: "只在钢琴卷帘里选中命中的音符，不改工程", verb: "选中" },
  { id: "transform", label: "修改", hint: "按下面的动作修改命中的音符", verb: "修改" },
  { id: "delete", label: "删除", hint: "删除命中的音符", verb: "删除" },
  { id: "copy", label: "叠加副本", hint: "保留原音符，再按动作加一份副本（例如叠八度）", verb: "叠加" },
];

type Kind = "number" | "bool" | "pitch" | "pitchClass" | "rank" | "percent";
interface PropMeta { label: string; kind: Kind; ops: CondOp[]; min: number; max: number; step: number; unit?: string; def: number }
const CMP: CondOp[] = ["eq", "ne", "lt", "le", "gt", "ge", "inside", "outside"];
export const COND_PROPS: Record<CondProperty, PropMeta> = {
  pitch: { label: "音高", kind: "pitch", ops: CMP, min: 0, max: 127, step: 1, def: 60 },
  pitchClass: { label: "音名", kind: "pitchClass", ops: ["in"], min: 0, max: 11, step: 1, def: 0 },
  velocity: { label: "力度", kind: "number", ops: CMP, min: 1, max: 127, step: 1, def: 64 },
  length: { label: "长度", kind: "number", ops: CMP, min: 0, max: 4096, step: 0.0625, unit: "拍", def: 0.25 },
  position: { label: "片段内位置", kind: "number", ops: CMP, min: 0, max: 100000, step: 0.25, unit: "拍", def: 0 },
  beatPosition: { label: "格内位置", kind: "number", ops: ["eq", "lt", "ge", "inside", "outside"], min: 0, max: 16, step: 0.0625, unit: "拍", def: 0.5 },
  barBeat: { label: "小节内第几拍", kind: "number", ops: ["eq", "ne", "inside", "outside"], min: 1, max: 32, step: 1, def: 1 },
  chance: { label: "播放概率", kind: "percent", ops: CMP, min: 0, max: 100, step: 1, unit: "%", def: 100 },
  muted: { label: "已静音", kind: "bool", ops: ["eq"], min: 0, max: 1, step: 1, def: 1 },
  inScale: { label: "在调内", kind: "bool", ops: ["eq"], min: 0, max: 1, step: 1, def: 0 },
  chordRank: { label: "和弦中的位置", kind: "rank", ops: ["eq", "ne"], min: -8, max: 7, step: 1, def: -1 },
  chordSize: { label: "同时发声数", kind: "number", ops: CMP, min: 1, max: 32, step: 1, def: 3 },
  index: { label: "音符序号", kind: "number", ops: ["every", ...CMP], min: 0, max: 100000, step: 1, def: 2 },
};
export const OP_LABELS: Record<CondOp, string> = {
  eq: "=", ne: "≠", lt: "<", le: "≤", gt: ">", ge: "≥", inside: "介于", outside: "不在", in: "属于", every: "每隔",
};

interface ActMeta { label: string; ops: ActOp[]; kind: Kind }
export const ACT_PROPS: Record<ActProperty, ActMeta> = {
  pitch: { label: "音高", ops: ["add", "set", "mirror", "random", "toScale"], kind: "pitch" },
  velocity: { label: "力度", ops: ["add", "set", "multiply", "compress", "limit", "random"], kind: "number" },
  length: { label: "长度", ops: ["set", "add", "multiply", "limit", "random"], kind: "number" },
  position: { label: "位置", ops: ["add", "random", "multiply"], kind: "number" },
  chance: { label: "播放概率", ops: ["set", "add"], kind: "percent" },
  muted: { label: "静音", ops: ["set", "toggle"], kind: "bool" },
};
export const ACT_OP_LABELS: Record<ActOp, string> = {
  set: "设为", add: "加", mirror: "围绕翻转", random: "随机", toScale: "吸附到调内", multiply: "乘以",
  compress: "压缩 / 扩展", limit: "限制在", toggle: "切换",
};
/** Units and defaults for each action field, as the dialog shows them. */
export function actionFields(a: Pick<LogicalAction, "property" | "op">): { unit?: string; unit2?: string; two?: boolean; none?: boolean; def: number; def2?: number; min: number; max: number; step: number } {
  const { property: p, op } = a;
  if (op === "toScale" || op === "toggle") return { none: true, def: 0, min: 0, max: 0, step: 1 };
  if (p === "muted") return { def: 1, min: 0, max: 1, step: 1 };
  if (op === "multiply") return { unit: "%", def: p === "velocity" ? 120 : 200, min: 0, max: 1000, step: 1 };
  if (op === "limit") return p === "velocity" ? { two: true, def: 70, def2: 110, min: 1, max: 127, step: 1 } : { two: true, unit: "拍", def: 0.125, def2: 1, min: TICK, max: 4096, step: 0.0625 };
  if (op === "compress") return { two: true, unit: "中心", unit2: "%", def: 90, def2: 50, min: 0, max: 400, step: 1 };
  if (op === "random") return p === "pitch" ? { two: true, unit: "半音", def: -2, def2: 2, min: -48, max: 48, step: 1 }
    : p === "velocity" ? { unit: "±", def: 8, min: 0, max: 126, step: 1 } : { unit: "± tick", def: 10, min: 0, max: 960, step: 1 };
  if (p === "pitch") return op === "add" ? { unit: "半音", def: 12, min: -127, max: 127, step: 1 } : { def: 60, min: 0, max: 127, step: 1 };
  if (p === "velocity") return op === "add" ? { def: -10, min: -126, max: 126, step: 1 } : { def: 100, min: 1, max: 127, step: 1 };
  if (p === "chance") return { unit: "%", def: op === "add" ? -25 : 50, min: op === "add" ? -100 : 0, max: 100, step: 1 };
  // length / position in beats
  return { unit: "拍", def: op === "set" ? 0.25 : p === "position" ? 0.25 : 0.125, min: op === "set" ? TICK : -4096, max: 4096, step: 0.0625 };
}

export function defaultCondition(property: CondProperty): LogicalCondition {
  const m = COND_PROPS[property];
  if (property === "pitchClass") return { property, op: "in", values: [1, 3, 6, 8, 10] };
  if (property === "beatPosition") return { property, op: "inside", value: 0.375, value2: 0.625, grid: 1 };
  if (property === "index") return { property, op: "every", value: 2, value2: 2 };
  if (m.kind === "bool") return { property, op: "eq", value: property === "muted" };
  if (property === "chance") return { property, op: "lt", value: 1 };
  return { property, op: m.ops[0] === "eq" && property !== "chordRank" ? "lt" : m.ops[0], value: m.def };
}
export function defaultAction(property: ActProperty, op = ACT_PROPS[property].ops[0]): LogicalAction {
  const f = actionFields({ property, op });
  if (f.none) return { property, op };
  if (property === "muted") return { property, op, value: true };
  if (property === "chance") return { property, op, value: f.def / 100 };
  return { property, op, value: f.def, ...(f.two ? { value2: f.def2 } : {}) };
}

export const PITCH_CLASSES = ["C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"];
/** Same spelling as lib/music noteName (kept here so this module has no theme dependency). */
export const noteName = (pitch: number) => ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][((pitch % 12) + 12) % 12] + (Math.floor(pitch / 12) - 1);
const fmt = (v: number) => Number.isFinite(v) ? String(Math.round(v * 1000) / 1000) : "？";
const rankText = (r: number) => r === -1 ? "最高音" : r === 0 ? "最低音" : r < 0 ? `第 ${-r} 高` : `第 ${r + 1} 低`;

/** One plain-language line per rule, shown under the editor. */
export function describeCondition(c: LogicalCondition): string {
  const m = COND_PROPS[c.property];
  const show = (v: unknown) => !Number.isFinite(Number(v)) ? "？" : m.kind === "pitch" ? noteName(Number(v)) : m.kind === "percent" ? `${Math.round(Number(v) * 100)}%` : m.kind === "rank" ? rankText(Number(v)) : `${fmt(Number(v))}${m.unit && m.unit !== "%" ? " " + m.unit : ""}`;
  let text: string;
  if (m.kind === "bool") text = c.value ? m.label : `不${m.label.replace(/^已/, "")}`;
  else if (c.property === "chordRank") text = `${c.op === "ne" ? "不是" : "是"}和弦中的${rankText(Number(c.value))}`;
  else if (c.property === "pitchClass") text = `音名是 ${(c.values ?? []).map((v) => PITCH_CLASSES[v]).join(" ") || "（无）"}`;
  else if (c.op === "every") text = `每 ${c.value} 个中的第 ${c.value2} 个`;
  else if (c.op === "inside" || c.op === "outside") text = `${m.label}${c.op === "inside" ? "在" : "不在"} ${show(c.value)}–${show(c.value2)}`;
  else text = `${m.label} ${OP_LABELS[c.op]} ${show(c.value)}`;
  if (c.property === "beatPosition") text += `（每 ${fmt(c.grid ?? 1)} 拍一格）`;
  return c.not ? `不是「${text}」` : text;
}
export function describeAction(a: LogicalAction): string {
  const m = ACT_PROPS[a.property];
  const f = actionFields(a);
  const v = Number(a.value ?? 0), v2 = Number(a.value2 ?? 0);
  const n = (x: number) => !Number.isFinite(x) ? "？" : a.property === "chance" ? `${Math.round(x * 100)}%` : a.property === "pitch" && (a.op === "set" || a.op === "mirror") ? noteName(x) : fmt(x);
  const unit = f.unit && !["中心", "±", "± tick"].includes(f.unit) ? (f.unit === "%" ? "%" : " " + f.unit) : "";
  switch (a.op) {
    case "toScale": return "音高吸附到调内";
    case "toggle": return "切换静音";
    case "add": return `${m.label}${!(v < 0) ? "加" : "减"} ${n(Math.abs(v))}${a.property === "chance" ? "" : unit}`;
    case "set": return a.property === "muted" ? (a.value ? "静音" : "取消静音") : `${m.label}设为 ${n(v)}${a.property === "pitch" || a.property === "chance" ? "" : unit}`;
    case "mirror": return `音高围绕 ${n(v)} 翻转`;
    case "multiply": return `${m.label}乘以 ${fmt(v)}%`;
    case "compress": return `力度以 ${fmt(v)} 为中心缩放到 ${fmt(v2)}%`;
    case "limit": return `${m.label}限制在 ${fmt(v)}–${fmt(v2)}${unit}`;
    case "random": return a.property === "pitch" ? `音高随机偏移 ${fmt(v)}…${fmt(v2)} 半音` : `${m.label}随机 ±${fmt(v)}${a.property === "velocity" ? "" : " tick"}`;
  }
}
export function describeRule(r: LogicalRule): string {
  const where = r.conditions.length ? r.conditions.map(describeCondition).join("，且") + " 的音符" : "全部音符";
  const verb = MODES.find((m) => m.id === r.mode)!.verb;
  if (r.mode === "select" || r.mode === "delete") return `${verb}${where}`;
  const what = r.actions.length ? r.actions.map(describeAction).join("，") : "（还没有动作）";
  return r.mode === "copy" ? `为${where}叠加一份副本：${what}` : `${where}：${what}`;
}

/** Problems the dialog can show before asking the host. Index is 1-based like the host's messages. */
export function ruleProblems(r: LogicalRule): { where: "condition" | "action" | "rule"; index: number; text: string }[] {
  const out: { where: "condition" | "action" | "rule"; index: number; text: string }[] = [];
  if (r.conditions.length > MAX_CONDITIONS) out.push({ where: "rule", index: 0, text: `最多 ${MAX_CONDITIONS} 个条件` });
  r.conditions.forEach((c, i) => {
    const num = (v: unknown) => typeof v === "number" && Number.isFinite(v);
    if (c.property === "pitchClass" && !(c.values?.length)) out.push({ where: "condition", index: i + 1, text: "至少选一个音名" });
    else if (COND_PROPS[c.property].kind !== "bool" && c.property !== "pitchClass" && !num(c.value)) out.push({ where: "condition", index: i + 1, text: "请填写数值" });
    else if ((c.op === "inside" || c.op === "outside" || c.op === "every") && !num(c.value2)) out.push({ where: "condition", index: i + 1, text: "请填写第二个数值" });
    else if (c.op === "every" && (Number(c.value) < 1 || Number(c.value2) < 1 || Number(c.value2) > Number(c.value))) out.push({ where: "condition", index: i + 1, text: "「每 N 个中的第 M 个」要求 1 ≤ M ≤ N" });
  });
  if ((r.mode === "transform" || r.mode === "copy") && !r.actions.length) out.push({ where: "rule", index: 0, text: "至少添加一个动作" });
  r.actions.forEach((a, i) => {
    const f = actionFields(a);
    if (!f.none && a.property !== "muted" && !(typeof a.value === "number" && Number.isFinite(a.value))) out.push({ where: "action", index: i + 1, text: "请填写数值" });
    else if (f.two && !(typeof a.value2 === "number" && Number.isFinite(a.value2))) out.push({ where: "action", index: i + 1, text: "请填写第二个数值" });
  });
  return out;
}
/** Maps host errors such as `Condition 3: …` / `Action 2: …` to a row. */
export function errorRow(message: string): { where: "condition" | "action"; index: number } | null {
  const m = /^(Condition|Action)\s+(\d+)/i.exec(message);
  return m ? { where: m[1].toLowerCase() === "condition" ? "condition" : "action", index: Number(m[2]) } : null;
}

// ---------- reference evaluator (mock + tests) ----------

export interface LogicalContext {
  clipStartBeat: number; clipLengthBeats: number;
  /** Bar start and beats-per-bar for an absolute beat. */
  barAt: (beat: number) => { start: number; meterBeat: number };
  /** Pitch classes of the effective key, or null when the key is off. */
  scalePitchClasses: number[] | null;
}

function mulberry(seed: number) {
  let a = seed >>> 0;
  return () => { a = (a + 0x6d2b79f5) >>> 0; let t = a; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
}
const near = (a: number, b: number) => Math.abs(a - b) <= 1e-6;
function compare(op: CondOp, x: number, c: LogicalCondition): boolean {
  const v = Number(c.value), v2 = Number(c.value2);
  switch (op) {
    case "eq": return near(x, v);
    case "ne": return !near(x, v);
    case "lt": return x < v - 1e-9;
    case "le": return x <= v + 1e-9;
    case "gt": return x > v + 1e-9;
    case "ge": return x >= v - 1e-9;
    case "inside": return x >= Math.min(v, v2) - 1e-9 && x <= Math.max(v, v2) + 1e-9;
    case "outside": return x < Math.min(v, v2) - 1e-9 || x > Math.max(v, v2) + 1e-9;
    default: return false;
  }
}

/** Indices (in `notes` order) matching every condition, limited to `scope` when given. */
export function matchNotes(notes: Note[], conditions: LogicalCondition[], ctx: LogicalContext, scope?: number[]): number[] {
  const order = notes.map((_, i) => i).sort((a, b) => notes[a].startBeat - notes[b].startBeat || notes[a].pitch - notes[b].pitch);
  const indexOf = new Map(order.map((n, i) => [n, i]));
  const chord = (i: number, tolerance: number) => {
    const s = notes[i].startBeat;
    const group = notes.map((n, j) => [n, j] as const).filter(([n]) => Math.abs(n.startBeat - s) <= tolerance + 1e-9).sort((a, b) => a[0].pitch - b[0].pitch || a[1] - b[1]);
    return { size: group.length, rank: group.findIndex(([, j]) => j === i) };
  };
  const allowed = scope ? new Set(scope) : null;
  const out: number[] = [];
  notes.forEach((n, i) => {
    if (allowed && !allowed.has(i)) return;
    const ok = conditions.every((c) => {
      let hit: boolean;
      const abs = ctx.clipStartBeat + n.startBeat;
      switch (c.property) {
        case "pitch": hit = compare(c.op, n.pitch, c); break;
        case "pitchClass": hit = (c.values ?? []).includes(n.pitch % 12); break;
        case "velocity": hit = compare(c.op, n.velocity, c); break;
        case "length": hit = compare(c.op, n.lengthBeats, c); break;
        case "position": hit = compare(c.op, n.startBeat, c); break;
        case "beatPosition": { const g = c.grid ?? 1; const r = ((abs % g) + g) % g; hit = compare(c.op, near(r, g) ? 0 : r, c); break; }
        case "barBeat": { const bar = ctx.barAt(abs); hit = compare(c.op, Math.floor((abs - bar.start) / bar.meterBeat + 1e-9) + 1, c); break; }
        case "chance": hit = compare(c.op, n.chance ?? 1, c); break;
        case "muted": hit = !!n.muted === !!c.value; break;
        case "inScale": {
          if (!ctx.scalePitchClasses) throw new Error("Condition uses inScale but the clip key is off");
          hit = ctx.scalePitchClasses.includes(n.pitch % 12) === !!c.value; break;
        }
        case "chordRank": { const g = chord(i, c.tolerance ?? 1 / 64); const v = Number(c.value); const rank = v < 0 ? g.rank - g.size : g.rank; hit = c.op === "ne" ? rank !== v : rank === v; break; }
        case "chordSize": hit = compare(c.op, chord(i, c.tolerance ?? 1 / 64).size, c); break;
        case "index": { const k = indexOf.get(i)!; hit = c.op === "every" ? k % Number(c.value) === Number(c.value2) - 1 : compare(c.op, k, c); break; }
      }
      return c.not ? !hit : hit;
    });
    if (ok) out.push(i);
  });
  return out;
}

const clamp = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v));
/** Applies actions to one note, returning the new note and whether anything had to be clamped. */
export function applyActions(n: Note, actions: LogicalAction[], ctx: LogicalContext, rnd: () => number): { note: Note; clamped: boolean } {
  let pitch = n.pitch, vel = n.velocity, len = n.lengthBeats, start = n.startBeat, chance = n.chance ?? 1, muted = !!n.muted;
  const sym = (r: number) => (rnd() * 2 - 1) * r;
  for (const a of actions) {
    const v = Number(a.value ?? 0), v2 = Number(a.value2 ?? 0);
    if (a.property === "pitch") {
      if (a.op === "set") pitch = v; else if (a.op === "add") pitch += v; else if (a.op === "mirror") pitch = 2 * v - pitch;
      else if (a.op === "random") pitch += Math.round(Math.min(v, v2) + rnd() * Math.abs(v2 - v));
      else if (a.op === "toScale" && ctx.scalePitchClasses) {
        for (let d = 0; d < 12; d++) {
          if (ctx.scalePitchClasses.includes(((pitch - d) % 12 + 12) % 12)) { pitch -= d; break; }
          if (ctx.scalePitchClasses.includes((pitch + d) % 12)) { pitch += d; break; }
        }
      }
    } else if (a.property === "velocity") {
      if (a.op === "set") vel = v; else if (a.op === "add") vel += v; else if (a.op === "multiply") vel = vel * v / 100;
      else if (a.op === "compress") vel = v + (vel - v) * v2 / 100; else if (a.op === "limit") vel = clamp(vel, Math.min(v, v2), Math.max(v, v2));
      else if (a.op === "random") vel += Math.round(sym(v));
    } else if (a.property === "length") {
      if (a.op === "set") len = v; else if (a.op === "add") len += v; else if (a.op === "multiply") len = len * v / 100;
      else if (a.op === "limit") len = clamp(len, Math.min(v, v2), Math.max(v, v2)); else if (a.op === "random") len += Math.round(sym(v)) * TICK;
    } else if (a.property === "position") {
      if (a.op === "add") start += v; else if (a.op === "multiply") start = start * v / 100; else if (a.op === "random") start += Math.round(sym(v)) * TICK;
    } else if (a.property === "chance") {
      chance = a.op === "set" ? v : chance + v;
    } else if (a.property === "muted") {
      muted = a.op === "toggle" ? !muted : !!a.value;
    }
  }
  const raw = { pitch: Math.round(pitch), vel: Math.round(vel), len, start, chance };
  const out: Note = { ...n, pitch: clamp(raw.pitch, 0, 127), velocity: clamp(raw.vel, 1, 127), chance: clamp(chance, 0, 1), muted };
  out.startBeat = clamp(start, 0, Math.max(0, ctx.clipLengthBeats - TICK));
  out.lengthBeats = clamp(len, TICK, ctx.clipLengthBeats - out.startBeat);
  if (n.chance === undefined && out.chance === 1) delete out.chance;
  if (!n.muted && !out.muted) delete out.muted;
  const clamped = out.pitch !== raw.pitch || out.velocity !== raw.vel || !near(out.startBeat, raw.start) || !near(out.lengthBeats, raw.len) || !near(out.chance ?? 1, raw.chance);
  return { note: out, clamped };
}

/** Whole-clip result for one rule: the matched indices and the clip's notes afterwards. */
export function runRule(notes: Note[], rule: LogicalRule, ctx: LogicalContext, seed = 0, scope?: number[]): { matched: number[]; notes: Note[]; clamped: number } {
  const matched = matchNotes(notes, rule.conditions, ctx, scope);
  if (rule.mode === "select") return { matched, notes, clamped: 0 };
  if (rule.mode === "delete") { const hit = new Set(matched); return { matched, notes: notes.filter((_, i) => !hit.has(i)), clamped: 0 }; }
  const rnd = mulberry(seed);
  let clamped = 0;
  const next = rule.mode === "copy" ? [...notes] : notes.slice();
  for (const i of matched) {
    const r = applyActions(notes[i], rule.actions, ctx, rnd);
    if (r.clamped) clamped++;
    if (rule.mode === "copy") { const { noteId: _id, originalTiming: _t, ...copy } = r.note; next.push(copy); }
    else next[i] = r.note;
  }
  return { matched, notes: next, clamped };
}

// ---------- factory presets (mirrored by the host; host names win) ----------

export const FACTORY_PRESETS: LogicalPreset[] = [
  { name: "删除弱力度幽灵音", description: "删掉力度低于 20 的音符", mode: "delete", conditions: [{ property: "velocity", op: "lt", value: 20 }], actions: [] },
  { name: "高八度叠加", description: "每个音符再叠一个高八度", mode: "copy", conditions: [], actions: [{ property: "pitch", op: "add", value: 12 }] },
  { name: "低八度叠加", description: "每个音符再叠一个低八度", mode: "copy", conditions: [], actions: [{ property: "pitch", op: "add", value: -12 }] },
  { name: "和弦最高音提八度", description: "把每个和弦的最高音移高一个八度", mode: "transform", conditions: [{ property: "chordRank", op: "eq", value: -1 }, { property: "chordSize", op: "ge", value: 2 }], actions: [{ property: "pitch", op: "add", value: 12 }] },
  { name: "只选和弦最低音", description: "选中每个和弦的最低音（贝斯线）", mode: "select", conditions: [{ property: "chordRank", op: "eq", value: 0 }], actions: [] },
  { name: "反拍减弱", description: "落在八分反拍上的音符力度减 15", mode: "transform", conditions: [{ property: "beatPosition", op: "inside", value: 0.375, value2: 0.625, grid: 1 }], actions: [{ property: "velocity", op: "add", value: -15 }] },
  { name: "每小节第一拍加重", description: "小节第一拍上的音符力度加 12", mode: "transform", conditions: [{ property: "barBeat", op: "eq", value: 1 }, { property: "beatPosition", op: "lt", value: 0.125, grid: 1 }], actions: [{ property: "velocity", op: "add", value: 12 }] },
  { name: "力度压缩到 70–110", description: "让力度更整齐", mode: "transform", conditions: [], actions: [{ property: "velocity", op: "limit", value: 70, value2: 110 }] },
  { name: "轻微随机力度", description: "力度随机 ±8，听起来更像人弹", mode: "transform", conditions: [], actions: [{ property: "velocity", op: "random", value: 8 }] },
  { name: "轻微随机起音", description: "起音随机 ±10 tick", mode: "transform", conditions: [], actions: [{ property: "position", op: "random", value: 10 }] },
  { name: "调外音吸到调内", description: "把不在当前调式里的音符移到最近的调内音", mode: "transform", conditions: [{ property: "inScale", op: "eq", value: false }], actions: [{ property: "pitch", op: "toScale" }] },
  { name: "删除极短音符", description: "删掉短于 1/32 音符的碎音", mode: "delete", conditions: [{ property: "length", op: "lt", value: 0.125 }], actions: [] },
  { name: "长度统一为 1/16", description: "所有音符改成十六分音符长度", mode: "transform", conditions: [], actions: [{ property: "length", op: "set", value: 0.25 }] },
  { name: "选中 C2–C6 以外的音", description: "找出超出常用音域的音符", mode: "select", conditions: [{ property: "pitch", op: "outside", value: 36, value2: 84 }], actions: [] },
];
