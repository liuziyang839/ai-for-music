// Frequency response of the built-in equaliser, computed in the UI so the curve follows the hand
// on every frame. Mirrors designBand / equaliserResponse in src/BuiltinAnalysisDSP.cpp exactly:
// same RBJ biquads, Butterworth cascades for cuts, tilt as a low/high shelf pair, and the same
// per-band channel routing (stereo, mid, side, left, right).

export interface EqBand {
  enabled: boolean; type: number; frequency: number; gain: number; q: number; slope: number; channel: number; solo: boolean;
}
type Section = [number, number, number, number, number, number];

function biquad(type: number, rate: number, frequency: number, gain: number, q: number): Section {
  const w = 2 * Math.PI * frequency / rate;
  const cosine = Math.cos(w), sine = Math.sin(w), alpha = sine / (2 * q);
  const a = 10 ** (gain / 40), beta = 2 * Math.sqrt(a) * alpha;
  switch (type) {
    case 0: return [1 + alpha * a, -2 * cosine, 1 - alpha * a, 1 + alpha / a, -2 * cosine, 1 - alpha / a];
    case 1: return [a * ((a + 1) - (a - 1) * cosine + beta), 2 * a * ((a - 1) - (a + 1) * cosine), a * ((a + 1) - (a - 1) * cosine - beta),
      (a + 1) + (a - 1) * cosine + beta, -2 * ((a - 1) + (a + 1) * cosine), (a + 1) + (a - 1) * cosine - beta];
    case 2: return [a * ((a + 1) + (a - 1) * cosine + beta), -2 * a * ((a - 1) + (a + 1) * cosine), a * ((a + 1) + (a - 1) * cosine - beta),
      (a + 1) - (a - 1) * cosine + beta, 2 * ((a - 1) - (a + 1) * cosine), (a + 1) - (a - 1) * cosine - beta];
    case 3: return [(1 + cosine) / 2, -(1 + cosine), (1 + cosine) / 2, 1 + alpha, -2 * cosine, 1 - alpha];
    case 4: return [(1 - cosine) / 2, 1 - cosine, (1 - cosine) / 2, 1 + alpha, -2 * cosine, 1 - alpha];
    case 5: return [1, -2 * cosine, 1, 1 + alpha, -2 * cosine, 1 - alpha];
    default: return [alpha, 0, -alpha, 1 + alpha, -2 * cosine, 1 - alpha];
  }
}

export function designBand(band: EqBand, rate: number, soloing: boolean): Section[] {
  if (!band.enabled || (soloing && !band.solo)) return [];
  const type = soloing ? 6 : Math.round(band.type);
  const frequency = Math.max(5, Math.min(rate * .49, band.frequency));
  const { q, gain } = band;
  if (type === 3 || type === 4) {
    const order = Math.max(1, Math.min(16, Math.round(band.slope / 6)));
    const sections: Section[] = [];
    if (order % 2) {
      const k = Math.tan(Math.PI * frequency / rate);
      const b = type === 4 ? k / (1 + k) : 1 / (1 + k);
      sections.push([b, type === 4 ? b : -b, 0, 1, (k - 1) / (k + 1), 0]);
    }
    for (let pair = 0; pair < Math.floor(order / 2); pair++) {
      const butterworthQ = 1 / (2 * Math.sin(Math.PI * (2 * pair + 1) / (2 * order)));
      sections.push(biquad(type, rate, frequency, 0, butterworthQ * (pair === 0 ? q / Math.SQRT1_2 : 1)));
    }
    return sections;
  }
  if (type === 7) return [biquad(1, rate, frequency, -gain / 2, q), biquad(2, rate, frequency, gain / 2, q)];
  return [biquad(type, rate, frequency, gain, q)];
}

type Complex = [number, number];
const mul = (a: Complex, b: Complex): Complex => [a[0] * b[0] - a[1] * b[1], a[0] * b[1] + a[1] * b[0]];
const add = (a: Complex, b: Complex): Complex => [a[0] + b[0], a[1] + b[1]];
const scale = (a: Complex, s: number): Complex => [a[0] * s, a[1] * s];
const div = (a: Complex, b: Complex): Complex => { const d = b[0] * b[0] + b[1] * b[1] || 1e-300; return [(a[0] * b[0] + a[1] * b[1]) / d, (a[1] * b[0] - a[0] * b[1]) / d]; };
const db = (a: Complex) => 20 * Math.log10(Math.max(1e-30, Math.hypot(a[0], a[1])));

function sectionsAt(sections: Section[], z: Complex, z2: Complex): Complex {
  let h: Complex = [1, 0];
  for (const c of sections) {
    const num = add(add([c[0], 0], scale(z, c[1])), scale(z2, c[2]));
    const den = add(add([c[3], 0], scale(z, c[4])), scale(z2, c[5]));
    h = mul(h, div(num, den));
  }
  return h;
}

export const isSoloing = (bands: readonly EqBand[]) => bands.some((b) => b.enabled && b.solo);

/** Log-spaced frequencies from 20 Hz to `maximum`. */
export function logFrequencies(count: number, maximum: number) {
  return Array.from({ length: count }, (_, i) => 20 * (maximum / 20) ** (i / (count - 1)));
}

/** dB response of one band on its own (ignores channel routing): used for the coloured band contours. */
export function bandResponse(band: EqBand, rate: number, frequencies: readonly number[], soloing = false) {
  const sections = designBand(band, rate, soloing);
  return frequencies.map((f) => {
    if (!sections.length) return 0;
    const z: Complex = [Math.cos(-2 * Math.PI * f / rate), Math.sin(-2 * Math.PI * f / rate)];
    return db(sectionsAt(sections, z, mul(z, z)));
  });
}

/** Combined response per output view, with the same channel matrix as the host. */
export function eqResponse(bands: readonly EqBand[], rate: number, frequencies: readonly number[]) {
  const soloing = isSoloing(bands);
  const designs = bands.map((b) => ({ sections: designBand(b, rate, soloing), channel: Math.round(b.channel) })).filter((d) => d.sections.length);
  const leftDb: number[] = [], rightDb: number[] = [], midDb: number[] = [], sideDb: number[] = [];
  for (const f of frequencies) {
    const z: Complex = [Math.cos(-2 * Math.PI * f / rate), Math.sin(-2 * Math.PI * f / rate)], z2 = mul(z, z);
    let m: [Complex, Complex, Complex, Complex] = [[1, 0], [0, 0], [0, 0], [1, 0]];
    for (const d of designs) {
      const h = sectionsAt(d.sections, z, z2);
      let n: [Complex, Complex, Complex, Complex] = [h, [0, 0], [0, 0], h];
      if (d.channel === 3) n = [h, [0, 0], [0, 0], [1, 0]];
      if (d.channel === 4) n = [[1, 0], [0, 0], [0, 0], h];
      if (d.channel === 1 || d.channel === 2) {
        const cross = scale(d.channel === 1 ? add(h, [-1, 0]) : add([1, 0], scale(h, -1)), .5);
        const same = scale(add(h, [1, 0]), .5);
        n = [same, cross, cross, same];
      }
      m = [add(mul(n[0], m[0]), mul(n[1], m[2])), add(mul(n[0], m[1]), mul(n[1], m[3])),
        add(mul(n[2], m[0]), mul(n[3], m[2])), add(mul(n[2], m[1]), mul(n[3], m[3]))];
    }
    leftDb.push(db(m[0])); rightDb.push(db(m[3]));
    midDb.push(db(scale(add(add(m[0], m[1]), add(m[2], m[3])), .5)));
    sideDb.push(db(scale(add(add(m[0], scale(m[1], -1)), add(scale(m[2], -1), m[3])), .5)));
  }
  return { leftDb, rightDb, midDb, sideDb };
}
