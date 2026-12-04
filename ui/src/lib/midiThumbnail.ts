import type { Clip, Note } from "../bridge/types";

/** Most bars the overview draws for one clip. */
export const THUMBNAIL_MAX_BARS = 2048;

const thumbnails = new WeakMap<Clip, readonly Note[]>();

/**
 * Overview bars for a MIDI clip. Editing data stays lossless; the overview must stay cheap to draw, but it
 * must never drop notes (it used to sample 128 notes, so a dense clip showed only a few of them). Every
 * note is covered: when a clip has more notes than the budget, notes on the same pitch that start within
 * a small time quantum of the previous bar's end are merged into that bar, and the quantum doubles until
 * the result fits. At normal zoom the quantum is below a pixel, so the picture matches drawing every note.
 */
export function midiThumbnail(clip: Clip): readonly Note[] {
  const cached = thumbnails.get(clip);
  if (cached) return cached;
  const result = thumbnailBars(clip.notes ?? [], clip.lengthBeats);
  thumbnails.set(clip, result);
  return result;
}

export function thumbnailBars(notes: readonly Note[], lengthBeats: number, maxBars = THUMBNAIL_MAX_BARS): readonly Note[] {
  if (notes.length <= maxBars) return notes;
  const byPitch = new Map<number, Note[]>();
  for (const n of notes) {
    const row = byPitch.get(n.pitch);
    if (row) row.push(n); else byPitch.set(n.pitch, [n]);
  }
  for (const row of byPitch.values()) row.sort((a, b) => a.startBeat - b.startBeat);
  let quantum = Math.max(1 / 64, Math.max(lengthBeats, 1) / maxBars);
  for (;;) {
    const bars: Note[] = [];
    for (const row of byPitch.values()) {
      let current: Note | null = null;
      for (const n of row) {
        const end = n.startBeat + n.lengthBeats;
        if (current && n.startBeat <= current.startBeat + current.lengthBeats + quantum) {
          current.lengthBeats = Math.max(current.lengthBeats, end - current.startBeat);
          current.velocity = Math.max(current.velocity, n.velocity);
        } else {
          current = { ...n };
          bars.push(current);
        }
      }
    }
    if (bars.length <= maxBars || quantum > lengthBeats) return bars;
    quantum *= 2;
  }
}
