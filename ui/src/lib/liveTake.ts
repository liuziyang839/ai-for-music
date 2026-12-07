// The take being recorded, built from the meters stream (Logic / Cubase draw a take as it grows):
// - every armed track reports its input peak each meter frame (also while stopped: the input meter);
// - while recording the host adds where the capture started and the notes played so far.
// Audio peaks are kept against the playhead beat they arrived at, so the arranger draws a waveform that grows
// with the take; the recorded clip replaces it once the host stores the take.
import type { Meters } from "../bridge/types";

export type LiveNote = [pitch: number, startBeat: number, endBeat: number | null, velocity: number];
export type LiveTake = {
  startBeat: number;
  /** Per track, flat [beat, peak, beat, peak, ...] in arrival order. */
  peaks: Map<string, number[]>;
  notes: Record<string, LiveNote[]>;
  /** Furthest beat reached, for the region's right edge (cycle recording wraps the playhead). */
  endBeat: number;
};

let take: LiveTake | null = null;
/** Per armed track: current peak, the peak held for 1.5 s, and a latched clip flag (an over at or above −0.1 dBFS
 *  stays lit until the user clears it, like an interface's clip LED or Logic's red peak readout). */
const inputs = new Map<string, { peak: number; hold: number; at: number; clip: boolean }>();
const CLIP = 0.989;
/** Peaks per track kept in a take (about 30 a second: 20 minutes). */
const MAX_POINTS = 36000;

export function feedLiveTake(m: Meters, positionBeats: number, now = performance.now()) {
  const rec = m.recording;
  for (const [id, peak] of Object.entries(rec?.inputs ?? {})) {
    const last = inputs.get(id);
    const hold = !last || peak >= last.hold || now - last.at > 1500 ? peak : last.hold;
    inputs.set(id, { peak, hold, at: peak >= (last?.hold ?? 0) || now - (last?.at ?? 0) > 1500 ? now : last!.at,
      clip: (last?.clip ?? false) || peak >= CLIP });
  }
  for (const id of [...inputs.keys()]) if (!rec?.inputs || !(id in rec.inputs)) inputs.delete(id);
  if (rec?.startBeat === undefined) { take = null; return; }
  if (!take || Math.abs(take.startBeat - rec.startBeat) > 1e-6) take = { startBeat: rec.startBeat, peaks: new Map(), notes: {}, endBeat: rec.startBeat };
  if (positionBeats >= take.startBeat) {
    take.endBeat = Math.max(take.endBeat, positionBeats);
    for (const [id, peak] of Object.entries(rec.inputs ?? {})) {
      let list = take.peaks.get(id);
      if (!list) take.peaks.set(id, list = []);
      list.push(positionBeats, peak);
      if (list.length > MAX_POINTS * 2) list.splice(0, list.length - MAX_POINTS * 2);
    }
  }
  take.notes = rec.notes ?? {};
}

export const liveTake = () => take;
/** Current input peak (0..1) and the held peak of the last 1.5 s for an armed track, or null when not armed. */
export const inputLevel = (trackId: string) => inputs.get(trackId) ?? null;
/** Clears a track's clip light (click on it). */
export function resetInputClip(trackId: string) { const entry = inputs.get(trackId); if (entry) entry.clip = false; }
/** dBFS text for a 0..1 peak. */
export const peakDb = (peak: number) => peak > 1e-5 ? `${(20 * Math.log10(peak)).toFixed(1)}` : "-∞";
