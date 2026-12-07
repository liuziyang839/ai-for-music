// One-click parts that follow the project's chords: bass, keys, guitar, strings, pads, plucks, arpeggios, a lead
// melody and drums. Each chord is performed over its own span (chords may be any length). Keys and guitar can use
// every pattern of the accompaniment library (POP909-derived and rule-written); bass, keys and drums can also be
// played by the host's AI players (players.create), which follow the same chords. A genre picks a style for every
// part and sets the swing, so "整首编曲" can write a whole arrangement in one go.
import type { Note } from "../bridge/types";
import { performChords, voiceProgression, type PatternId } from "./chordPerform";
import { QUALITIES } from "./chordPads";
import type { Chord } from "./chordSuggest";
import { resolvePattern } from "./patternCatalog";

export type TimedChord = Chord & { startBeat: number; endBeat: number };
export type ArrangeRole = "bass" | "keys" | "guitar" | "strings" | "pad" | "pluck" | "arp" | "lead" | "drums";

export type ArrangeStyle = { id: string; label: string; tip: string };
/** Styles played by the host's AI players (players.create); the rest are written here. */
export const PLAYER_STYLE_IDS = ["pop", "rock", "rnb", "lofi", "electronic", "jazz", "funk", "bossa"] as const;
const PLAYER_LABELS: Record<string, string> = { pop: "流行", rock: "摇滚", rnb: "R&B", lofi: "Lo-fi", electronic: "电子", jazz: "爵士", funk: "Funk", bossa: "Bossa" };
const playerStyles = (what: string): ArrangeStyle[] => PLAYER_STYLE_IDS.map((s) => ({ id: "player:" + s, label: `AI ${PLAYER_LABELS[s]}`,
  tip: `AI 演奏员按${PLAYER_LABELS[s]}风格演奏${what}，跟着和弦和段落变化（生成后可在演奏员面板继续调）` }));
export const isPlayerStyle = (style: string) => style.startsWith("player:");
export const isLibraryStyle = (style: string) => style.startsWith("lib:");

export const ARRANGE_ROLES: { id: ArrangeRole; label: string; tip: string; styles: ArrangeStyle[]; library?: boolean; player?: "bass" | "keyboard" | "drummer" }[] = [
  { id: "bass", label: "贝斯", tip: "低音声部", player: "bass", styles: [
    { id: "root-whole", label: "根音长音", tip: "每个和弦一个根音，按住到下一个和弦" },
    { id: "root-8", label: "根音八分", tip: "八分音符重复根音，流行 / 摇滚的推动感" },
    { id: "root-fifth", label: "根音 + 五度", tip: "1、3 拍根音，2、4 拍五度" },
    { id: "ballad", label: "抒情", tip: "根音长音，第 3 拍补一个五度" },
    { id: "rock8", label: "摇滚八分", tip: "八分根音推进，小节末用五度带到下一个和弦" },
    { id: "octave", label: "八度跳", tip: "根音和高八度交替的八分音符，迪斯科 / 舞曲" },
    { id: "offbeat", label: "反拍低音", tip: "落在反拍上的根音，House / 电子" },
    { id: "funk16", label: "Funk 十六分", tip: "十六分切分加八度跳音" },
    { id: "rnb", label: "R&B 切分", tip: "长根音加提前进入的切分" },
    { id: "trap808", label: "Trap 808", tip: "长 808 根音加切分重击" },
    { id: "reggae", label: "雷鬼", tip: "避开第一拍的 one-drop 低音" },
    { id: "bossa", label: "波萨诺瓦", tip: "根音-五音的切分低音" },
    { id: "walk", label: "爵士行走", tip: "四分音符行走，换和弦前用经过音" },
    ...playerStyles("贝斯"),
  ] },
  { id: "keys", label: "键盘", tip: "钢琴、电钢琴、风琴的和弦伴奏", library: true, player: "keyboard", styles: [
    { id: "block", label: "柱式和弦", tip: "每个和弦按一次" }, { id: "pulse4", label: "四分柱式", tip: "每拍一次" },
    { id: "pulse8", label: "八分柱式", tip: "流行钢琴式的八分推动" }, { id: "ballad", label: "抒情分解", tip: "低音落拍，上方八分分解" },
    { id: "alberti", label: "阿尔贝蒂", tip: "古典式分解" }, { id: "oompah", label: "低音和弦交替", tip: "1、3 拍低音，2、4 拍和弦" },
    { id: "offbeat", label: "反拍", tip: "雷鬼 / ska 的反拍和弦" }, { id: "bossa", label: "波萨诺瓦", tip: "切分和弦加根音-五音低音" },
    ...playerStyles("键盘"),
  ] },
  { id: "guitar", label: "吉他", tip: "扫弦、分解、强力和弦、Funk 切音", library: true, styles: [
    { id: "strum", label: "扫弦", tip: "下 下上 上下上" }, { id: "arp-pick", label: "分解拨弦", tip: "八分音符分解和弦" },
    { id: "power8", label: "强力和弦", tip: "根音 + 五度 + 八度的八分推进（摇滚）" }, { id: "funk-chops", label: "Funk 切音", tip: "短促的十六分切音" },
    { id: "skank", label: "雷鬼反拍", tip: "反拍上的短和弦" }, { id: "bossa", label: "波萨诺瓦", tip: "切分和弦" },
  ] },
  { id: "strings", label: "弦乐", tip: "弦乐铺底与短弓", styles: [
    { id: "legato", label: "连奏长音", tip: "开放排列长音，顶声部加八度" }, { id: "swell", label: "半小节渐强", tip: "每半小节重新起弓" },
    { id: "spiccato", label: "八分短弓", tip: "跳弓式八分音符" }, { id: "octaves", label: "高音八度线", tip: "和弦顶音的八度长音" },
  ] },
  { id: "pad", label: "Pad", tip: "铺底长音，开放排列", styles: [
    { id: "pad", label: "整段长音", tip: "每个和弦按住整段" }, { id: "pad-half", label: "半小节换气", tip: "每半小节重新按一次" },
    { id: "pad-pulse", label: "侧链感律动", tip: "每拍一下、反拍留空，像被侧链压过" },
  ] },
  { id: "pluck", label: "Pluck", tip: "短促的高音区和弦拨奏", styles: [
    { id: "pluck-8", label: "八分拨奏", tip: "八分音符短和弦" }, { id: "pluck-off", label: "反拍拨奏", tip: "落在反拍的短和弦" },
    { id: "pluck-syn", label: "切分拨奏", tip: "3-3-2 切分节奏" }, { id: "pluck-16", label: "十六分律动", tip: "十六分的跳跃和弦" },
  ] },
  { id: "arp", label: "琶音", tip: "合成器琶音声部", styles: [
    { id: "arpUp", label: "上行十六分", tip: "十六分音符一路往上" }, { id: "arpUpDown", label: "上下八分", tip: "八分音符上去再下来" },
    { id: "arp-down", label: "下行十六分", tip: "十六分音符从高往下" }, { id: "arp-trance", label: "Trance 门限", tip: "十六分的和弦音轮转，跨两个八度" },
  ] },
  { id: "lead", label: "主旋律", tip: "按和弦写的旋律：和弦音落强拍，弱拍走音阶，两小节动机重复变化", styles: [
    { id: "hook", label: "流行 Hook", tip: "八分为主的上口动机，A A′ B A 结构" }, { id: "lyrical", label: "抒情长线", tip: "长音为主、级进的歌唱旋律" },
    { id: "riff", label: "律动 Riff", tip: "十六分切分的器乐 riff" }, { id: "arp-lead", label: "和弦音主音", tip: "沿和弦音上下跳的合成器主音" },
  ] },
  { id: "drums", label: "鼓", tip: "AI 鼓手按风格演奏（GM 鼓位：36 底鼓、38 军鼓、42 闭镲…）", player: "drummer", styles: playerStyles("鼓") },
];

/** A genre sets a style for every part, the swing and which parts "整首编曲" writes by default. */
export type ArrangeGenre = { id: string; label: string; swing: number; picks: Partial<Record<ArrangeRole, string>>; parts: ArrangeRole[] };
export const ARRANGE_GENRES: ArrangeGenre[] = [
  { id: "pop", label: "流行", swing: .5, parts: ["drums", "bass", "keys", "pad", "lead"],
    picks: { bass: "root-8", keys: "pulse8", guitar: "strum", strings: "legato", pad: "pad", pluck: "pluck-syn", arp: "arpUpDown", lead: "hook", drums: "player:pop" } },
  { id: "ballad", label: "抒情", swing: .5, parts: ["bass", "keys", "strings", "lead"],
    picks: { bass: "ballad", keys: "ballad", guitar: "arp-pick", strings: "legato", pad: "pad", pluck: "pluck-8", arp: "arpUpDown", lead: "lyrical", drums: "player:pop" } },
  { id: "rock", label: "摇滚", swing: .5, parts: ["drums", "bass", "guitar", "lead"],
    picks: { bass: "rock8", keys: "pulse8", guitar: "power8", strings: "spiccato", pad: "pad", pluck: "pluck-8", arp: "arpUpDown", lead: "riff", drums: "player:rock" } },
  { id: "rnb", label: "R&B", swing: .58, parts: ["drums", "bass", "keys", "pad", "lead"],
    picks: { bass: "rnb", keys: "player:rnb", guitar: "arp-pick", strings: "legato", pad: "pad", pluck: "pluck-syn", arp: "arpUpDown", lead: "lyrical", drums: "player:rnb" } },
  { id: "lofi", label: "Lo-fi", swing: .6, parts: ["drums", "bass", "keys", "pad"],
    picks: { bass: "root-fifth", keys: "player:lofi", guitar: "arp-pick", strings: "legato", pad: "pad", pluck: "pluck-off", arp: "arpUpDown", lead: "lyrical", drums: "player:lofi" } },
  { id: "house", label: "House / EDM", swing: .5, parts: ["drums", "bass", "pluck", "pad", "arp"],
    picks: { bass: "offbeat", keys: "offbeat", guitar: "skank", strings: "swell", pad: "pad-pulse", pluck: "pluck-off", arp: "arp-trance", lead: "hook", drums: "player:electronic" } },
  { id: "trap", label: "Trap / 嘻哈", swing: .5, parts: ["drums", "bass", "pad", "lead"],
    picks: { bass: "trap808", keys: "block", guitar: "arp-pick", strings: "octaves", pad: "pad", pluck: "pluck-syn", arp: "arpUp", lead: "arp-lead", drums: "player:electronic" } },
  { id: "funk", label: "Funk", swing: .54, parts: ["drums", "bass", "guitar", "keys"],
    picks: { bass: "funk16", keys: "player:funk", guitar: "funk-chops", strings: "spiccato", pad: "pad", pluck: "pluck-16", arp: "arpUp", lead: "riff", drums: "player:funk" } },
  { id: "jazz", label: "爵士", swing: .67, parts: ["drums", "bass", "keys"],
    picks: { bass: "walk", keys: "player:jazz", guitar: "arp-pick", strings: "legato", pad: "pad", pluck: "pluck-8", arp: "arpUpDown", lead: "lyrical", drums: "player:jazz" } },
  { id: "bossa", label: "波萨诺瓦", swing: .5, parts: ["drums", "bass", "guitar", "keys"],
    picks: { bass: "bossa", keys: "bossa", guitar: "bossa", strings: "legato", pad: "pad", pluck: "pluck-syn", arp: "arpUpDown", lead: "lyrical", drums: "player:bossa" } },
  { id: "reggae", label: "雷鬼", swing: .5, parts: ["drums", "bass", "guitar", "keys"],
    picks: { bass: "reggae", keys: "offbeat", guitar: "skank", strings: "spiccato", pad: "pad", pluck: "pluck-off", arp: "arpUpDown", lead: "riff", drums: "player:pop" } },
  { id: "cinematic", label: "影视 / 史诗", swing: .5, parts: ["bass", "strings", "pad", "arp", "lead"],
    picks: { bass: "root-whole", keys: "ballad", guitar: "arp-pick", strings: "swell", pad: "pad", pluck: "pluck-8", arp: "arpUpDown", lead: "lyrical", drums: "player:pop" } },
];

/** Picks a starting role from a track or instrument name ("Bass", "贝斯", "Pad", "Pluck", "Arp" …). */
export function guessRole(name: string): ArrangeRole | null {
  const n = name.toLowerCase();
  if (/bass|贝斯|低音|808|sub/.test(n)) return "bass";
  if (/drum|鼓|kit|perc|打击/.test(n)) return "drums";
  if (/guitar|吉他/.test(n)) return "guitar";
  if (/string|弦乐|violin|cello|小提琴|大提琴/.test(n)) return "strings";
  if (/pluck|拨/.test(n)) return "pluck";
  if (/lead|主音|主旋律|melody|旋律/.test(n)) return "lead";
  if (/arp|琶音/.test(n)) return "arp";
  if (/pad|铺底|长音/.test(n)) return "pad";
  if (/piano|keys|钢琴|键盘|organ|风琴|rhodes|电钢琴|epiano/.test(n)) return "keys";
  return null;
}

const pc = (n: number) => ((n % 12) + 12) % 12;
const fifthOf = (c: Chord) => {
  const steps = (QUALITIES[c.quality]?.steps ?? [0, 4, 7]).map(pc);
  return pc(c.root + (steps.includes(7) ? 7 : steps.includes(6) ? 6 : steps.includes(8) ? 8 : 0));
};
const tonesOf = (c: Chord) => (QUALITIES[c.quality]?.steps ?? [0, 4, 7]).map((s) => pc(c.root + s));
function rng(seed: number) {
  let s = (seed >>> 0) || 0x9e3779b9;
  return () => { s ^= s << 13; s ^= s >>> 17; s ^= s << 5; return (s >>> 0) / 4294967296; };
}
const note = (pitch: number, startBeat: number, lengthBeats: number, velocity: number): Note =>
  ({ pitch, startBeat, lengthBeats, velocity: Math.max(1, Math.min(127, Math.round(velocity))) });

/** Bass lines played on the chord's bass note (slash bass when there is one), in the E1–D#2 range. */
function bassLine(chords: TimedChord[], style: string, velocity: number): Note[] {
  const low = (p: number) => 28 + ((pc(p) - 4 + 12) % 12); // E1 (28) … D#2 (39)
  const notes: Note[] = [];
  const add = (pitch: number, startBeat: number, lengthBeats: number, v = velocity) => { if (lengthBeats > .04) notes.push(note(pitch, startBeat, lengthBeats, v)); };
  chords.forEach((c, i) => {
    const root = low(c.bass ?? c.root), fifth = low(fifthOf(c)) < root ? low(fifthOf(c)) + 12 : low(fifthOf(c));
    const { startBeat: a, endBeat: b } = c;
    const span = b - a;
    const next = chords[i + 1];
    const grid = (step: number, f: (at: number, k: number) => void) => { for (let k = 0, at = a; at < b - 1e-6; k++, at = a + k * step) f(at, k); };
    /** A rhythm cell repeated every bar of the chord: [beat, length, "root" | "fifth" | "oct" | "next", velocity offset]. */
    const cell = (hits: [number, number, "root" | "fifth" | "oct", number][]) => {
      for (let bar = a; bar < b - 1e-6; bar += 4)
        for (const [at, len, which, dv] of hits) {
          const t = bar + at;
          if (t >= b - 1e-6) continue;
          add(which === "fifth" ? fifth : which === "oct" ? root + 12 : root, t, Math.min(len, b - t), velocity + dv);
        }
    };
    switch (style) {
      case "root-8": grid(.5, (at, k) => add(root, at, Math.min(.45, b - at), velocity + (k % 2 ? -10 : 4))); break;
      case "root-fifth": grid(1, (at, k) => add(k % 2 ? fifth : root, at, Math.min(.9, b - at), velocity + (k % 2 ? -6 : 4))); break;
      case "ballad": cell([[0, 2, "root", 4], [2, 2, "fifth", -8]]); break;
      case "rock8": grid(.5, (at) => add(at + .5 >= b - 1e-6 && span >= 2 ? fifth : root, at, Math.min(.42, b - at), velocity + ((at - a) % 1 ? -8 : 4))); break;
      case "octave": grid(.5, (at, k) => add(k % 2 ? root + 12 : root, at, Math.min(.4, b - at), velocity + (k % 2 ? -8 : 4))); break;
      case "offbeat": grid(1, (at) => add(root, at + .5, Math.min(.4, b - at - .5))); break;
      case "funk16": cell([[0, .4, "root", 8], [.75, .2, "root", -14], [1.5, .2, "oct", -4], [2, .4, "root", 4], [2.75, .2, "fifth", -12], [3.25, .2, "root", -10], [3.5, .2, "oct", -2]]); break;
      case "rnb": cell([[0, 1.3, "root", 6], [1.75, .25, "root", -12], [2.5, .9, "fifth", -6], [3.5, .45, "root", -4]]); break;
      case "trap808": cell([[0, 1.4, "root", 10], [1.5, .45, "root", -6], [2.75, .7, "root", 2], [3.5, .45, "oct", -8]]); break;
      case "reggae": cell([[1, .45, "root", 4], [1.5, .45, "fifth", -6], [2, .9, "root", 0], [3.5, .45, "root", -6]]); break;
      case "bossa": cell([[0, 1.4, "root", 4], [1.5, .45, "fifth", -6], [2, 1.4, "fifth", 0], [3.5, .45, "root", -6]]); break;
      case "walk": {
        const target = next ? low(next.bass ?? next.root) : root;
        const third = low(tonesOf(c)[1] ?? c.root);
        grid(1, (at, k) => {
          const lastBeat = at + 1 >= b - 1e-6 && span >= 2 && next && target !== root;
          // Approach the next root from a semitone below or above, whichever is closer to this one.
          const approach = target > root ? target - 1 : target + 1;
          const line = [root, third < root ? third + 12 : third, fifth, (fifth + 2) > 40 ? fifth - 2 : fifth + 2];
          add(lastBeat ? approach : line[k % line.length], at, Math.min(.92, b - at), velocity + (k === 0 ? 6 : -4));
        });
        break;
      }
      default: add(root, a, span * .97, velocity + 4);
    }
  });
  return notes;
}

/** Performs each chord over its own span with a chord-assistant or library pattern. */
function patterned(chords: TimedChord[], pattern: string, o: { octave: number; spread: "close" | "open"; bass: boolean; dynamics: number; gate?: number }): Note[] {
  const resolved = isLibraryStyle(pattern) ? resolvePattern(pattern.slice(4)) : pattern as PatternId;
  const voiced = voiceProgression(chords, { octave: o.octave, spread: o.spread, bass: o.bass });
  return chords.flatMap((c, i) => performChords([voiced[i]], { pattern: resolved, chordBeats: c.endBeat - c.startBeat, barBeats: 4, dynamics: o.dynamics, humanize: .25, seed: 17 + i, phrase: false })
    .map((n) => ({ ...n, startBeat: n.startBeat + c.startBeat, lengthBeats: o.gate ? Math.min(n.lengthBeats, o.gate) : n.lengthBeats }))
    .filter((n) => n.startBeat < c.endBeat - 1e-6));
}

/** Chords on a fixed rhythm (beats within each bar), e.g. plucks, stabs and swells. */
function rhythmChords(chords: TimedChord[], hits: number[], velocity: number, o: { octave: number; spread: "close" | "open"; length: number; tones?: (upper: number[]) => number[] }): Note[] {
  const voiced = voiceProgression(chords, { octave: o.octave, spread: o.spread, bass: false });
  return chords.flatMap((c, i) => {
    const out: Note[] = [];
    const tones = o.tones ? o.tones(voiced[i].upper) : voiced[i].upper;
    for (let bar = Math.floor(c.startBeat / 4) * 4; bar < c.endBeat; bar += 4)
      for (const h of hits) {
        const at = bar + h;
        if (at < c.startBeat - 1e-6 || at >= c.endBeat - 1e-6) continue;
        for (const pitch of tones) out.push(note(pitch, at, Math.min(o.length, c.endBeat - at), velocity + (h % 1 ? -8 : 0)));
      }
    return out;
  });
}

/** Power chords: root, fifth and octave in the E2–E3 range on driving eighths. */
function powerChords(chords: TimedChord[], velocity: number): Note[] {
  return chords.flatMap((c) => {
    const root = 40 + ((pc(c.bass ?? c.root) - 4 + 12) % 12); // E2 … D#3
    const out: Note[] = [];
    for (let at = c.startBeat; at < c.endBeat - 1e-6; at += .5)
      for (const p of [root, root + 7, root + 12]) out.push(note(p, at, Math.min(.42, c.endBeat - at), velocity + ((at - c.startBeat) % 1 ? -10 : 4)));
    return out;
  });
}

/** Arpeggio through two octaves of chord tones, up, down or rotating like a trance gate. */
function arpeggio(chords: TimedChord[], style: string, velocity: number): Note[] {
  const voiced = voiceProgression(chords, { octave: 4, spread: "close", bass: false });
  return chords.flatMap((c, i) => {
    const up = [...voiced[i].upper, ...voiced[i].upper.map((n) => n + 12)];
    const seq = style === "arp-down" ? [...up].reverse() : [0, 2, 1, 3, 2, 4, 3, 5].map((k) => up[k % up.length]);
    const out: Note[] = [];
    for (let k = 0, at = c.startBeat; at < c.endBeat - 1e-6; k++, at = c.startBeat + k * .25)
      out.push(note(seq[k % seq.length], at, Math.min(style === "arp-trance" ? .18 : .23, c.endBeat - at), velocity + (k % 4 === 0 ? 6 : -6)));
    return out;
  });
}

/** Major key that best fits the chords (tones weighted by length; the first and last chord roots count extra). */
export function estimateKey(chords: TimedChord[]): number {
  const weight = new Array<number>(12).fill(0);
  for (const c of chords) for (const t of tonesOf(c)) weight[t] += c.endBeat - c.startBeat;
  const major = [0, 2, 4, 5, 7, 9, 11];
  let best = 0, score = -Infinity;
  for (let k = 0; k < 12; k++) {
    let s = major.reduce((a, d) => a + weight[(k + d) % 12], 0);
    if (chords.length && pc(chords[0].root) === k) s += 4;
    if (chords.length && pc(chords[chords.length - 1].root) === k) s += 3;
    if (s > score) { score = s; best = k; }
  }
  return best;
}

/**
 * A melody over the chords: chord tones on strong beats and long notes, scale steps between, a two-bar rhythm
 * motif repeated as A A′ B A, phrases ending on a chord tone. Deterministic for a seed.
 */
function melody(chords: TimedChord[], style: string, velocity: number, seed: number): Note[] {
  const random = rng(seed * 7919 + 13);
  const key = estimateKey(chords);
  const scale = [0, 2, 4, 5, 7, 9, 11].map((d) => (key + d) % 12);
  const lo = style === "lyrical" ? 64 : 67, hi = style === "arp-lead" ? 88 : 84;
  const motifs: Record<string, [number, number][]> = {
    hook: [[0, .5], [.5, .5], [1, 1], [2.5, .5], [3, 1], [4, .5], [4.5, .5], [5, .5], [5.5, .5], [6, 1.5]],
    lyrical: [[0, 1.5], [1.5, .5], [2, 2], [4, 1], [5, 1], [6, 2]],
    riff: [[0, .25], [.5, .25], [.75, .25], [1.5, .5], [2, .25], [2.5, .5], [3.5, .5], [4, .25], [4.5, .25], [4.75, .25], [5.5, .5], [6, .5], [7, .5]],
    "arp-lead": Array.from({ length: 16 }, (_, k) => [k * .5, .45] as [number, number]),
  };
  const rhythm = motifs[style] ?? motifs.hook;
  const contour = (n: number) => Array.from({ length: n }, () => [-2, -1, -1, 1, 1, 2, 0][Math.floor(random() * 7)]);
  const shapes = { A: contour(rhythm.length), B: contour(rhythm.length) };
  const chordAt = (t: number) => chords.find((c) => t >= c.startBeat - 1e-6 && t < c.endBeat - 1e-6) ?? chords[chords.length - 1];
  const start = chords[0].startBeat, end = chords[chords.length - 1].endBeat;
  const pitchesIn = (pcs: number[]) => { const out: number[] = []; for (let p = lo; p <= hi; p++) if (pcs.includes(pc(p))) out.push(p); return out; };
  const out: Note[] = [];
  let prev = pitchesIn(tonesOf(chords[0])).find((p) => p >= 72) ?? 72;
  for (let phrase = 0, at0 = start; at0 < end - 1e-6; phrase++, at0 += 8) {
    const shape = phrase % 4 === 2 ? shapes.B : shapes.A;
    rhythm.forEach(([at, len], k) => {
      const t = at0 + at;
      if (t >= end - 1e-6) return;
      const c = chordAt(t);
      const length = Math.min(len * .95, c.endBeat - t, end - t);
      const strong = Math.abs(at % 2) < 1e-6 || len >= 1;
      const last = k === rhythm.length - 1;
      // A′ (second phrase of four) varies its last two notes; B uses a new contour.
      const step = phrase % 4 === 1 && k >= rhythm.length - 2 ? -shape[k] || 1 : shape[k];
      const arp = style === "arp-lead";
      const pool = pitchesIn(strong || last || arp ? tonesOf(c) : scale);
      const scaleSteps = pitchesIn(scale);
      const target = arp ? prev + (k % 8 < 4 ? 4 : -4) : scaleSteps[Math.max(0, Math.min(scaleSteps.length - 1, scaleSteps.findIndex((p) => p >= prev) + step))] ?? prev;
      let pitch = pool.reduce((b, p) => Math.abs(p - target) < Math.abs(b - target) ? p : b, pool[0] ?? prev);
      if (last) pitch = pitchesIn([pc(c.root), tonesOf(c)[1] ?? pc(c.root)]).reduce((b, p) => Math.abs(p - prev) < Math.abs(b - prev) ? p : b, pitch);
      prev = pitch;
      out.push(note(pitch, t, length, velocity + (strong ? 6 : -4) + (random() * 6 - 3)));
    });
  }
  return out;
}

/** Moves off-beat eighths later for a swing feel (0.5 straight … 0.67 triplet). */
export function swingNotes(notes: Note[], swing: number): Note[] {
  if (swing <= .5) return notes;
  const shift = swing - .5;
  return notes.map((n) => {
    const frac = ((n.startBeat % 1) + 1) % 1;
    return Math.abs(frac - .5) < 1e-6 ? { ...n, startBeat: n.startBeat + shift, lengthBeats: Math.max(.05, n.lengthBeats - shift) } : n;
  });
}

/** Notes (on the timeline) for a role and style over the given chords. AI-player styles return [] (the host plays them). */
export function arrangePart(chords: TimedChord[], role: ArrangeRole, style: string, o: { energy?: number; swing?: number; seed?: number } = {}): Note[] {
  const energy = Math.max(0, Math.min(1, o.energy ?? .55));
  const velocity = 70 + energy * 36;
  if (!chords.length || isPlayerStyle(style) || role === "drums") return [];
  const notes = ((): Note[] => {
    switch (role) {
      case "bass": return bassLine(chords, style, velocity);
      case "keys": return patterned(chords, style, { octave: 4, spread: "close", bass: false, dynamics: energy });
      case "guitar":
        if (style === "power8") return powerChords(chords, velocity);
        if (style === "funk-chops") return rhythmChords(chords, [.25, .75, 1.5, 1.75, 2.25, 2.75, 3.5], velocity - 6, { octave: 4, spread: "close", length: .1 });
        if (style === "skank") return rhythmChords(chords, [.5, 1.5, 2.5, 3.5], velocity - 4, { octave: 4, spread: "close", length: .2 });
        return patterned(chords, style === "arp-pick" ? "arpUpDown" : style, { octave: 3, spread: "close", bass: false, dynamics: energy });
      case "strings":
        if (style === "swell") return rhythmChords(chords, [0, 2], velocity - 12, { octave: 4, spread: "open", length: 1.95 });
        if (style === "spiccato") return rhythmChords(chords, [0, .5, 1, 1.5, 2, 2.5, 3, 3.5], velocity - 8, { octave: 4, spread: "close", length: .2 });
        if (style === "octaves") return rhythmChords(chords, [0], velocity - 6, { octave: 5, spread: "close", length: 4, tones: (u) => [u[u.length - 1], u[u.length - 1] + 12] });
        return patterned(chords, "block", { octave: 4, spread: "open", bass: false, dynamics: energy * .7 })
          .flatMap((n, _k, all) => { const top = Math.max(...all.filter((m) => m.startBeat === n.startBeat).map((m) => m.pitch)); return n.pitch === top ? [n, { ...n, pitch: n.pitch + 12, velocity: n.velocity - 10 }] : [n]; });
      case "pad":
        if (style === "pad-half") return rhythmChords(chords, [0, 2], velocity - 14, { octave: 4, spread: "open", length: 1.9 });
        if (style === "pad-pulse") return rhythmChords(chords, [0, 1, 2, 3], velocity - 10, { octave: 4, spread: "open", length: .55 });
        return patterned(chords, "block", { octave: 4, spread: "open", bass: false, dynamics: energy * .7 });
      case "pluck": return rhythmChords(chords, style === "pluck-off" ? [.5, 1.5, 2.5, 3.5] : style === "pluck-syn" ? [0, .75, 1.5, 2.5, 3.25]
        : style === "pluck-16" ? [0, .25, .75, 1.25, 1.5, 2, 2.5, 2.75, 3.25, 3.5] : [0, .5, 1, 1.5, 2, 2.5, 3, 3.5], velocity, { octave: 5, spread: "close", length: .22 });
      case "arp": return style === "arpUp" || style === "arpUpDown" ? patterned(chords, style, { octave: 4, spread: "close", bass: false, dynamics: energy * .9 }) : arpeggio(chords, style, velocity);
      case "lead": return melody(chords, style, velocity, o.seed ?? 1);
      default: return [];
    }
  })();
  return swingNotes(notes, o.swing ?? .5);
}
