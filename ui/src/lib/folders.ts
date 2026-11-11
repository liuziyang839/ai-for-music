import type { Track } from "../bridge/types";
export const TRACK_DRAG_TYPE = "application/x-afm-track";
export function visibleFolderTracks(tracks: Track[]): Track[] {
  const byId = new Map(tracks.map((t) => [t.id, t]));
  return tracks.filter((track) => {
    const seen = new Set<string>();
    for (let id = track.folderId; id && !seen.has(id); id = byId.get(id)?.folderId) {
      seen.add(id);
      if (byId.get(id)?.folderCollapsed) return false;
    }
    return true;
  });
}
export function folderDropAction(tracks: Track[], sourceId: string, destination: Track | null) {
  const source = tracks.find((t) => t.id === sourceId);
  if (!source || source.id === destination?.id) return null;
  if (destination?.kind === "folder") {
    const seen = new Set<string>();
    for (let t: Track | undefined = destination; t && !seen.has(t.id); t = tracks.find((p) => p.id === t?.folderId)) {
      if (t.id === sourceId) return null;
      seen.add(t.id);
    }
    return { method: "folder.add_tracks", params: { folderId: destination.id, trackIds: [source.id] } };
  }
  return source.folderId ? { method: "folder.remove_tracks", params: { folderId: source.folderId, trackIds: [source.id] } } : null;
}
