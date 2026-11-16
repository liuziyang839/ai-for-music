// Browser stand-in for cross-track patterns (pattern.* in docs/bridge-protocol.md) so the
// pattern dock and arranger grouping can be designed outside the desktop host. It keeps the
// host's rules that the UI relies on: linked placements, group move/duplicate/delete, edits on
// any linked clip updating the lane everywhere, split rejection and enable-time validation.
import type { Clip, Note, PatternDetail, Session } from "./types";

type Handler = (p: any) => unknown;
const uid = () => Math.random().toString(16).slice(2, 10) + Math.random().toString(16).slice(2, 10);
const EPS = 1e-6;
const clone = <T,>(v: T): T => JSON.parse(JSON.stringify(v));

export function mockPatternHandlers(state: () => Session, base: Record<string, Handler>) {
  const s = () => state();
  // Kept on the session object so the mock's undo snapshots include the library.
  const L = () => ((s() as any).__patternLib ??= {}) as Record<string, PatternDetail>;
  const track = (id: string) => {
    const t = s().tracks.find((x) => x.id === id);
    if (!t) throw new Error("Track not found");
    if (t.kind !== "instrument") throw new Error("Choose an instrument track for each pattern lane");
    return t;
  };
  const pattern = (id: string) => {
    const p = L()[id];
    if (!p) throw new Error("Pattern not found");
    return p;
  };
  const timelineClips = () => s().tracks.flatMap((t) => t.clips.map((c) => ({ c, t })));
  const sceneClips = () => (s().scenes ?? []).flatMap((row) => row.cells.map((cell) => ({ c: cell.clip, row, cell })));
  const allClips = () => [...timelineClips().map((x) => x.c), ...sceneClips().map((x) => x.c)];
  const instanceClips = (instanceId: string) => {
    const tl = timelineClips().filter(({ c }) => c.patternInstanceId === instanceId);
    const sc = sceneClips().filter(({ c }) => c.patternInstanceId === instanceId);
    if (!tl.length && !sc.length) throw new Error("Pattern instance not found");
    return { tl, sc };
  };
  const recordingGuard = () => { if (s().recording) throw new Error("Cannot edit patterns while recording"); };
  const windowed = (notes: Note[], offset: number, len: number) => notes
    .filter((n) => n.startBeat >= offset - EPS && n.startBeat < offset + len - EPS)
    .map((n) => ({ ...n, startBeat: n.startBeat - offset, lengthBeats: Math.min(n.lengthBeats, offset + len - n.startBeat) }));
  const overlaps = (trackId: string, start: number, len: number, ignore: Set<string>) =>
    s().tracks.find((t) => t.id === trackId)!.clips.some((c) => !ignore.has(c.id) && c.startBeat < start + len - EPS && c.startBeat + c.lengthBeats > start + EPS);
  const refresh = () => {
    const counts = new Map<string, Set<string>>();
    for (const c of allClips()) if (c.patternId && c.patternInstanceId) {
      if (!counts.has(c.patternId)) counts.set(c.patternId, new Set());
      counts.get(c.patternId)!.add(c.patternInstanceId);
    }
    for (const p of Object.values(L())) {
      p.instanceCount = counts.get(p.id)?.size ?? 0;
      // Every linked clip shows the lane's notes through its window.
      for (const c of allClips()) if (c.patternId === p.id) {
        const t = s().tracks.find((x) => x.clips.includes(c)) ?? s().tracks.find((x) => x.id === (sceneClips().find((y) => y.c === c)?.cell.trackId));
        const lane = p.lanes.find((l) => l.trackId === t?.id);
        if (lane) { c.notes = windowed(lane.notes, c.offsetBeats ?? 0, c.lengthBeats); c.name = p.name; c.color = p.color; }
      }
    }
    s().patterns = [...Object.values(L())].map((p) => ({ id: p.id, name: p.name, color: p.color, lengthBeats: p.lengthBeats, instanceCount: p.instanceCount,
      lanes: p.lanes.map((l) => ({ trackId: l.trackId, noteCount: l.notes.filter((n) => n.startBeat < p.lengthBeats).length })) }));
  };
  const makeClip = (p: PatternDetail, instanceId: string, start: number, len = p.lengthBeats, offset = 0): Clip => ({
    id: uid(), type: "midi", name: p.name, color: p.color, startBeat: start, lengthBeats: len, offsetBeats: offset, muted: false, notes: [],
    patternId: p.id, patternInstanceId: instanceId,
  });
  const placeTimeline = (p: PatternDetail, start: number, len = p.lengthBeats, offset = 0, ignore = new Set<string>()) => {
    if (!p.lanes.length) throw new Error("Add at least one lane to the pattern before placing it");
    for (const l of p.lanes) { track(l.trackId); if (overlaps(l.trackId, start, len, ignore)) throw new Error("Pattern placement would overlap an existing clip"); }
    const instanceId = uid();
    const clipIds = p.lanes.map((l) => {
      const c = makeClip(p, instanceId, start, len, offset);
      track(l.trackId).clips.push(c);
      return c.id;
    });
    return { patternId: p.id, instanceId, startBeat: start, lengthBeats: len, clipIds };
  };
  const syncFromClip = (clipId: string) => {
    const hit = timelineClips().find(({ c }) => c.id === clipId) ?? sceneClips().map(({ c, cell }) => ({ c, t: { id: cell.trackId } })).find(({ c }) => c.id === clipId);
    if (!hit?.c.patternId) return;
    const p = L()[hit.c.patternId];
    const lane = p?.lanes.find((l) => l.trackId === hit.t.id);
    if (!p || !lane) return;
    const off = hit.c.offsetBeats ?? 0, len = hit.c.lengthBeats;
    for (const n of hit.c.notes ?? []) if (n.startBeat + off + n.lengthBeats > p.lengthBeats + EPS) throw new Error("Note extends beyond pattern length");
    lane.notes = [...lane.notes.filter((n) => n.startBeat < off - EPS || n.startBeat >= off + len - EPS),
      ...(hit.c.notes ?? []).map((n) => ({ ...n, startBeat: n.startBeat + off }))].sort((a, b) => a.startBeat - b.startBeat || a.pitch - b.pitch);
  };
  const validNotes = (notes: unknown, len: number): Note[] => {
    if (!Array.isArray(notes) || notes.length > 10000) throw new Error("notes must be an array with at most 10000 notes");
    for (const n of notes) if (n.startBeat + n.lengthBeats > len + EPS) throw new Error("Note extends beyond pattern length");
    return clone(notes);
  };

  const read: Record<string, Handler> = {
    "pattern.get": (p) => p?.patternId ? clone(pattern(p.patternId)) : clone(s().patterns ?? []),
  };
  const write: Record<string, Handler> = {
    "pattern.save": (p) => {
      recordingGuard();
      const isNew = !p.patternId;
      if (isNew && Object.keys(L()).length >= 256) throw new Error("Pattern library is full");
      const pat: PatternDetail = isNew ? { id: uid(), name: `Pattern ${Object.keys(L()).length + 1}`, color: "#6c83ca", lengthBeats: 16, lanes: [], instanceCount: 0 } : pattern(p.patternId);
      if (p.name !== undefined) {
        const name = String(p.name).trim();
        if (!name || name.length > 80 || /[\r\n\t]/.test(name)) throw new Error("Use a single-line pattern name of 1 to 80 characters");
        pat.name = name;
      }
      if (p.color !== undefined) { if (!/^#[0-9a-f]{6}$/i.test(p.color)) throw new Error("color must be #rrggbb"); pat.color = p.color.toLowerCase(); }
      if (p.lengthBeats !== undefined) {
        if (p.lengthBeats < 0.0625 || p.lengthBeats > 4096) throw new Error("Out of range: lengthBeats");
        const old = pat.lengthBeats;
        pat.lengthBeats = p.lengthBeats;
        if (!p.lanes) for (const l of pat.lanes) l.notes = l.notes.filter((n) => n.startBeat < pat.lengthBeats - EPS)
          .map((n) => ({ ...n, lengthBeats: Math.min(n.lengthBeats, pat.lengthBeats - n.startBeat) }));
        for (const c of allClips()) if (c.patternId === pat.id && (c.offsetBeats ?? 0) < EPS && Math.abs(c.lengthBeats - old) < EPS) c.lengthBeats = pat.lengthBeats;
      }
      if (p.lanes) pat.lanes = p.lanes.map((l: any) => { track(l.trackId); return { trackId: l.trackId, notes: validNotes(l.notes ?? [], pat.lengthBeats) }; });
      L()[pat.id] = pat;
      refresh();
      return clone(pat);
    },
    "pattern.lane_set": (p) => {
      recordingGuard();
      const pat = pattern(p.patternId);
      track(p.trackId);
      const notes = validNotes(p.notes, pat.lengthBeats);
      const lane = pat.lanes.find((l) => l.trackId === p.trackId);
      if (lane) lane.notes = notes;
      else {
        const groups = new Map<string, Clip>();
        for (const { c } of timelineClips()) if (c.patternId === pat.id && c.patternInstanceId && !groups.has(c.patternInstanceId)) groups.set(c.patternInstanceId, c);
        for (const c of groups.values()) if (overlaps(p.trackId, c.startBeat, c.lengthBeats, new Set())) throw new Error("Pattern lane placement would overlap an existing clip");
        pat.lanes.push({ trackId: p.trackId, notes });
        for (const c of groups.values()) track(p.trackId).clips.push(makeClip(pat, c.patternInstanceId!, c.startBeat, c.lengthBeats, c.offsetBeats));
      }
      refresh();
      return clone(pat);
    },
    "pattern.lane_remove": (p) => {
      recordingGuard();
      const pat = pattern(p.patternId);
      if (!pat.lanes.some((l) => l.trackId === p.trackId)) throw new Error("Track is not in this pattern");
      pat.lanes = pat.lanes.filter((l) => l.trackId !== p.trackId);
      const t = track(p.trackId);
      t.clips = t.clips.filter((c) => c.patternId !== pat.id);
      for (const row of s().scenes ?? []) row.cells = row.cells.filter((cell) => !(cell.trackId === p.trackId && cell.clip.patternId === pat.id));
      refresh();
      return clone(pat);
    },
    "pattern.place": (p) => {
      recordingGuard();
      const pat = pattern(p.patternId);
      if ((p.startBeat === undefined) === (p.sceneId === undefined)) throw new Error("Choose either startBeat or sceneId to place the pattern");
      if (p.startBeat !== undefined) { const r = placeTimeline(pat, p.startBeat); refresh(); return r; }
      const row = (s().scenes ?? []).find((r) => r.id === p.sceneId);
      if (!row) throw new Error("Scene not found");
      if (!pat.lanes.length) throw new Error("Add at least one lane to the pattern before placing it");
      if (pat.lanes.some((l) => row.cells.some((c) => c.trackId === l.trackId))) throw new Error("Target scene cell is already occupied");
      const instanceId = uid();
      const clipIds = pat.lanes.map((l) => {
        const clip = makeClip(pat, instanceId, 0);
        row.cells.push({ trackId: l.trackId, loop: p.loop ?? true, clip });
        return clip.id;
      });
      refresh();
      return { patternId: pat.id, instanceId, sceneId: row.id, lengthBeats: pat.lengthBeats, clipIds };
    },
    "pattern.move_instance": (p) => {
      recordingGuard();
      const { tl, sc } = instanceClips(p.instanceId);
      if (sc.length) throw new Error("Scene pattern instances cannot be moved on the timeline");
      const ignore = new Set(tl.map(({ c }) => c.id));
      for (const { c, t } of tl) if (overlaps(t.id, p.startBeat, c.lengthBeats, ignore)) throw new Error("Moving the pattern instance would overlap an existing clip");
      for (const { c } of tl) c.startBeat = p.startBeat;
      return { patternId: tl[0].c.patternId, instanceId: p.instanceId, startBeat: p.startBeat, lengthBeats: tl[0].c.lengthBeats, clipIds: [...ignore] };
    },
    "pattern.duplicate_instance": (p) => {
      recordingGuard();
      const { tl, sc } = instanceClips(p.instanceId);
      const first = (tl[0] ?? sc[0]).c;
      const r = placeTimeline(pattern(first.patternId!), p.startBeat, first.lengthBeats, first.offsetBeats);
      refresh();
      return r;
    },
    "pattern.remove_instance": (p) => {
      recordingGuard();
      const { tl, sc } = instanceClips(p.instanceId);
      for (const t of s().tracks) t.clips = t.clips.filter((c) => c.patternInstanceId !== p.instanceId);
      for (const row of s().scenes ?? []) row.cells = row.cells.filter((cell) => cell.clip.patternInstanceId !== p.instanceId);
      const patternId = (tl[0] ?? sc[0]).c.patternId;
      refresh();
      return { patternId, instanceId: p.instanceId, removedClips: tl.length + sc.length };
    },
    "pattern.make_unique": (p) => {
      recordingGuard();
      const { tl, sc } = instanceClips(p.instanceId);
      const src = pattern((tl[0] ?? sc[0]).c.patternId!);
      const copy: PatternDetail = { ...clone(src), id: uid(), name: p.name ?? `${src.name.slice(0, 71)} (Unique)` };
      L()[copy.id] = copy;
      for (const { c } of [...tl, ...sc]) c.patternId = copy.id;
      refresh();
      return { patternId: copy.id, instanceId: p.instanceId, clipIds: [...tl, ...sc].map(({ c }) => c.id), pattern: clone(copy) };
    },
    "pattern.detach": (p) => {
      recordingGuard();
      const { tl, sc } = instanceClips(p.instanceId);
      for (const { c } of [...tl, ...sc]) { delete c.patternId; delete c.patternInstanceId; }
      refresh();
      return { instanceId: p.instanceId, clipIds: [...tl, ...sc].map(({ c }) => c.id) };
    },
    "pattern.remove": (p) => {
      recordingGuard();
      pattern(p.patternId);
      if (allClips().some((c) => c.patternId === p.patternId)) throw new Error("Remove or detach every placement before deleting this pattern");
      delete L()[p.patternId];
      refresh();
      return { patternId: p.patternId };
    },
    "pattern.from_clips": (p) => {
      recordingGuard();
      const ids: string[] = p.clipIds ?? [];
      if (!ids.length || ids.length > 128) throw new Error("Choose 1 to 128 MIDI clips");
      const picked = timelineClips().filter(({ c }) => ids.includes(c.id));
      if (picked.length !== ids.length) throw new Error("Clip not found");
      for (const { c } of picked) {
        if (c.type !== "midi") throw new Error("Choose ordinary MIDI clips (audio clips cannot be added to a pattern)");
        if (c.patternId) throw new Error("Clip already belongs to a pattern");
      }
      const start = Math.min(...picked.map(({ c }) => c.startBeat));
      const end = Math.max(...picked.map(({ c }) => c.startBeat + c.lengthBeats));
      const pat: PatternDetail = { id: uid(), name: p.name ?? `Pattern ${Object.keys(L()).length + 1}`, color: p.color ?? picked[0].c.color ?? "#6c83ca", lengthBeats: end - start, lanes: [], instanceCount: 0 };
      for (const t of s().tracks) {
        const mine = picked.filter((x) => x.t === t);
        if (!mine.length) continue;
        pat.lanes.push({ trackId: t.id, notes: mine.flatMap(({ c }) => (c.notes ?? []).filter((n) => n.startBeat < c.lengthBeats)
          .map((n) => ({ ...n, startBeat: n.startBeat + c.startBeat - start }))) });
        t.clips = t.clips.filter((c) => !ids.includes(c.id));
      }
      L()[pat.id] = pat;
      const r = placeTimeline(pat, start);
      refresh();
      return { ...r, pattern: clone(pat) };
    },
  };

  // Group-aware wrappers over the plain clip commands, as on the host.
  const groupOf = (clipId: string) => timelineClips().find(({ c }) => c.id === clipId)?.c.patternInstanceId;
  const wrap: Record<string, Handler> = {
    "clip.move": (p) => {
      const g = groupOf(p.clipId);
      if (!g) return base["clip.move"](p);
      const own = timelineClips().find(({ c }) => c.id === p.clipId)!;
      if (p.trackId && p.trackId !== own.t.id) throw new Error("Pattern instance clips stay on their assigned lane tracks");
      return write["pattern.move_instance"]({ instanceId: g, startBeat: p.startBeat });
    },
    "clip.duplicate": (p) => {
      const g = groupOf(p.clipId);
      if (!g) return base["clip.duplicate"](p);
      const r = write["pattern.duplicate_instance"]({ instanceId: g, startBeat: p.startBeat }) as { instanceId: string; clipIds: string[] };
      return { clipId: r.clipIds[0], instanceId: r.instanceId, clipIds: r.clipIds };
    },
    "clip.delete": (p) => {
      const groups = new Set(p.clipIds.map(groupOf).filter(Boolean));
      const ids = timelineClips().filter(({ c }) => p.clipIds.includes(c.id) || (c.patternInstanceId && groups.has(c.patternInstanceId))).map(({ c }) => c.id);
      const r = base["clip.delete"]({ ...p, clipIds: ids });
      refresh();
      return r;
    },
    "clip.split": (p) => {
      if (groupOf(p.clipId)) throw new Error("Detach the pattern instance before splitting its clips");
      return base["clip.split"](p);
    },
    "midi.set_notes": (p) => {
      const r = base["midi.set_notes"](p);
      syncFromClip(p.clipId);
      refresh();
      return r;
    },
  };
  return { read, write: { ...write, ...Object.fromEntries(Object.entries(wrap).filter(([k]) => base[k])) } };
}
