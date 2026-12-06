// The physical model's laws (src/PhysModDSP.h), for the panel's screens: the string's loop (loss filter, loop gain,
// each harmonic's T60), the ideal pluck and the pick, the struck materials' modes with the half-sine mallet and the
// strike position, and the body resonances.
import { PHYSMOD_BODY, PHYSMOD_MATERIALS } from "../../bridge/physmodSpecs";

export const RATE = 48000;
export type Settings = { model: number; material: number; decay: number; damping: number; hardness: number; position: number; body: number;
  release: number; velocity: number; tone: number; tune: number };
export const hz = (note: number, cents = 0) => 440 * 2 ** ((note - 69) / 12 + cents / 1200);
/** T60 at a note: quoted at middle C, halving every two octaves up. */
export const t60At = (seconds: number, note: number) => seconds * 2 ** (-(note - 60) / 24);

/** |H(w)| of the string's loss filter H(z) = (1 - S) + S z^-1, S = damping / 200. */
export const lossMagnitude = (S: number, w: number) => Math.sqrt((1 - S) ** 2 + S * S + 2 * S * (1 - S) * Math.cos(w));
/** Loop gain g = min(0.99999, rho / |H(w0)|), rho = 10^(-3 / (T60 f0)). */
export function loopGain(f0: number, t60: number, damping: number, rate = RATE) {
  const S = damping / 200, rho = 10 ** (-3 / (t60 * f0));
  return Math.min(.99999, rho / lossMagnitude(S, 2 * Math.PI * f0 / rate));
}
/** T60 of the string's harmonic k: -3 / (f0 log10(g |H(k w0)|)). */
export function stringT60(f0: number, k: number, t60: number, damping: number, rate = RATE) {
  const g = loopGain(f0, t60, damping, rate), S = damping / 200;
  const perPeriod = g * lossMagnitude(S, 2 * Math.PI * k * f0 / rate);
  return perPeriod >= 1 ? Infinity : -3 / (f0 * Math.log10(perPeriod));
}
/** The ideal pluck's harmonic k: |sin(k pi beta)| / k^2. */
export const pluckLevel = (k: number, beta: number) => Math.abs(Math.sin(k * Math.PI * beta)) / (k * k);
/** Effective hardness: hardness (0..1) * (0.6 + 0.4 v). */
export const effectiveHardness = (hardness: number, velocity = 1) => hardness / 100 * (.6 + .4 * velocity);
/** The pick: a zero-phase one-pole low-pass at f0 * 2^(8 he) (none once it passes 0.45 fs). */
export function pickLowpass(f: number, f0: number, he: number, rate = RATE) {
  const fc = Math.min(.45 * rate, f0 * 2 ** (8 * he));
  if (fc >= .449 * rate) return 1;
  const a = Math.exp(-2 * Math.PI * fc / rate), w = 2 * Math.PI * f / rate;
  return (1 - a) ** 2 / ((1 - a * Math.cos(w)) ** 2 + (a * Math.sin(w)) ** 2);
}
/** Mallet contact time (s): 0.5 + 7.5 (1 - he) ms. */
export const contactTime = (he: number) => (.5 + 7.5 * (1 - he)) * .001;
/** |F(f)| / F(0) of a half-sine force of length tau: |cos(pi f tau) / (1 - 4 f^2 tau^2)|. */
export function malletSpectrum(f: number, tau: number) {
  const x = 2 * f * tau;
  if (Math.abs(1 - x * x) < 1e-9) return Math.PI / 4;
  return Math.abs(Math.cos(Math.PI * f * tau) / (1 - x * x));
}
/** Strike-position weight of mode k (1-based): |sin(pi k p)|. */
export const modeWeight = (k: number, p: number) => Math.abs(Math.sin(Math.PI * k * p));

export type Partial = { hz: number; level: number; t60: number; ratio: number };
/** The partials a note sounds with (levels relative to the loudest, T60 in s), up to 16 harmonics or the material's modes. */
export function partials(s: Settings, note: number, rate = RATE): Partial[] {
  const f0 = hz(note, s.tune), t60 = t60At(s.decay, note), he = effectiveHardness(s.hardness);
  const result: Partial[] = [];
  if (s.model < .5) {
    const beta = s.position / 100;
    const base = pluckLevel(1, beta) * pickLowpass(f0, f0, he, rate);
    for (let k = 1; k <= 16 && k * f0 < .45 * rate; k++)
      result.push({ hz: k * f0, ratio: k, level: pluckLevel(k, beta) * pickLowpass(k * f0, f0, he, rate) / Math.max(1e-12, base),
        t60: stringT60(f0, k, t60, s.damping, rate) });
  } else {
    const modes = PHYSMOD_MATERIALS[Math.round(s.material)]?.modes ?? PHYSMOD_MATERIALS[0].modes;
    const tau = contactTime(he), alpha = 2 * s.damping / 100;
    modes.forEach(([ratio, level], index) => {
      const f = ratio * f0;
      if (f >= .45 * rate) return;
      result.push({ hz: f, ratio, level: level * modeWeight(index + 1, s.position / 100) * malletSpectrum(f, tau), t60: t60 * ratio ** -alpha });
    });
  }
  const top = Math.max(1e-12, ...result.map((p) => p.level));
  return result.map((p) => ({ ...p, level: p.level / top }));
}
/** The body's gain at f (body 0..1): |1 + body * sum(w_i BP_i(f))| with TPT band-passes. */
export function bodyGain(f: number, amount: number, rate = RATE) {
  let re = 1, im = 0;
  for (const [fc, q, weight] of PHYSMOD_BODY) {
    const k = 1 / q, g = Math.tan(Math.PI * fc / rate), s = Math.tan(Math.PI * f / rate) / g;   // s = j * this
    // k s j / (1 - s^2 + k s j)
    const dr = 1 - s * s, di = k * s, nr = 0, ni = k * s, den = dr * dr + di * di;
    re += amount * weight * (nr * dr + ni * di) / den;
    im += amount * weight * (ni * dr - nr * di) / den;
  }
  return Math.hypot(re, im);
}
/** The string's starting shape (n points, 0..1 along it): the pluck triangle rounded by the pick. */
export function pluckShape(beta: number, he: number, n = 128) {
  const shape = Array.from({ length: n }, (_, i) => { const u = (i + .5) / n; return u < beta ? u / beta : (1 - u) / (1 - beta); });
  const a = Math.exp(-2 * Math.PI * Math.min(.45 * n, 2 ** (8 * he)) / n);   // the pick's low-pass, at the string's own scale
  for (let pass = 0; pass < 2; pass++) {
    let state = shape[pass === 0 ? 0 : n - 1];
    for (let k = 0; k < n; k++) { const i = pass === 0 ? k : n - 1 - k; state = (1 - a) * shape[i] + a * state; shape[i] = state; }
  }
  const top = Math.max(...shape.map(Math.abs));
  return shape.map((v) => v / top);
}
