// Cross-track batch edits. Every helper turns a multi-selection (clips or tracks, on any tracks)
// into one host request: either a native multi-target command or a batch.apply list, which the
// host runs as a single undo transaction (all-or-nothing). Pure functions, so they are unit-tested.
import type { Clip, Session, Track } from "../bridge/types";

export type BatchStep = { method: string; params: Record<string, unknown> };
export type BatchRequest = { method: string; params: Record<string, unknown> } | null;

type Located = { clip: Clip; track: Track; trackIndex: number };

/** Selected clips in arrangement order: by track (top to bottom), then by start. */
export function selectedClips(session: Session | null, ids: string[]): Located[] {
  if (!session) return [];
  const wanted = new Set(ids);
  const out: Located[] = [];
  session.tracks.forEach((track, trackIndex) => {
    for (const clip of track.clips) if (wanted.has(clip.id)) out.push({ clip, track, trackIndex });
  });
  return out.sort((a, b) => a.trackIndex - b.trackIndex || a.clip.startBeat - b.clip.startBeat);
}

const batch = (steps: BatchStep[]): BatchRequest => steps.length ? { method: "batch.apply", params: { steps } } : null;
const clamp = (value: number, low: number, high: number) => Math.min(high, Math.max(low, value));
const editable = (c: Located) => !c.clip.patternId && !c.clip.patternInstanceId && !c.track.frozen;

/** Split every selected clip that the beat falls inside (one host command, one undo step). */
export function splitAt(clips: Located[], beat: number): BatchRequest {
  const inside = clips.filter((c) => editable(c) && beat > c.clip.startBeat + 1e-6 && beat < c.clip.startBeat + c.clip.lengthBeats - 1e-6);
  return inside.length ? { method: "clip.split", params: { clipIds: inside.map((c) => c.clip.id), beat } } : null;
}

export function setMuted(clips: Located[], muted: boolean): BatchRequest {
  return batch(clips.filter((c) => c.clip.muted !== muted).map((c) => ({ method: "clip.mute", params: { clipId: c.clip.id, enabled: muted } })));
}

/** Relative clip gain for audio clips, kept inside the host's -100..+12 dB range. */
export function offsetGain(clips: Located[], deltaDb: number): BatchRequest {
  return batch(clips.filter((c) => c.clip.type === "audio").map((c) => ({
    method: "clip.audio_set", params: { clipId: c.clip.id, gainDb: Math.round(clamp((c.clip.gainDb ?? 0) + deltaDb, -100, 12) * 100) / 100 },
  })));
}

/** The same fade-in / fade-out lengths on every audio clip; each is shortened so the two never overlap. */
export function setFades(clips: Located[], fadeInMs: number | undefined, fadeOutMs: number | undefined, bpm: number): BatchRequest {
  const steps: BatchStep[] = [];
  for (const c of clips.filter((x) => x.clip.type === "audio")) {
    const clipMs = c.clip.lengthBeats * 60000 / Math.max(1, bpm);
    const params: Record<string, unknown> = { clipId: c.clip.id };
    let fin = fadeInMs, fout = fadeOutMs;
    if (fin !== undefined && fout !== undefined && fin + fout > clipMs) { const k = clipMs / (fin + fout); fin *= k; fout *= k; }
    if (fin !== undefined && c.clip.fadeInEditable !== false) params.fadeInMs = Math.max(0, Math.min(fin, clipMs - (fout ?? c.clip.fadeOutMs ?? 0)));
    if (fout !== undefined && c.clip.fadeOutEditable !== false) params.fadeOutMs = Math.max(0, Math.min(fout, clipMs - (fin ?? c.clip.fadeInMs ?? 0)));
    if (Object.keys(params).length > 1) steps.push({ method: "clip.audio_set", params });
  }
  return batch(steps);
}

/** Transpose audio clips (pitch shift, kept within ±24) and MIDI clips (every note) together, in one undo step. */
export function transpose(clips: Located[], semitones: number): BatchRequest {
  const steps: BatchStep[] = clips.filter((c) => c.clip.type === "audio" && editable(c)).map((c) => ({
    method: "clip.audio_set", params: { clipId: c.clip.id, transpose: clamp((c.clip.transpose ?? 0) + semitones, -24, 24) },
  }));
  const midi = clips.filter((c) => c.clip.type === "midi" && editable(c) && !c.clip.player && !c.clip.drumPatternId);
  if (midi.length) steps.push({ method: "midi.logical", params: {
    targets: midi.map((c) => ({ clipId: c.clip.id })), mode: "transform", conditions: [],
    actions: [{ property: "pitch", op: "add", value: semitones }],
  } });
  return batch(steps);
}

export function normalize(clips: Located[], targetDb = -1): BatchRequest {
  return batch(clips.filter((c) => c.clip.type === "audio" && editable(c)).map((c) => ({ method: "clip.normalize", params: { clipId: c.clip.id, targetDb } })));
}

/** "Base 1", "Base 2"… in arrangement order (top track first, then left to right). */
export function renameSeries(clips: Located[], base: string): BatchRequest {
  const name = base.trim().slice(0, 120);
  if (!name) return null;
  return batch(clips.map((c, i) => ({ method: "clip.rename", params: { clipId: c.clip.id, name: clips.length > 1 ? `${name} ${i + 1}` : name } })));
}

// ---------------- tracks ----------------
/** Selected tracks in mixer order. */
export function selectedTracks(session: Session | null, ids: string[]): Track[] {
  if (!session) return [];
  const wanted = new Set(ids);
  return session.tracks.filter((t) => wanted.has(t.id));
}

export function renameTracks(tracks: Track[], base: string): BatchRequest {
  const name = base.trim().slice(0, 120);
  if (!name) return null;
  return batch(tracks.map((t, i) => ({ method: "track.rename", params: { trackId: t.id, name: tracks.length > 1 ? `${name} ${i + 1}` : name } })));
}

/** Move every selected fader by the same dB amount, as when dragging one of a selected group. */
export function offsetTrackGain(tracks: Track[], deltaDb: number): BatchRequest {
  return batch(tracks.filter((t) => !t.gainAutomated).map((t) => ({
    method: "track.gain", params: { trackId: t.id, db: Math.round(clamp(t.gainDb + deltaDb, -100, 12) * 100) / 100 },
  })));
}

export function deleteTracks(tracks: Track[]): BatchRequest {
  return batch(tracks.map((t) => ({ method: "track.delete", params: { trackId: t.id } })));
}

export function duplicateTracks(tracks: Track[]): BatchRequest {
  return batch(tracks.map((t) => ({ method: "track.duplicate", params: { trackId: t.id } })));
}

export function colorTracks(tracks: Track[], color: string): BatchRequest {
  return tracks.length ? { method: "track.color_batch", params: { tracks: tracks.map((t) => ({ trackId: t.id, color })) } } : null;
}
