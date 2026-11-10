import type { Clip, Note } from "../bridge/types";

const thumbnails = new WeakMap<Clip, readonly Note[]>();
/** Editing data stays lossless; the overview draws a bounded, cached sample. */
export function midiThumbnail(clip: Clip): readonly Note[] {
  const cached = thumbnails.get(clip);
  if (cached) return cached;
  const notes = clip.notes ?? [];
  const sample = notes.length <= 128 ? notes : Array.from({ length: 128 }, (_, i) => notes[Math.floor(i * notes.length / 128)]);
  thumbnails.set(clip, sample);
  return sample;
}
