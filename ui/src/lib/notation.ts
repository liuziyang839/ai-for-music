/** Display-only notation. All positions/durations are integer ticks, 96 per quarter. */
export const TICKS_PER_BEAT = 96;
export interface MidiScoreNote { id: string; pitch: number; startBeat: number; lengthBeats: number; velocity: number }
export interface Meter { beat: number; numerator: number; denominator: number }
export interface ScoreKey { root: number; mode: "major" | "minor" }
export type Grid = "auto" | "1/4" | "1/8" | "1/16" | "1/32" | "1/8T" | "1/16T";
export interface NotationOptions {
  grid?: Grid; staves?: "auto" | "treble" | "bass" | "grand"; split?: number; clean?: boolean;
  /** Like Logic's Interpretation: a note is written up to the next onset on its staff (at most a whole note),
   *  so played or transcribed parts (keys released early under the pedal) do not turn into rows of short rests. */
  interpret?: boolean;
  /** Clip length in beats: bars continue (with rests) to here. */
  lengthBeats?: number;
  voiceThresholdBeats?: number;
  /** Per-bar written key signatures and a fixed timeline for project scores. */
  barFifths?: readonly number[];
  inlineFifths?: readonly (readonly { tick: number; fifths: number }[])[];
  bars?: readonly NotationBar[];
  transpose?: number;
}
export type Alter = -2 | -1 | 0 | 1 | 2;
export interface Spelling { step: "C" | "D" | "E" | "F" | "G" | "A" | "B"; alter: Alter; octave: number }
export interface ScoreNote extends Spelling { pitch: number; sourceIds: string[]; accidental?: Alter; tieStart: boolean; tieStop: boolean }
export interface Duration { value: "w" | "h" | "q" | "8" | "16" | "32"; dots: number }
export interface ScoreEvent {
  kind: "chord" | "rest"; startTick: number; durationTicks: number; durations: Duration[];
  notes: ScoreNote[]; sourceIds: string[]; ties: string[]; measureRest?: boolean;
  tuplet?: { actual: 3; normal: 2; group: number; start: boolean; stop: boolean };
}
export interface ScoreVoice { number: number; stem: "up" | "down"; events: ScoreEvent[] }
export interface BeamGroup { voice: number; eventIndices: number[] }
export interface ScoreMeasure { index: number; startTick: number; durationTicks: number; meter: Meter; voices: ScoreVoice[]; beams: BeamGroup[] }
export interface Score { ticksPerBeat: number; fifths: number; key: ScoreKey; offsetTicks: number; staves: { clef: "treble" | "bass"; measures: ScoreMeasure[] }[] }
export interface NotationBar { start: number; end: number; meter: Meter }
const mod = (n: number, d: number) => (n % d + d) % d;
export function keyFifths(key: ScoreKey): number {
  const major = mod(key.root + (key.mode === "minor" ? 3 : 0), 12);
  return [0, -5, 2, -3, 4, -1, 6, 1, -4, 3, -2, 5][major];
}
const steps = ["C", "D", "E", "F", "G", "A", "B"] as const;
const naturals = [0, 2, 4, 5, 7, 9, 11];
function keyAlters(fifths: number): number[] {
  const a = Array(7).fill(0); const order = fifths >= 0 ? [3, 0, 4, 1, 5, 2, 6] : [6, 2, 5, 1, 4, 0, 3];
  order.slice(0, Math.abs(fifths)).forEach(i => a[i] = Math.sign(fifths)); return a;
}
export function spellPitch(pitch: number, fifths: number): Spelling {
  const a = keyAlters(fifths), pc = mod(pitch, 12);
  let i = a.findIndex((alter, j) => mod(naturals[j] + alter, 12) === pc), alter: number;
  if (i >= 0) alter = a[i];
  else if (naturals.includes(pc)) { i = naturals.indexOf(pc); alter = 0; }
  else {
    const preferSharp = fifths > 0 || (fifths === 0 && [1, 6].includes(pc));
    i = naturals.findIndex(n => mod(pc - n, 12) === (preferSharp ? 1 : 11));
    alter = preferSharp ? 1 : -1;
  }
  return { step: steps[i], alter: alter as Alter, octave: (pitch - naturals[i] - alter) / 12 - 1 };
}
const grids: Record<Exclude<Grid, "auto">, number> = { "1/4": 96, "1/8": 48, "1/16": 24, "1/32": 12, "1/8T": 32, "1/16T": 16 };
interface QNote { id: string; pitch: number; start: number; end: number; grid: number; endGrid: number }
function autoGrid(onsets: number[]): number {
  const error = (g: number) => onsets.reduce((sum, x) => sum + Math.pow(x - Math.round(x / g) * g, 2), 0) / Math.max(1, onsets.length);
  // Coarsest onset grid within 30 ms at 120 BPM; straight durations retain 16th-note resolution.
  const fits = (g: number) => onsets.every(x => Math.abs(x - Math.round(x / g) * g) <= 6.25);
  const straight = [96, 48, 24, 12].find(fits) ?? 12;
  const triplet = [32, 16].find(fits);
  // Played or transcribed onsets jitter, so a triplet grid often "fits" as well as straight 16ths. Write
  // triplets only when straight 16ths do not fit or the triplet grid is clearly closer (Logic/Cubase default
  // to straight and need a triplet pattern that stands out).
  return triplet && (straight < 24 || error(triplet) * 2 + 1 < error(straight)) ? triplet : Math.min(24, straight);
}
const values = [[384, "w"], [192, "h"], [96, "q"], [48, "8"], [24, "16"], [12, "32"]] as const;
const durationChoices = [1, 2 / 3].map(ratio => values.flatMap(([n, value]) => [0, 1, 2].map(dots =>
  ({ ticks: n * (2 - 1 / 2 ** dots) * ratio, duration: { value, dots } }))).sort((a, b) => b.ticks - a.ticks));
function pieces(start: number, end: number, meter: Meter, triplet: boolean): { start: number; ticks: number; duration: Duration }[] {
  const result = []; const unit = meter.numerator > 3 && meter.numerator % 3 === 0 && meter.denominator === 8 ? 144 : 96;
  const candidates = durationChoices[+triplet];
  while (start < end) {
    const chosen = candidates.find(c => {
      if (!Number.isInteger(c.ticks) || c.ticks > end - start) return false;
      if (triplet) return c.duration.dots === 0 && start % c.ticks === 0;
      // Long notes align to their base; offbeat notes cannot hide beat boundaries.
      if (c.ticks >= unit) {
        if (c.duration.dots === 2) return false;
        if (unit === 144) return c.ticks % unit === 0 && start % c.ticks === 0;
        if (c.duration.dots === 0) return start % c.ticks === 0;
        const base = c.ticks / (2 - 1 / 2 ** c.duration.dots);
        const group = meter.numerator === 4 ? 192 : unit * meter.numerator;
        return start % base === 0 && (start % c.ticks === 0 || Math.floor(start / group) === Math.floor((start + c.ticks - 1) / group));
      }
      return Math.floor(start / unit) === Math.floor((start + c.ticks - 1) / unit) && start % (c.ticks / (2 - 1 / 2 ** c.duration.dots)) === 0;
    });
    // Display must never fail: fall back to the largest plain value that fits, and let a
    // sliver below the smallest value merge into what is already written.
    const fallback = chosen ?? candidates.find(c => c.duration.dots === 0 && Number.isInteger(c.ticks) && c.ticks <= end - start);
    if (!fallback) { if (result.length) result[result.length - 1].ticks += end - start; else result.push({ start, ticks: end - start, duration: { value: "32" as const, dots: 0 } }); break; }
    result.push({ start, ticks: fallback.ticks, duration: fallback.duration }); start += fallback.ticks;
  }
  return result;
}
export function notationBars(meters: readonly Meter[], endTick: number, offset = 0): NotationBar[] {
  const changes = meters.map(meter => ({ meter, tick: meter.beat === 0 ? 0 : Math.round(meter.beat * 96) + offset }));
  const bars: NotationBar[] = [];
  let index = 0;
  for (let start = 0; start < endTick;) {
    while (changes[index + 1]?.tick <= start) index++;
    const meter = changes[index].meter;
    const end = Math.min(start + meter.numerator * 384 / meter.denominator, changes[index + 1]?.tick ?? Infinity);
    bars.push({ start, end, meter });
    start = end;
  }
  return bars;
}
/** Meter beats are relative to the clip origin. offsetBeats pads the first bar before clip beat zero. */
export function toScore(notes: readonly MidiScoreNote[], meter: readonly Meter[], key: ScoreKey, offsetBeats = 0, options: NotationOptions = {}): Score {
  // A negative or non-finite pad is a caller rounding issue, not a reason to refuse to draw.
  if (!Number.isFinite(offsetBeats) || offsetBeats < 0) offsetBeats = 0;
  const meters = (meter.length ? [...meter] : [{ beat: 0, numerator: 4, denominator: 4 }]).sort((a, b) => a.beat - b.beat);
  for (const m of meters) if (!Number.isFinite(m.beat) || !Number.isInteger(m.numerator) || m.numerator < 1 || ![1, 2, 4, 8, 16, 32].includes(m.denominator)) throw new Error("Invalid meter");
  if (!Number.isInteger(key.root) || key.root < 0 || key.root > 11) throw new Error("Invalid key");
  const beatIndex = (beat: number) => Math.abs(beat - Math.round(beat)) <= 0.065 ? Math.round(beat) : Math.floor(beat);
  const offset = Math.round(offsetBeats * 96), beatGrids = new Map<number, number>();
  const onsets = new Map<number, number[]>();
  for (const n of notes) {
    if (!n.id || !Number.isInteger(n.pitch) || n.pitch < 0 || n.pitch > 127 || !Number.isFinite(n.startBeat) || n.startBeat < 0 || !Number.isFinite(n.lengthBeats) || n.lengthBeats <= 0) throw new Error("Invalid note");
    if (!options.grid || options.grid === "auto") {
      const b = beatIndex(n.startBeat + offsetBeats);
      if (!onsets.has(b)) onsets.set(b, []);
      onsets.get(b)!.push(n.startBeat * 96 + offset);
    }
  }
  for (const [beat, values] of onsets) beatGrids.set(beat, autoGrid(values));
  const gridAt = (beat: number) => options.grid && options.grid !== "auto"
    ? grids[options.grid] : beatGrids.get(beatIndex(beat)) ?? 24;
  const quantized: QNote[] = notes.map(n => {
    const grid = gridAt(n.startBeat + offsetBeats);
    const endGrid = gridAt(n.startBeat + n.lengthBeats + offsetBeats);
    const start = Math.max(0, Math.round((n.startBeat * 96 + offset) / grid + 1e-9) * grid);
    return { id: n.id, pitch: n.pitch + (options.transpose ?? 0), start, end: Math.max(start + Math.min(grid, endGrid), Math.round(((n.startBeat + n.lengthBeats) * 96 + offset) / endGrid + 1e-9) * endGrid), grid, endGrid };
  });
  const fifths = keyFifths(key), split = options.split ?? 60;
  const clefs: ("treble" | "bass")[] = options.staves === "treble" ? ["treble"] : options.staves === "bass" ? ["bass"] : ["treble", "bass"];
  const last = quantized.reduce((max, n) => Math.max(max, n.end), Math.max(offset + 1, offset + Math.round(Math.max(0, options.lengthBeats ?? 0) * 96)));
  const bars = options.bars ?? notationBars(meters, last, offset);
  if (options.bars) {
    const end = bars.at(-1)?.end ?? 0;
    for (const n of quantized) n.end = Math.min(end, n.end);
  }
  return { ticksPerBeat: 96, fifths, key: { ...key }, offsetTicks: offset, staves: clefs.map(clef => {
    const ns = quantized.filter(n => clefs.length === 1 || (clef === "bass" ? n.pitch < split : n.pitch >= split)).map(n => ({ ...n })).sort((a, b) => a.start - b.start || b.pitch - a.pitch);
    if (options.clean !== false) for (let i = 0; i < ns.length; i++) {
      const note = ns[i];
      let lo = i + 1, hi = ns.length;
      const from = Math.max(note.start + 1, note.end - note.grid / 2);
      while (lo < hi) {
        const mid = (lo + hi) >>> 1;
        if (ns[mid].start < from) lo = mid + 1; else hi = mid;
      }
      const next = ns[lo]?.start <= note.end + note.grid / 2 ? ns[lo] : undefined;
      if (next) ns[i].end = next.start;
    }
    if (options.interpret) {
      let lo = 0;
      for (let i = 0; i < ns.length; i++) {
        const note = ns[i];
        if (lo <= i) lo = i + 1;
        while (lo < ns.length && ns[lo].start <= note.start) lo++;
        const limit = Math.min(ns[lo]?.start ?? note.end, note.start + 384, bars.at(-1)?.end ?? Infinity);
        if (limit > note.end) note.end = limit;
      }
    }
    const voices: QNote[][] = [[], []];
    const chordVoices = new Map<string, number>();
    const voiceEnd = [0, 0];
    const threshold = Math.round((options.voiceThresholdBeats ?? 0) * 96);
    for (const n of ns) {
      if (n.end <= n.start) continue;
      const chord = n.start + ":" + n.end;
      const same = chordVoices.get(chord);
      const free = voiceEnd.findIndex(end => end <= n.start + threshold);
      const distance = (voice: QNote[]) => voice.reduce((d, x) => Math.min(d, Math.abs(x.pitch - n.pitch)), Infinity);
      const v = same ?? (free >= 0 ? free : distance(voices[0]) <= distance(voices[1]) ? 0 : 1);
      voices[v].push(n);
      chordVoices.set(chord, v);
      voiceEnd[v] = Math.max(voiceEnd[v], n.end);
    }
    if (!voices[1].length) voices.pop();
    const cursors = voices.map(() => 0);
    const spellings = new Map<string, Spelling>();
    return { clef, measures: bars.map((bar, index) => {
      const writtenFifths = options.barFifths?.[index] ?? fifths;
      const inlineFifths = options.inlineFifths?.[index] ?? [];
      const durationTicks = bar.end - bar.start;
      const vs: ScoreVoice[] = voices.map((v, vi) => {
        while (cursors[vi] < v.length && v[cursors[vi]].end <= bar.start) cursors[vi]++;
        const touching: QNote[] = [];
        for (let i = cursors[vi]; i < v.length && v[i].start < bar.end; i++)
          if (v[i].end > bar.start) touching.push(v[i]);
        // Tuplet regions belong to this voice's endpoints outside the straight 32nd grid,
        // not to a note's onset grid for its entire sustain or to the whole bar.
        const tripletBeats = new Set<number>();
        for (const n of touching) for (const [tick, grid] of [[n.start, n.grid], [n.end, n.endGrid]]) {
          if ((grid === 32 || grid === 16) && tick % 12 !== 0) tripletBeats.add(Math.floor(tick / 96));
        }
        // Every endpoint must be writable: a 32nd grid in straight beats, a 16th-triplet grid in
        // triplet beats. Mixed grids (a triplet onset ending in a straight beat, cleaned or
        // overlapping notes in one voice) otherwise leave ticks no note value can spell.
        const writable = (tick: number) => {
          const beat = Math.floor(tick / 96), unit = tripletBeats.has(beat) ? 16 : 12;
          const snapped = beat * 96 + Math.round((tick - beat * 96) / unit) * unit;
          return Math.min(bar.end, Math.max(bar.start, snapped));
        };
        const relevant = touching.flatMap(n => {
          const start = n.start < bar.start ? n.start : writable(n.start), end = n.end > bar.end ? n.end : writable(n.end);
          return Math.min(end, bar.end) > Math.max(start, bar.start) ? [{ ...n, start, end }] : [];
        });
        const tripletBoundaries = [...tripletBeats].flatMap(beat => [beat * 96, (beat + 1) * 96]).filter(t => t > bar.start && t < bar.end);
        const boundaries = [...new Set([bar.start, bar.end, ...tripletBoundaries, ...relevant.flatMap(n => [Math.max(bar.start, n.start), Math.min(bar.end, n.end)])])].sort((a, b) => a - b);
        const events: ScoreEvent[] = [];
        for (let i = 0; i < boundaries.length - 1; i++) {
          const a = boundaries[i], b = boundaries[i + 1], active = relevant.filter(n => n.start <= a && n.end >= b);
          const wholeRest = !relevant.length;
          const triplet = tripletBeats.has(Math.floor(a / 96));
          const ps = wholeRest ? [{ start: 0, ticks: durationTicks, duration: { value: "w" as const, dots: 0 } }] : pieces(a - bar.start, b - bar.start, bar.meter, triplet);
          for (const p of ps) {
            const absolute = p.start + bar.start;
            let current = writtenFifths;
            for (const change of inlineFifths) {
              if (change.tick > p.start) break;
              current = change.fifths;
            }
            const eventNotes = active.map(n => {
              const spelling = spellings.get(n.id) ?? spellPitch(n.pitch, current);
              if (options.barFifths) spellings.set(n.id, spelling);
              return { ...spelling, pitch: n.pitch, sourceIds: [n.id], tieStart: n.end > absolute + p.ticks, tieStop: n.start < absolute };
            });
            const event: ScoreEvent = { kind: active.length ? "chord" : "rest", startTick: p.start, durationTicks: p.ticks, durations: [{ ...p.duration }], notes: eventNotes, sourceIds: active.map(n => n.id), ties: eventNotes.filter(n => n.tieStart).flatMap(n => n.sourceIds), ...(wholeRest ? { measureRest: true } : {}) };
            if (triplet) event.tuplet = { actual: 3, normal: 2, group: Math.floor(absolute / 96), start: false, stop: false };
            events.push(event);
          }
        }
        for (const e of events) if (e.tuplet) {
          const group = events.filter(x => x.tuplet?.group === e.tuplet!.group);
          e.tuplet.start = e === group[0]; e.tuplet.stop = e === group.at(-1);
        }
        return { number: vi + 1, stem: vi === 0 ? "up" : "down", events };
      });
      const state = new Map<string, number>();
      let keyState = keyAlters(writtenFifths), nextKey = 0;
      for (const e of vs.flatMap(v => v.events).sort((a, b) => a.startTick - b.startTick)) {
        while (inlineFifths[nextKey]?.tick <= e.startTick) {
          keyState = keyAlters(inlineFifths[nextKey++].fifths);
          state.clear();
        }
        for (const n of e.notes) {
          const k = n.step + n.octave, expected = state.get(k) ?? keyState[steps.indexOf(n.step)];
          if (!n.tieStop && n.alter !== expected) n.accidental = n.alter;
          state.set(k, n.alter);
        }
      }
      const beams: BeamGroup[] = [], beamUnit = bar.meter.denominator === 8 && bar.meter.numerator % 3 === 0 ? 144 : bar.meter.numerator === 4 && bar.meter.denominator === 4 ? 192 : 384 / bar.meter.denominator;
      const beamBucket = (tick: number) => {
        if (bar.meter.denominator === 8 && [5, 7].includes(bar.meter.numerator)) {
          const boundaries = bar.meter.numerator === 5 ? [144, 240] : [96, 192, 336];
          return boundaries.findIndex(end => tick < end);
        }
        return Math.floor(tick / beamUnit);
      };
      for (const v of vs) {
        let group: number[] = [];
        const flush = () => { if (group.length > 1) beams.push({ voice: v.number, eventIndices: group }); group = []; };
        v.events.forEach((e, i) => {
          const previous = v.events[group.at(-1) ?? i];
          if (e.kind === "rest" || !["8", "16", "32"].includes(e.durations[0].value) || beamBucket(e.startTick) !== beamBucket(previous.startTick)) flush();
          if (e.kind === "chord" && ["8", "16", "32"].includes(e.durations[0].value)) group.push(i);
        }); flush();
      }
      return { index, startTick: bar.start, durationTicks, meter: { ...bar.meter }, voices: vs, beams };
    }) };
  }) };
}
export const buildScore = toScore;
