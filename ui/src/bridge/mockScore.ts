import type { ScoreOutlineFace, Session } from "./types";

const layoutFields: Record<string, (v: unknown) => boolean> = {
  title: text(256), subtitle: text(256), composer: text(256), arranger: text(256),
  paper: choice("a4", "letter"), orientation: choice("portrait", "landscape"), pitch: choice("concert", "written"),
  instrumentNames: choice("en", "zh", "track"),
  staffSizeMm: number(3, 10), firstSystemIndentMm: number(0, 35),
  barsPerSystem: number(1, 32, true), barNumbers: number(-1, 32, true),
  showChords: bool, showRehearsal: bool, showTempo: bool, multiMeasureRests: bool,
  marginsMm: v => record(v) && Object.keys(v).length === 4 && ["top", "bottom", "left", "right"].every(side => number(5, 40)(v[side])),
};
const trackFields: Record<string, (v: unknown) => boolean> = {
  instrument: choice("treble", "piano", "violin", "viola", "cello", "bass", "flute", "oboe", "bassoon",
    "clarinet-bb", "trumpet-bb", "horn-f", "alto-sax-eb", "tenor-sax-bb", "trombone", "guitar", "bass-guitar", "drums", "voice"),
  included: bool, group: text(80), groupSymbol: choice("none", "bracket", "brace"), connectBarlines: bool,
  name: text(128), abbreviation: text(64),
  grid: choice("auto", "1/4", "1/8", "1/16", "1/32", "1/8T", "1/16T"),
  splitPitch: number(0, 127, true), voiceThresholdBeats: number(0, 1),
  partLayout: record,
  drumMap: v => record(v) && Object.entries(v).every(([pitch, item]) =>
    String(Number(pitch)) === pitch && number(0, 127, true)(Number(pitch)) && record(item) &&
    Object.keys(item).length === 2 && number(-6, 14, true)(item.position) && choice("normal", "x", "diamond", "triangle")(item.head)),
};
function record(v: unknown): v is Record<string, unknown> { return !!v && typeof v === "object" && !Array.isArray(v); }
function text(max: number) { return (v: unknown) => typeof v === "string" && [...v].length <= max; }
function bool(v: unknown) { return typeof v === "boolean"; }
function choice(...values: string[]) { return (v: unknown) => typeof v === "string" && values.includes(v); }
function number(min: number, max: number, integer = false) {
  return (v: unknown) => typeof v === "number" && v >= min && v <= max && (!integer || Number.isInteger(v));
}
function merge<T>(before: T, patch: unknown, validators: typeof layoutFields): T {
  if (!record(patch)) throw new Error("Score settings patch must be an object");
  const after = { ...before } as Record<string, unknown>;
  for (const [key, value] of Object.entries(patch)) {
    if (value === null) delete after[key];
    else {
      if (!Object.hasOwn(validators, key) || !validators[key](value)) throw new Error("Invalid score option: " + key);
      after[key] = structuredClone(value);
    }
  }
  return after as T;
}

function mockFontOutlines(p: Record<string, unknown>): ScoreOutlineFace {
  if (typeof p.text !== "string") throw new Error("font.outlines requires text");
  if (Object.hasOwn(p, "family") && (typeof p.family !== "string" || !p.family.trim() || [...p.family.trim()].length > 128))
    throw new Error("Invalid font family");
  if (Object.hasOwn(p, "weight") && p.weight !== "regular" && p.weight !== "bold") throw new Error("Invalid font weight");
  const points = new Set(p.text);
  if (points.size > 4096) throw new Error("font.outlines accepts at most 4096 distinct code points");
  for (const char of points) {
    const cp = char.codePointAt(0)!;
    if (cp >= 0xd800 && cp <= 0xdfff) throw new Error("font.outlines requires Unicode scalars");
  }
  // Browser preview has no access to installed font outlines. Keep its bundle small.
  return { units: 2048, ascent: 1638, descent: -410, glyphs: {} };
}

export function mockScoreHandlers(state: () => Session) {
  const get = () => structuredClone(state().score ?? { layout: {}, tracks: {}, order: [] });
  const track = (id: unknown) => {
    if (typeof id !== "string" || !state().tracks.some(t => t.id === id)) throw new Error("Score track not found");
    return id;
  };
  return {
    read: { "score.get": get, "font.outlines": mockFontOutlines },
    write: {
      "score.set_layout": ({ patch }: { patch: unknown }) => {
        const settings = get();
        settings.layout = merge(settings.layout, patch, layoutFields);
        state().score = settings;
        return get();
      },
      "score.set_track": ({ trackId, patch }: { trackId: unknown; patch: unknown }) => {
        const id = track(trackId), settings = get();
        if (patch === null) delete settings.tracks[id];
        else {
          const current = settings.tracks[id] ?? {};
          const next = merge(current, patch, trackFields);
          if (record(patch) && record(patch.partLayout)) next.partLayout = merge(current.partLayout ?? {}, patch.partLayout, layoutFields);
          settings.tracks = { ...settings.tracks, [id]: next };
        }
        state().score = settings;
        return get();
      },
      "score.reorder": ({ trackIds }: { trackIds: unknown }) => {
        if (!Array.isArray(trackIds) || trackIds.length > 1024 || new Set(trackIds).size !== trackIds.length)
          throw new Error("Invalid or duplicate score track ID");
        const settings = { ...get(), order: trackIds.map(track) };
        state().score = settings;
        return get();
      },
    },
  };
}

type WritableFile = { write(data: Blob): Promise<void>; close(): Promise<void>; abort(): Promise<void> };
type DirectoryHandle = {
  values(): AsyncIterable<{ name: string }>;
  getFileHandle(name: string, opts: { create: boolean }): Promise<{ createWritable(): Promise<WritableFile> }>;
};

function exportBlob(p: Record<string, unknown>, binaryOnly: boolean) {
  if (typeof p.suggestedName !== "string" || p.suggestedName.length > 180) throw new Error("Invalid score export name");
  const name = p.suggestedName.replace(/[<>:"/\\|?*\x00-\x1f]/g, "_").trim().replace(/[. ]+$/, "") || "Score";
  let blob: Blob;
  if (!binaryOnly && p.extension === "musicxml" && typeof p.text === "string") {
    blob = new Blob([p.text], { type: "application/vnd.recordare.musicxml+xml" });
    if (!blob.size || blob.size > 16 * 1024 * 1024) throw new Error("Invalid MusicXML export");
  } else if (p.extension === "pdf" && typeof p.base64 === "string" &&
    p.base64.length <= Math.ceil(32 * 1024 * 1024 / 3) * 4 && p.base64.length % 4 === 0) {
    const bytes = atob(p.base64);
    if (!bytes.startsWith("%PDF-") || bytes.length <= 5 || bytes.length > 32 * 1024 * 1024) throw new Error("Invalid PDF export");
    blob = new Blob([Uint8Array.from(bytes, c => c.charCodeAt(0))], { type: "application/pdf" });
  } else throw new Error("Invalid score export");
  const suffix = "." + p.extension;
  return { name: name.toLowerCase().endsWith(suffix) ? name : name + suffix, blob };
}

export async function saveMockScoreFile(method: "file.save_binary" | "file.save_score_batch", p: Record<string, unknown>) {
  if (method === "file.save_binary") {
    const { name, blob } = exportBlob(p, true);
    const url = URL.createObjectURL(blob);
    const anchor = document.createElement("a");
    anchor.href = url; anchor.download = name; anchor.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
    return { path: name };
  }
  if (!Array.isArray(p.files) || !p.files.length || p.files.length > 128) throw new Error("Invalid score file list");
  const files = p.files.map(file => exportBlob(file, false));
  if (files.reduce((total, file) => total + file.blob.size, 0) > 64 * 1024 * 1024) throw new Error("Score batch exceeds 64 MiB");
  const pick = (window as Window & { showDirectoryPicker?: (options: { mode: "readwrite" }) => Promise<DirectoryHandle> }).showDirectoryPicker;
  if (!pick) throw new Error("This browser cannot choose an export directory");
  let dir: DirectoryHandle;
  try { dir = await pick.call(window, { mode: "readwrite" }); }
  catch (e) { if ((e as Error).name === "AbortError") return { cancelled: true as const }; throw e; }
  const seen = new Set<string>();
  for await (const entry of dir.values()) seen.add(entry.name.toLowerCase());
  const paths: string[] = [];
  try {
    for (const file of files) {
      const dot = file.name.lastIndexOf(".");
      let candidate = file.name;
      for (let i = 2; seen.has(candidate.toLowerCase()); i++) candidate = file.name.slice(0, dot) + " (" + i + ")" + file.name.slice(dot);
      const handle = await dir.getFileHandle(candidate, { create: true });
      const writable = await handle.createWritable();
      try { await writable.write(file.blob); await writable.close(); }
      catch (e) { await writable.abort().catch(() => {}); throw e; }
      seen.add(candidate.toLowerCase());
      paths.push(candidate);
    }
  } catch (e) { return { paths, error: (e as Error).message }; }
  return { paths };
}
