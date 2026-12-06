// Edit clipboard for notes and clips (Cubase / Logic / Ableton conventions), as pure planning functions.
//
// - Notes copied in the piano roll keep their timing relative to the start of the selection, floored to the
//   editor grid, so a phrase that starts on an off-beat lands on the same off-beat when pasted.
// - Pasting notes into a clip places them at the playhead when it is inside the clip, otherwise at the clip
//   start (or at the clicked position from a menu). The clip grows to the end of the bar when the notes run past it.
// - Pasting notes where there is no MIDI clip (empty track, empty space) creates one: it starts on the bar
//   the paste position falls in and ends on the bar after the last note.
// - Clips are copied by reference and pasted with clip.duplicate, keeping their relative times and track
//   offsets; the first copied track goes to the chosen track. Cut MIDI clips come back from their notes.
// - Every paste is one host request (a single command or a batch.apply list), so one undo step.
import type { Clip, Note, Session, Track } from "../bridge/types";
import type { BatchStep } from "./batchEdit";
import { barAt, isMixTrack } from "./music";

export type NoteClipboard = {
  kind: "notes";
  /** Notes relative to the copy origin (beat 0 = the selection start floored to the editor grid). */
  notes: Note[];
  /** End of the last note, relative to the origin. */
  span: number;
  /** Paste step for repeated pastes: span rounded up to the editor grid. */
  step: number;
  sourceClipId: string;
};

export type ClipItem = {
  clipId: string;
  sourceTrackId: string;
  /** Track offset from the first copied track, in arrangement order. */
  trackOffset: number;
  /** Start relative to the earliest copied clip. */
  offset: number;
  /** State at copy time, used when the clip no longer exists (cut). */
  snapshot: Clip;
};
export type ClipClipboard = { kind: "clips"; items: ClipItem[]; span: number; cut: boolean };
/** The host keeps range copies; the UI only remembers that the range was the last thing copied. */
export type RangeClipboard = { kind: "range" };
export type EditClipboard = NoteClipboard | ClipClipboard | RangeClipboard;

const EPS = 1e-6;
/** Smallest MIDI clip the host accepts. */
const MIN_CLIP = 0.0625;

/** Copy notes (clip-local beats) relative to `origin`; per-clip identity and timing history are left behind. */
export function copyNotes(notes: Note[], origin: number, grid: number, sourceClipId: string): NoteClipboard | null {
  if (!notes.length) return null;
  const copied = notes
    .map(({ noteId: _id, originalTiming: _timing, startsBeforeClip: _before, expression: _expression, ...n }) => ({ ...n, startBeat: n.startBeat - origin }))
    .sort((a, b) => a.startBeat - b.startBeat || a.pitch - b.pitch);
  const span = Math.max(...copied.map((n) => n.startBeat + n.lengthBeats));
  const unit = grid > 0 ? grid : 0.25;
  return { kind: "notes", notes: copied, span, step: Math.max(unit, Math.ceil(span / unit - EPS) * unit), sourceClipId };
}

/** Where a copy starts: the first selected note floored to the grid (bar grid = 4 uses whole beats here). */
export function copyOrigin(notes: Note[], grid: number): number {
  const first = Math.min(...notes.map((n) => n.startBeat));
  const unit = grid > 0 ? grid : 0.25;
  return Math.max(0, Math.floor(first / unit + EPS) * unit);
}

export const editableMidi = (clip: Clip | undefined | null): boolean =>
  !!clip && clip.type === "midi" && !clip.harmonyPart && !clip.drumPatternId && !clip.player && !clip.patternId && !clip.patternInstanceId;

/** Notes placed at clip-local beat `at`; same pitch on the same start replaces what was there. */
export function placeNotes(existing: Note[], board: NoteClipboard, at: number): { notes: Note[]; pasted: Note[] } {
  const pasted = board.notes.map((n) => ({ ...n, startBeat: Math.max(0, n.startBeat + at) }));
  const taken = new Set(pasted.map((n) => `${n.pitch}@${n.startBeat.toFixed(4)}`));
  return { notes: [...existing.filter((n) => !taken.has(`${n.pitch}@${n.startBeat.toFixed(4)}`)), ...pasted], pasted };
}

/** Paste into an existing MIDI clip at clip-local `at`. Grows the clip to the end of a bar when needed. */
export function pasteIntoClip(session: Session | null, clip: Clip, board: NoteClipboard, at: number): { request: { method: string; params: Record<string, unknown> }; pasted: Note[]; grown: boolean } {
  const { notes, pasted } = placeNotes(clip.notes ?? [], board, at);
  const end = at + board.span;
  const steps: BatchStep[] = [];
  let grown = false;
  if (end > clip.lengthBeats + EPS) {
    const absoluteEnd = clip.startBeat + end;
    const bar = barAt(absoluteEnd - EPS, session);
    steps.push({ method: "clip.resize", params: { clipId: clip.id, startBeat: clip.startBeat, lengthBeats: Math.max(bar.end - clip.startBeat, end) } });
    grown = true;
  }
  steps.push({ method: "midi.set_notes", params: { clipId: clip.id, notes } });
  return { request: steps.length === 1 ? steps[0] : { method: "batch.apply", params: { steps } }, pasted, grown };
}

/** A new MIDI clip on `track` holding the notes at absolute beat `at`: whole bars around the notes. */
export function pasteAsNewClip(session: Session | null, track: Track, board: NoteClipboard, at: number) {
  const start = barAt(at + EPS, session).start;
  const lastEnd = at + board.span;
  const end = Math.max(barAt(lastEnd - EPS, session).end, start + MIN_CLIP);
  const notes = board.notes.map((n) => ({ ...n, startBeat: n.startBeat + at - start }));
  return { method: "midi.add", params: { trackId: track.id, name: track.name, startBeat: start, lengthBeats: end - start, notes } };
}

/** Clip under `beat` on `track` that notes can go into, if any. */
export function midiClipAt(track: Track, beat: number): Clip | undefined {
  return track.clips.find((c) => editableMidi(c) && beat >= c.startBeat - EPS && beat < c.startBeat + c.lengthBeats - EPS);
}

export const acceptsNotes = (track: Track | undefined): boolean => !!track && track.kind === "instrument" && !track.frozen;

/** Copy clips in arrangement order. Pattern instances copy once per instance. */
export function copyClips(session: Session | null, ids: string[], cut = false): ClipClipboard | null {
  if (!session) return null;
  const wanted = new Set(ids);
  const located: { clip: Clip; track: Track; index: number }[] = [];
  session.tracks.forEach((track, index) => { for (const clip of track.clips) if (wanted.has(clip.id)) located.push({ clip, track, index }); });
  if (!located.length) return null;
  const seen = new Set<string>();
  const once = located.filter(({ clip }) => !clip.patternInstanceId || (!seen.has(clip.patternInstanceId) && !!seen.add(clip.patternInstanceId)));
  const first = Math.min(...once.map((c) => c.index));
  const start = Math.min(...once.map((c) => c.clip.startBeat));
  const end = Math.max(...once.map((c) => c.clip.startBeat + c.clip.lengthBeats));
  return {
    kind: "clips", cut, span: end - start,
    items: once.map(({ clip, track, index }) => ({ clipId: clip.id, sourceTrackId: track.id, trackOffset: index - first, offset: clip.startBeat - start,
      snapshot: { ...clip, notes: clip.notes ? clip.notes.map((n) => ({ ...n })) : undefined } })),
  };
}

const clipFits = (clip: Clip, track: Track) => !track.frozen && !isMixTrack(track.kind)
  && (clip.type === "audio" ? track.kind === "audio" : track.kind === "instrument");

/**
 * Paste clips at `at`. The first copied track lands on `targetTrackId` (or stays where it was), the others keep
 * their distance below it. Returns the request plus what could not be placed and why.
 */
export function pasteClips(session: Session | null, board: ClipClipboard, at: number, targetTrackId?: string | null) {
  const skipped: string[] = [];
  if (!session) return { request: null, skipped };
  const tracks = session.tracks;
  const exists = new Set(tracks.flatMap((t) => t.clips.map((c) => c.id)));
  const indexOf = (id: string) => tracks.findIndex((t) => t.id === id);
  const firstSource = board.items.find((i) => i.trackOffset === 0) ?? board.items[0];
  const anchor = targetTrackId ? indexOf(targetTrackId) : indexOf(firstSource.sourceTrackId);
  const steps: BatchStep[] = [];
  for (const item of board.items) {
    const index = anchor < 0 ? indexOf(item.sourceTrackId) : anchor + item.trackOffset;
    const track = tracks[index];
    const clip = item.snapshot;
    if (!track) { skipped.push(`${clip.name}：下方没有对应的轨道`); continue; }
    if (!clipFits(clip, track)) {
      skipped.push(`${clip.name}：${clip.type === "audio" ? "音频片段只能放到音频轨" : "MIDI 片段只能放到乐器轨"}`);
      continue;
    }
    const startBeat = Math.max(0, at + item.offset);
    if (exists.has(item.clipId)) steps.push({ method: "clip.duplicate", params: { clipId: item.clipId, startBeat, trackId: track.id } });
    else if (clip.type === "midi") steps.push({ method: "midi.add", params: { trackId: track.id, name: clip.name, startBeat, lengthBeats: Math.max(MIN_CLIP, clip.lengthBeats),
      notes: (clip.notes ?? []).filter((n) => n.startBeat >= 0 && n.startBeat < clip.lengthBeats)
        .map(({ noteId: _id, originalTiming: _timing, startsBeforeClip: _before, expression: _expression, ...n }) => n),
      ...(clip.midiChannel ? { midiChannel: clip.midiChannel } : {}) } });
    else skipped.push(`${clip.name}：剪切后的音频片段无法再粘贴，请撤销剪切或改用复制`);
  }
  return { request: steps.length ? { method: "batch.apply", params: { steps } } : null, skipped };
}

/** New clip IDs out of a batch.apply result (clip.duplicate may return several for pattern groups). */
export function pastedClipIds(result: unknown): string[] {
  const results = (result as { results?: unknown[] } | null)?.results ?? [];
  return results.flatMap((r) => {
    const o = r as { clipId?: string; clipIds?: string[] } | null;
    return o?.clipIds ?? (o?.clipId ? [o.clipId] : []);
  });
}
