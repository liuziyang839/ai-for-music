// Chord pads: shared types, chord vocabulary and a reference voicing used by the
// browser mock. The host's voicing is authoritative; the UI only shows what the
// host reports (chordpads.activity) when sounding notes matter.

export type ChordPad = { root: number; quality: string; inversion: number; bass: number | null; symbol?: string };
export type ChordPadSpread = "close" | "open";
export interface ChordPadSettings {
  enabled: boolean;
  pads: ChordPad[];
  triggerNote: number;
  octave: number;
  voiceLeading: boolean;
  spread: ChordPadSpread;
  bass: boolean;
  strumMs: number;
  latencySamples: number;
}
export interface ChordPadState extends ChordPadSettings { trackId: string }
export type ChordPadActivity = { active: number[]; notes: number[] };
export type SuggestStyle = "triads" | "sevenths";

export const TONES = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
export const MAX_PADS = 16;
export const LIMITS = { octave: [1, 7], strumMs: [0, 200], triggerNote: [0, 127] } as const;

/** Intervals and symbol suffixes, mirroring the host's harmony quality table. */
export const QUALITIES: Record<string, { label: string; suffix: string; steps: number[] }> = {
  major: { label: "大三", suffix: "", steps: [0, 4, 7] },
  minor: { label: "小三", suffix: "m", steps: [0, 3, 7] },
  diminished: { label: "减三", suffix: "dim", steps: [0, 3, 6] },
  augmented: { label: "增三", suffix: "aug", steps: [0, 4, 8] },
  sus2: { label: "挂二", suffix: "sus2", steps: [0, 2, 7] },
  sus4: { label: "挂四", suffix: "sus4", steps: [0, 5, 7] },
  power: { label: "五度", suffix: "5", steps: [0, 7] },
  sixth: { label: "大六", suffix: "6", steps: [0, 4, 7, 9] },
  minor6: { label: "小六", suffix: "m6", steps: [0, 3, 7, 9] },
  dominant7: { label: "属七", suffix: "7", steps: [0, 4, 7, 10] },
  major7: { label: "大七", suffix: "maj7", steps: [0, 4, 7, 11] },
  minor7: { label: "小七", suffix: "m7", steps: [0, 3, 7, 10] },
  half_diminished7: { label: "半减七", suffix: "m7b5", steps: [0, 3, 6, 10] },
  diminished7: { label: "减七", suffix: "dim7", steps: [0, 3, 6, 9] },
  minor_major7: { label: "小大七", suffix: "mMaj7", steps: [0, 3, 7, 11] },
  add9: { label: "加九", suffix: "add9", steps: [0, 4, 7, 14] },
  dominant9: { label: "属九", suffix: "9", steps: [0, 4, 7, 10, 14] },
  major9: { label: "大九", suffix: "maj9", steps: [0, 4, 7, 11, 14] },
  minor9: { label: "小九", suffix: "m9", steps: [0, 3, 7, 10, 14] },
};
export const SCALE_LABELS: Record<string, string> = { major: "大调", minor: "小调" };
export const INVERSION_LABELS = ["原位", "第一转位", "第二转位", "第三转位", "第四转位"];

export const DEFAULT_SETTINGS: ChordPadSettings = {
  enabled: false, pads: [], triggerNote: 36, octave: 4, voiceLeading: true, spread: "close", bass: true, strumMs: 0, latencySamples: 0,
};

export const toneCount = (quality: string) => QUALITIES[quality]?.steps.length ?? 3;
export const noteLabel = (pitch: number) => TONES[((pitch % 12) + 12) % 12] + (Math.floor(pitch / 12) - 1);

export function chordSymbol(pad: ChordPad) {
  const q = QUALITIES[pad.quality];
  const base = TONES[pad.root] + (q?.suffix ?? "");
  if (pad.bass != null && pad.bass !== pad.root) return base + "/" + TONES[pad.bass];
  if (pad.inversion > 0 && q) return base + "/" + TONES[(pad.root + q.steps[pad.inversion % q.steps.length]) % 12];
  return base;
}

const MAJOR_DEGREES = [0, 2, 4, 5, 7, 9, 11];
const MINOR_DEGREES = [0, 2, 3, 5, 7, 8, 10];
const NUMERALS = ["I", "II", "III", "IV", "V", "VI", "VII"];

/** Roman numeral of a pad relative to a key, e.g. "vi", "V7", "♭VII", "ii°". */
export function romanNumeral(pad: ChordPad, keyRoot: number, scale: string) {
  const degrees = scale === "minor" ? MINOR_DEGREES : MAJOR_DEGREES;
  const offset = (pad.root - keyRoot + 12) % 12;
  let index = degrees.indexOf(offset);
  let accidental = "";
  if (index < 0) {
    index = degrees.indexOf((offset + 1) % 12);
    accidental = "♭";
    if (index < 0) { index = degrees.indexOf((offset + 11) % 12); accidental = "♯"; }
  }
  const minorish = /^(minor|diminished|half_diminished7|diminished7|minor6|minor7|minor_major7|minor9)$/.test(pad.quality);
  let numeral = NUMERALS[index] ?? "?";
  if (minorish) numeral = numeral.toLowerCase();
  const tail = pad.quality === "diminished" ? "°" : pad.quality === "diminished7" ? "°7" : pad.quality === "half_diminished7" ? "ø7"
    : pad.quality === "augmented" ? "+" : pad.quality === "major7" || pad.quality === "minor_major7" ? "maj7"
    : pad.quality === "major9" ? "maj9" : /7$/.test(pad.quality) ? "7" : /9$/.test(pad.quality) ? "9"
    : /6$/.test(pad.quality) ? "6" : "";
  return accidental + numeral + tail;
}

/** Diatonic pad set for a key (mock mirror of chordpads.suggest). */
export function suggestPads(root: number, scale: string, style: SuggestStyle): ChordPad[] {
  const minor = scale === "minor";
  const degrees = minor ? MINOR_DEGREES : MAJOR_DEGREES;
  const triads = minor
    ? ["minor", "diminished", "major", "minor", "major", "major", "major"]
    : ["major", "minor", "minor", "major", "major", "minor", "diminished"];
  const sevenths = minor
    ? ["minor7", "half_diminished7", "major7", "minor7", "dominant7", "major7", "dominant7"]
    : ["major7", "minor7", "minor7", "major7", "dominant7", "minor7", "half_diminished7"];
  const qualities = style === "sevenths" ? sevenths : triads;
  const pads: ChordPad[] = degrees.map((d, i) => ({ root: (root + d) % 12, quality: qualities[i], inversion: 0, bass: null }));
  pads.push(style === "sevenths"
    ? { root, quality: minor ? "minor" : "major", inversion: 0, bass: null }
    : { root: (root + 7) % 12, quality: "dominant7", inversion: 0, bass: null });
  return pads.map((p) => ({ ...p, symbol: chordSymbol(p) }));
}

/** Reference voicing (browser mock only). */
export function voicePad(pad: ChordPad, s: Pick<ChordPadSettings, "octave" | "voiceLeading" | "spread" | "bass">, previous: number[] = []) {
  const steps = QUALITIES[pad.quality]?.steps ?? [0, 4, 7];
  const rootPitch = 12 * (s.octave + 1) + pad.root;
  const shape = (inversion: number, shift: number) => {
    let notes = steps.map((step, i) => rootPitch + step + (i < inversion ? 12 : 0) + shift).sort((a, b) => a - b);
    if (s.spread === "open" && notes.length >= 3) {
      const second = notes[notes.length - 2];
      notes = [second - 12, ...notes.filter((n) => n !== second)].sort((a, b) => a - b);
    }
    return notes;
  };
  let notes = shape(Math.min(pad.inversion, steps.length - 1), 0);
  if (s.voiceLeading && previous.length) {
    let best: number[] | null = null;
    let bestCost = Infinity;
    for (let inversion = 0; inversion < steps.length; inversion++) for (const shift of [-12, 0, 12]) {
      const candidate = shape(inversion, shift);
      if (candidate[0] < 48 || candidate[candidate.length - 1] > 84) continue;
      const cost = candidate.reduce((sum, n) => sum + Math.min(...previous.map((p) => Math.abs(p - n))), 0);
      if (cost < bestCost || (cost === bestCost && best && candidate[0] < best[0])) { best = candidate; bestCost = cost; }
    }
    if (best) notes = best;
  }
  if (s.bass) {
    const pc = pad.bass ?? pad.root;
    let low = notes[0] - 1;
    while (((low % 12) + 12) % 12 !== pc) low--;
    notes = [low, ...notes];
  }
  return notes;
}
