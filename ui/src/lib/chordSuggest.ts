// Chord suggestion engine for the chord pads' composing assistant.
//
// Given the chords so far, a key and a style it ranks what could come next and writes
// whole continuations. It mixes three ideas from the tools musicians already use:
//  - function and statistics (Hookpad's Magic Chord: what usually follows this degree),
//  - named progressions (王道进行, 卡农, 2-5-1 …: complete the pattern the user started),
//  - voice-leading distance (Cubase's Chord Assistant proximity),
// plus the "off-key" moves a theory-aware player reaches for: secondary dominants,
// borrowed chords, tritone substitutes and pivot modulations, gated by an adventure amount.
// Pure and deterministic (seeded), so it is testable and the same input gives the same ideas.
import type { ChordPad } from "../bridge/types";
import { QUALITIES, TONES, chordSymbol, romanNumeral } from "./chordPads";
import { chordModel } from "./chordModel";
import { STYLES, styleRules } from "./chordStyles";
import type { StyleId as Style } from "./chordStyles";
export { STYLES, STYLE_FAMILIES } from "./chordStyles";
export type { StyleFamilyId, StyleId, Style as StyleMetadata } from "./chordStyles";
export { isChordStatsLoaded, loadChordStats } from "./chordModel";

export type Mode = "major" | "minor";
export type Key = { root: number; scale: Mode };
export type Chord = { root: number; quality: string; bass?: number | null };
export type Category = "diatonic" | "borrowed" | "secondary" | "substitute" | "modulation";
/** Existing callers use Style for the stable string ID. */
export type { StyleId as Style } from "./chordStyles";

const JAZZ_STYLES: Style[] = ["jazz", "swing", "bossa", "ballad_jazz", "waltz"];
const ruleFor = (style: Style) => styleRules.get(style) ?? styleRules.get("pop")!;
const usesSevenths = (style: Style) => ["sevenths", "ninths"].includes(ruleFor(style).color);

export const CATEGORY_LABELS: Record<Category, { label: string; tip: string }> = {
  diatonic: { label: "顺阶", tip: "调内和弦，最稳妥" },
  borrowed: { label: "借用", tip: "借自平行大小调，带一点色彩" },
  secondary: { label: "离调", tip: "副属和弦，临时偏向另一个和弦" },
  substitute: { label: "替代", tip: "三全音替代等爵士手法" },
  modulation: { label: "转调", tip: "走向一个新的调" },
};

export type Suggestion = {
  chord: Chord;
  category: Category;
  /** 0..1, relative to the best idea in the same request. */
  score: number;
  reason: string;
  pattern?: string;
  /** Probability among retained corpus transitions, when the chord has corpus support. */
  corpusProbability?: number;
  /** Key the music is in once this chord sounds (only differs on modulation). */
  key: Key;
};

export type Continuation = {
  id: string;
  label: string;
  description: string;
  chords: { chord: Chord; category: Category; key: Key }[];
  /** Keys the phrase passes through, in order, when it modulates. */
  keys: Key[];
};

// ---------------------------------------------------------------- pitch helpers

const MAJOR = [0, 2, 4, 5, 7, 9, 11];
const MINOR = [0, 2, 3, 5, 7, 8, 10];
const pc = (n: number) => ((n % 12) + 12) % 12;
const scaleOf = (mode: Mode) => mode === "minor" ? MINOR : MAJOR;
/** Pitch classes counted as "in key": natural minor also accepts the raised leading tone. */
const keySet = (k: Key) => new Set([...scaleOf(k.scale), ...(k.scale === "minor" ? [11] : [])].map((d) => pc(k.root + d)));
const parallelSet = (k: Key) => new Set(scaleOf(k.scale === "minor" ? "major" : "minor").map((d) => pc(k.root + d)));

export const pitchClasses = (c: Chord) => {
  const steps = QUALITIES[c.quality]?.steps ?? [0, 4, 7];
  const set = new Set(steps.map((s) => pc(c.root + s)));
  if (c.bass != null) set.add(pc(c.bass));
  return [...set];
};

type Cls = "M" | "m" | "d" | "a" | "s" | "5";
export function chordClass(quality: string): Cls {
  if (/^(minor|minor6|minor7|minor_major7|minor9)$/.test(quality)) return "m";
  if (/^(diminished|diminished7|half_diminished7)$/.test(quality)) return "d";
  if (quality === "augmented") return "a";
  if (/^sus/.test(quality)) return "s";
  if (quality === "power") return "5";
  return "M";
}
const isDominant = (q: string) => q === "dominant7" || q === "dominant9";
const sameChord = (a: Chord, b: Chord) => a.root === b.root && a.quality === b.quality && (a.bass ?? null) === (b.bass ?? null);
const sameShape = (a: Chord, b: Chord) => pc(a.root) === pc(b.root) && chordClass(a.quality) === chordClass(b.quality);
/** A candidate realises a pattern chord: same shape, and a dominant seventh only where the pattern has one. */
const realises = (candidate: Chord, pattern: Chord) => sameShape(candidate, pattern)
  && (candidate.bass ?? null) === (pattern.bass ?? null) && (!isDominant(candidate.quality) || isDominant(pattern.quality))
  && (pattern.quality !== "add9" && pattern.quality !== "diminished7" || candidate.quality === pattern.quality);

// ---------------------------------------------------------------- roman numerals

const NUM = ["I", "II", "III", "IV", "V", "VI", "VII"];
const ROMAN = /^([♭b#♯]?)(VII|VI|V|IV|III|II|I|vii|vi|v|iv|iii|ii|i)(maj9|maj7|ø7|°7|°|\+|sus4|sus2|add9|m7|7|9|6|5)?(?:\/([♭b#♯]?)([1-7]))?$/;
const acc = (s: string) => s === "♭" || s === "b" ? -1 : s === "#" || s === "♯" ? 1 : 0;

/** Parse a roman numeral ("IV", "♭VII", "ii7", "V7/7", "iiø7", "III7") against a key. */
export function parseRoman(text: string, key: Key): Chord {
  const m = ROMAN.exec(text);
  if (!m) throw new Error("bad roman numeral " + text);
  const [, a, num, suffix = "", ba, bd] = m;
  const degree = NUM.indexOf(num.toUpperCase());
  const upper = num === num.toUpperCase();
  const root = pc(key.root + scaleOf(key.scale)[degree] + acc(a));
  const quality = suffix === "°" ? "diminished" : suffix === "°7" ? "diminished7" : suffix === "ø7" ? "half_diminished7"
    : suffix === "+" ? "augmented" : suffix === "5" ? "power" : suffix === "sus4" ? "sus4" : suffix === "sus2" ? "sus2" : suffix === "add9" ? "add9"
    : suffix === "7" ? (upper ? "dominant7" : "minor7") : suffix === "m7" ? "minor7"
    : suffix === "maj7" ? (upper ? "major7" : "minor_major7") : suffix === "9" ? (upper ? "dominant9" : "minor9")
    : suffix === "maj9" ? "major9" : suffix === "6" ? (upper ? "sixth" : "minor6") : upper ? "major" : "minor";
  const bass = bd ? pc(key.root + scaleOf(key.scale)[Number(bd) - 1] + acc(ba)) : null;
  return { root, quality, bass: bass === root ? null : bass };
}

export const roman = (c: Chord, key: Key) => romanNumeral({ root: c.root, quality: c.quality, inversion: 0, bass: c.bass ?? null }, key.root, key.scale);
const FLATS = ["C", "D♭", "D", "E♭", "E", "F", "G♭", "G", "A♭", "A", "B♭", "B"];
const SHARPS = ["C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"];
/** Flat keys: F B♭ E♭ A♭ D♭ G♭ major and their relative minors. */
const flatKey = (k: Key) => [5, 10, 3, 8, 1, 6].includes(pc(k.scale === "minor" ? k.root + 3 : k.root));
/** Spell a pitch class for a key: flats in flat keys and for lowered degrees, sharps in sharp keys. */
export function spell(n: number, key?: Key) {
  const p = pc(n);
  if (!key) return TONES[p];
  if (!/♭|♯/.test(TONES[p])) return TONES[p];
  if (flatKey(key)) return FLATS[p];
  if (scaleOf(key.scale).map((d) => pc(key.root + d)).includes(p) || (key.scale === "minor" && pc(p - key.root) === 11)) return SHARPS[p];
  return FLATS[p];
}
export const symbol = (c: Chord, key?: Key) => {
  if (!key) return chordSymbol({ root: c.root, quality: c.quality, inversion: 0, bass: c.bass ?? null });
  // A diminished seventh leading into a key tone is a raised degree: G♯dim7 → A, not A♭dim7.
  const leading = c.quality === "diminished7" && keySet(key).has(pc(c.root + 1)) && /♭|♯/.test(TONES[pc(c.root)]);
  const base = (leading ? SHARPS[pc(c.root)] : spell(c.root, key)) + (QUALITIES[c.quality]?.suffix ?? "");
  return c.bass != null && c.bass !== c.root ? base + "/" + spell(c.bass, key) : base;
};
export const keyName = (k: Key) => spell(k.root, k) + (k.scale === "minor" ? " 小调" : " 大调");
export const toPad = (c: Chord): ChordPad => ({ root: c.root, quality: c.quality, inversion: 0, bass: c.bass ?? null });

// ---------------------------------------------------------------- knowledge

/** Degree-to-degree tendencies (index = scale degree 0..6), the backbone of "what usually comes next". */
const MAJOR_FLOW: number[][] = [
  // to: I    ii   iii  IV   V    vi   vii
  [0, .10, .05, .30, .30, .22, .03], // I
  [.05, 0, .03, .07, .65, .05, .10], // ii
  [.05, .05, 0, .30, .05, .50, .02], // iii
  [.30, .05, .10, 0, .40, .10, .05], // IV
  [.55, .02, .05, .13, 0, .23, .02], // V
  [.05, .20, .08, .37, .27, 0, .03], // vi
  [.70, 0, .15, 0, .05, .10, 0], // vii°
];
const MINOR_FLOW: number[][] = [
  // to: i    ii°  III  iv   V    VI   VII
  [0, .05, .10, .25, .15, .25, .20], // i
  [.10, 0, .02, .03, .70, .05, .10], // ii°
  [.10, 0, 0, .25, .10, .35, .20], // III
  [.25, .05, .10, 0, .35, .10, .15], // iv
  [.65, 0, 0, .10, 0, .25, 0], // V
  [.15, .05, .15, .20, .15, 0, .30], // VI
  [.30, 0, .35, .05, .10, .20, 0], // VII
];

type Pattern = { name: string; mode: Mode; chords: string[]; styles: Style[]; loop?: boolean; styleSpecific?: boolean };
/** Named progressions musicians recognise; a matching prefix pulls the next chord of the pattern. */
export const PATTERNS: Pattern[] = [
  { name: "王道进行 4536", mode: "major", chords: ["IV", "V", "iii", "vi"], styles: ["pop", "ballad", "rnb", "jpop"], loop: true },
  { name: "卡农进行", mode: "major", chords: ["I", "V", "vi", "iii", "IV", "I", "IV", "V"], styles: ["pop", "ballad", "classical"], loop: true },
  { name: "万能进行 1564", mode: "major", chords: ["I", "V", "vi", "IV"], styles: ["pop", "rock", "ballad"], loop: true },
  { name: "6415", mode: "major", chords: ["vi", "IV", "I", "V"], styles: ["pop", "rock", "film"], loop: true },
  { name: "50 年代进行 1645", mode: "major", chords: ["I", "vi", "IV", "V"], styles: ["pop", "ballad"], loop: true },
  { name: "小王道 4566", mode: "major", chords: ["IV", "V", "vi", "vi"], styles: ["pop", "ballad"] },
  { name: "低音下行", mode: "major", chords: ["I", "V/7", "vi", "I/5", "IV", "I/3", "ii", "V"], styles: ["ballad", "pop", "classical"] },
  { name: "2-5-1", mode: "major", chords: ["ii7", "V7", "Imaj7"], styles: [...JAZZ_STYLES, "rnb", "classical"] },
  { name: "1-6-2-5 回旋", mode: "major", chords: ["Imaj7", "vi7", "ii7", "V7"], styles: ["jazz", "rnb", "pop"], loop: true },
  { name: "3-6-2-5", mode: "major", chords: ["iii7", "vi7", "ii7", "V7", "Imaj7"], styles: ["jazz", "rnb"] },
  { name: "丸之内进行", mode: "major", chords: ["IVmaj7", "III7", "vi7", "v7", "I7"], styles: ["rnb", "jazz", "pop"], loop: true },
  { name: "借用 iv", mode: "major", chords: ["I", "IV", "iv", "I"], styles: ["ballad", "film", "pop"] },
  { name: "马里奥终止", mode: "major", chords: ["♭VI", "♭VII", "I"], styles: ["film", "rock"] },
  { name: "混合利底亚", mode: "major", chords: ["I", "♭VII", "IV", "I"], styles: ["rock", "film"], loop: true },
  { name: "布鲁斯", mode: "major", chords: ["I7", "IV7", "I7", "V7", "IV7", "I7"], styles: ["rock", "jazz"] },
  { name: "史诗小调", mode: "minor", chords: ["i", "VI", "III", "VII"], styles: ["film", "pop", "rock"], loop: true },
  { name: "安达卢西亚终止", mode: "minor", chords: ["i", "VII", "VI", "V"], styles: ["film", "rock", "classical"], loop: true },
  { name: "小调 2-5-1", mode: "minor", chords: ["iiø7", "V7", "i7"], styles: [...JAZZ_STYLES, "rnb"] },
  { name: "小调流行", mode: "minor", chords: ["i", "iv", "VII", "III"], styles: ["pop", "ballad"], loop: true },
  { name: "小调 4-5-1", mode: "minor", chords: ["iv", "V7", "i"], styles: ["classical", "ballad", "film"] },
  { name: "1-6-2-5 副属回旋", mode: "major", chords: ["Imaj7", "VI7", "ii7", "V7"], styles: ["swing", "bossa"], loop: true },
  { name: "iii–VI–ii–V 转回", mode: "major", chords: ["iii7", "VI7", "ii7", "V7"], styles: ["swing", "bossa"], loop: true },
  { name: "后门终止", mode: "major", chords: ["iv7", "♭VII7", "Imaj7"], styles: ["ballad_jazz", "bossa", "neosoul"] },
  { name: "三全音替代终止", mode: "major", chords: ["ii7", "♭II7", "Imaj7"], styles: ["swing", "ballad_jazz", "jazz"] },
  { name: "Coltrane 转换片段", mode: "major", chords: ["Imaj7", "♭III7", "♭VImaj7", "VII7", "IIImaj7"], styles: ["swing", "jazz"] },
  { name: "Rhythm Changes 桥段", mode: "major", chords: ["III7", "VI7", "II7", "V7"], styles: ["swing", "jazz"] },
  { name: "Lady Bird 转回", mode: "major", chords: ["Imaj7", "♭IIImaj7", "♭VImaj7", "♭IImaj7"], styles: ["swing", "ballad_jazz"] },
  { name: "小调 ii–V 链", mode: "minor", chords: ["iiø7", "V7", "i7", "iv7", "VII7", "IIImaj7"], styles: ["swing", "waltz", "bossa"] },
  { name: "波萨诺瓦主音转回", mode: "major", chords: ["Imaj7", "i7", "iv7", "♭VII7", "Imaj7"], styles: ["bossa", "ballad_jazz"] },
  { name: "华尔兹小调终止", mode: "minor", chords: ["iv7", "iiø7", "V7", "i6"], styles: ["waltz", "ballad_jazz"] },
  { name: "福音半音经过", mode: "major", chords: ["I", "I7", "IV", "#iv°7", "I/5"], styles: ["gospel"] },
  { name: "福音变格终止", mode: "major", chords: ["I7", "IV", "iv6", "I"], styles: ["gospel", "neosoul"] },
  { name: "Neo-soul 九和弦与挂留", mode: "major", chords: ["Imaj9", "ii9", "Vsus4", "Imaj9"], styles: ["neosoul", "rnb"] },
  { name: "Neo-soul 平行小九", mode: "minor", chords: ["i9", "iv9", "VImaj9", "V9"], styles: ["neosoul", "rnb"], loop: true },
  { name: "艺术摇滚小调中音", mode: "minor", chords: ["i", "VI", "III", "VII"], styles: ["art_rock"], styleSpecific: true },
  { name: "艺术摇滚自然小调铺陈", mode: "minor", chords: ["i", "VI", "VII", "i"], styles: ["art_rock"], styleSpecific: true },
  { name: "艺术摇滚利底亚", mode: "major", chords: ["Iadd9", "II", "IVadd9", "I"], styles: ["art_rock", "rock"], styleSpecific: true },
  { name: "艺术摇滚平行挂留", mode: "major", chords: ["Isus2", "♭IIsus2", "♭IIIsus2", "Iadd9"], styles: ["art_rock", "post_rock"], styleSpecific: true },
  { name: "艺术摇滚半音折返", mode: "major", chords: ["Iadd9", "♭IImaj7", "♭IIImaj7", "♭IImaj7", "Iadd9"], styles: ["art_rock"], styleSpecific: true },
  { name: "迷幻主音踏板", mode: "major", chords: ["I", "II/1", "♭VII/1", "Isus4"], styles: ["rock"], styleSpecific: true },
  { name: "垃圾摇滚强力和弦平移", mode: "minor", chords: ["i5", "♭V5", "VI5", "III5"], styles: ["alt_rock"], styleSpecific: true },
  ...[...styleRules].flatMap(([style, rules]) => (["major", "minor"] as const).map((mode): Pattern => {
    const [name, chords] = rules[mode];
    return { name, mode, chords: chords.split(" "), styles: [style], styleSpecific: true };
  })),
];

const STYLE_TASTE = new Map([...styleRules].map(([style, { taste }]) => [style, {
  diatonic: taste[0], borrowed: taste[1], secondary: taste[2], substitute: taste[3], modulation: taste[4],
}]));

const patternsByMode = (mode: Mode, root: number) => PATTERNS.filter((p) => p.mode === mode)
  .map((p) => ({ ...p, chords: p.chords.map((r) => parseRoman(r, { root, scale: mode })) }));
// Suggestions and continuation sampling repeatedly revisit the same few keys.
const parsedPatterns = Array.from({ length: 12 }, (_, root) => ({
  major: patternsByMode("major", root), minor: patternsByMode("minor", root),
}));

const MAJOR_TRIADS = ["major", "minor", "minor", "major", "major", "minor", "diminished"];
const MINOR_TRIADS = ["minor", "diminished", "major", "minor", "major", "major", "major"];
const MAJOR_7THS = ["major7", "minor7", "minor7", "major7", "dominant7", "minor7", "half_diminished7"];
const MINOR_7THS = ["minor7", "half_diminished7", "major7", "minor7", "dominant7", "major7", "dominant7"];

/** Diatonic chord on a degree, coloured for the style (jazz sevenths, R&B ninths, ballad add9…). */
function diatonicChord(key: Key, degree: number, style: Style): Chord {
  const root = pc(key.root + scaleOf(key.scale)[degree]);
  const triads = key.scale === "minor" ? MINOR_TRIADS : MAJOR_TRIADS;
  const sevenths = key.scale === "minor" ? MINOR_7THS : MAJOR_7THS;
  const { color } = ruleFor(style);
  let quality = usesSevenths(style) ? sevenths[degree] : triads[degree];
  if (color === "ninths") quality = quality === "major7" ? "major9" : quality === "minor7" ? "minor9" : quality;
  if (color === "cadence" && degree === 4) quality = "dominant7";
  if (color === "add9" && key.scale === "major" && (degree === 0 || degree === 3)) quality = "add9";
  if (color === "sus" && degree === 0 && key.scale === "major") quality = "sus2";
  if (color === "power" && quality !== "diminished") quality = "power";
  if (color === "sixths" && key.scale === "major" && degree === 0) quality = "sixth";
  if (color === "dominants" && degree === 0) quality = key.scale === "minor" ? "minor7" : "dominant7";
  if (degree === 4 && key.scale === "minor" && color !== "power") {
    quality = usesSevenths(style) || color === "cadence" || style === "gospel" ? "dominant7" : "major";
  }
  return { root, quality };
}

/** Degree of a chord root in the key, or −1. */
const degreeOf = (c: Chord, key: Key) => scaleOf(key.scale).indexOf(pc(c.root - key.root));

/** Diatonic means every chord tone (and the bass) is in the key. */
export function classify(c: Chord, key: Key): Category {
  const inKey = keySet(key);
  const tones = pitchClasses(c);
  if (tones.every((t) => inKey.has(t))) return "diatonic";
  const par = parallelSet(key);
  if (tones.every((t) => inKey.has(t) || par.has(t)) && !isDominant(c.quality)) return "borrowed";
  if (isDominant(c.quality) || c.quality === "diminished7" || c.quality === "major") {
    const target = c.quality === "diminished7" ? pc(c.root + 1) : pc(c.root + 5);
    if (inKey.has(target) && target !== pc(c.root)) return "secondary";
    if (isDominant(c.quality) && inKey.has(pc(c.root - 1))) return "substitute";
  }
  if (tones.every((t) => inKey.has(t) || par.has(t))) return "borrowed";
  return "borrowed";
}

/** Smoothness 0..1: common tones and small total movement between two chords. */
export function smoothness(a: Chord, b: Chord) {
  const pa = pitchClasses(a), pb = pitchClasses(b);
  let moves = 0;
  for (const t of pb) moves += Math.min(...pa.map((s) => Math.min(pc(t - s), pc(s - t))));
  const common = pb.filter((t) => pa.includes(t)).length;
  return Math.max(0, Math.min(1, .55 * (1 - moves / (2.5 * pb.length)) + .45 * common / Math.max(1, Math.min(pa.length, pb.length))));
}

// ---------------------------------------------------------------- candidates

type Candidate = { chord: Chord; category: Category; key: Key; reason: string; base: number; prior?: number; pattern?: string };

function candidates(key: Key, style: Style): Candidate[] {
  const out: Candidate[] = [];
  const add = (c: Candidate) => { if (!out.some((o) => sameChord(o.chord, c.chord))) out.push(c); };
  const major = key.scale === "major";
  for (let d = 0; d < 7; d++) {
    const chord = diatonicChord(key, d, style);
    add({ chord, category: classify(chord, key), key, reason: "", base: 0 });
  }

  // Secondary dominants of ii, iii, IV, V, vi (major) / III, iv, V, VI, VII (minor), plus vii°7 of V and vi.
  const targets = major ? [1, 2, 3, 4, 5] : [2, 3, 4, 5, 6];
  for (const d of targets) {
    const target = diatonicChord(key, d, style);
    add({ chord: { root: pc(target.root + 7), quality: "dominant7" }, category: "secondary", key,
      reason: `副属和弦 V/${roman({ root: target.root, quality: chordClass(target.quality) === "m" ? "minor" : "major" }, key)}：临时离调，强烈推向 ${symbol(target, key)}`, base: 0 });
  }
  for (const d of major ? [4, 5] : [4]) {
    const target = diatonicChord(key, d, style);
    add({ chord: { root: pc(target.root - 1), quality: "diminished7" }, category: "secondary", key,
      reason: `导七和弦：半音上行解决到 ${symbol(target, key)}`, base: 0 });
  }

  // Borrowed chords from the parallel key.
  const borrowed = major
    ? [["iv", "借用平行小调的 iv，带一点忧伤", .9], ["♭VI", "借用 ♭VI，开阔的电影感", .85], ["♭VII", "借用 ♭VII，摇滚和混合利底亚的味道", .85],
      ["♭III", "借用 ♭III，明亮里带一点暗", .5], ["iiø7", "借用小调的半减七，柔和地走向属", .45],
      ["v7", "借用小属七，R&B 常用的松弛感", style === "rnb" ? .7 : .3], ["♭II", "那不勒斯和弦，戏剧性地走向属", ruleFor(style).color === "cadence" || style === "film" ? .35 : .15]] as const
    : [["IV", "多利亚的大 IV，小调里的一点亮色", .7], ["I", "皮卡第三度：小调结束在大主和弦", .3], ["♭II", "那不勒斯和弦，戏剧性地走向属", .35],
      ["ii", "借用大调的 ii，柔和一些", .4]] as const;
  for (const [r, why, prior] of borrowed) {
    let chord = parseRoman(r, key);
    if (usesSevenths(style) && chord.quality === "major") chord = { ...chord, quality: "major7" };
    if (usesSevenths(style) && chord.quality === "minor") chord = { ...chord, quality: "minor7" };
    add({ chord, category: "borrowed", key, reason: why, base: 0, prior });
  }

  for (const p of parsedPatterns[pc(key.root)][key.scale]) {
    if (!p.styleSpecific || !p.styles.includes(style)) continue;
    for (const chord of p.chords) {
      add({ chord, category: classify(chord, key), key, reason: `风格和声「${p.name}」`, base: .10 });
    }
  }

  // Tritone substitute of the dominant (and of the previous chord's dominant pull).
  const dom = diatonicChord(key, 4, "jazz");
  add({ chord: { root: pc(dom.root + 6), quality: "dominant7" }, category: "substitute", key, reason: `三全音替代 ${symbol(dom, key)}：低音半音下行回到主和弦`, base: 0 });

  // Modulation: the dominant of a nearby key (pivot), or a direct chromatic-mediant jump.
  const mods: [number, Mode, string][] = major
    ? [[2, "major", "上移全音，副歌常用的提升感"], [9, "minor", "转到关系小调"], [7, "major", "转到属调，更明亮"], [5, "major", "转到下属调，更柔和"],
      [1, "major", "上移半音，最后一遍副歌的推进"], [8, "major", "转到 ♭VI 大调，三度关系的色彩突变"], [3, "major", "转到 ♭III 大调，电影里常见"]]
    : [[3, "major", "转到关系大调"], [7, "minor", "转到属小调"], [5, "minor", "转到下属小调"], [2, "minor", "上移全音"], [8, "major", "转到 ♭VI 大调"]];
  for (const [shift, scale, why] of mods) {
    const next: Key = { root: pc(key.root + shift), scale };
    const pivot = { root: pc(next.root + 7), quality: style === "pop" || style === "rock" ? "major" : "dominant7" };
    const direct = shift === 8 || shift === 3;
    add(direct
      ? { chord: { root: next.root, quality: scale === "minor" ? "minor" : "major" }, category: "modulation", key: next, reason: `${why}（直接进入 ${keyName(next)}）`, base: 0 }
      : { chord: pivot, category: "modulation", key: next, reason: `${why}：先到 ${symbol(pivot, next)}，下一步落在 ${keyName(next)} 的主和弦`, base: 0 });
  }
  return out;
}

// ---------------------------------------------------------------- scoring

const FUNCTION_REASONS: Record<string, string> = {
  "4>0": "属到主：完全终止，最稳的落脚", "4>5": "阻碍终止：避开预期的主和弦，情绪一转",
  "3>4": "下属到属：把张力推上去", "3>0": "变格终止：温和地回到主和弦", "1>4": "ii 到 V：最经典的预备",
  "5>3": "vi 到 IV：流行里最顺的下行", "0>4": "主到属：建立张力", "0>3": "主到下属：打开空间", "0>5": "主到关系小调：转暗",
  "2>5": "iii 到 vi：四度下行", "6>0": "导和弦解决到主", "5>1": "vi 到 ii：五度循环往前推",
};

function patternHits(history: Chord[], key: Key, style: Style) {
  const hits: { chord: Chord; strength: number; name: string }[] = [];
  for (const p of parsedPatterns[pc(key.root)][key.scale]) {
    const matchesStyle = p.styles.includes(style);
    if (p.styleSpecific && !matchesStyle) continue;
    const chords = p.chords;
    const n = chords.length;
    const maxK = Math.min(history.length, n - 1);
    for (let k = maxK; k >= 1; k--) {
      const tail = history.slice(-k);
      const before = hits.length;
      for (let start = 0; start < (p.loop ? n : n - k); start++) {
        if (!tail.every((c, i) => sameShape(c, chords[(start + i) % n]))) continue;
        const next = chords[(start + k) % n];
        const styleFit = matchesStyle ? (style === "art_rock" && p.styleSpecific ? 1.15 : 1) : .55;
        const strength = (k >= 2 ? .55 + .15 * Math.min(3, k - 2) : .12) * styleFit;
        hits.push({ chord: next, strength, name: p.name });
      }
      if (hits.length > before) break;
    }
  }
  return hits;
}

function flow(prev: Chord, c: Chord, key: Key) {
  const a = degreeOf(prev, key), b = degreeOf(c, key);
  if (a < 0 || b < 0) return 0;
  if (chordClass(prev.quality) !== chordClass(diatonicChord(key, a, "pop").quality) && !(a === 4 && chordClass(prev.quality) === "M")) return 0;
  return (key.scale === "minor" ? MINOR_FLOW : MAJOR_FLOW)[a][b];
}

/** Where a chromatic chord wants to go: dominant → a fifth down, dim7 → a semitone up, ♭VII/♭VI → home. */
function resolution(prev: Chord, c: Chord, key: Key) {
  if (isDominant(prev.quality) || (chordClass(prev.quality) === "M" && classify(prev, key) !== "diatonic")) {
    if (pc(c.root) === pc(prev.root + 5)) return isDominant(prev.quality) ? .7 : .5;
    if (isDominant(prev.quality) && pc(c.root) === pc(prev.root - 1)) return .35;
  }
  if (prev.quality === "diminished7" && pc(c.root) === pc(prev.root + 1)) return .65;
  const off = pc(prev.root - key.root), to = pc(c.root - key.root), cls = chordClass(c.quality);
  if (key.scale === "major") {
    if (off === 10 && chordClass(prev.quality) === "M") return to === 0 ? .55 : to === 5 ? .25 : 0;
    if (off === 8 && chordClass(prev.quality) === "M") return to === 10 ? .45 : to === 7 ? .3 : to === 0 ? .25 : 0;
    if (off === 5 && chordClass(prev.quality) === "m") return to === 0 ? .6 : to === 7 ? .25 : 0;
    if (off === 1 && chordClass(prev.quality) === "M") return to === 7 && cls !== "m" ? .7 : 0;
  }
  return 0;
}

export type SuggestOptions = { key: Key; style: Style; adventure: number };

/** Rank ideas for the next chord after `history` (may be empty). */
export function suggestNext(history: Chord[], opts: SuggestOptions): Suggestion[] {
  return rankCandidates(history, opts, true);
}

function rankCandidates(history: Chord[], opts: SuggestOptions, useCorpus: boolean): Suggestion[] {
  const { key, style } = opts;
  const adventure = Math.max(0, Math.min(1, opts.adventure));
  const prev = history[history.length - 1];
  const pool = candidates(key, style);
  const model = useCorpus && prev ? chordModel(history, key, style) : undefined;
  const hits = prev ? patternHits(history, key, style) : [];
  for (const h of hits) if (!pool.some((c) => realises(c.chord, h.chord))) {
    pool.push({ chord: h.chord, category: classify(h.chord, key), key, reason: "", base: 0 });
  }
  if (model) for (const chord of model.chords) {
    if (!pool.some((c) => sameChord(c.chord, chord))) {
      pool.push({ chord, category: classify(chord, key), key, reason: "", base: 0, prior: .7 });
    }
  }
  const taste = STYLE_TASTE.get(style) ?? STYLE_TASTE.get("pop")!;
  const { color } = ruleFor(style);
  const appetite: Record<Category, number> = {
    diatonic: 1 - .7 * adventure,
    borrowed: .12 + .95 * adventure,
    secondary: .12 + .95 * adventure,
    substitute: .03 + .6 * adventure,
    modulation: .02 + .6 * adventure,
  };
  const scored = pool.map((c) => {
    let s = .04 + c.base;
    let reason = c.reason;
    let pattern: string | undefined;
    if (prev) {
      const f = flow(prev, c.chord, key);
      s += .55 * f;
      const r = resolution(prev, c.chord, key);
      if (r > .3 * f) { s += r; if (!reason || c.category === "diatonic") reason = `解决上一个和弦 ${symbol(prev, key)} 的倾向`; }
      const best = hits.filter((h) => realises(c.chord, h.chord)).sort((a, b) => b.strength - a.strength)[0];
      if (best) { s += best.strength; if (best.strength >= .3) { pattern = best.name; reason = `沿着「${best.name}」`; } }
      s += .18 * smoothness(prev, c.chord);
      if (!reason && c.category === "diatonic") {
        const a = degreeOf(prev, key), b = degreeOf(c.chord, key);
        reason = FUNCTION_REASONS[`${a}>${b}`] ?? (f >= .2 ? "常见的顺阶走向" : "顺阶和弦，较少见的走法");
      }
    } else {
      // Opening chord: tonic first, then the usual openers.
      const d = degreeOf(c.chord, key);
      s += c.category === "diatonic" ? [.9, .25, .1, .45, .3, .5, 0][d] ?? 0 : .1;
      if (!reason) reason = d === 0 ? "从主和弦开始，调性最清楚" : d === 5 ? "从关系小调开始，开头就带情绪" : d === 3 ? "从下属开始，留出悬念" : "顺阶和弦";
    }
    const probability = model ? model.probability(c.chord) : 0;
    if (model && probability > 0) {
      const common = Math.sqrt(probability);
      // Low-frequency *observed* moves receive a bounded lift at high adventure.
      const uncommon = Math.min(1, 8 * common) * (1 - common);
      s += model.support * ((1 - adventure) * common + adventure * uncommon);
    }
    if (prev && sameShape(prev, c.chord)) s *= .15;
    if (!reason) reason = CATEGORY_LABELS[c.category].tip;
    if (color === "ninths" && /9$/.test(c.chord.quality)) s *= 1.6;
    if (color === "power") {
      if (c.chord.quality === "power") s *= 1.7;
      else if (c.chord.quality !== "major" && c.chord.quality !== "minor") s *= .35;
    }
    if (c.chord.quality === "diminished" && color !== "cadence") s *= .5;
    s *= c.prior ?? 1;
    s *= taste[c.category] * appetite[c.category];
    return { chord: c.chord, category: c.category, key: c.key, reason, pattern, score: s,
      ...(probability > 0 ? { corpusProbability: probability } : {}) };
  });
  scored.sort((a, b) => b.score - a.score || symbol(a.chord).localeCompare(symbol(b.chord)));
  const top = scored[0]?.score || 1;
  return scored.map((s) => ({ ...s, score: Math.max(0, Math.min(1, s.score / top)) }));
}

/** Best few per category, for the grouped view. */
export function groupByCategory(list: Suggestion[], perGroup = 3) {
  const groups = new Map<Category, Suggestion[]>();
  for (const s of list) {
    const g = groups.get(s.category) ?? [];
    if (g.length < perGroup) g.push(s);
    groups.set(s.category, g);
  }
  return (Object.keys(CATEGORY_LABELS) as Category[]).filter((c) => groups.get(c)?.length).map((c) => ({ category: c, items: groups.get(c)! }));
}

// ---------------------------------------------------------------- continuations

function rng(seed: number) {
  let t = seed >>> 0;
  return () => {
    t += 0x6d2b79f5;
    let r = Math.imul(t ^ (t >>> 15), 1 | t);
    r ^= r + Math.imul(r ^ (r >>> 7), 61 | r);
    return ((r ^ (r >>> 14)) >>> 0) / 4294967296;
  };
}

type Flavour = { id: string; label: string; allow?: Category[]; want?: Category; temperature: number };
const FLAVOURS: Flavour[] = [
  { id: "best", label: "最推荐", allow: ["diatonic", "borrowed", "secondary", "substitute"], temperature: .5 },
  { id: "safe", label: "稳妥顺阶", allow: ["diatonic"], temperature: .65 },
  { id: "colour", label: "借用色彩", allow: ["diatonic", "borrowed"], want: "borrowed", temperature: .7 },
  { id: "tonicize", label: "离调推进", allow: ["diatonic", "secondary", "substitute"], want: "secondary", temperature: .7 },
  { id: "modulate", label: "转调", want: "modulation", temperature: .65 },
  { id: "explore", label: "曲库变奏", allow: ["diatonic", "borrowed", "secondary", "substitute"], temperature: .9 },
];

export type ContinueOptions = SuggestOptions & { length?: number; seed?: number };

/** Recognize a pattern even across inversions, extensions, rotations and transpositions. */
function cycleShape(chords: readonly Chord[]) {
  const rotations = chords.map((first, index) => chords.slice(index).concat(chords.slice(0, index))
    .map((chord) => `${pc(chord.root - first.root)}${chordClass(chord.quality)}`).join(","));
  return rotations.sort()[0];
}

const fixedShapes = new Map<number, Set<string>>();
for (const pattern of PATTERNS) {
  const chords = pattern.chords.map((numeral) => parseRoman(numeral, { root: 0, scale: pattern.mode }));
  const shapes = fixedShapes.get(chords.length) ?? new Set<string>();
  shapes.add(cycleShape(chords));
  fixedShapes.set(chords.length, shapes);
}

function fixedSignature(chords: readonly Chord[]) {
  const shapes = fixedShapes.get(chords.length);
  if (!shapes) return undefined;
  const signature = cycleShape(chords);
  return shapes.has(signature) ? signature : undefined;
}

/** Only count complete, non-overlapping occurrences of a four-chord cycle. */
function repeatsFixedCycle(seq: Chord[], chord: Chord) {
  if (seq.length < 7) return false;
  const signature = fixedSignature([...seq.slice(-3), chord]);
  if (!signature) return false;
  for (let i = 0; i <= seq.length - 7; i++) {
    if (cycleShape(seq.slice(i, i + 4)) === signature) return true;
  }
  return false;
}

function writePhrase(history: Chord[], opts: ContinueOptions, target: number, flavour: Flavour, random: () => number) {
  const chords: Continuation["chords"] = [];
  let key = opts.key;
  const keys: Key[] = [key];
  const seq = [...history];
  const adventure = Math.max(0, Math.min(1, opts.adventure));
  const temperature = flavour.temperature + .9 * adventure;
  let used = false, corpusSteps = 0;
  while (seq.length < target) {
    const remaining = target - seq.length;
    const options = rankCandidates(seq, { key, style: opts.style, adventure }, history.length > 0)
      .filter((s) => s.category !== "modulation" || (flavour.want === "modulation" && !used && remaining >= 2))
      .filter((s) => !flavour.allow || flavour.allow.includes(s.category))
      .filter((s) => !repeatsFixedCycle(seq, s.chord));
    const due = flavour.want === "modulation" ? 2 : 1;
    const preferred = !used && remaining === due ? options.filter((s) => s.category === flavour.want) : [];
    const pool = preferred.length ? preferred : options;
    if (!pool.length) return undefined;
    const weights = pool.map((s) => {
      const degree = degreeOf(s.chord, s.key);
      const probability = s.corpusProbability ?? 0;
      // A non-zero rule prior keeps resolutions and chromatic ideas available in sparse rows.
      let weight = Math.pow(s.score * (.11 + Math.sqrt(probability)), 1 / temperature);
      if (s.category === flavour.want && !used) weight *= 2;
      if (remaining === 1) weight *= degree === 0 ? 6 : degree === 6 ? .01 : .4;
      if (remaining === 2) weight *= degree === 4 || degree === 3 || isDominant(s.chord.quality) ? 1.7 : .8;
      if (seq.some((c) => sameChord(c, s.chord)) && remaining > 1) weight *= .72;
      if (seq.length && sameChord(seq[seq.length - 1], s.chord)) weight *= .12;
      if (remaining === 1 && s.chord.bass != null) weight *= .45;
      return weight;
    });
    let draw = random() * weights.reduce((sum, weight) => sum + weight, 0);
    const pick = pool[weights.findIndex((weight) => (draw -= weight) < 0)] ?? pool[0];
    if (pick.corpusProbability) corpusSteps++;
    if (pick.category === flavour.want) used = true;
    if (pick.key.root !== key.root || pick.key.scale !== key.scale) {
      key = pick.key;
      keys.push(key);
    }
    seq.push(pick.chord);
    chords.push({ chord: pick.chord, category: pick.category, key: pick.key });
  }
  if (flavour.want && !used) return undefined;
  return { chords, keys, corpusSteps };
}

/** Generate up to `length` total chords (including history), preserving the existing length contract. */
export function continueProgression(history: Chord[], opts: ContinueOptions): Continuation[] {
  const target = Math.max(opts.length ?? Math.ceil((history.length + 2) / 4) * 4, history.length + 1);
  const random = rng(opts.seed ?? 1);
  const out: Continuation[] = [];
  const signatures = new Set<string>();
  const label = STYLES.find(({ id }) => id === opts.style)?.label;
  const accept = ({ id, label: name }: Pick<Flavour, "id" | "label">, phrase: NonNullable<ReturnType<typeof writePhrase>>) => {
    const chords = phrase.chords.map(({ chord }) => chord);
    if (out.some((entry) => entry.chords.every(({ chord }, i) => sameChord(chord, chords[i])))) return false;
    const fixed = [fixedSignature(chords), fixedSignature([...history, ...chords])];
    if (fixed.some((signature) => signature && signatures.has(signature))) return false;
    for (const signature of fixed) if (signature) signatures.add(signature);
    const source = phrase.corpusSteps > 0 ? `曲库：${label} · ` : "";
    out.push({ id, label: name, chords: phrase.chords, keys: phrase.keys,
      description: source + describe(history, phrase.chords, phrase.keys, opts) });
    return true;
  };
  for (const flavour of FLAVOURS) {
    for (let attempt = 0; attempt < 6; attempt++) {
      const phrase = writePhrase(history, opts, target, flavour, random);
      if (phrase && accept(flavour, phrase)) break;
      if (flavour.want === "modulation" && target - history.length < 2) break;
    }
  }
  // If a specialist cannot fit (e.g. only one chord is left), vary the ending of
  // the best phrase over the full legal pool to retain six distinct choices.
  if (out.length > 0 && out.length < FLAVOURS.length) {
    const best = out[0];
    const prefix = best.chords.slice(0, -1);
    const seq = [...history, ...prefix.map(({ chord }) => chord)];
    const key = best.chords[best.chords.length - 1].key;
    for (const ending of rankCandidates(seq, { ...opts, key }, history.length > 0)) {
      if (out.length >= FLAVOURS.length) break;
      if (ending.category === "modulation" || repeatsFixedCycle(seq, ending.chord)) continue;
      const { chord, category, key: endingKey, corpusProbability } = ending;
      accept({ id: `variation-${out.length + 1}`, label: "终止变奏" }, {
        chords: [...prefix, { chord, category, key: endingKey }], keys: best.keys, corpusSteps: corpusProbability ? 1 : 0,
      });
    }
  }
  return out;
}


function describe(history: Chord[], chords: Continuation["chords"], keys: Key[], opts: ContinueOptions) {
  const all = [...history, ...chords.map((c) => c.chord)];
  const names = new Set<string>();
  for (let i = 0; i < chords.length; i++) {
    const before = history.length + i;
    const key = i > 0 ? chords[i - 1].key : opts.key;
    const hits = patternHits(all.slice(0, before), key, opts.style)
      .filter((h) => h.strength >= .3 && realises(chords[i].chord, h.chord));
    for (const h of hits) names.add(h.name);
  }
  const parts: string[] = [];
  if (names.size) parts.push("含「" + [...names].slice(0, 2).join("」「") + "」");
  const cats = new Set(chords.map((c) => c.category));
  if (cats.has("secondary")) parts.push("副属离调");
  if (cats.has("borrowed")) parts.push("借用和弦");
  if (cats.has("substitute")) parts.push("三全音替代");
  if (keys.length > 1) parts.push("转到 " + keyName(keys[keys.length - 1]));
  const last = chords[chords.length - 1], before = all[all.length - 2];
  const lastKey = last.key;
  if (degreeOf(last.chord, lastKey) === 0 && before) {
    const degree = degreeOf(before, lastKey);
    parts.push(degree === 4 ? "V→I 属到主" : degree === 3 ? "IV→I 变格终止" : "落在主和弦");
  } else parts.push("开放结尾");
  return parts.join(" · ");
}
