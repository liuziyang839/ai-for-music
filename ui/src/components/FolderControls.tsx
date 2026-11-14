import type { Track } from "../bridge/types";
import { cmd, useStore } from "../store";
import type { MenuItem } from "./Menu";
import { folderDropAction, TRACK_DRAG_TYPE } from "../lib/folders";
export function FolderToggle({ track }: { track: Track }) {
  if (track.kind !== "folder") return null;
  return <button className="toggle folder-toggle" aria-label={`${track.name} ${track.folderCollapsed ? "展开" : "折叠"}`}
    aria-expanded={!track.folderCollapsed} title={track.folderType === "summing" ? "汇总型文件夹" : "纯组织型文件夹"}
    onPointerDown={(e) => e.stopPropagation()} onClick={() => cmd("folder.set_collapsed", { folderId: track.id, collapsed: !track.folderCollapsed })}>
    {track.folderCollapsed ? "▶" : "▼"}</button>;
}
export async function createFolder() {
  const st = useStore.getState();
  const tracks = st.session?.tracks ?? [];
  const selected = tracks.filter((t) => t.id === st.selectedTrackId || t.clips.some((c) => st.selectedClipIds.includes(c.id))).map((t) => t.id);
  const result = await cmd<{ folderId: string }>("folder.create", { name: `文件夹 ${tracks.filter((t) => t.kind === "folder").length + 1}`, type: "organizational", trackIds: selected });
  if (result) st.selectTrack(result.folderId);
}
export function folderMenuItems(track: Track): MenuItem[] {
  return [
    ...(track.kind === "folder" ? [
      { label: track.folderType === "summing" ? "转为纯组织型文件夹" : "转为汇总型文件夹", action: () => cmd("folder.set_type", { folderId: track.id, type: track.folderType === "summing" ? "organizational" : "summing" }) },
      { label: "删除文件夹，保留轨道", danger: true, action: () => cmd("folder.delete", { folderId: track.id, mode: "keep_tracks" }) },
      { label: "删除文件夹及所有子轨道", danger: true, action: () => cmd("folder.delete", { folderId: track.id, mode: "delete_tracks" }) },
    ] : []),
    ...(track.folderId ? [{ label: "移出当前文件夹", action: () => cmd("folder.remove_tracks", { folderId: track.folderId, trackIds: [track.id] }) }] : []),
  ];
}
/** Drop target for track reordering/foldering. Put it on the whole strip or header. */
export function trackDropTargetProps(track: Track) {
  return {
    onDragOver: (e: React.DragEvent) => { if (e.dataTransfer.types.includes(TRACK_DRAG_TYPE)) { e.preventDefault(); e.stopPropagation(); } },
    onDrop: (e: React.DragEvent) => {
      const id = e.dataTransfer.getData(TRACK_DRAG_TYPE); if (!id) return;
      e.preventDefault(); e.stopPropagation();
      const action = folderDropAction(useStore.getState().session?.tracks ?? [], id, track);
      if (action) cmd(action.method, action.params);
    },
  };
}

/** Drag source for a track. Only put it on a grab area (name plate) that holds no
 *  faders or knobs: a native drag on an ancestor steals the pointer from them. */
export function trackDragHandleProps(track: Track) {
  return {
    draggable: true,
    onDragStart: (e: React.DragEvent) => { e.dataTransfer.setData(TRACK_DRAG_TYPE, track.id); e.dataTransfer.effectAllowed = "move"; },
  };
}

/** Whole element is both source and target. Only for headers without continuous controls. */
export function trackDropProps(track: Track) {
  return { ...trackDropTargetProps(track), ...trackDragHandleProps(track) };
}
