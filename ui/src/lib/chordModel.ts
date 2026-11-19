import type { Chord, Key, Style } from "./chordSuggest";
import { styleFamilyById, type StyleFamilyId } from "./chordStyles";
import { chordStatCoverage, chordStatQualities } from "./chordStats.coverage";

type Row = { counts: number[]; total: number };
type Table = Readonly<Record<string, Row>>;
type Corpus = { chordStatTables: Readonly<Record<string, string>> };
const decoded = new Map<string, Table[]>();
const corpora = new Map<StyleFamilyId, Corpus>();
const pending = new Map<StyleFamilyId, Promise<void>>();
const ready = Promise.resolve();
const pageLoaded = typeof window !== "undefined" && typeof document !== "undefined" && document.readyState !== "complete"
  ? new Promise<void>((resolve) => window.addEventListener("load", () => resolve(), { once: true }))
  : ready;
let notifyFirstLoad: () => void;
let lastRequested = new Promise<void>((resolve) => { notifyFirstLoad = resolve; });
const qualityIds = new Map<string, number>(chordStatQualities.map((quality, index) => [quality, index]));
const pc = (n: number) => ((n % 12) + 12) % 12;

// Independent entry points keep every corpus out of the initial module graph.
const loaders: Record<StyleFamilyId, () => Promise<Corpus>> = {
  pop: () => import("./chordStats.pop"),
  rock: () => import("./chordStats.rock"),
  soul: () => import("./chordStats.soul"),
  jazz: () => import("./chordStats.jazz"),
  electronic: () => import("./chordStats.electronic"),
  hiphop: () => import("./chordStats.hiphop"),
  roots: () => import("./chordStats.roots"),
  world: () => import("./chordStats.world"),
  screen: () => import("./chordStats.screen"),
  classical: () => import("./chordStats.classical"),
};

function loadFamily(family: StyleFamilyId): Promise<void> {
  const existing = pending.get(family);
  if (existing) return existing;
  const request = pageLoaded.then(loaders[family]).then((data) => {
    corpora.set(family, data);
    notifyFirstLoad();
  }).catch((error: unknown) => {
    pending.delete(family);
    throw error;
  });
  pending.set(family, request);
  return request;
}

/**
 * Await one style's family before rerunning the synchronous engine.
 * The legacy no-argument form observes the latest request or the first load.
 */
export function loadChordStats(style?: Style): Promise<void> {
  if (style === undefined) return lastRequested;
  const family = styleFamilyById.get(style);
  if (!family || chordStatCoverage[style] === undefined) return ready;
  lastRequested = loadFamily(family);
  return lastRequested;
}

/** Check whether the style can be queried without waiting for a family download. */
export function isChordStatsLoaded(style: Style): boolean {
  const family = styleFamilyById.get(style);
  return !family || chordStatCoverage[style] === undefined || corpora.has(family);
}

function token(chord: Chord, key: Key, qualityCount: number) {
  const quality = qualityIds.get(chord.quality);
  return quality === undefined ? undefined : pc(chord.root - key.root) * qualityCount + quality;
}

function tables(id: string, packed: string) {
  const cached = decoded.get(id);
  if (cached) return cached;
  const rows = JSON.parse(packed) as Record<string, number[]>[];
  const model = rows.map((table) => Object.fromEntries(Object.entries(table).map(([context, counts]) => {
    let total = 0;
    for (let i = 1; i < counts.length; i += 2) total += counts[i];
    return [context, { counts, total }];
  })));
  decoded.set(id, model);
  return model;
}

/** Mixture over observed suffixes, with higher orders weighted by their retained support. */
export function chordModel(history: readonly Chord[], key: Key, style: Style) {
  const family = styleFamilyById.get(style);
  if (!history.length || !family || chordStatCoverage[style] === undefined) return undefined;
  const corpus = corpora.get(family);
  if (!corpus) {
    lastRequested = loadFamily(family);
    void lastRequested.catch(() => { /* The harmony rules remain available. */ });
    return undefined;
  }
  const id = `${style}:${key.scale}`;
  const packed = corpus.chordStatTables[id];
  if (!packed) return undefined;
  const model = tables(id, packed);
  const qualities = chordStatQualities;
  const radix = 12 * qualities.length;
  const probabilities = new Map<number, number>();
  let context = 0, place = 1, order = 0, previous: number | undefined, mass = 0;
  for (let i = history.length - 1; i >= 0 && order < model.length; i--) {
    const id = token(history[i], key, qualities.length);
    if (id === undefined) break;
    if (id === previous) continue;
    previous = id;
    context += id * place;
    const row = model[order][context];
    if (row) {
      const weight = [1, 2, 4][order] * row.total / (row.total + 20);
      for (let j = 0; j < row.counts.length; j += 2) {
        const next = row.counts[j];
        probabilities.set(next, (probabilities.get(next) ?? 0) + weight * row.counts[j + 1] / row.total);
      }
      mass += weight;
    }
    order++;
    place *= radix;
  }
  if (!mass) return undefined;
  return {
    support: chordStatCoverage[style] ? .33 : .11,
    chords: [...probabilities.keys()].map((id): Chord => ({
      root: pc(key.root + Math.floor(id / qualities.length)),
      quality: qualities[id % qualities.length],
    })),
    probability(chord: Chord) {
      const id = token(chord, key, qualities.length);
      return id === undefined ? 0 : (probabilities.get(id) ?? 0) / mass;
    },
  };
}
