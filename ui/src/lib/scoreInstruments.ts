import type { DrumHead, ScoreDrum, ScoreInstrumentId } from "../bridge/types";

export type ScoreClef = "treble" | "bass" | "alto" | "percussion";
export interface ScoreInstrument {
  id: ScoreInstrumentId;
  name: string;
  abbreviation: string;
  clefs: readonly ScoreClef[];
  /** Written pitch plus this interval gives sounding pitch. */
  chromatic: number;
  diatonic: number;
  range: readonly [number, number];
}

const instruments: ScoreInstrument[] = [
  { id: "treble", name: "Instrument", abbreviation: "Inst.", clefs: ["treble"], chromatic: 0, diatonic: 0, range: [0, 127] },
  { id: "piano", name: "Piano", abbreviation: "Pno.", clefs: ["treble", "bass"], chromatic: 0, diatonic: 0, range: [21, 108] },
  { id: "violin", name: "Violin", abbreviation: "Vln.", clefs: ["treble"], chromatic: 0, diatonic: 0, range: [55, 103] },
  { id: "viola", name: "Viola", abbreviation: "Vla.", clefs: ["alto"], chromatic: 0, diatonic: 0, range: [48, 91] },
  { id: "cello", name: "Cello", abbreviation: "Vc.", clefs: ["bass"], chromatic: 0, diatonic: 0, range: [36, 81] },
  { id: "bass", name: "Double Bass", abbreviation: "D.B.", clefs: ["bass"], chromatic: -12, diatonic: -7, range: [28, 67] },
  { id: "flute", name: "Flute", abbreviation: "Fl.", clefs: ["treble"], chromatic: 0, diatonic: 0, range: [60, 96] },
  { id: "oboe", name: "Oboe", abbreviation: "Ob.", clefs: ["treble"], chromatic: 0, diatonic: 0, range: [58, 91] },
  { id: "bassoon", name: "Bassoon", abbreviation: "Bsn.", clefs: ["bass"], chromatic: 0, diatonic: 0, range: [34, 75] },
  { id: "clarinet-bb", name: "B♭ Clarinet", abbreviation: "Cl.", clefs: ["treble"], chromatic: -2, diatonic: -1, range: [50, 94] },
  { id: "trumpet-bb", name: "B♭ Trumpet", abbreviation: "Tpt.", clefs: ["treble"], chromatic: -2, diatonic: -1, range: [52, 82] },
  { id: "horn-f", name: "F Horn", abbreviation: "Hn.", clefs: ["treble"], chromatic: -7, diatonic: -4, range: [34, 77] },
  { id: "alto-sax-eb", name: "E♭ Alto Saxophone", abbreviation: "A. Sax", clefs: ["treble"], chromatic: -9, diatonic: -5, range: [49, 80] },
  { id: "tenor-sax-bb", name: "B♭ Tenor Saxophone", abbreviation: "T. Sax", clefs: ["treble"], chromatic: -14, diatonic: -8, range: [44, 75] },
  { id: "trombone", name: "Trombone", abbreviation: "Tbn.", clefs: ["bass"], chromatic: 0, diatonic: 0, range: [40, 72] },
  { id: "guitar", name: "Guitar", abbreviation: "Gtr.", clefs: ["treble"], chromatic: -12, diatonic: -7, range: [40, 88] },
  { id: "bass-guitar", name: "Bass Guitar", abbreviation: "Bass", clefs: ["bass"], chromatic: -12, diatonic: -7, range: [28, 67] },
  { id: "drums", name: "Drum Set", abbreviation: "Dr.", clefs: ["percussion"], chromatic: 0, diatonic: 0, range: [35, 81] },
  { id: "voice", name: "Voice", abbreviation: "V.", clefs: ["treble"], chromatic: 0, diatonic: 0, range: [48, 84] },
];
export const SCORE_INSTRUMENTS: readonly ScoreInstrument[] = instruments;
export const SCORE_INSTRUMENT_BY_ID = Object.fromEntries(instruments.map(instrument => [instrument.id, instrument])) as Record<ScoreInstrumentId, ScoreInstrument>;

const guesses: [RegExp, ScoreInstrumentId][] = [
  [/drum|percussion|\bkit\b|\b808\b|鼓/, "drums"],
  [/bass\s*(guitar|electric)|electric bass|贝斯/, "bass-guitar"],
  [/double bass|contrabass|upright bass|低音提琴/, "bass"],
  [/clarinet|单簧管|黑管/, "clarinet-bb"], [/trumpet|小号/, "trumpet-bb"],
  [/trombone|长号/, "trombone"], [/horn|圆号/, "horn-f"], [/tenor.*sax/, "tenor-sax-bb"],
  [/sax|萨克斯/, "alto-sax-eb"], [/violin|小提琴/, "violin"], [/viola|中提琴/, "viola"],
  [/cello|大提琴/, "cello"], [/bassoon|巴松/, "bassoon"], [/oboe|双簧管/, "oboe"],
  [/flute|长笛/, "flute"], [/piano|rhodes|keyboard|钢琴/, "piano"],
  [/guitar|吉他/, "guitar"], [/voice|choir|vocal|人声/, "voice"],
];

export function inferScoreInstrument(name: string, plugins: readonly string[], drumRack = false): ScoreInstrumentId {
  if (drumRack) return "drums";
  for (const text of [name, ...plugins]) {
    const match = guesses.find(([pattern]) => pattern.test(text.toLowerCase()));
    if (match) return match[1];
  }
  return "treble";
}

const gmGroups: [number, DrumHead, number[]][] = [
  [0, "normal", [35, 36]], [4, "x", [37]], [4, "normal", [38, 40]], [5, "x", [39]],
  [1, "normal", [41]], [2, "normal", [43]], [3, "normal", [45]],
  [5, "normal", [47]], [6, "normal", [48]], [7, "normal", [50]],
  [9, "x", [42, 46]], [-1, "x", [44]], [10, "x", [49, 52, 55, 57]],
  [8, "x", [51, 59]], [8, "diamond", [53]], [10, "diamond", [54, 56, 58]],
  [7, "normal", [60, 62, 65, 67]], [5, "normal", [61, 63, 66, 68]],
  [3, "normal", [64]], [7, "x", [69, 71, 73, 75, 76, 78]], [5, "x", [70, 72, 74, 77, 79]],
  [8, "triangle", [80, 81]],
];
export const GM_SCORE_DRUMS: Readonly<Record<number, ScoreDrum>> = Object.fromEntries(
  gmGroups.flatMap(([position, head, pitches]) => pitches.map(pitch => [pitch, { position, head }])),
);
export const scoreDrum = (pitch: number, map?: Readonly<Record<number, ScoreDrum>>): ScoreDrum =>
  map?.[pitch] ?? GM_SCORE_DRUMS[pitch] ?? { position: 4, head: "normal" };

/** Position zero is the bottom staff line. Half-space steps follow treble display pitch. */
export function drumDisplayPitch(position: number) {
  const step = 2 + position;
  const octave = 4 + Math.floor(step / 7);
  const index = (step % 7 + 7) % 7;
  return { step: (["C", "D", "E", "F", "G", "A", "B"] as const)[index], octave };
}
