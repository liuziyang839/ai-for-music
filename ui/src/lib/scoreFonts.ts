import type { Backend, ScoreOutlineFace, ScoreFontWeight, ScoreSettings } from "../bridge/types";
import { EMPTY_SCORE_SETTINGS, getScoreTracks, scoreViewSettings } from "./scoreModel";
import type { ScoreSession, ScoreView } from "./scoreModel";
import { SCORE_INSTRUMENT_BY_ID } from "./scoreInstruments";
import { scoreChordText, scoreHeaderText, scoreInstrumentNames, scoreTempoText } from "./scoreTextContent";
import { hasBuiltInScoreGlyph, hasScoreGlyph, registerScoreFallbackFont } from "./scoreVector";

export type ScoreTextCodepoints = Record<ScoreFontWeight, number[]>;
const batchSize = 4096;

/** Collect the non-bundled glyphs used by the requested views. Defaults to the score and all parts. */
export function collectScoreText(session: ScoreSession, settings = session.score ?? EMPTY_SCORE_SETTINGS,
  views?: readonly ScoreView[]): ScoreTextCodepoints {
  const tracks = getScoreTracks(session, settings);
  const wanted: readonly ScoreView[] = views ?? [{ kind: "score" },
    ...tracks.filter(t => t.settings.included).map(({ track }) => ({ kind: "part", trackId: track.id } as const))];
  const points = { regular: new Set<number>(), bold: new Set<number>() };
  const collect = (text: string, weight: ScoreFontWeight) => {
    for (const char of text) {
      const cp = char.codePointAt(0)!;
      if (!hasBuiltInScoreGlyph(cp, weight)) points[weight].add(cp);
    }
  };
  for (const view of wanted) {
    const { active, layout } = scoreViewSettings(session, settings, view, tracks);
    const names = active.map(({ track, settings }) => scoreInstrumentNames(track.name, settings,
      SCORE_INSTRUMENT_BY_ID[settings.instrument], layout.instrumentNames));
    const header = scoreHeaderText(layout, view.kind === "part" ? names[0]?.name : undefined);
    header.forEach((text, index) => collect(text, index === 0 ? "bold" : "regular"));
    if (view.kind === "score") for (const name of names) {
      collect(name.name, "regular");
      collect(name.abbreviation, "regular");
    }
    if (layout.showTempo) {
      collect(scoreTempoText(session.bpm), "bold");
      for (const tempo of session.tempoMap ?? []) collect(scoreTempoText(tempo.bpm, tempo.text), "bold");
    }
    if (layout.showRehearsal) for (const marker of session.markers ?? []) collect(marker.name, "bold");
    if (layout.showChords) {
      const part = active[0];
      const transpose = view.kind === "part" && part && layout.pitch === "written"
        ? SCORE_INSTRUMENT_BY_ID[part.settings.instrument].chromatic : 0;
      for (const chord of session.harmony?.chords ?? []) collect(scoreChordText(chord, transpose), "bold");
    }
  }
  return { regular: [...points.regular], bold: [...points.bold] };
}

type FontRequests = { unavailable: Set<number>; pending: Map<number, Promise<void>> };
const requests = new WeakMap<Backend, Record<ScoreFontWeight, FontRequests>>();
const newRequests = (): FontRequests => ({ unavailable: new Set(), pending: new Map() });

/** Fetch and merge only new glyphs. Return the code points the backend could not supply. */
export async function ensureScoreGlyphs(backend: Backend, codepoints: Iterable<number>, weight: ScoreFontWeight = "regular") {
  const missing = [...new Set(codepoints)].filter(cp => !hasScoreGlyph(cp, weight));
  if (!missing.length) return [];
  for (const cp of missing) if (!Number.isInteger(cp) || cp < 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
    throw new RangeError("Score glyphs require Unicode scalars");
  let provider = requests.get(backend);
  if (!provider) {
    provider = { regular: newRequests(), bold: newRequests() };
    requests.set(backend, provider);
  }
  const { unavailable, pending } = provider[weight];
  const wanted = missing.filter(cp => !unavailable.has(cp) && !pending.has(cp));
  for (let i = 0; i < wanted.length; i += batchSize) {
    const batch = wanted.slice(i, i + batchSize);
    const text = String.fromCodePoint(...batch);
    const task = Promise.resolve().then(async () => {
      const reply = await backend.request<ScoreOutlineFace>("font.outlines", { text, weight });
      const face = reply.result;
      if (!reply.ok || !face) throw new Error(reply.error ?? "Cannot read score glyphs");
      const glyphs = Object.fromEntries(batch.filter(cp => face.glyphs[cp]).map(cp => [cp, face.glyphs[cp]]));
      registerScoreFallbackFont({ ...face, glyphs }, weight);
      for (const cp of batch) if (!hasScoreGlyph(cp, weight)) unavailable.add(cp);
    }).finally(() => { for (const cp of batch) pending.delete(cp); });
    for (const cp of batch) pending.set(cp, task);
  }
  await Promise.all(new Set(missing.map(cp => pending.get(cp))));
  return missing.filter(cp => !hasScoreGlyph(cp, weight));
}

/** Prepare the regular and bold text for a group of pages or an export. */
export async function prepareScoreGlyphs(backend: Backend, session: ScoreSession, settings?: ScoreSettings, views?: readonly ScoreView[]) {
  const { regular, bold } = collectScoreText(session, settings, views);
  const [missingRegular, missingBold] = await Promise.all([
    ensureScoreGlyphs(backend, regular, "regular"), ensureScoreGlyphs(backend, bold, "bold"),
  ]);
  return { regular: missingRegular, bold: missingBold };
}
