// Display maths for the afm_synth panel (and its browser preview). These follow
// the formulas in src/SynthDSP.cpp closely enough to draw; the host's own
// telemetry (oscillatorShapes, wavetable frames) is preferred when present.

const TAU = Math.PI * 2;
const basic = (shape: number, p: number) =>
  shape === 0 ? Math.sin(TAU * p) : shape === 1 ? (p < .25 ? 4 * p : p < .75 ? 2 - 4 * p : 4 * p - 4)
    : shape === 2 ? (p < .5 ? 2 * p : 2 * p - 2) : p < .5 ? 1 : -1;
const VOWELS = [[730, 1090, 2440, 1, .5, .25], [530, 1840, 2480, 1, .45, .3], [270, 2290, 3010, 1, .25, .2],
  [570, 840, 2410, 1, .6, .15], [300, 870, 2240, 1, .35, .1]];
const ORGAN = [[8, 0, 0, 0, 0, 0, 0], [8, 8, 0, 0, 0, 0, 0], [8, 8, 8, 0, 0, 0, 0], [8, 6, 8, 4, 0, 0, 0], [8, 8, 8, 8, 0, 0, 8], [8, 8, 8, 8, 8, 8, 8]];
const ORGAN_HARMONICS = [1, 2, 3, 4, 5, 6, 8];

/** Harmonic amplitudes (sine phase) for the additive tables, or null for time-domain tables. */
function harmonics(table: number, x: number): number[] | null {
  const count = 64, a = new Array(count + 1).fill(0);
  switch (table) {
    case 2: { const corner = 1.5 * 400 ** x; for (let h = 1; h <= count; h++) a[h] = 1 / h / Math.sqrt(1 + (h / corner) ** 4); return a; }
    case 3: { const n = 1 + x * 47; for (let h = 1; h <= Math.min(count, Math.floor(n) + 1); h++) a[h] = h <= Math.floor(n) ? 1 : n - Math.floor(n); return a; }
    case 4: { const top = 1023 ** x; for (let h = 1; h <= count; h += 2) if (h <= top + 2) a[h] = Math.min(1, (top + 2 - h) / 2) / h; return a; }
    case 5: {
      const s = x * 4, k = Math.min(3, Math.floor(s)), t = s - k;
      for (let h = 1; h <= count; h++) {
        let envelope = .015;
        for (let f = 0; f < 3; f++) {
          const centre = Math.exp(Math.log(VOWELS[k][f]) * (1 - t) + Math.log(VOWELS[k + 1][f]) * t);
          const gain = VOWELS[k][f + 3] * (1 - t) + VOWELS[k + 1][f + 3] * t;
          const d = (130 * h - centre) / ((60 + .06 * centre) * .5);
          envelope += gain / (1 + d * d);
        }
        a[h] = envelope / Math.sqrt(h);
      }
      return a;
    }
    case 6: {
      const s = x * 5, k = Math.min(4, Math.floor(s)), t = s - k;
      ORGAN_HARMONICS.forEach((h, b) => { const bar = ORGAN[k][b] * (1 - t) + ORGAN[k + 1][b] * t; if (bar > .01) a[h] += 10 ** (-3 * (8 - bar) / 20) * Math.min(1, bar); });
      return a;
    }
    case 9: { for (let h = 1; h <= count; h++) { const s = Math.sin(h * (.5 + 2.5 * x) + x * 3); a[h] = s * s / h ** .7; } return a; }
    default: return null;
  }
}

function timeDomain(table: number, x: number, p: number) {
  switch (table) {
    case 0: { const s = x * 3, k = Math.min(2, Math.floor(s)), t = s - k; return basic(k, p) * (1 - t) + basic(k + 1, p) * t; }
    case 1: return p < .5 - x * .47 ? 1 : -1;
    case 7: return Math.sin(TAU * p + x * 8 * Math.sin(TAU * p));
    case 8: { const v = p * (1 + x * 7); return 2 * (v - Math.floor(v)) - 1; }
    default: return 0;
  }
}

/** One cycle of a table frame at position x (0..1), peak-normalised. */
export function tableFrame(table: number, x: number, points: number): number[] {
  const a = harmonics(table, x);
  const out = Array.from({ length: points }, (_, i) => {
    const p = i / points;
    if (!a) return timeDomain(table, x, p);
    let sum = 0;
    for (let h = 1; h < a.length; h++) if (a[h]) sum += a[h] * Math.sin(TAU * h * p);
    return sum;
  });
  if (!a) { const mean = out.reduce((s, v) => s + v, 0) / points; out.forEach((v, i) => { out[i] = v - mean; }); }
  const peak = Math.max(1e-9, ...out.map(Math.abs));
  return out.map((v) => v / peak);
}

/** Current oscillator cycle with its warp applied (FM/RM use the oscillator's own sine, as the host display does). */
export function warpedShape(table: number, position: number, warp: number, amount: number, points: number): number[] {
  const fine = tableFrame(table, position, 512);
  const read = (p: number) => { const i = p * 512, k = Math.floor(i) % 512; return fine[k] + (i - Math.floor(i)) * (fine[(k + 1) % 512] - fine[k]); };
  return Array.from({ length: points }, (_, i) => {
    const phase = i / points, own = Math.sin(TAU * phase);
    let p = phase;
    if (warp === 1) { const v = p * (1 + amount * 7); p = v - Math.floor(v); }
    else if (warp === 2 || warp === 3) { const x = 2 * p - 1, k = 1 + amount * 4; const m = Math.abs(x) ** (warp === 2 ? 1 / k : k); p = Math.min(.99999, Math.max(0, ((x < 0 ? -m : m) + 1) / 2)); }
    else if (warp === 4) { const width = 1 - amount * .95; if (p >= width) return 0; p /= width; }
    else if (warp === 5) { const folded = p < .5 ? 2 * p : 2 - 2 * p; p = Math.min(.99999, p + (folded - p) * amount); }
    else if (warp === 7) { p += amount * own; p -= Math.floor(p); }
    let v = read(p);
    if (warp === 6 && amount > .001) { const levels = 2 ** (1 + (1 - amount) * 7); v = Math.round(v * levels) / levels; }
    if (warp === 8) v *= 1 + (own - 1) * amount;
    return v;
  });
}

export function lfoValue(shape: number, phase: number) {
  switch (shape) {
    case 0: return Math.sin(TAU * phase);
    case 1: return phase < .25 ? 4 * phase : phase < .75 ? 2 - 4 * phase : 4 * phase - 4;
    case 2: return 2 * phase - 1;
    case 3: return 1 - 2 * phase;
    case 4: return phase < .5 ? 1 : -1;
    case 5: return [.6, -.3, .9, -.8, .2, -.5, .7, -.1][Math.floor(phase * 8) % 8];
    default: { const k = Math.floor(phase * 4), t = phase * 4 - k, v = [.2, -.6, .8, -.3, .2]; return v[k] + (v[k + 1] - v[k]) * (.5 - .5 * Math.cos(Math.PI * t)); }
  }
}

export type CurvePoint = [x: number, y: number, bend?: number];
/** Value of a drawn LFO curve at x (0..1); mirrors LfoCurve::fromPoints in src/SynthDSP.cpp. */
export function curveValue(points: CurvePoint[], x: number) {
  if (!points.length) return 0;
  if (x <= points[0][0]) return points[0][1];
  if (x >= points[points.length - 1][0]) return points[points.length - 1][1];
  let k = 0;
  while (k + 1 < points.length && points[k + 1][0] <= x) k++;
  const [x0, y0, bend = 0] = points[k], [x1, y1] = points[Math.min(k + 1, points.length - 1)];
  let t = x1 > x0 ? (x - x0) / (x1 - x0) : 1;
  if (bend > 0) t = t ** (1 + bend * 4); else if (bend < 0) t = 1 - (1 - t) ** (1 - bend * 4);
  return y0 + (y1 - y0) * t;
}

/** Envelope level over time (seconds) for display; the shape follows the one-pole ADSR in the engine. */
export function envelopeCurve(attack: number, hold: number, decay: number, sustain: number, release: number, curve: number,
  gate: number, points: number): [number, number][] {
  const ratioA = Math.exp(Math.log(100) * (1 - curve) + Math.log(.3) * curve);
  const ratioD = Math.exp(Math.log(100) * (1 - curve) + Math.log(.0005) * curve);
  const shape = (t: number, ratio: number) => (1 - Math.exp(-t * Math.log((1 + ratio) / ratio))) * (1 + ratio);
  const total = gate + release / 1000;
  const result: [number, number][] = [];
  let releaseFrom = 0;
  for (let i = 0; i <= points; i++) {
    const t = i / points * total;
    let level;
    if (t < gate) {
      const a = attack / 1000, h = hold / 1000, d = decay / 1000;
      if (t < a) level = Math.min(1, shape(t / Math.max(a, 1e-6), ratioA));
      else if (t < a + h) level = 1;
      else level = Math.max(sustain, 1 - (1 - sustain) * Math.min(1, shape((t - a - h) / Math.max(d, 1e-6), ratioD)));
      releaseFrom = level;
    } else level = Math.max(0, releaseFrom * (1 - Math.min(1, shape((t - gate) / Math.max(release / 1000, 1e-6), ratioD))));
    result.push([t, level]);
  }
  return result;
}

type Complex = [number, number];
const mul = (a: Complex, b: Complex): Complex => [a[0] * b[0] - a[1] * b[1], a[0] * b[1] + a[1] * b[0]];
const div = (a: Complex, b: Complex): Complex => { const d = b[0] * b[0] + b[1] * b[1]; return [(a[0] * b[0] + a[1] * b[1]) / d, (a[1] * b[0] - a[0] * b[1]) / d]; };
const abs = (a: Complex) => Math.hypot(a[0], a[1]);
const biquad = (w: number, k: number, kind: "low" | "high" | "band") => {
  const den: Complex = [1 - w * w, k * w];
  const num: Complex = kind === "low" ? [1, 0] : kind === "high" ? [-w * w, 0] : [0, k * w];
  return div(num, den);
};

/** Magnitude response in dB of a filter type at frequency f (analogue prototypes of the engine's filters). */
export function filterResponseDb(type: number, cutoff: number, resonance: number, f: number) {
  const w = f / cutoff;
  const k12 = 1.414 * (1 - .985 * resonance), k2 = .765 * (1 - .97 * resonance);
  let h: Complex;
  switch (type) {
    case 0: h = biquad(w, k12, "low"); break;
    case 1: h = mul(biquad(w, 1.848, "low"), biquad(w, k2, "low")); break;
    case 2: h = biquad(w, k12, "high"); break;
    case 3: h = mul(biquad(w, 1.848, "high"), biquad(w, k2, "high")); break;
    case 4: h = biquad(w, k12, "band"); break;
    case 5: { const b = biquad(w, k12, "band"); h = [1 - b[0], -b[1]]; break; }
    case 6: { const b = biquad(w, .5, "band"); const g = resonance * 7; h = [1 + g * b[0], g * b[1]]; break; }
    case 7: {
      const pole = div([1, 0], [1, w]);
      const p4 = mul(mul(pole, pole), mul(pole, pole)), k = resonance * 4;
      h = div(p4, [1 + k * p4[0], k * p4[1]]); h = [h[0] * (1 + .6 * k), h[1] * (1 + .6 * k)]; break;
    }
    case 8: case 9: {
      const fb = (type === 8 ? 1 : -1) * .999 * (1 - (1 - resonance) ** 2), angle = -TAU * w;
      h = div([Math.sqrt(1 - fb * fb), 0], [1 - fb * Math.cos(angle), -fb * Math.sin(angle)]); break;
    }
    default: {
      const position = Math.max(0, Math.min(1, Math.log(cutoff / 20) / Math.log(1000))) * 4, k = Math.min(3, Math.floor(position)), t = position - k;
      const q = 1 / (4 + resonance * 16);
      let sum: Complex = [0, 0];
      for (let i = 0; i < 3; i++) {
        const centre = Math.exp(Math.log(VOWELS[k][i]) * (1 - t) + Math.log(VOWELS[k + 1][i]) * t);
        const gain = VOWELS[k][i + 3] * (1 - t) + VOWELS[k + 1][i + 3] * t;
        const b = biquad(f / centre, q, "band");
        sum = [sum[0] + b[0] * gain * 2.5, sum[1] + b[1] * gain * 2.5];
      }
      h = sum;
    }
  }
  return 20 * Math.log10(Math.max(1e-6, abs(h)));
}

/** Magnitude (dB) of the synth's 3-band EQ at f: RBJ low shelf (slope 1), peak, high shelf at 48 kHz,
 *  the same biquads as SynthDSP.cpp. */
export type EqBands = { lowFreq: number; lowGain: number; midFreq: number; midGain: number; midQ: number; highFreq: number; highGain: number };
export function eqResponseDb(eq: EqBands, f: number, rate = 48000) {
  const band = (kind: "low" | "peak" | "high", f0: number, q: number, gainDb: number) => {
    const A = 10 ** (gainDb / 40), w = 2 * Math.PI * Math.min(f0, .45 * rate) / rate, cw = Math.cos(w), sw = Math.sin(w);
    let n0, n1, n2, d0, d1, d2;
    if (kind === "peak") {
      const alpha = sw / (2 * q);
      [n0, n1, n2, d0, d1, d2] = [1 + alpha * A, -2 * cw, 1 - alpha * A, 1 + alpha / A, -2 * cw, 1 - alpha / A];
    } else {
      const root = Math.sqrt(A) * sw * Math.SQRT2, sign = kind === "low" ? 1 : -1;
      n0 = A * ((A + 1) - sign * (A - 1) * cw + root);
      n1 = sign * 2 * A * ((A - 1) - sign * (A + 1) * cw);
      n2 = A * ((A + 1) - sign * (A - 1) * cw - root);
      d0 = (A + 1) + sign * (A - 1) * cw + root;
      d1 = -sign * 2 * ((A - 1) + sign * (A + 1) * cw);
      d2 = (A + 1) + sign * (A - 1) * cw - root;
    }
    const wf = 2 * Math.PI * f / rate;
    const re = (a: number, b: number, c: number) => a + b * Math.cos(-wf) + c * Math.cos(-2 * wf);
    const im = (b: number, c: number) => b * Math.sin(-wf) + c * Math.sin(-2 * wf);
    const num = Math.hypot(re(n0, n1, n2), im(n1, n2)), den = Math.hypot(re(d0, d1, d2), im(d1, d2));
    return 20 * Math.log10(num / den);
  };
  return band("low", eq.lowFreq, .7071, eq.lowGain) + band("peak", eq.midFreq, eq.midQ, eq.midGain) + band("high", eq.highFreq, .7071, eq.highGain);
}

/** Static curve of the OTT-style compressor (one band, makeup included): output dB for a steady input level.
 *  Mirrors fxCompressor in SynthDSP.cpp (down above -24 dBFS up to 30:1, up below -36 dBFS up to 4:1, +24 dB max). */
export function ottCurveDb(input: number, upward: number, downward: number, depth: number, makeupDb = 6) {
  const down = 1 - 1 / (1 + downward * 29), up = 1 - 1 / (1 + upward * 3);
  let gain = 0;
  if (input > -24) gain -= (input + 24) * down;
  else if (input < -36 && input > -80) gain += Math.min(24, (-36 - input) * up);
  const wet = 10 ** ((gain + makeupDb * (down + up) * .5) / 20);
  return input + 20 * Math.log10(1 + depth * (wet - 1));
}
