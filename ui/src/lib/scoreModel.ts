import type { HarmonyChord, Note, ScorePageLayout, ScoreSettings, ScoreTrackSettings, Session, Track } from "../bridge/types";
import { clipPlayedNotes } from "./midiTools";
import { keyFifths, notationBars, TICKS_PER_BEAT, toScore } from "./notation";
import type { Meter, MidiScoreNote, ScoreKey, ScoreMeasure } from "./notation";
import { inferScoreInstrument, SCORE_INSTRUMENT_BY_ID } from "./scoreInstruments";
import type { ScoreClef, ScoreInstrument } from "./scoreInstruments";

export type ScoreSession = Pick<Session, "tracks" | "projectName" | "lengthBeats" | "bpm" | "tempoMap" |
  "timeSig" | "timeSignatureMap" | "markers" | "harmony" | "midiEditor" | "score">;
export type ScoreView = { kind: "score" } | { kind: "part"; trackId: string };
export type ScoreRange = { startBeat: number; endBeat: number };
export type ScoreNoteRef = { trackId: string; clipId: string; noteIndex: number; noteKey: string; sourceIndex?: number };
export type ScoreMark =
  | { kind: "tempo"; tick: number; bpm: number; text?: string }
  | { kind: "rehearsal"; tick: number; name: string }
  | { kind: "chord"; tick: number; chord: HarmonyChord };
export interface ProjectScoreBar {
  index: number;
  startTick: number;
  durationTicks: number;
  meter: Meter;
  key: ScoreKey;
  keyChanges: readonly { tick: number; key: ScoreKey }[];
  marks: readonly ScoreMark[];
}
export interface ProjectScoreStaff { clef: ScoreClef; measures: readonly ScoreMeasure[] }
export interface ProjectScorePart {
  trackId: string; trackName: string; settings: ScoreTrackSettings; instrument: ScoreInstrument;
  staves: readonly ProjectScoreStaff[];
  fifths: readonly number[];
  inlineFifths: readonly (readonly { tick: number; fifths: number }[])[];
  transpose: { chromatic: number; diatonic: number };
  sources: ReadonlyMap<string, ScoreNoteRef>;
  empty: readonly boolean[];
}
export interface ProjectScore {
  view: ScoreView;
  layout: ScorePageLayout;
  bars: readonly ProjectScoreBar[];
  parts: readonly ProjectScorePart[];
  /** Local ticks from the beginning of the first retained measure. */
  offsetTick: number;
  ticksPerBeat: number;
}

export const EMPTY_SCORE_SETTINGS: ScoreSettings = { layout: {}, tracks: {}, order: [] };
export const DEFAULT_SCORE_LAYOUT: ScorePageLayout = {
  title: "", subtitle: "", composer: "", arranger: "",
  paper: "a4", orientation: "portrait", marginsMm: { top: 13, bottom: 13, left: 13, right: 13 },
  staffSizeMm: 5.5, firstSystemIndentMm: 4, barNumbers: -1,
  pitch: "written", instrumentNames: "zh", showChords: true, showRehearsal: true, showTempo: true, multiMeasureRests: true,
};

export function getScoreTracks(session: ScoreSession, settings = session.score ?? EMPTY_SCORE_SETTINGS) {
  const order = new Map(settings.order.map((id, i) => [id, i]));
  return session.tracks.map(track => ({
    track,
    settings: {
      instrument: inferScoreInstrument(track.name, track.plugins.map(plugin => plugin.name), !!track.drumRack),
      included: track.kind === "instrument" || track.clips.some(clip => clip.type === "midi"),
      group: "", groupSymbol: "bracket", connectBarlines: false, grid: "auto",
      splitPitch: 60, voiceThresholdBeats: 0, ...settings.tracks[track.id],
    } satisfies ScoreTrackSettings,
  })).sort((a, b) => (order.get(a.track.id) ?? Infinity) - (order.get(b.track.id) ?? Infinity));
}

export function scoreViewSettings(session: ScoreSession, settings: ScoreSettings, view: ScoreView,
  tracks = getScoreTracks(session, settings)) {
  const active = tracks.filter(t => t.settings.included && (view.kind === "score" || view.trackId === t.track.id));
  const override = view.kind === "part" ? active[0]?.settings.partLayout : undefined;
  return { active, layout: { ...DEFAULT_SCORE_LAYOUT, title: session.projectName, ...settings.layout, ...override } };
}

const ticks = (beat: number) => Math.round(beat * TICKS_PER_BEAT);
const mod = (x: number, n: number) => ((x % n) + n) % n;
function key(root: number, scale: string): ScoreKey {
  return { root: mod(root, 12), mode: /minor|aeolian/i.test(scale) ? "minor" : "major" };
}
const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);
function atOrBefore<T>(list: readonly T[], beat: number, pos: (item: T) => number): T | undefined {
  for (let i = list.length - 1; i >= 0; i--) if (pos(list[i]) <= beat) return list[i];
  return undefined;
}

function material(track: Track, startBeat: number, endBeat: number) {
  const notes: MidiScoreNote[] = [];
  const sources = new Map<string, ScoreNoteRef>();
  const keys = (note: Note) => note.noteId ?? note.pitch + "@" + note.startBeat.toFixed(4);
  for (const clip of track.clips) {
    if (clip.type !== "midi" || clip.muted || clip.startBeat >= endBeat || clip.startBeat + clip.lengthBeats <= startBeat) continue;
    for (const [i, note] of clipPlayedNotes(clip).entries()) {
      if (note.muted) continue;
      const onset = clip.startBeat + note.startBeat;
      const start = Math.max(onset, startBeat), end = Math.min(onset + note.lengthBeats, endBeat);
      if (end <= start) continue;
      const id = clip.id + ":" + i;
      const original = note.sourceIndex === undefined ? note : clip.sourceNotes?.[note.sourceIndex] ?? note;
      sources.set(id, { trackId: track.id, clipId: clip.id, noteIndex: note.index, noteKey: keys(original),
        ...(note.sourceIndex === undefined ? {} : { sourceIndex: note.sourceIndex }) });
      notes.push({ id, pitch: note.pitch, startBeat: start, lengthBeats: end - start, velocity: note.velocity });
    }
  }
  return { notes, sources };
}

type CachedPart = { input: unknown; result: ProjectScorePart; clipRefs: readonly Track["clips"][number][] };
export interface ScoreBuildOptions { settings?: ScoreSettings; view?: ScoreView; range?: ScoreRange }
export interface ScoreModelCache {
  build(session: ScoreSession, options?: ScoreBuildOptions): ProjectScore;
  clear(): void;
}

/** Reuses unchanged tracks and preserves reference identity for identical bars on note edits. */
export function createScoreModelCache(): ScoreModelCache {
  const cache = new Map<string, CachedPart>();
  let lastBars: readonly ProjectScoreBar[] = [];
  return {
    clear() { cache.clear(); lastBars = []; },
    build(session, { settings = session.score ?? EMPTY_SCORE_SETTINGS, view = { kind: "score" } as const, range } = {}) {
      const { active, layout } = scoreViewSettings(session, settings, view);
      const projectEnd = session.tracks.reduce((end, t) => t.clips.reduce((m, c) => Math.max(m, c.startBeat + c.lengthBeats), end), session.lengthBeats);
      if (range && (!Number.isFinite(range.startBeat) || !Number.isFinite(range.endBeat) || range.startBeat < 0 || range.endBeat <= range.startBeat))
        throw new RangeError("Invalid score range");
      const startBeat = range?.startBeat ?? 0;
      const endBeat = range?.endBeat ?? Math.max(projectEnd, 1 / TICKS_PER_BEAT);
      const meters = session.timeSignatureMap?.slice().sort((a, b) => a.beat - b.beat) ?? [];
      if (meters[0]?.beat !== 0) meters.unshift({ beat: 0, bar: 0, ...session.timeSig });
      const timeline = notationBars(meters, Math.max(ticks(endBeat), ticks(startBeat) + 1));
      const first = timeline.findIndex(b => b.end > startBeat * TICKS_PER_BEAT);
      const offsetTick = timeline[first].start;
      const notation = timeline.slice(first).map(b => ({ ...b, start: b.start - offsetTick, end: b.end - offsetTick }));
      const keys = session.harmony?.keys.slice().sort((a, b) => a.beat - b.beat) ?? [];
      const keyEvents = [...new Map(keys.map(change => [ticks(change.beat), key(change.root, change.scale)])).entries()];
      const defaultKey = key(session.midiEditor?.root ?? 0, session.midiEditor?.mode ?? "major");
      const tempos = session.tempoMap?.slice().sort((a, b) => a.beat - b.beat) ?? [];
      const marks: ScoreMark[] = [];
      if (layout.showTempo) {
        const initial = atOrBefore(tempos, offsetTick / TICKS_PER_BEAT, t => t.beat);
        marks.push({ kind: "tempo", tick: 0, bpm: initial?.bpm ?? session.bpm, text: initial?.text });
        for (const tempo of tempos) if (ticks(tempo.beat) > offsetTick)
          marks.push({ kind: "tempo", tick: ticks(tempo.beat) - offsetTick, bpm: tempo.bpm, text: tempo.text });
      }
      if (layout.showRehearsal) for (const marker of session.markers ?? [])
        marks.push({ kind: "rehearsal", tick: ticks(marker.startBeat) - offsetTick, name: marker.name });
      if (layout.showChords) for (const chord of session.harmony?.chords ?? []) {
        const chordEnd = ticks(chord.endBeat) - offsetTick;
        if (chordEnd > 0) marks.push({ kind: "chord", tick: Math.max(0, ticks(chord.startBeat) - offsetTick), chord });
      }
      marks.sort((a, b) => a.tick - b.tick);
      let markIndex = 0, keyIndex = 0, activeKey = defaultKey;
      const bars = notation.map((bar, i): ProjectScoreBar => {
        while (marks[markIndex]?.tick < bar.start) markIndex++;
        const begin = markIndex;
        while (marks[markIndex]?.tick < bar.end) markIndex++;
        const absoluteStart = bar.start + offsetTick;
        while (keyEvents[keyIndex]?.[0] <= absoluteStart) activeKey = keyEvents[keyIndex++][1];
        const keyChanges = [];
        const firstKey = activeKey;
        while (keyEvents[keyIndex]?.[0] < bar.end + offsetTick) {
          const [tick, nextKey] = keyEvents[keyIndex++];
          if (!same(activeKey, nextKey)) keyChanges.push({ tick: tick - absoluteStart, key: nextKey });
          activeKey = nextKey;
        }
        const next = { index: first + i, startTick: bar.start, durationTicks: bar.end - bar.start, meter: bar.meter,
          key: firstKey, keyChanges, marks: marks.slice(begin, markIndex) };
        return same(lastBars[i], next) ? lastBars[i] : next;
      });
      lastBars = bars;
      const currentIds = new Set(session.tracks.map(t => t.id));
      for (const id of cache.keys()) if (!currentIds.has(id)) cache.delete(id);
      const parts = active.map(({ track, settings: trackSettings }): ProjectScorePart => {
        const instrument = SCORE_INSTRUMENT_BY_ID[trackSettings.instrument];
        const transpose = layout.pitch === "written" ? { chromatic: instrument.chromatic, diatonic: instrument.diatonic } : { chromatic: 0, diatonic: 0 };
        const signature = (key: ScoreKey) => {
          let fifths = keyFifths(key) + 12 * transpose.diatonic - 7 * transpose.chromatic;
          while (fifths > 7) fifths -= 12;
          while (fifths < -7) fifths += 12;
          return fifths;
        };
        const fifths = bars.map(bar => signature(bar.key));
        const inlineFifths = bars.map(bar => bar.keyChanges.map(change => ({ tick: change.tick, fifths: signature(change.key) })));
        const input = { trackName: track.name, trackSettings, transpose, fifths, inlineFifths, notation, startBeat, endBeat };
        const prev = cache.get(track.id);
        const clipRefs = track.clips.filter(c => c.type === "midi");
        if (prev && same(prev.input, input) && clipRefs.length === prev.clipRefs.length
          && clipRefs.every((clip, i) => clip === prev.clipRefs[i])) return prev.result;
        const { notes, sources } = material(track, startBeat, endBeat);
        const score = toScore(notes.map(n => ({ ...n, startBeat: n.startBeat - offsetTick / TICKS_PER_BEAT })), meters, bars[0].key, 0, {
          bars: notation, barFifths: fifths, inlineFifths, transpose: -transpose.chromatic, clean: false, grid: trackSettings.grid,
          staves: instrument.clefs.length > 1 ? "grand" : "treble", split: trackSettings.splitPitch - transpose.chromatic,
          voiceThresholdBeats: trackSettings.voiceThresholdBeats,
        });
        const staves = instrument.clefs.map((clef, si) => ({ clef, measures: score.staves[si].measures.map((measure, i) => {
          const old = prev?.result.staves[si]?.measures[i];
          return old && same(old, measure) ? old : measure;
        }) }));
        const empty = bars.map((_, i) => staves.every(s => s.measures[i].voices.every(v => v.events.every(e => e.kind === "rest"))));
        const result = { trackId: track.id, trackName: track.name, settings: trackSettings, instrument, staves, fifths, inlineFifths, transpose, sources, empty };
        cache.set(track.id, { input, result, clipRefs });
        return result;
      });
      return { view, layout, bars, parts, offsetTick, ticksPerBeat: TICKS_PER_BEAT };
    },
  };
}

export function buildProjectScore(session: ScoreSession, options?: ScoreBuildOptions): ProjectScore {
  return createScoreModelCache().build(session, options);
}

export interface ScoreMeasureSpan { start: number; count: number }
export function scoreMeasureSpans(score: ProjectScore): ScoreMeasureSpan[] {
  const spans: ScoreMeasureSpan[] = [];
  const part = score.view.kind === "part" && score.layout.multiMeasureRests ? score.parts[0] : undefined;
  const sameSignature = (i: number, j: number) => {
    const a = score.bars[i], b = score.bars[j];
    return a.meter.numerator === b.meter.numerator && a.meter.denominator === b.meter.denominator &&
      a.durationTicks === b.durationTicks && a.key.mode === b.key.mode && part?.fifths[i] === part?.fifths[j];
  };
  for (let i = 0; i < score.bars.length;) {
    let end = i + 1;
    if (part?.empty[i] && !score.bars[i].keyChanges.length && !score.bars[i].marks.some(mark => mark.kind !== "tempo" || i !== 0))
      while (part.empty[end] && !score.bars[end].marks.length && !score.bars[end].keyChanges.length && sameSignature(i, end)) end++;
    spans.push({ start: i, count: end - i });
    i = end;
  }
  return spans;
}
