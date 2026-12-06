// Auto-play: turns a chord progression into a performed MIDI part (block chords, pulses, arpeggios,
// strums, comping…), with musical velocities. Used for looping audition, auto-play pads and "生成 MIDI".
import type { Note } from "../bridge/types";
import { QUALITIES, voicePad } from "./chordPads";
import { toPad } from "./chordSuggest";
import type { Chord } from "./chordSuggest";
import type { AccompPattern } from "./accompPatterns";

export const loadAccompPatterns = () => import("./accompPatterns").then(module => module.ACCOMP_PATTERNS);

/** `root` and `fifth` are pitch classes: the chord's own fifth (diminished, perfect or augmented), or null when the
 *  chord has none, so a "fifth" hit in the bass never adds a note that is not in the chord. */
export type Voiced = { bass: number | null; upper: number[]; chordTones?: number[]; root?: number; fifth?: number | null };
export type PatternId = "block" | "pulse4" | "pulse8" | "ballad" | "arpUp" | "arpUpDown" | "alberti" | "oompah" | "strum" | "bossa" | "offbeat";
type Part = "bass" | "chord" | "arp" | "fifth" | "octave" | "tone";
/** One hit inside a bar cycle: position and length in beats, which part plays, and (for arps) which tone. */
type Hit = { at: number; len: number; part: Part; tone?: number; strum?: "down" | "up"; accent?: number; velocity?: number; register?: "bass" };

export const PATTERNS: { id: PatternId; label: string; tip: string }[] = [
  { id: "block", label: "柱式和弦", tip: "每个和弦按一次，一直按住" },
  { id: "pulse4", label: "四分柱式", tip: "每拍弹一次，低音按住" },
  { id: "pulse8", label: "八分柱式", tip: "流行钢琴式的八分音符推动" },
  { id: "ballad", label: "抒情分解", tip: "低音落拍，上方八分分解" },
  { id: "arpUp", label: "上行琶音", tip: "十六分音符一路往上" },
  { id: "arpUpDown", label: "上下琶音", tip: "八分音符上去再下来" },
  { id: "alberti", label: "阿尔贝蒂", tip: "低-高-中-高，古典伴奏" },
  { id: "oompah", label: "低音和弦交替", tip: "1、3 拍低音，2、4 拍和弦" },
  { id: "strum", label: "吉他扫弦", tip: "下 下上 上下上，带扫弦时差" },
  { id: "bossa", label: "波萨诺瓦", tip: "切分的和弦加根音-五音低音" },
  { id: "offbeat", label: "反拍", tip: "和弦落在反拍上（雷鬼 / ska）" },
];

/** Hits for one bar of `bar` beats. Arp tones index into the upper voicing (wrapping up an octave). */
function hits(id: PatternId, bar: number): Hit[] {
  const every = (step: number, f: (at: number, i: number) => Hit | Hit[] | null) => {
    const out: Hit[] = [];
    for (let i = 0, at = 0; at < bar - 1e-9; i++, at = i * step) { const h = f(at, i); if (h) out.push(...(Array.isArray(h) ? h : [h])); }
    return out;
  };
  switch (id) {
    case "block": return [{ at: 0, len: bar, part: "bass" }, { at: 0, len: bar, part: "chord" }];
    case "pulse4": return [{ at: 0, len: bar, part: "bass" }, ...every(1, at => ({ at, len: 0.9, part: "chord" }))];
    case "pulse8": return [{ at: 0, len: bar / 2, part: "bass" }, { at: bar / 2, len: bar / 2, part: "bass" }, ...every(0.5, at => ({ at, len: 0.42, part: "chord" }))];
    case "ballad": {
      const order = [0, 1, 2, 1, 3, 1, 2, 1];
      return [{ at: 0, len: bar, part: "bass" }, ...every(0.5, (at, i) => i === 0 ? null : ({ at, len: Math.min(1.5, bar - at), part: "arp", tone: order[i % order.length] }))];
    }
    case "arpUp": return [{ at: 0, len: bar, part: "bass" }, ...every(0.25, (at, i) => ({ at, len: 0.3, part: "arp", tone: i % 8 }))];
    case "arpUpDown": {
      const order = [0, 1, 2, 3, 4, 3, 2, 1];
      return [{ at: 0, len: bar, part: "bass" }, ...every(0.5, (at, i) => ({ at, len: 0.55, part: "arp", tone: order[i % order.length] }))];
    }
    case "alberti": {
      const order = [0, -1, 1, -1];
      return [{ at: 0, len: bar, part: "bass" }, ...every(0.5, (at, i) => ({ at, len: 0.5, part: "arp", tone: order[i % 4] }))];
    }
    case "oompah": return every(1, (at, i) => i % 2 === 0 ? { at, len: 0.9, part: i % 4 === 2 ? "fifth" : "bass" } : { at, len: 0.45, part: "chord" });
    case "strum": {
      const plan: [number, "down" | "up", number][] = [[0, "down", 1], [1, "down", 0.9], [1.5, "up", 0.6], [2.5, "up", 0.6], [3, "down", 0.85], [3.5, "up", 0.6]];
      return [{ at: 0, len: bar, part: "bass" }, ...plan.filter(([at]) => at < bar).map(([at, strum, accent]) => ({ at, len: 0.48, part: "chord" as const, strum, accent }))];
    }
    case "bossa": return [
      { at: 0, len: 1.4, part: "bass" }, { at: 1.5, len: 0.45, part: "fifth" }, { at: 2, len: 1.4, part: "fifth" }, { at: 3.5, len: 0.45, part: "bass" },
      { at: 0, len: 0.9, part: "chord" }, { at: 1.5, len: 0.9, part: "chord" }, { at: 3, len: 0.45, part: "chord" },
    ].filter(h => h.at < bar) as Hit[];
    case "offbeat": return [{ at: 0, len: 0.9, part: "bass" }, { at: bar / 2, len: 0.9, part: "bass" }, ...every(1, at => ({ at: at + 0.5, len: 0.3, part: "chord" }))];
  }
}

/** Deterministic PRNG so the same settings always give the same MIDI. */
function rng(seed: number) {
  let s = (seed >>> 0) || 0x9e3779b9;
  return () => { s ^= s << 13; s ^= s >>> 17; s ^= s << 5; return ((s >>> 0) / 4294967296); };
}

/** Voice-leads a progression: upper structure around the given octave, bass in the C2–B2 octave. */
export function voiceProgression(chords: Chord[], o: { octave?: number; spread?: "close" | "open"; bass?: boolean } = {}): Voiced[] {
  let previous: number[] = [];
  return chords.map(c => {
    const upper = voicePad(toPad(c), { octave: o.octave ?? 4, voiceLeading: true, spread: o.spread ?? "close", bass: false }, previous);
    previous = upper;
    const distance = (pitch: number) => ((pitch - c.root) % 12 + 12) % 12;
    const chordTones = [...new Map(upper.map(pitch => [distance(pitch), pitch])).values()]
      .sort((a, b) => distance(a) - distance(b));
    const root = (c.root % 12 + 12) % 12;
    const steps = new Set((QUALITIES[c.quality]?.steps ?? [0, 4, 7]).map(i => ((i % 12) + 12) % 12));
    const fifthStep = steps.has(7) ? 7 : steps.has(6) ? 6 : steps.has(8) ? 8 : null;
    const fifth = fifthStep === null ? null : (root + fifthStep) % 12;
    if (o.bass === false) return { bass: null, upper, chordTones, root, fifth };
    const pc = ((c.bass ?? c.root) % 12 + 12) % 12;
    return { bass: 36 + pc, upper, chordTones, root, fifth };
  });
}

export type PerformOptions = {
  pattern: PatternId | AccompPattern;
  /** Beats per chord (e.g. 4 = one 4/4 bar). */
  chordBeats: number;
  /** Beats per bar (time signature numerator scaled to quarter notes). */
  barBeats?: number;
  /** 0..1 overall dynamics (soft → loud). */
  dynamics?: number;
  /** 0..1 how much velocity and timing vary. */
  humanize?: number;
  /** Tempo, only used to turn strum spread into beats. */
  bpm?: number;
  seed?: number;
  /** Shapes each 4-chord phrase: a little lift into the middle, softer at the end. */
  phrase?: boolean;
};

const clamp = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, v));

/** Performs voiced chords back to back from beat 0. Returns notes sorted by start then pitch. */
export function performChords(voiced: Voiced[], o: PerformOptions): Note[] {
  const registered = typeof o.pattern !== "string" ? o.pattern : null;
  const bar = registered ? registered.meter[0] * 4 / registered.meter[1] : o.barBeats ?? 4;
  const span = o.chordBeats;
  if (!Number.isFinite(bar) || !Number.isFinite(span) || bar <= 0 || span <= 0) return [];
  const random = rng(o.seed ?? 1);
  const human = clamp(o.humanize ?? 0.35, 0, 1);
  const base = 62 + clamp(o.dynamics ?? 0.55, 0, 1) * 46;
  const strumGap = ((o.bpm ?? 120) / 60) * 0.012; // ~12 ms between strings, in beats
  const swing = clamp(registered?.swing ?? 0, 0, 1) / 6;
  const pattern: Hit[] = typeof o.pattern === "string" ? hits(o.pattern, bar) : o.pattern.hits.map(h => {
    const at = h.at + (Math.abs(h.at % 1 - .5) < 1e-9 ? swing : 0);
    return { at, len: Math.min(h.len, bar - at), part: h.role, tone: h.tone, velocity: h.velocity, register: h.register };
  });
  const notes: Note[] = [];
  voiced.forEach((v, ci) => {
    const start = ci * span;
    const end = start + span;
    const phraseGain = o.phrase === false ? 0 : [0, 3, 5, -2][ci % 4] + (ci === voiced.length - 1 ? -4 : 0);
    const arpTones = [...v.upper, ...v.upper.map(n => n + 12), ...v.upper.map(n => n + 24)];
    for (let cycle = Math.floor(start / bar) * bar; cycle < end; cycle += bar) {
      for (const h of pattern) {
        const at = cycle + h.at;
        if (at < start - 1e-9 || at >= end - 1e-9) continue;
        const inBar = ((at % bar) + bar) % bar;
        const metric = inBar < 1e-9 ? 14 : Math.abs(inBar - bar / 2) < 1e-9 ? 7 : Math.abs(inBar - Math.round(inBar)) < 1e-9 ? 0 : -9;
        // A chord change landing on a weak position still gets weight.
        const change = Math.abs(at - start) < 1e-9 && inBar > 1e-9 ? 8 : 0;
        const len = Math.max(0.05, Math.min(h.len, end - at) * 0.98);
        const vel = (extra: number) => clamp(Math.round(
          (base + metric + change + phraseGain + extra + (h.accent !== undefined ? (h.accent - 1) * 30 : 0))
            * (h.velocity ?? 1) + (random() * 2 - 1) * human * 9), 1, 127);
        const jitter = () => (random() * 2 - 1) * human * 0.012;
        const push = (pitch: number, extra: number, offset = 0) => {
          if (!Number.isInteger(pitch) || pitch < 0 || pitch > 127) return;
          const s = Math.max(start, at + offset + (at > start + 1e-9 ? jitter() : Math.abs(jitter())));
          if (s < end) notes.push({ pitch, startBeat: s, lengthBeats: Math.min(len, end - s), velocity: vel(extra) });
        };
        if (h.part === "bass" || h.part === "fifth" || h.part === "octave") {
          if (v.bass === null) continue;
          // The fifth is the chord's own fifth (above a slash bass too); a chord without one falls back to its root.
          const above = (pc: number) => v.bass! + ((((pc - v.bass!) % 12) + 12) % 12 || 12);
          const fifth = v.fifth ?? v.root ?? null;
          const step = h.part === "octave" ? 12 : h.part === "fifth" ? (fifth === null ? 7 : above(fifth) - v.bass) : 0;
          push(v.bass + step, 6);
        } else if (h.part === "chord") {
          const tones = h.strum === "up" ? [...v.upper].reverse() : v.upper;
          tones.forEach((n, i) => {
            const top = h.strum ? 0 : i === v.upper.length - 1 ? 5 : i === 0 ? 0 : -4;
            push(n, top - (h.strum ? i * 2 : 0), h.strum ? i * strumGap : 0);
          });
        } else if (h.part === "tone") {
          const tones = v.chordTones ?? v.upper;
          const t = h.tone ?? 0;
          if (tones.length) {
            const pitch = tones[t % tones.length] + Math.floor(t / tones.length) * 12;
            if (h.register === "bass" && v.bass !== null) push(v.bass + ((pitch - v.bass) % 12 + 12) % 12, 2);
            else if (h.register !== "bass") push(pitch, -3);
          }
        } else {
          const t = h.tone ?? 0;
          const pitch = t < 0 ? v.upper[v.upper.length - 1] : arpTones[t % arpTones.length];
          push(pitch, -6 + (t === 0 ? 4 : 0));
        }
      }
    }
  });
  return notes.sort((a, b) => a.startBeat - b.startBeat || a.pitch - b.pitch);
}

/** Groups notes that start together (for scheduling live audition). */
export function noteEvents(notes: Note[]): { at: number; notes: Note[] }[] {
  const out: { at: number; notes: Note[] }[] = [];
  for (const n of notes) {
    const last = out[out.length - 1];
    if (last && Math.abs(last.at - n.startBeat) < 0.004) last.notes.push(n); else out.push({ at: n.startBeat, notes: [n] });
  }
  return out;
}
