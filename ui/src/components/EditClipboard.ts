// Ctrl+C / Ctrl+X / Ctrl+V for notes and clips, wired to the store. Planning lives in lib/clipboard.ts.
//
// Which editor owns the keys follows the last click: inside the piano roll, the keys act on notes in the
// open clip; anywhere else they act on clips in the arrangement (an active time range keeps its own keys).
// The last thing copied decides what Ctrl+V pastes, the way one system clipboard would.
import type { Clip, Note, Track } from "../bridge/types";
import {
  acceptsNotes, copyClips, editableMidi, midiClipAt, pastedClipIds, pasteAsNewClip, pasteClips, pasteIntoClip,
  type EditClipboard, type NoteClipboard,
} from "../lib/clipboard";
import { formatBBT, snapBeat } from "../lib/music";
import { cmd, transportRef, useStore } from "../store";

let board: EditClipboard | null = null;
/** Where the last paste went, so pressing Ctrl+V again (playhead unchanged) continues after it, as in Ableton. */
let lastPaste: { board: EditClipboard; target: string; at: number; playhead: number } | null = null;
/** Notes to select in the piano roll once the host reports the pasted clip. */
let pendingSelection: { clipId: string; keys: Set<string> } | null = null;
let rollFocused = false;

if (typeof window !== "undefined")
  window.addEventListener("pointerdown", (e) => { rollFocused = !!(e.target as Element | null)?.closest?.(".roll"); }, true);

export const pianoRollFocused = () => rollFocused;
export const clipboardKind = () => board?.kind ?? null;
export const noteClipboard = (): NoteClipboard | null => board?.kind === "notes" ? board : null;
export function setClipboard(next: EditClipboard | null) { board = next; lastPaste = null; }
export const noteKey = (n: Pick<Note, "pitch" | "startBeat">) => `${n.pitch}@${n.startBeat.toFixed(4)}`;
/** The pasted notes to select, once the clip's notes include them (the host's state may arrive after the reply). */
export function takePendingSelection(clipId: string, notes: Note[]): Set<string> | null {
  if (pendingSelection?.clipId !== clipId) return null;
  const keys = pendingSelection.keys;
  if (!notes.some((n) => keys.has(noteKey(n)))) return null;
  pendingSelection = null;
  return keys;
}

const st = () => useStore.getState();
const toast = (text: string, kind?: "info" | "error") => st().toast(text, kind);
const playheadBeat = () => {
  const s = st();
  return snapBeat(Math.max(0, transportRef.current.positionBeats), s.snap || 0, s.session);
};
/** Paste position: continues after the previous paste of the same clipboard while the playhead has not moved. */
function chained(target: string, at: number, step: number): number {
  const p = transportRef.current.positionBeats;
  if (lastPaste && lastPaste.board === board && lastPaste.target === target && Math.abs(lastPaste.playhead - p) < 1e-6) return lastPaste.at + step;
  return at;
}
const remember = (target: string, at: number) => { if (board) lastPaste = { board, target, at, playhead: transportRef.current.positionBeats }; };
const barLabel = (beat: number) => formatBBT(beat, st().session).split(".")[0];

// ------------------------------------------------------------------ notes

/** Copy notes from the piano roll (clip-local beats, origin already floored to the grid by the caller). */
export function copyNotes(next: NoteClipboard | null, cut: boolean) {
  if (!next) return;
  setClipboard(next);
  toast(`已${cut ? "剪切" : "复制"} ${next.notes.length} 个音符，到目标位置按 Ctrl+V 粘贴（没有 MIDI 片段的轨道会自动新建）`);
}

/**
 * Paste the copied notes. `into` is the clip to paste into (the open clip when the piano roll has the keys);
 * `at` an explicit position (a menu click). Without either, the selected MIDI clip, then the clip under the
 * playhead on the selected track, then a new clip on the selected track.
 */
export async function pasteNotes(opts: { into?: Clip; trackId?: string; beat?: number } = {}): Promise<boolean> {
  const notes = noteClipboard();
  if (!notes) return false;
  const s = st();
  const session = s.session;
  if (!session) return false;
  const trackOf = (clipId: string) => session.tracks.find((t) => t.clips.some((c) => c.id === clipId));
  let clip: Clip | undefined = opts.into;
  let track: Track | undefined = clip ? trackOf(clip.id) : undefined;
  const explicit = opts.beat !== undefined;
  const beat = explicit ? opts.beat! : playheadBeat();
  if (!clip && opts.trackId) {
    track = session.tracks.find((t) => t.id === opts.trackId);
    clip = track && midiClipAt(track, beat);
  }
  if (!clip && !opts.trackId) {
    const selected = session.tracks.flatMap((t) => t.clips).filter((c) => s.selectedClipIds.includes(c.id));
    if (selected.length === 1 && editableMidi(selected[0])) { clip = selected[0]; track = trackOf(clip.id); }
    else {
      track = session.tracks.find((t) => t.id === s.selectedTrackId);
      clip = track && midiClipAt(track, beat);
    }
  }
  if (clip) {
    if (!editableMidi(clip)) { toast(clip.player ? "先把演奏员片段转为 MIDI，再粘贴音符" : "这个片段跟和弦或节奏联动，先解除联动再粘贴音符", "error"); return true; }
    if (track?.frozen) { toast("先解冻轨道，再粘贴音符", "error"); return true; }
    const inside = beat >= clip.startBeat - 1e-6 && beat < clip.startBeat + clip.lengthBeats - 1e-6;
    const local = chained(clip.id, inside || explicit ? Math.max(0, beat - clip.startBeat) : 0, notes.step);
    const plan = pasteIntoClip(session, clip, notes, local);
    pendingSelection = { clipId: clip.id, keys: new Set(plan.pasted.map(noteKey)) };
    if (await cmd(plan.request.method, plan.request.params)) {
      remember(clip.id, local);
      useStore.setState({ selectedClipIds: [clip.id], editClipId: clip.id, ...(track ? { selectedTrackId: track.id } : {}) });
      toast(`已粘贴 ${plan.pasted.length} 个音符${plan.grown ? "，片段已延长" : ""}`);
    }
    return true;
  }
  if (!track || !acceptsNotes(track)) {
    toast(track?.frozen ? "先解冻轨道，再粘贴音符" : "选择一条乐器轨（或其中的 MIDI 片段）再粘贴音符", "error");
    return true;
  }
  const at = chained(`track:${track.id}`, beat, notes.step);
  const request = pasteAsNewClip(session, track, notes, at);
  const r = await cmd<{ clipId: string }>(request.method, request.params);
  if (r) {
    remember(`track:${track.id}`, at);
    const start = request.params.startBeat as number;
    pendingSelection = { clipId: r.clipId, keys: new Set((request.params.notes as Note[]).map(noteKey)) };
    useStore.setState({ selectedClipIds: [r.clipId], editClipId: r.clipId, selectedTrackId: track.id });
    toast(`已在「${track.name}」第 ${barLabel(start)} 小节新建 MIDI 片段，粘贴了 ${notes.notes.length} 个音符`);
  }
  return true;
}

// ------------------------------------------------------------------ clips

export async function copySelectedClips(cut: boolean): Promise<boolean> {
  const s = st();
  if (!s.selectedClipIds.length || !s.session) return false;
  const next = copyClips(s.session, s.selectedClipIds, cut);
  if (!next) return false;
  if (cut) {
    if (next.items.some((i) => i.snapshot.type === "audio")) {
      toast("音频片段剪切后无法再粘贴：请用 Ctrl+C 复制后再删除，或用范围工具剪切", "error");
      return true;
    }
    setClipboard(next);
    if (await cmd("clip.delete", { clipIds: s.selectedClipIds })) toast(`已剪切 ${next.items.length} 个片段，按 Ctrl+V 粘贴到播放头`);
    return true;
  }
  setClipboard(next);
  toast(`已复制 ${next.items.length} 个片段，选择目标轨道后按 Ctrl+V 粘贴到播放头`);
  return true;
}

async function pasteClipBoard(trackId?: string, beat?: number): Promise<boolean> {
  if (board?.kind !== "clips") return false;
  const s = st();
  const target = trackId ?? s.selectedTrackId ?? undefined;
  const at = chained(`clips:${target ?? ""}`, beat ?? playheadBeat(), board.span);
  const plan = pasteClips(s.session, board, at, target);
  if (!plan.request) { toast(plan.skipped[0] ?? "没有可以粘贴的片段", "error"); return true; }
  const r = await cmd(plan.request.method, plan.request.params);
  if (r) {
    remember(`clips:${target ?? ""}`, at);
    const ids = pastedClipIds(r);
    if (ids.length) s.selectClips(ids);
    toast(plan.skipped.length ? `已粘贴 ${ids.length} 个片段；${plan.skipped.length} 个没有放下：${plan.skipped[0]}` : `已粘贴 ${ids.length} 个片段`, plan.skipped.length ? "error" : "info");
  }
  return true;
}

// ------------------------------------------------------------------ one entry point

/** Ctrl+V outside the piano roll, or "paste here" from a menu (trackId + beat). */
export async function paste(at: { trackId?: string; beat?: number } = {}): Promise<void> {
  if (!board) { toast("剪贴板是空的：先选中音符或片段，按 Ctrl+C 复制"); return; }
  if (board.kind === "notes") { await pasteNotes(at); return; }
  if (board.kind === "clips") { await pasteClipBoard(at.trackId, at.beat); return; }
  const s = st();
  const atBeat = at.beat ?? playheadBeat();
  const trackId = at.trackId ?? s.timeRange?.trackIds[0] ?? s.selectedTrackId ?? undefined;
  if (await cmd("range.paste", { atBeat, ...(trackId ? { trackId } : {}), insert: false })) toast("已粘贴");
}

export const canPaste = () => !!board;
export const pasteLabel = () => board?.kind === "notes" ? `粘贴 ${board.notes.length} 个音符` : board?.kind === "clips" ? `粘贴 ${board.items.length} 个片段` : board ? "粘贴范围" : "粘贴";
