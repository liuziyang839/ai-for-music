// Range tool (Cubase Range Selection / Logic Marquee): a time range across one or more tracks that
// cut / copy / paste / delete / close-gap / insert-silence / split / duplicate act on, in one undo step.
import { snapBeat } from "../lib/music";
import { cmd, transportRef, useStore } from "../store";
import * as I from "./Icons";
import type { MenuItem } from "./Menu";
import { clipboardKind, setClipboard } from "./EditClipboard";

export type TimeRange = { startBeat: number; endBeat: number; trackIds: string[] };

const range = () => useStore.getState().timeRange;
const payload = (r: TimeRange) => ({ startBeat: r.startBeat, endBeat: r.endBeat, trackIds: r.trackIds });
const toast = (t: string) => useStore.getState().toast(t);
const bars = (r: TimeRange) => {
  const s = useStore.getState().session;
  const beatsPerBar = s ? s.timeSig.numerator * 4 / s.timeSig.denominator : 4;
  const n = (r.endBeat - r.startBeat) / beatsPerBar;
  return Number.isInteger(n) ? `${n} 小节` : `${Math.round(n * 100) / 100} 小节`;
};

export async function rangeDelete(close = false) {
  const r = range(); if (!r) return;
  if (await cmd("range.delete", { range: payload(r), close })) {
    toast(close ? `已删除 ${bars(r)} 并合拢` : `已清空范围内容（${bars(r)}）`);
    if (close) useStore.getState().set({ timeRange: null });
  }
}
export async function rangeCut() { const r = range(); if (r && await cmd("range.cut", { range: payload(r) })) { setClipboard({ kind: "range" }); toast(`已剪切 ${bars(r)}`); } }
export async function rangeCopy() { const r = range(); if (r && await cmd("range.copy", { range: payload(r) })) { setClipboard({ kind: "range" }); toast(`已复制 ${bars(r)}，到目标位置按 Ctrl+V 粘贴`); } }
export async function rangeSplit() { const r = range(); if (r && await cmd("range.split", { range: payload(r) })) toast("已在范围两端拆分片段"); }
export async function rangeInsertSilence() {
  const r = range(); if (!r) return;
  if (await cmd("range.insert_silence", { range: payload(r) })) toast(`已插入 ${bars(r)} 空白，后面的内容右移`);
}
export async function rangeDuplicate() {
  const r = range(); if (!r) return;
  if (await cmd("range.duplicate", { range: payload(r) })) {
    const len = r.endBeat - r.startBeat;
    useStore.getState().set({ timeRange: { ...r, startBeat: r.endBeat, endBeat: r.endBeat + len } });
    toast(`已复制到后面（${bars(r)}）`);
  }
}
/** Paste at the playhead (snapped) onto the selected track, or the original tracks. Insert pushes later material right. */
export async function rangePaste(insert = false) {
  const s = useStore.getState();
  const at = snapBeat(Math.max(0, transportRef.current.positionBeats), s.snap || 0, s.session);
  const trackId = s.timeRange?.trackIds[0] ?? s.selectedTrackId ?? undefined;
  if (await cmd("range.paste", { atBeat: at, ...(trackId ? { trackId } : {}), insert })) toast(insert ? "已插入粘贴" : "已粘贴");
}

export function rangeMenuItems(): MenuItem[] {
  const r = range();
  if (!r) return [];
  return [
    { header: `范围 · ${bars(r)} · ${r.trackIds.length} 条轨道` },
    { label: "剪切", icon: <I.Scissors />, kbd: "Ctrl+X", action: () => void rangeCut() },
    { label: "复制", kbd: "Ctrl+C", action: () => void rangeCopy() },
    { label: "粘贴到播放头", kbd: "Ctrl+V", action: () => void rangePaste(false) },
    { label: "插入粘贴", note: "后面的内容右移", kbd: "Ctrl+Shift+V", action: () => void rangePaste(true) },
    { sep: true },
    { label: "删除", icon: <I.Trash />, kbd: "Delete", action: () => void rangeDelete(false) },
    { label: "删除并合拢", note: "后面的内容左移，填上空隙", kbd: "Shift+Delete", action: () => void rangeDelete(true) },
    { label: "插入空白时间", note: "在范围处插入同样长的空白", kbd: "Ctrl+Shift+Space", action: () => void rangeInsertSilence() },
    { sep: true },
    { label: "在两端拆分", kbd: "S", action: () => void rangeSplit() },
    { label: "复制到后面", kbd: "Ctrl+D", action: () => void rangeDuplicate() },
    { label: "设为循环区域", action: () => void cmd("transport.loop", { enabled: true, startBeat: r.startBeat, endBeat: r.endBeat }) },
    { sep: true },
    { label: "取消范围", kbd: "Esc", action: () => useStore.getState().set({ timeRange: null }) },
  ];
}

/** Keyboard on an active range. Returns true when the key was handled. */
export function rangeKey(e: Pick<KeyboardEvent, "key" | "ctrlKey" | "metaKey" | "shiftKey" | "altKey" | "code">): (() => void) | null {
  if (!range()) return null;
  const ctrl = e.ctrlKey || e.metaKey;
  const k = e.key.toLowerCase();
  if (k === "escape") return () => useStore.getState().set({ timeRange: null });
  if ((k === "delete" || k === "backspace") && !ctrl) return () => void rangeDelete(e.shiftKey);
  if (ctrl && k === "x") return () => void rangeCut();
  if (ctrl && k === "c") return () => void rangeCopy();
  // Notes or clips copied after the range was copied paste as themselves (App handles them).
  if (ctrl && k === "v" && (e.shiftKey || clipboardKind() === "range" || clipboardKind() === null)) return () => void rangePaste(e.shiftKey);
  if (ctrl && k === "d") return () => void rangeDuplicate();
  if (ctrl && e.shiftKey && (e.code === "Space" || k === " ")) return () => void rangeInsertSilence();
  if (!ctrl && !e.altKey && k === "s") return () => void rangeSplit();
  return null;
}
