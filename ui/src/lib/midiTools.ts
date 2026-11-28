import type { Clip, MidiScale, Note, Session } from "../bridge/types";

export const SCALES: Record<string, [string, number[]]> = {
  off: ["无音阶", []], major: ["大调", [0, 2, 4, 5, 7, 9, 11]], minor: ["自然小调", [0, 2, 3, 5, 7, 8, 10]],
  dorian: ["多利亚", [0, 2, 3, 5, 7, 9, 10]], phrygian: ["弗里几亚", [0, 1, 3, 5, 7, 8, 10]], lydian: ["利底亚", [0, 2, 4, 6, 7, 9, 11]],
  mixolydian: ["混合利底亚", [0, 2, 4, 5, 7, 9, 10]], locrian: ["洛克里亚", [0, 1, 3, 5, 6, 8, 10]],
  harmonic: ["和声小调", [0, 2, 3, 5, 7, 8, 11]], melodic: ["旋律小调", [0, 2, 3, 5, 7, 9, 11]],
  pentaMajor: ["大调五声", [0, 2, 4, 7, 9]], pentaMinor: ["小调五声", [0, 3, 5, 7, 10]], blues: ["布鲁斯", [0, 3, 5, 6, 7, 10]],
};
export const ROOTS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
export const defaultScale: MidiScale = { root: 9, mode: "off", fold: false, snap: false };
export function effectiveScale(session: Session | null | undefined, clip: Clip): MidiScale {
  return clip.scale && !clip.scale.inherited ? clip.scale : session?.midiEditor ?? defaultScale;
}
export function inScale(pitch: number, scale: MidiScale) {
  const intervals = SCALES[scale.mode]?.[1] ?? [];
  return !intervals.length || intervals.includes((pitch - scale.root + 120) % 12);
}
export function scalePitches(scale: MidiScale) {
  return Array.from({ length: 128 }, (_, n) => n).filter(n => inScale(n, scale));
}
export function snapPitch(pitch: number, scale: MidiScale) {
  return scalePitches(scale).reduce((best, n) => Math.abs(n - pitch) < Math.abs(best - pitch) ? n : best);
}
export function movePitch(pitch: number, delta: number, scale: MidiScale) {
  if (!scale.snap || !delta) return Math.max(0, Math.min(127, pitch + delta));
  if (Math.abs(delta) === 12) return snapPitch(Math.max(0, Math.min(127, pitch + delta)), scale);
  const pitches = scalePitches(scale);
  const next = delta > 0 ? pitches.filter(n => n > pitch) : pitches.filter(n => n < pitch).reverse();
  return next[Math.min(Math.abs(delta), next.length) - 1] ?? pitch;
}
export function pitchRows(scale: MidiScale) {
  return (scale.fold ? scalePitches(scale) : Array.from({ length: 128 }, (_, n) => n)).reverse();
}

export interface ReferenceNote extends Note { clipId: string; trackId: string; color: string; editable: false }
export function referenceNotes(session: Session | null, current: Clip, trackId: string, openedClipIds: string[]): ReferenceNote[] {
  const settings = session?.midiEditor;
  const notes: ReferenceNote[] = [];
  for (const track of session?.tracks ?? []) for (const clip of track.clips) {
    if (clip.id === current.id || clip.type !== "midi") continue;
    const opened = openedClipIds.includes(clip.id);
    const reference = settings?.referenceMode === "selected" ? settings.referenceTrackIds.includes(track.id)
      : settings?.referenceMode !== "off" && track.id !== trackId;
    if (!opened && !reference) continue;
    const shift = clip.startBeat - current.startBeat;
    const from = Math.max(0, -shift), to = Math.min(clip.lengthBeats, current.lengthBeats - shift);
    if (to <= from) continue;
    const add = (note: Note, onset = note.startBeat, duration = note.lengthBeats) => {
      const start = Math.max(0, shift, shift + onset);
      const end = Math.min(current.lengthBeats, shift + onset + duration, shift + clip.lengthBeats);
      if (end > start) notes.push({ ...note, startBeat: start, lengthBeats: end - start, muted: clip.muted || note.muted,
        clipId: clip.id, trackId: track.id, color: track.color, editable: false });
    };
    if (clip.looped && clip.sourceNotes && (clip.loopLengthBeats ?? 0) > 0) {
      const loop = clip.loopLengthBeats!, loopStart = clip.loopStartBeat ?? 0;
      for (const note of clip.sourceNotes) {
        const onset = Math.max(0, note.startBeat - loopStart);
        const end = Math.min(loop, note.startBeat + note.lengthBeats - loopStart);
        if (end <= onset) continue;
        const firstCycle = Math.max(0, Math.floor((from + clip.offsetBeats - end) / loop));
        const lastCycle = Math.ceil((to + clip.offsetBeats - onset) / loop);
        for (let cycle = firstCycle; cycle < lastCycle; cycle++) add(note, cycle * loop + onset - clip.offsetBeats, end - onset);
      }
    } else for (const note of clip.referenceNotes ?? clip.notes ?? []) {
      add(note);
    }
  }
  return notes;
}

/** A note as it sounds inside its clip (clip-local beats), with its index in clip.notes when it maps 1:1 (-1 for loop repeats). */
export interface PlacedNote extends Note { index: number; sourceIndex?: number }

/** Every note a MIDI clip plays, in clip-local beats within [0, lengthBeats): loops unrolled, notes cut at the clip end. */
export function clipPlayedNotes(clip: Clip): PlacedNote[] {
  const out: PlacedNote[] = [];
  const len = clip.lengthBeats;
  if (clip.looped && clip.sourceNotes && (clip.loopLengthBeats ?? 0) > 0) {
    const loop = clip.loopLengthBeats!, loopStart = clip.loopStartBeat ?? 0, offset = clip.offsetBeats ?? 0;
    for (const [sourceIndex, note] of clip.sourceNotes.entries()) {
      const onset = Math.max(0, note.startBeat - loopStart);
      const end = Math.min(loop, note.startBeat + note.lengthBeats - loopStart);
      if (end <= onset) continue;
      const first = Math.max(0, Math.floor((offset - end) / loop)), last = Math.ceil((len + offset - onset) / loop);
      for (let cycle = first; cycle < last; cycle++) {
        const s = cycle * loop + onset - offset, e = Math.min(len, s + end - onset);
        if (e > Math.max(0, s)) out.push({ ...note, startBeat: Math.max(0, s), lengthBeats: e - Math.max(0, s), index: -1, sourceIndex });
      }
    }
    return out;
  }
  (clip.notes ?? []).forEach((note, index) => {
    const e = Math.min(len, note.startBeat + note.lengthBeats);
    if (note.startBeat < len && e > note.startBeat) out.push({ ...note, lengthBeats: e - note.startBeat, index });
  });
  return out;
}
