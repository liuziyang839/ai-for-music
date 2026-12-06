// The granular engine's laws (src/GranularDSP.h), for the panel's screens: the Tukey grain window, grain timing and
// overlap normalisation, the read window on the source, playback rates and the sweep source's pitch.
import { GRANULAR_SWEEP_LOW, GRANULAR_SWEEP_RATIO } from "../../bridge/granularSpecs";

/** Tukey window at x in [0, 1] with taper fraction alpha (1 = Hann, 0 = rectangle). */
export function tukey(x: number, alpha: number) {
  if (x <= 0 || x >= 1) return 0;
  if (alpha <= 1e-9) return 1;
  const edge = alpha / 2;
  if (x < edge) return .5 * (1 - Math.cos(Math.PI * x / edge));
  if (x > 1 - edge) return .5 * (1 - Math.cos(Math.PI * (1 - x) / edge));
  return 1;
}
/** Grains overlapping at any moment on average: density (1/s) * size (s). */
export const overlap = (density: number, sizeMs: number) => density * sizeMs / 1000;
/** Each grain's gain: 1 / sqrt(max(1, density * size)). */
export const grainGain = (density: number, sizeMs: number) => 1 / Math.sqrt(Math.max(1, overlap(density, sizeMs)));
/** The interval range with jitter (fraction of 1 / density): [1 - j/2, 1 + j/2]. */
export const intervalRange = (density: number, jitter: number) => [(1 - jitter / 200) / density, (1 + jitter / 200) / density] as const;
/** Read centre (0..1) after t seconds: position + scan * t, wrapped. */
export const readCentre = (position: number, scan: number, t: number) => { const c = position / 100 + scan / 100 * t; return c - Math.floor(c); };
/** Playback rate for a note: 2^((note - 60 + pitch) / 12); detune spans +-detune / 2 cents around it. */
export const playbackRate = (note: number, pitch: number, cents = 0) => 2 ** ((note - 60 + pitch) / 12 + cents / 1200);
/** The sweep source's frequency at position u: 130.81 * 8^u Hz. */
export const sweepHz = (u: number) => GRANULAR_SWEEP_LOW * GRANULAR_SWEEP_RATIO ** u;
/** Grain start times in [0, seconds) without jitter: every 1 / density from 0. */
export const grainTimes = (density: number, seconds: number) => Array.from({ length: Math.ceil(seconds * density) }, (_, i) => i / density).filter((t) => t < seconds);
