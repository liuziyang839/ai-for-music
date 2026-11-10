import type { Clip, Session, Track } from "./types";

export interface StatePatch {
  baseRevision: number;
  revision: number;
  fields: Partial<Omit<Session, "tracks" | "syncRevision">>;
  tracks: Omit<Track, "clips">[];
  clips: { trackId: string; clip: Clip }[];
  removedTrackIds: string[];
  removedClipIds: string[];
  trackOrder?: string[];
  clipOrder: { trackId: string; clipIds: string[] }[];
}
export type SyncReply = { kind: "full"; state: Session } | { kind: "patch"; state: StatePatch }
  | { kind: "unchanged"; revision: number };

/** Structural sharing also applies to recovery full snapshots and mock backends. */
export function reconcile<T>(before: T | undefined, next: T): T {
  if (Object.is(before, next)) return next;
  if (!before || !next || typeof before !== "object" || typeof next !== "object") return next;
  if (Array.isArray(before) && Array.isArray(next)) {
    const keyed = new Map(before.filter((v) => v && typeof v === "object" && "id" in v).map((v) => [v.id, v]));
    const result = next.map((v, i) => reconcile(v && typeof v === "object" && "id" in v ? keyed.get(v.id) : before[i], v));
    return (before.length === result.length && result.every((v, i) => v === before[i]) ? before : result) as T;
  }
  if (Array.isArray(before) || Array.isArray(next)) return next;
  const a = before as Record<string, unknown>, b = next as Record<string, unknown>;
  const keys = Object.keys(b), result: Record<string, unknown> = {};
  let same = Object.keys(a).length === keys.length;
  for (const key of keys) { result[key] = reconcile(a[key], b[key]); same &&= Object.hasOwn(a, key) && result[key] === a[key]; }
  return (same ? before : result) as T;
}

/** Only changed owners get new clip arrays; unchanged entity objects stay identical. */
export function applyPatch(current: Session, patch: StatePatch): Session | null {
  if (patch.revision <= (current.syncRevision ?? -1)) return current; // duplicate push after command reply
  if (current.syncRevision !== patch.baseRevision || patch.revision !== patch.baseRevision + 1) return null;
  const tracks = new Map(current.tracks.map((t) => [t.id, t]));
  const changed = new Map<string, Track>();
  const touch = (id: string) => {
    if (!changed.has(id)) {
      const track = tracks.get(id);
      if (!track) return undefined;
      changed.set(id, { ...track, clips: track.clips });
    }
    return changed.get(id)!;
  };
  for (const id of patch.removedTrackIds) tracks.delete(id);
  for (const t of patch.tracks) {
    const old = tracks.get(t.id);
    const track = reconcile(old, { ...t, clips: old?.clips ?? [] });
    tracks.set(t.id, track); changed.set(t.id, { ...track });
  }
  // Group edits, so a track's clip array is traversed once even for batch changes.
  const upserts = new Map<string, Map<string, Clip>>();
  for (const { trackId, clip } of patch.clips) {
    if (!upserts.has(trackId)) upserts.set(trackId, new Map());
    upserts.get(trackId)!.set(clip.id, clip);
  }
  const removed = new Set(patch.removedClipIds);
  for (const [id, clips] of upserts) {
    const track = touch(id); if (!track) return null;
    const next: Clip[] = [];
    for (const c of track.clips) {
      if (!removed.has(c.id)) next.push(clips.has(c.id) ? reconcile(c, clips.get(c.id)!) : c);
      clips.delete(c.id);
    }
    next.push(...clips.values()); track.clips = next;
  }
  const ordered = new Set(patch.clipOrder.map((o) => o.trackId));
  if (removed.size) for (const [id, original] of tracks) {
    const track = changed.get(id) ?? original;
    if (!upserts.has(id) && !ordered.has(id) && track.clips.some((c) => removed.has(c.id)))
      touch(id)!.clips = track.clips.filter((c) => !removed.has(c.id));
  }
  for (const { trackId, clipIds } of patch.clipOrder) {
    const track = touch(trackId); if (!track) return null;
    if (new Set(clipIds).size !== clipIds.length || clipIds.some((id) => removed.has(id))) return null;
    // Cross-track moves may reuse a clip which is only present in its previous owner.
    const clips = new Map(track.clips.map((c) => [c.id, c]));
    const next = clipIds.map((id) => clips.get(id) ?? patch.clips.find((c) => c.clip.id === id)?.clip);
    if (next.some((c) => !c)) return null;
    track.clips = next as Clip[];
  }
  for (const [id, t] of changed) if (tracks.has(id)) tracks.set(id, t);
  const order = patch.trackOrder ?? [...tracks.keys()];
  if (order.length !== tracks.size || order.some((id) => !tracks.has(id)) || new Set(order).size !== order.length) return null;
  const nextTracks = order.map((id) => tracks.get(id)!);
  return { ...current, ...reconcile(current, { ...current, ...patch.fields }),
    tracks: nextTracks.every((t, i) => t === current.tracks[i]) && nextTracks.length === current.tracks.length ? current.tracks : nextTracks,
    syncRevision: patch.revision };
}
