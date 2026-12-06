// The electric piano's laws (src/EPianoDSP.h), for the panel's screens: the pickup's field and response, one steady
// cycle of the output and its harmonics, and the decay times across the keyboard.
export type EPianoModel = 0 | 1;   // 0 tine (electromagnetic, Lorentzian field), 1 reed (electrostatic, 1 / (1 - y))
export const LORENTZ_SLOPE_MAX = 3 * Math.sqrt(3) / 8;
const REED_KNEE = .8, REED_SPAN = .15;

/** Rest offset of the tine or reed from the pickup: tine 1.2 * voicing, reed 0.4 * voicing (voicing in %). */
export const restOf = (model: EPianoModel, voicing: number) => (model === 1 ? .4 : 1.2) * voicing / 100;
/** Swing at full hammer: tine 0.02 + 1.48 * bark, reed 0.02 + 0.78 * bark (bark in %). */
export const swingOf = (model: EPianoModel, bark: number) => model === 1 ? .02 + .78 * bark / 100 : .02 + 1.48 * bark / 100;
/** The reed's approach to the plate is soft-limited at 0.95. */
export function reedLimit(y: number): [number, number] {
  if (y <= REED_KNEE) return [y, 1];
  const t = Math.tanh((y - REED_KNEE) / REED_SPAN);
  return [REED_KNEE + REED_SPAN * t, 1 - t * t];
}
/** The pickup's field (flux / capacitance) at displacement y: tine 1 / (1 + y^2), reed 1 / (1 - y) (limited). */
export function field(model: EPianoModel, y: number) {
  if (model === 0) return 1 / (1 + y * y);
  return 1 / (1 - reedLimit(y)[0]);
}
/** |d field / dy|: the pickup's sensitivity at y. */
export function slope(model: EPianoModel, y: number) {
  if (model === 0) { const q = 1 + y * y; return 2 * y / (q * q); }
  const [limited, d] = reedLimit(y);
  return d / ((1 - limited) * (1 - limited));
}
/** Hammer factor h = v^sensitivity (v 0..1). */
export const hammerOf = (velocity: number, sensitivity: number) => sensitivity <= 0 ? 1 : Math.max(0, velocity) ** sensitivity;

/** One steady period of the output for the fundamental (the bell gone), n points: out(theta) as the engine computes it. */
export function cycle(model: EPianoModel, voicing: number, bark: number, hammer: number, n = 256) {
  const rest = restOf(model, voicing), swingMax = swingOf(model, bark), swing = swingMax * hammer;
  const normal = (model === 1 ? (1 - rest) ** 2 : 1 / LORENTZ_SLOPE_MAX) / swingMax;
  const out: number[] = [];
  for (let i = 0; i < n; i++) {
    const theta = 2 * Math.PI * i / n;
    const y = rest + swing * Math.sin(theta);
    out.push(slope(model, y) * swing * Math.cos(theta) * normal);
  }
  return out;
}
/** Harmonic amplitudes 1..count of a periodic cycle (DFT). */
export function harmonics(samples: number[], count = 8) {
  const n = samples.length, result: number[] = [];
  for (let k = 1; k <= count; k++) {
    let re = 0, im = 0;
    for (let i = 0; i < n; i++) { const a = 2 * Math.PI * k * i / n; re += samples[i] * Math.cos(a); im -= samples[i] * Math.sin(a); }
    result.push(2 * Math.hypot(re, im) / n);
  }
  return result;
}
/** T60 (seconds) of a note: the value at middle C, halving every two octaves up. */
export const t60At = (atMiddleC: number, note: number) => atMiddleC * 2 ** (-(note - 60) / 24);
export const hz = (note: number, cents = 0) => 440 * 2 ** ((note - 69) / 12 + cents / 1200);
