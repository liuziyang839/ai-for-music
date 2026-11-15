// Track list interactions shared by the arranger headers: modifier selection,
// drag-to-reorder (with folder drop) and the rubber-band selection.
import type { Track } from "../bridge/types";
import { cmd, useStore } from "../store";

/** Cubase/Logic selection: click selects one, Ctrl toggles, Shift extends a range. */
export function pointerSelect(track: Track, event: { ctrlKey: boolean; metaKey: boolean; shiftKey: boolean }, order: string[]) {
  const st = useStore.getState();
  if (event.ctrlKey || event.metaKey) {
    const has = st.selectedTrackIds.includes(track.id);
    const next = has ? st.selectedTrackIds.filter((id) => id !== track.id) : [...st.selectedTrackIds, track.id];
    st.selectTracks(next, has ? next.at(-1) ?? null : track.id);
    return;
  }
  if (event.shiftKey && st.selectedTrackId) {
    const a = order.indexOf(st.selectedTrackId), b = order.indexOf(track.id);
    if (a >= 0 && b >= 0) { st.selectTracks(order.slice(Math.min(a, b), Math.max(a, b) + 1), track.id); return; }
  }
  // Pressing an already-selected track keeps the group so it can be dragged together;
  // a plain click without dragging narrows the selection on release.
  if (st.selectedTrackIds.length > 1 && st.selectedTrackIds.includes(track.id)) { st.selectTracks(st.selectedTrackIds, track.id); return; }
  st.selectTrack(track.id);
}

export type TrackDrop = { into: string } | { before: string | null; folderId: string | null };

/** Move the given tracks (in project order) to the drop target. */
export async function moveTracks(ids: string[], drop: TrackDrop) {
  const current = () => useStore.getState().session?.tracks ?? [];
  const tracks = current();
  const byId = new Map(tracks.map((t) => [t.id, t]));
  // Members of a moved folder travel with it; never move a folder into itself.
  const sources = tracks.filter((t) => ids.includes(t.id) && !(t.folderId && ids.includes(t.folderId)));
  if ("into" in drop) {
    const folder = byId.get(drop.into);
    const members = sources.filter((t) => t.id !== drop.into && t.kind !== "folder" && t.folderId !== drop.into).map((t) => t.id);
    if (folder && members.length) await cmd("folder.add_tracks", { folderId: folder.id, trackIds: members });
    return;
  }
  for (const source of sources) {
    if (source.id === drop.before) continue;
    if (source.kind !== "folder" && (source.folderId ?? null) !== drop.folderId) {
      if (source.folderId) await cmd("folder.remove_tracks", { folderId: source.folderId, trackIds: [source.id] });
      if (drop.folderId) await cmd("folder.add_tracks", { folderId: drop.folderId, trackIds: [source.id] });
    }
    const list = current();
    const from = list.findIndex((t) => t.id === source.id);
    const anchor = drop.before ? list.findIndex((t) => t.id === drop.before) : list.length;
    if (from < 0 || anchor < 0) continue;
    const index = Math.max(0, Math.min(list.length - 1, anchor > from ? anchor - 1 : anchor));
    if (index === from) continue;
    if (source.kind === "folder") await cmd("track.move", { trackId: source.id, index: anchor > from ? Math.min(list.length - 1, anchor - 1) : anchor });
    else await cmd("track.move", { trackId: source.id, index });
  }
}
