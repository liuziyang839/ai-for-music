import type { Chord, Key, Style } from "./chordSuggest";

type Row = { counts: number[]; total: number };
type Table = Readonly<Record<string, Row>>;
const decoded = new Map<string, Table[]>();
let corpus: typeof import("./chordStats") | undefined;
let loading: Promise<void> | undefined;
const qualityIds = new Map<string, number>();
const pc = (n: number) => ((n % 12) + 12) % 12;

/** Wait for corpus support before running a synchronous recommendation or continuation. */
export function loadChordStats(): Promise<void> {
  return loading ??= import("./chordStats").then((data) => {
    data.chordStatQualities.forEach((quality, index) => qualityIds.set(quality, index));
    corpus = data;
  });
}

function preload() {
  void loadChordStats().catch(() => { /* The harmony rules are available if the chunk is unavailable. */ });
}

if (typeof window !== "undefined" && typeof document !== "undefined") {
  const schedule = () => {
    if (typeof window.requestIdleCallback === "function") window.requestIdleCallback(preload, { timeout: 1500 });
    else window.setTimeout(preload, 0);
  };
  if (document.readyState === "complete") schedule();
  else window.addEventListener("load", schedule, { once: true });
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
  if (history.length === 0 || style === "classical") return undefined;
  if (!corpus) {
    if (!loading) preload();
    return undefined;
  }
  const id = `${style}:${key.scale}`;
  const packed = corpus.chordStatTables[id];
  if (!packed) return undefined;
  const model = tables(id, packed);
  const qualities = corpus.chordStatQualities;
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
