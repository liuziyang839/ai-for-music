// Accompaniment pattern catalogue: the 11 built-in shapes plus the style library (POP909-derived and
// rule-written), grouped by family and style. The style library is lazy-loaded; ids are plain strings.
import { useEffect, useState } from "react";
import type { AccompPattern } from "./accompPatterns";
import { loadAccompPatterns, PATTERNS, type PatternId } from "./chordPerform";

export const BASIC_FAMILY = "基础";
export const STYLE_LABELS: Record<string, string> = {
  ballad: "抒情", pop_upbeat: "流行快歌", piano_song: "钢琴弹唱", rock: "摇滚", country: "乡村", gospel: "福音",
  rnb: "R&B / Neo Soul", funk: "Funk", jazz: "爵士 Comping", swing: "Swing", bossa_nova: "波萨诺瓦", samba: "桑巴",
  reggae_ska: "雷鬼 / Ska", montuno: "拉丁 Montuno", classical: "古典", waltz: "华尔兹", cinematic: "影视 / 新世纪",
  electronic: "电子", lofi: "Lo-fi",
};
export const styleLabel = (s: string) => STYLE_LABELS[s] ?? s;

let cache: readonly AccompPattern[] | null = null;
let pending: Promise<readonly AccompPattern[]> | null = null;
const listeners = new Set<() => void>();
export function preloadPatterns() {
  if (cache || pending) return pending ?? Promise.resolve(cache!);
  pending = loadAccompPatterns().then((list) => { cache = list; pending = null; for (const fn of listeners) fn(); return list; });
  return pending;
}

export type Family = { family: string; styles: { style: string; label: string; patterns: AccompPattern[] }[] };
function families(list: readonly AccompPattern[]): Family[] {
  const map = new Map<string, Map<string, AccompPattern[]>>();
  for (const p of list) {
    const f = map.get(p.family) ?? new Map<string, AccompPattern[]>();
    f.set(p.style, [...(f.get(p.style) ?? []), p]);
    map.set(p.family, f);
  }
  return [...map].map(([family, styles]) => ({ family, styles: [...styles].map(([style, patterns]) => ({ style, label: styleLabel(style), patterns })) }));
}

/** Loads the style library on first use and re-renders when it arrives. */
export function usePatternCatalog() {
  const [, bump] = useState(0);
  useEffect(() => {
    const fn = () => bump((n) => n + 1);
    listeners.add(fn);
    void preloadPatterns();
    return () => { listeners.delete(fn); };
  }, []);
  return { loaded: !!cache, families: cache ? families(cache) : [] };
}

/** A pattern id resolved for performChords: built-in id or the style pattern object ("block" until loaded). */
export function resolvePattern(id: string): PatternId | AccompPattern {
  if (PATTERNS.some((p) => p.id === id)) return id as PatternId;
  const found = cache?.find((p) => p.id === id);
  if (!found) void preloadPatterns();
  return found ?? "block";
}

export function patternInfo(id: string): { label: string; tip: string; family: string; style?: string } {
  const basic = PATTERNS.find((p) => p.id === id);
  if (basic) return { label: basic.label, tip: basic.tip, family: BASIC_FAMILY };
  const p = cache?.find((x) => x.id === id);
  return p ? { label: p.name, tip: p.tip, family: p.family, style: p.style } : { label: "柱式和弦", tip: "", family: BASIC_FAMILY };
}
