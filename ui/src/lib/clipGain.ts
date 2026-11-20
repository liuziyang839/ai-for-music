// Clip gain envelope (Pro Tools / Cubase clip gain): points in clip-local beats and dB, linear in dB between points.
export type GainPoint = { beatInClip: number; gainDb: number };
export const GAIN_MIN = -36, GAIN_MAX = 12;

export const dbToY = (db: number, top: number, height: number) =>
  top + (1 - (Math.max(GAIN_MIN, Math.min(GAIN_MAX, db)) - GAIN_MIN) / (GAIN_MAX - GAIN_MIN)) * height;
export const yToDb = (y: number, top: number, height: number) =>
  Math.round((GAIN_MIN + (1 - Math.max(0, Math.min(1, (y - top) / height))) * (GAIN_MAX - GAIN_MIN)) * 10) / 10;

/** Envelope value at a clip-local beat (holds the first/last value outside the points). */
export function gainAt(points: GainPoint[], beat: number): number {
  if (!points.length) return 0;
  if (beat <= points[0].beatInClip) return points[0].gainDb;
  for (let i = 1; i < points.length; i++) {
    const a = points[i - 1], b = points[i];
    if (beat <= b.beatInClip) return b.beatInClip === a.beatInClip ? b.gainDb : a.gainDb + (b.gainDb - a.gainDb) * (beat - a.beatInClip) / (b.beatInClip - a.beatInClip);
  }
  return points[points.length - 1].gainDb;
}

/** Adds a point, or moves the one at `index`; keeps points sorted with unique beats inside 0..length. */
export function placePoint(points: GainPoint[], index: number, beat: number, db: number, length: number): { points: GainPoint[]; index: number } {
  const b = Math.max(0, Math.min(length, beat));
  const point = { beatInClip: b, gainDb: Math.max(-120, Math.min(48, db)) };
  const rest = points.filter((_, i) => i !== index && Math.abs(points[i].beatInClip - b) > 1e-6);
  const next = [...rest, point].sort((x, y) => x.beatInClip - y.beatInClip);
  return { points: next, index: next.indexOf(point) };
}
