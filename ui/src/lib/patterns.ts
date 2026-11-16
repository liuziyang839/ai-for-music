// Cross-track pattern helpers (FL-style multi-channel patterns, see docs/bridge-protocol.md pattern.*).
// One placement = one clip per lane track sharing a patternInstanceId; the host keeps them linked.
import type { Clip, Note, PatternSummary, Session, Track } from "../bridge/types";

export interface PatternInstance {
  instanceId: string;
  patternId: string;
  where: "timeline" | "scene";
  startBeat: number;
  lengthBeats: number;
  offsetBeats: number;
  sceneId?: string;
  sceneName?: string;
  clipIds: string[];
  trackIds: string[];
  trimmed: boolean;
}

const EPS = 1e-6;

/** Every placement in the project, timeline first (by start), then scene rows (by row order). */
export function patternInstances(s: Session | null, patternId?: string): PatternInstance[] {
  if (!s) return [];
  const byId = new Map<string, PatternInstance>();
  const lengthOf = (id: string) => s.patterns?.find((p) => p.id === id)?.lengthBeats ?? 0;
  const add = (c: Clip, trackId: string, where: PatternInstance["where"], scene?: { id: string; name: string }) => {
    if (!c.patternId || !c.patternInstanceId || (patternId && c.patternId !== patternId)) return;
    let inst = byId.get(c.patternInstanceId);
    if (!inst) {
      inst = { instanceId: c.patternInstanceId, patternId: c.patternId, where, startBeat: where === "timeline" ? c.startBeat : 0,
        lengthBeats: c.lengthBeats, offsetBeats: c.offsetBeats ?? 0, sceneId: scene?.id, sceneName: scene?.name, clipIds: [], trackIds: [],
        trimmed: where === "timeline" && ((c.offsetBeats ?? 0) > EPS || Math.abs(c.lengthBeats - lengthOf(c.patternId)) > EPS) };
      byId.set(c.patternInstanceId, inst);
    }
    inst.clipIds.push(c.id);
    inst.trackIds.push(trackId);
  };
  for (const t of s.tracks) for (const c of t.clips) add(c, t.id, "timeline");
  for (const row of s.scenes ?? []) for (const cell of row.cells) add(cell.clip, cell.trackId, "scene", row);
  const sceneOrder = (id?: string) => (s.scenes ?? []).findIndex((r) => r.id === id);
  return [...byId.values()].sort((a, b) => a.where !== b.where ? (a.where === "timeline" ? -1 : 1)
    : a.where === "timeline" ? a.startBeat - b.startBeat : sceneOrder(a.sceneId) - sceneOrder(b.sceneId));
}

/** Every clip id that shares a placement with any of `ids` (the arranger selects whole groups). */
export function expandGroups(s: Session | null, ids: string[]): string[] {
  if (!s) return ids;
  const groups = new Set<string>();
  const clips = s.tracks.flatMap((t) => t.clips);
  for (const c of clips) if (ids.includes(c.id) && c.patternInstanceId) groups.add(c.patternInstanceId);
  if (!groups.size) return ids;
  const out = new Set(ids);
  for (const c of clips) if (c.patternInstanceId && groups.has(c.patternInstanceId)) out.add(c.id);
  return [...out];
}

/** One representative per placement: the host moves/duplicates the whole group from any member. */
export function onePerGroup<T extends { patternInstanceId?: string }>(clips: T[]): T[] {
  const seen = new Set<string>();
  return clips.filter((c) => {
    if (!c.patternInstanceId) return true;
    if (seen.has(c.patternInstanceId)) return false;
    seen.add(c.patternInstanceId);
    return true;
  });
}

/** Why the selection cannot become a pattern, or null when pattern.from_clips will accept it. */
export function synthesizeBlocker(s: Session | null, ids: string[]): string | null {
  if (!s || !ids.length) return "先选择 MIDI 片段";
  const picked = s.tracks.flatMap((t) => t.clips.filter((c) => ids.includes(c.id)).map((c) => ({ c, t })));
  if (!picked.length) return "先选择 MIDI 片段";
  for (const { c, t } of picked) {
    if (c.type !== "midi") return "音频片段不能放进 Pattern";
    if (t.kind !== "instrument") return "只能使用乐器轨上的片段";
    if (t.frozen) return "先解冻轨道";
    if (c.patternId) return "所选片段已经属于一个 Pattern";
    if (c.drumPatternId) return "先解除鼓组节奏";
    if (c.harmonyPart) return "先解除和弦跟随";
    if (c.player) return "先把演奏员片段转为 MIDI";
    if (c.midiTakeStack) return "先展平 MIDI 录次";
    if (c.looped) return "循环片段不能直接合成";
  }
  const start = Math.min(...picked.map(({ c }) => c.startBeat));
  const end = Math.max(...picked.map(({ c }) => c.startBeat + c.lengthBeats));
  for (const t of new Set(picked.map(({ t }) => t)))
    if (t.clips.some((c) => !ids.includes(c.id) && c.startBeat < end - EPS && c.startBeat + c.lengthBeats > start + EPS))
      return `「${t.name}」在这段时间里还有未选中的片段`;
  return null;
}

export const isDrumTrack = (t?: Track) => !!t?.drumRack || !!t?.plugins?.some((d) => d.builtinType === "afm_drum_machine");

/** The pitch a lane's step row toggles: the lane's most used pitch, else kick (drums) or middle C. */
export function stepPitch(notes: Note[], drum = false): number {
  const count = new Map<number, number>();
  for (const n of notes) count.set(n.pitch, (count.get(n.pitch) ?? 0) + 1);
  let best = drum ? 36 : 60, most = 0;
  for (const [p, k] of count) if (k > most || (k === most && p < best)) { best = p; most = k; }
  return best;
}

/** Step rows for a lane: drums get one row per sound (rack pads plus any used pitch, low to high,
 *  up to 8 rows unless more pitches are used), melodic lanes one row on their main pitch (other pitches live in the piano roll). */
export function laneRows(notes: Note[], drum: boolean, padNotes: number[] = []): number[] {
  if (!drum) return [stepPitch(notes)];
  const used = new Set(notes.map((n) => n.pitch));
  const pitches = [...new Set([...padNotes, ...used])].sort((a, b) => a - b);
  if (!pitches.length) return [36, 38, 42];
  // Keep every used pitch; fill the rest with pads.
  const keep = pitches.filter((p) => used.has(p));
  for (const p of pitches) if (keep.length < 8 && !used.has(p)) keep.push(p);
  return keep.sort((a, b) => a - b);
}

/** Step cells for a lane: on = a note of `pitch` starts in the cell; other = some other pitch does. */
export function laneSteps(notes: Note[], lengthBeats: number, step: number, pitch: number) {
  const cells = Math.max(1, Math.round(lengthBeats / step));
  const out = Array.from({ length: cells }, () => ({ on: false, other: false, velocity: 0 }));
  for (const n of notes) {
    const i = Math.floor(n.startBeat / step + EPS);
    if (i < 0 || i >= cells) continue;
    if (n.pitch === pitch && Math.abs(n.startBeat - i * step) < EPS) { out[i].on = true; out[i].velocity = n.velocity; }
    else out[i].other = true;
  }
  return out;
}

/** Toggle one step of `pitch`; keeps every other note (and its chance/range fields) untouched. */
export function toggleStep(notes: Note[], index: number, step: number, pitch: number, lengthBeats: number, velocity = 100): Note[] {
  const at = index * step;
  const hit = notes.findIndex((n) => n.pitch === pitch && Math.abs(n.startBeat - at) < EPS);
  if (hit >= 0) return notes.filter((_, i) => i !== hit);
  const len = Math.min(step, lengthBeats - at);
  if (len <= EPS) return notes;
  return [...notes, { pitch, startBeat: at, lengthBeats: len, velocity }].sort((a, b) => a.startBeat - b.startBeat || a.pitch - b.pitch);
}

export function patternLengthText(p: Pick<PatternSummary, "lengthBeats">, bpb = 4) {
  const bars = p.lengthBeats / bpb;
  return Number.isInteger(bars) ? `${bars} 小节` : `${+p.lengthBeats.toFixed(3)} 拍`;
}

/** "3 条轨 · 2 处" style subtitle for the library list. */
export function patternSubtitle(p: PatternSummary, bpb = 4) {
  const parts = [patternLengthText(p, bpb), `${p.lanes.length} 条轨`];
  parts.push(p.instanceCount ? `用在 ${p.instanceCount} 处` : "未放置");
  return parts.join(" · ");
}
