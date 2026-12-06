// Chord recognition from MIDI notes, for parts that follow the project's chords when the chords arrived as a
// chord MIDI clip rather than on the chord track. Segments at note changes (on a grid), weighs each pitch class by
// how long it sounds in the segment, and picks the chord template that explains the most sound with the fewest
// missing or foreign tones. The lowest note becomes a slash bass when it is a chord tone other than the root.
import type { Note } from "../bridge/types";
import { QUALITIES } from "./chordPads";

export type DetectedChord = { startBeat: number; endBeat: number; root: number; quality: string; bass: number | null };

/** Qualities worth recognising from a voicing (the ninths are left to the sevenths and add9). */
const CANDIDATES = ["major", "minor", "diminished", "augmented", "sus2", "sus4", "sixth", "minor6", "dominant7", "major7", "minor7",
  "half_diminished7", "diminished7", "minor_major7", "add9"];
/** Slight preference for the plain chords when two explain the notes equally well. */
const SIMPLE: Record<string, number> = { major: .12, minor: .12, dominant7: .05, minor7: .05, major7: .04, power: -.2, augmented: -.05, diminished: -.02 };

function name(weights: number[], lowest: number) {
  const total = weights.reduce((a, b) => a + b, 0);
  if (total <= 0) return null;
  const present = weights.map((w) => w / total);
  let best: { root: number; quality: string; score: number } | null = null;
  for (const quality of CANDIDATES) {
    const steps = [...new Set(QUALITIES[quality].steps.map((s) => s % 12))];
    for (let root = 0; root < 12; root++) {
      const tones = steps.map((s) => (root + s) % 12);
      const covered = tones.reduce((a, pc) => a + present[pc], 0);
      const missing = tones.filter((pc) => present[pc] < .02).length;
      // A missing fifth is common in voicings; a missing third or seventh is not.
      const missingFifthOnly = missing === 1 && present[(root + 7) % 12] < .02 && steps.includes(7);
      const score = covered - (missingFifthOnly ? .08 : missing * .35) + (lowest === root ? .1 : 0) + (SIMPLE[quality] ?? 0);
      if (!best || score > best.score + 1e-9) best = { root, quality, score };
    }
  }
  return best;
}

/**
 * Chords of a MIDI part. `notes` are relative to the clip; `clipStart` places the result on the timeline.
 * Walks the part in `step`-beat windows and keeps adding windows to the current chord while their sound fits it;
 * a window whose notes are mostly foreign to the current chord starts the next one. So arpeggios and broken
 * chords, where any short slice holds only a note or two, still read as the chord they outline.
 * Chords shorter than `minBeats` fold into the one before.
 */
export function detectChords(notes: Note[], clipStart = 0, o: { step?: number; minBeats?: number } = {}): DetectedChord[] {
  const step = o.step ?? 1, minBeats = o.minBeats ?? 1;
  if (!notes.length) return [];
  const first = Math.floor(Math.min(...notes.map((n) => n.startBeat)) / step) * step;
  const last = Math.max(...notes.map((n) => n.startBeat + n.lengthBeats));
  const windowOf = (a: number, b: number) => {
    const weights = new Array<number>(12).fill(0);
    let lowest = Infinity;
    for (const n of notes) {
      const overlap = Math.min(b, n.startBeat + n.lengthBeats) - Math.max(a, n.startBeat);
      if (overlap <= 1e-6) continue;
      // Notes struck in the window count fully; notes still ringing from before count for less.
      const struck = n.startBeat >= a - 1e-6 ? 1 : .5;
      weights[((n.pitch % 12) + 12) % 12] += overlap * struck * (n.velocity ?? 100) / 100;
      if (n.startBeat >= a - 1e-6 || overlap > (b - a) * .5) lowest = Math.min(lowest, n.pitch);
    }
    return { weights, lowest };
  };
  type Seg = { a: number; b: number; weights: number[]; lowest: number };
  const segs: Seg[] = [];
  for (let a = first; a < last - 1e-9; a += step) {
    const w = windowOf(a, a + step);
    const total = w.weights.reduce((x, y) => x + y, 0);
    const cur = segs[segs.length - 1];
    if (total <= 0) { if (cur) cur.b = a + step; continue; }
    if (cur) {
      // A chord heard for one window only (a bass note on the downbeat, the first notes of an arpeggio) is judged
      // together with this window, so its first slice cannot fix the wrong chord.
      const young = cur.b - cur.a <= step + 1e-9;
      const basis = young ? cur.weights.map((v, pc) => v + w.weights[pc]) : cur.weights;
      const chord = name(basis, ((Math.min(cur.lowest, w.lowest) % 12) + 12) % 12);
      const tones = chord ? QUALITIES[chord.quality].steps.map((x) => (chord.root + x) % 12) : [];
      const share = (ws: number[]) => { const t = ws.reduce((x, y) => x + y, 0); return t ? ws.reduce((x, v, pc) => x + (tones.includes(pc) ? 0 : v), 0) / t : 0; };
      const foreign = share(w.weights);
      if (foreign <= .3 && (!young || share(cur.weights) <= .3)) {
        cur.b = a + step;
        w.weights.forEach((v, pc) => { cur.weights[pc] += v; });
        cur.lowest = young ? Math.min(cur.lowest, w.lowest) : cur.lowest;
        continue;
      }
    }
    segs.push({ a, b: a + step, weights: [...w.weights], lowest: w.lowest });
  }
  const out: DetectedChord[] = [];
  for (const seg of segs) {
    if (seg.weights.filter((v) => v > 0).length < 2) { const prev = out[out.length - 1]; if (prev) prev.endBeat = clipStart + seg.b; continue; }
    const low = ((seg.lowest % 12) + 12) % 12;
    const chord = name(seg.weights, low);
    if (!chord) continue;
    const tones = QUALITIES[chord.quality].steps.map((x) => (chord.root + x) % 12);
    const bass = Number.isFinite(seg.lowest) && low !== chord.root && tones.includes(low) ? low : null;
    const prev = out[out.length - 1];
    const start = clipStart + seg.a, end = clipStart + Math.min(seg.b, Math.ceil(last / step - .05) * step);
    if (prev && prev.root === chord.root && prev.quality === chord.quality && prev.bass === bass) prev.endBeat = end;
    else if (prev && end - start < minBeats - 1e-9) prev.endBeat = end;
    else out.push({ startBeat: start, endBeat: end, root: chord.root, quality: chord.quality, bass });
  }
  return out;
}

/** How chord-like a MIDI part is: the share of its sounding time with three or more notes together. */
export function chordiness(notes: Note[]): number {
  if (!notes.length) return 0;
  const edges = [...new Set(notes.flatMap((n) => [n.startBeat, n.startBeat + n.lengthBeats]))].sort((a, b) => a - b);
  let sounding = 0, chordal = 0;
  for (let i = 0; i + 1 < edges.length; i++) {
    const a = edges[i], b = edges[i + 1], mid = (a + b) / 2;
    const count = notes.filter((n) => n.startBeat <= mid && n.startBeat + n.lengthBeats > mid).length;
    if (count) sounding += b - a;
    if (count >= 3) chordal += b - a;
  }
  return sounding ? chordal / sounding : 0;
}
