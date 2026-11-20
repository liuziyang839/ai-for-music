import type { DrumPad, LibraryAssignment, LibraryCategory, LibraryItem, LibrarySearch, Track } from "./types";

const folder = "C:/Sample Library";
const gm: [number, string][] = [[36, "kick"], [38, "snare"], [39, "clap"], [42, "hihat_closed"],
  [46, "hihat_open"], [45, "tom"], [47, "tom"], [50, "tom"], [49, "crash"], [51, "ride"], [54, "perc"], [56, "perc"]];

export function mockLibraryHandlers(findTrack: (id: string) => Track, bpm: () => number) {
  let folders = [folder];
  const items: LibraryItem[] = [];
  const add = (pack: string, category: string, filename: string, kind: LibraryItem["kind"] = "oneshot",
    sourceBpm: number | null = null, key: string | null = null) => {
    items.push({ folder, pack, category, filename, path: [folder, pack, category, filename].join("/"), kind, bpm: sourceBpm, key,
      durationSeconds: kind === "oneshot" ? .45 : 2, sampleRate: kind === "midi" ? 0 : 48000,
      channels: kind === "midi" ? 0 : 2, favorite: false, tags: [] });
  };
  for (const category of new Set(gm.map(([, category]) => category))) {
    if (category !== "ride") {
      add("Sea Glass Drums", category, category + " Soft.wav");
      add("Sea Glass Drums", category, category + " Punchy.wav");
    }
    add("Tape Machine", category, category + " Dry.wav");
  }
  add("Tape Machine", "loop_drum", "Break 126bpm.wav", "loop", 126);
  add("Evening Keys", "loop_melodic", "Chime 90bpm Am.wav", "loop", 90, "Am");
  add("Evening Keys", "keys", "Chime Am.mid", "midi", null, "Am");

  const sample = (path: string) => {
    const item = items.find(x => x.path === path);
    if (!item) throw new Error("Sample is not in the library index");
    return item;
  };
  type Scan = { jobId: string; started: number; cancelled: boolean };
  const scans = new Map<string, Scan>();
  let sequence = 0;
  const job = (jobId: string) => {
    const scan = scans.get(jobId);
    if (!scan) return undefined;
    const progress = scan.cancelled ? 1 : Math.min(1, (Date.now() - scan.started) / 800);
    const running = progress < 1;
    return { jobId, kind: "library.scan", running, progress, scanned: Math.floor(items.length * progress),
      result: running ? null : scan.cancelled ? { ok: false, cancelled: true }
        : { ok: true, scanned: items.length, cached: items.length, updated: 0, removed: 0, skipped: 0,
          total: items.length, unavailableFolders: [], elapsedSeconds: .8 } };
  };
  let preview: { path: string; durationSeconds: number; until: number } | undefined;
  const candidates = (category: string, pack = "") => items.filter(item => item.category === category && item.kind === "oneshot")
    .sort((a, b) => Number(b.pack === pack) - Number(a.pack === pack) || a.path.localeCompare(b.path));
  const findPad = (track: Track, note: number) => track.drumRack?.pads.find(pad => pad.note === note);

  return {
    job,
    cancel(jobId: string) {
      const scan = scans.get(jobId);
      if (!scan || !job(jobId)?.running) throw new Error("No running sample library scan for this job");
      scan.cancelled = true;
      return true;
    },
    read: {
      "library.folders_get": () => ({ folders: [...folders] }),
      "library.folders_set": (p: { folders: string[] }) => ({ folders: folders = [...new Set(p.folders)] }),
      "library.scan": () => {
        const jobId = "mock-library-" + ++sequence;
        scans.set(jobId, { jobId, started: Date.now(), cancelled: false });
        return job(jobId);
      },
      "library.search": (p: LibrarySearch) => {
        const tokens = (p.query ?? "").toLowerCase().split(/\s+/).filter(Boolean);
        const matches = items.filter(i => (!p.category || i.category === p.category) && (!p.kind || i.kind === p.kind)
          && (p.pack === undefined || i.pack.toLowerCase() === p.pack.toLowerCase())
          && (!p.favorites || i.favorite) && (!p.key || i.key?.toLowerCase() === p.key.toLowerCase())
          && (!p.folder || i.path.startsWith(p.folder + "/"))
          && (p.bpmMin == null || (i.bpm != null && i.bpm >= p.bpmMin))
          && (p.bpmMax == null || (i.bpm != null && i.bpm <= p.bpmMax))
          && tokens.every(t => (i.filename + " " + i.pack + " " + i.category + " " + i.tags.join(" ")).toLowerCase().includes(t)));
        matches.sort((a, b) => (p.sort === "pack" ? a.pack.localeCompare(b.pack)
          : p.sort === "bpm" ? (a.bpm ?? Infinity) - (b.bpm ?? Infinity)
          : p.sort === "duration" ? a.durationSeconds - b.durationSeconds : 0) || a.filename.localeCompare(b.filename));
        const start = p.offset ?? 0;
        return { total: matches.length, items: matches.slice(start, start + (p.limit ?? 100)) };
      },
      "library.categories": () => {
        const result = new Map<string, LibraryCategory>();
        for (const { category, pack } of items) {
          const row = result.get(category) ?? { category, count: 0, packs: [] };
          row.count++;
          if (!row.packs.includes(pack)) row.packs.push(pack);
          result.set(category, row);
        }
        return { categories: [...result.values()].sort((a, b) => a.category.localeCompare(b.category)) };
      },
      "library.favorite": (p: { path: string; favorite: boolean }) => Object.assign(sample(p.path), { favorite: p.favorite }),
      "library.tag": (p: { path: string; tags: string[] }) => Object.assign(sample(p.path), { tags: [...new Set(p.tags)] }),
      "library.preview": (p: { path: string; on: boolean; syncToTempo?: boolean }) => {
        if (!p.on) { preview = undefined; return { active: false, durationSeconds: 0 }; }
        const item = sample(p.path);
        const synced = !!(p.syncToTempo && item.kind === "loop" && item.bpm);
        const durationSeconds = item.durationSeconds * (synced ? item.bpm! / bpm() : 1);
        preview = { path: item.path, durationSeconds, until: Date.now() + durationSeconds * 1000 };
        return { active: true, path: item.path, durationSeconds, synced };
      },
      "library.preview_status": () => preview && Date.now() < preview.until
        ? { active: true, path: preview.path, durationSeconds: preview.durationSeconds }
        : { active: false, path: null, durationSeconds: null },
      "drum.pad_candidates": (p: { trackId: string; note: number; pack?: string; limit?: number }) => {
        const pad = findPad(findTrack(p.trackId), p.note);
        const category = pad?.libraryCategory ?? gm.find(([note]) => note === p.note)?.[1];
        if (!category) throw new Error("This pad has no library category");
        return { trackId: p.trackId, note: p.note, category,
          items: candidates(category, p.pack ?? pad?.libraryPack).slice(0, p.limit ?? 50) };
      },
    },
    write: {
      "drum.kit_from_library": (p: { trackId: string; pack?: string; style?: string; seed?: number }) => {
        const track = findTrack(p.trackId), seed = p.seed ?? 0;
        const pack = p.pack ?? (p.style && "Tape Machine".toLowerCase().includes(p.style.toLowerCase()) ? "Tape Machine" : "Sea Glass Drums");
        const instanceId = track.drumRack?.instanceId ?? "mock-drum-" + ++sequence;
        if (!track.plugins.some(plugin => plugin.id === instanceId))
          track.plugins.unshift({ id: instanceId, name: "Drum Machine", type: "instrument", manufacturer: "AI for Music",
            builtin: true, enabled: true, ready: true, error: "", hasEditor: true, drumRack: true, presetKey: "builtin:afm_drum_machine" });
        const pads: DrumPad[] = [];
        const assignments: LibraryAssignment[] = gm.map(([note, category]) => {
          const choices = candidates(category, pack);
          const primary = choices.filter(item => item.pack === pack);
          const pool = primary.length ? primary : choices;
          const item = pool[(note + seed) % pool.length];
          if (item) pads.push({ note, name: item.filename, file: item.path, missing: false, seconds: item.durationSeconds,
            gainDb: 0, pan: 0, tune: 0, choke: category.startsWith("hihat_") ? 1 : 0,
            startSeconds: 0, endSeconds: item.durationSeconds, muted: false, gated: false,
            libraryPath: item.path, libraryPack: item.pack, libraryCategory: category });
          return { note, category, path: item?.path ?? null, pack: item?.pack ?? null, fallback: !!item && item.pack !== pack };
        });
        track.kind = "instrument";
        track.drumRack = { instanceId, type: "afm_drum_machine", version: 2, pads };
        return { trackId: track.id, instanceId, pack, seed, pads: assignments };
      },
      "drum.pad_replace": (p: { trackId: string; path: string; note: number }) => {
        const track = findTrack(p.trackId), pad = findPad(track, p.note), item = sample(p.path);
        if (!pad || item.kind !== "oneshot") throw new Error("Choose a populated pad and an indexed one-shot");
        Object.assign(pad, { file: item.path, seconds: item.durationSeconds, libraryPath: item.path,
          libraryPack: item.pack, libraryCategory: item.category });
        return track.drumRack;
      },
    },
  };
}
