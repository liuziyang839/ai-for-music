// One-click parts that follow the project's chords: bass lines, keyboard comping, arpeggios, pads and plucks.
// Each chord is performed over its own span (chords may be any length), with the same voice-leading and
// accompaniment patterns as the chord assistant, so a new bass or pluck track gets a playable first draft.
import type { Note } from "../bridge/types";
import { performChords, voiceProgression, type PatternId } from "./chordPerform";
import { QUALITIES } from "./chordPads";
import type { Chord } from "./chordSuggest";

export type TimedChord = Chord & { startBeat: number; endBeat: number };
export type ArrangeRole = "bass" | "keys" | "arp" | "pad" | "pluck";

export type ArrangeStyle = { id: string; label: string; tip: string };
export const ARRANGE_ROLES: { id: ArrangeRole; label: string; tip: string; styles: ArrangeStyle[] }[] = [
  { id: "bass", label: "贝斯", tip: "低音声部：根音、五度、八度或律动低音", styles: [
    { id: "root-whole", label: "根音长音", tip: "每个和弦一个根音，按住到下一个和弦" },
    { id: "root-8", label: "根音八分", tip: "八分音符重复根音，流行 / 摇滚的推动感" },
    { id: "root-fifth", label: "根音 + 五度", tip: "1、3 拍根音，2、4 拍五度" },
    { id: "octave", label: "八度跳", tip: "根音和高八度交替的八分音符，迪斯科 / 舞曲" },
    { id: "offbeat", label: "反拍低音", tip: "落在反拍上的根音，House / 电子" },
    { id: "walk", label: "经过音", tip: "根音为主，换和弦前用经过音走向下一个根音" },
  ] },
  { id: "keys", label: "键盘 / 和弦", tip: "钢琴、电钢琴、风琴一类的和弦伴奏", styles: [
    { id: "block", label: "柱式和弦", tip: "每个和弦按一次" }, { id: "pulse8", label: "八分柱式", tip: "流行钢琴式的八分推动" },
    { id: "ballad", label: "抒情分解", tip: "低音落拍，上方八分分解" }, { id: "strum", label: "扫弦", tip: "吉他扫弦节奏" },
    { id: "offbeat", label: "反拍", tip: "雷鬼 / ska 的反拍和弦" }, { id: "bossa", label: "波萨诺瓦", tip: "切分和弦加根音-五音低音" },
  ] },
  { id: "arp", label: "琶音", tip: "合成器琶音声部", styles: [
    { id: "arpUp", label: "上行十六分", tip: "十六分音符一路往上" }, { id: "arpUpDown", label: "上下八分", tip: "八分音符上去再下来" },
    { id: "alberti", label: "阿尔贝蒂", tip: "低-高-中-高" },
  ] },
  { id: "pad", label: "Pad 长音", tip: "铺底长音，开放排列", styles: [
    { id: "pad", label: "整段长音", tip: "每个和弦按住整段" }, { id: "pad-half", label: "半小节换气", tip: "每半小节重新按一次" },
  ] },
  { id: "pluck", label: "Pluck 拨奏", tip: "短促的高音区和弦拨奏", styles: [
    { id: "pluck-8", label: "八分拨奏", tip: "八分音符短和弦" }, { id: "pluck-off", label: "反拍拨奏", tip: "落在反拍的短和弦" },
    { id: "pluck-syn", label: "切分拨奏", tip: "3-3-2 切分节奏" },
  ] },
];

/** Picks a starting role from a track or instrument name ("Bass", "贝斯", "Pad", "Pluck", "Arp" …). */
export function guessRole(name: string): ArrangeRole | null {
  const n = name.toLowerCase();
  if (/bass|贝斯|低音|808|sub/.test(n)) return "bass";
  if (/pluck|拨/.test(n)) return "pluck";
  if (/arp|琶音/.test(n)) return "arp";
  if (/pad|铺底|长音|string|弦乐/.test(n)) return "pad";
  if (/piano|keys|钢琴|键盘|organ|风琴|rhodes|电钢琴|epiano|guitar|吉他/.test(n)) return "keys";
  return null;
}

const pc = (n: number) => ((n % 12) + 12) % 12;
const fifthOf = (c: Chord) => {
  const steps = (QUALITIES[c.quality]?.steps ?? [0, 4, 7]).map(pc);
  return pc(c.root + (steps.includes(7) ? 7 : steps.includes(6) ? 6 : steps.includes(8) ? 8 : 0));
};

/** Bass lines played on the chord's bass note (slash bass when there is one), in the E1–D#2 range. */
function bassLine(chords: TimedChord[], style: string, velocity: number): Note[] {
  const low = (p: number) => 28 + ((pc(p) - 4 + 12) % 12); // E1 (28) … D#2 (39)
  const notes: Note[] = [];
  const add = (pitch: number, startBeat: number, lengthBeats: number, v = velocity) =>
    lengthBeats > .04 && notes.push({ pitch, startBeat, lengthBeats, velocity: Math.max(1, Math.min(127, Math.round(v))) });
  chords.forEach((c, i) => {
    const root = low(c.bass ?? c.root), fifth = low(fifthOf(c)) < root ? low(fifthOf(c)) + 12 : low(fifthOf(c));
    const { startBeat: a, endBeat: b } = c;
    const span = b - a;
    const grid = (step: number, f: (at: number, k: number) => void) => { for (let k = 0, at = a; at < b - 1e-6; k++, at = a + k * step) f(at, k); };
    switch (style) {
      case "root-8": grid(.5, (at, k) => add(root, at, Math.min(.45, b - at), velocity + (k % 2 ? -10 : 4))); break;
      case "root-fifth": grid(1, (at, k) => add(k % 2 ? fifth : root, at, Math.min(.9, b - at), velocity + (k % 2 ? -6 : 4))); break;
      case "octave": grid(.5, (at, k) => add(k % 2 ? root + 12 : root, at, Math.min(.4, b - at), velocity + (k % 2 ? -8 : 4))); break;
      case "offbeat": grid(1, (at) => add(root, at + .5, Math.min(.4, b - at - .5))); break;
      case "walk": {
        const next = chords[i + 1];
        const target = next ? low(next.bass ?? next.root) : root;
        grid(1, (at, k) => {
          const lastBeat = at + 1 >= b - 1e-6 && span >= 2 && next && target !== root;
          // Approach the next root from a semitone below or above, whichever is closer to this one.
          const approach = target > root ? target - 1 : target + 1;
          add(lastBeat ? approach : k % 2 && span >= 2 ? fifth : root, at, Math.min(.9, b - at), velocity + (k === 0 ? 6 : -4));
        });
        break;
      }
      default: add(root, a, span * .97, velocity + 4);
    }
  });
  return notes;
}

/** Performs each chord over its own span with a chord-assistant pattern. */
function patterned(chords: TimedChord[], pattern: PatternId, o: { octave: number; spread: "close" | "open"; bass: boolean; dynamics: number; gate?: number; shift?: number }): Note[] {
  const voiced = voiceProgression(chords, { octave: o.octave, spread: o.spread, bass: o.bass });
  return chords.flatMap((c, i) => performChords([voiced[i]], { pattern, chordBeats: c.endBeat - c.startBeat, barBeats: 4, dynamics: o.dynamics, humanize: .25, seed: 17 + i, phrase: false })
    .map((n) => ({ ...n, startBeat: n.startBeat + c.startBeat + (o.shift ?? 0), lengthBeats: o.gate ? Math.min(n.lengthBeats, o.gate) : n.lengthBeats }))
    .filter((n) => n.startBeat < c.endBeat - 1e-6));
}

/** Plucks: short upper-register chords on a fixed rhythm (beats within each bar). */
function rhythmChords(chords: TimedChord[], hits: number[], velocity: number, o: { octave: number; spread: "close" | "open"; length: number }): Note[] {
  const voiced = voiceProgression(chords, { octave: o.octave, spread: o.spread, bass: false });
  return chords.flatMap((c, i) => {
    const out: Note[] = [];
    for (let bar = Math.floor(c.startBeat / 4) * 4; bar < c.endBeat; bar += 4)
      for (const h of hits) {
        const at = bar + h;
        if (at < c.startBeat - 1e-6 || at >= c.endBeat - 1e-6) continue;
        for (const pitch of voiced[i].upper) out.push({ pitch, startBeat: at, lengthBeats: Math.min(o.length, c.endBeat - at), velocity: Math.round(velocity + (h % 1 ? -8 : 0)) });
      }
    return out;
  });
}

/** Notes (on the timeline) for a role and style over the given chords. */
export function arrangePart(chords: TimedChord[], role: ArrangeRole, style: string, o: { energy?: number } = {}): Note[] {
  const energy = Math.max(0, Math.min(1, o.energy ?? .55));
  const velocity = 70 + energy * 36;
  if (!chords.length) return [];
  switch (role) {
    case "bass": return bassLine(chords, style, velocity);
    case "keys": return patterned(chords, style as PatternId, { octave: 4, spread: "close", bass: false, dynamics: energy });
    case "arp": return patterned(chords, style as PatternId, { octave: 4, spread: "close", bass: false, dynamics: energy * .9 });
    case "pad": return style === "pad-half"
      ? rhythmChords(chords, [0, 2], velocity - 14, { octave: 4, spread: "open", length: 1.9 })
      : patterned(chords, "block", { octave: 4, spread: "open", bass: false, dynamics: energy * .7 });
    case "pluck": return rhythmChords(chords, style === "pluck-off" ? [.5, 1.5, 2.5, 3.5] : style === "pluck-syn" ? [0, .75, 1.5, 2.5, 3.25] : [0, .5, 1, 1.5, 2, 2.5, 3, 3.5],
      velocity, { octave: 5, spread: "close", length: .22 });
  }
}
