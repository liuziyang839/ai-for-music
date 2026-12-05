// afm_multisample panel maths. The envelope curve follows the engine's documented
// response (src/MultisampleDSP.cpp): linear attack, hold, decay and release linear
// in dB at 100 dB per stage time, voice ends at -100 dB.

/** Points [seconds, level 0..1] of the amplitude envelope with the key released at `holdFor` seconds. */
export function envelopeCurve(attack: number, hold: number, decay: number, sustain: number, release: number, holdFor: number, points = 240) {
  const s = Math.max(0, Math.min(1, sustain));
  const level = (t: number) => {
    if (t < attack) return attack > 0 ? t / attack : 1;
    if (t < attack + hold) return 1;
    const dbPerSecond = decay > 0 ? 100 / decay : Infinity;
    const floor = s > 0 ? 20 * Math.log10(s) : -100;
    const db = Math.max(floor, -dbPerSecond * (t - attack - hold));
    return db <= -100 ? 0 : 10 ** (db / 20);
  };
  const atRelease = level(holdFor);
  const total = holdFor + Math.max(.001, release);
  const result: [number, number][] = [];
  for (let i = 0; i <= points; i++) {
    const t = i / points * total;
    if (t <= holdFor) { result.push([t, level(t)]); continue; }
    const db = (atRelease > 0 ? 20 * Math.log10(atRelease) : -100) - 100 * (t - holdFor) / Math.max(.001, release);
    result.push([t, db <= -100 ? 0 : 10 ** (db / 20)]);
  }
  return result;
}

const BLACK = new Set([1, 3, 6, 8, 10]);
export const isBlack = (key: number) => BLACK.has(((key % 12) + 12) % 12);
export const noteName = (key: number) => ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][((key % 12) + 12) % 12] + (Math.floor(key / 12) - 1);

/** Range of keys to draw: the mapped keys (and keyswitches) widened to whole octaves, at least `minimumOctaves`. */
export function keyRange(mapped: number[], minimumOctaves = 4): [number, number] {
  if (!mapped.length) return [36, 36 + 12 * minimumOctaves - 1];
  let low = Math.floor(Math.min(...mapped) / 12) * 12, high = Math.ceil((Math.max(...mapped) + 1) / 12) * 12 - 1;
  for (let down = true; high - low + 1 < 12 * minimumOctaves; down = !down) {  // widen alternately below and above
    if (down && low >= 12) low -= 12;
    else if (high + 12 <= 127) high += 12;
    else if (low >= 12) low -= 12;
    else break;
  }
  return [Math.max(0, low), Math.min(127, high)];
}

/** Magnitude (dB) of the host filter modes at `f` Hz (engine: TPT state-variable filter, Q = 0.7071 * 10^(res/20); the
 *  24 dB modes cascade two Butterworth stages, Q 0.5412 and 1.3066 scaled by the resonance). Modes follow the "filter"
 *  parameter: 2 LP12, 3 LP24, 4 HP12, 5 HP24, 6 band-pass (peak 0 dB), 7 notch. Analog prototype (no warping). */
export function hostFilterDb(mode: number, cutoff: number, resonanceDb: number, f: number) {
  const q = .70710678 * 10 ** (resonanceDb / 20), x = f / Math.max(1, cutoff);
  const stage = (kind: "lp" | "hp" | "bp" | "notch", stageQ: number) => {
    const denominator = Math.hypot(1 - x * x, x / stageQ);
    const numerator = kind === "lp" ? 1 : kind === "hp" ? x * x : kind === "bp" ? x / stageQ : Math.abs(1 - x * x);
    return numerator / Math.max(1e-12, denominator);
  };
  const scale = q / .70710678;
  const gain = mode === 2 ? stage("lp", q) : mode === 3 ? stage("lp", .54119610) * stage("lp", 1.3065630 * scale)
    : mode === 4 ? stage("hp", q) : mode === 5 ? stage("hp", .54119610) * stage("hp", 1.3065630 * scale)
    : mode === 6 ? stage("bp", q) : mode === 7 ? stage("notch", q) : 1;
  return 20 * Math.log10(Math.max(1e-9, gain));
}

/** Zone map geometry: keys on a uniform semitone scale whose octaves line up with a piano drawn over the same width
 *  (`low` is a C, the range is whole octaves), velocity 127 at the top. */
export function zoneBox(zone: [number, number, number, number, ...number[]], low: number, high: number, width: number, height: number) {
  const semitone = width / Math.max(1, high - low + 1);
  const [loKey, hiKey, loVel, hiVel] = zone;
  return { x: (loKey - low) * semitone, width: (hiKey - loKey + 1) * semitone,
    y: (1 - hiVel / 127) * height, height: Math.max(1, (hiVel - loVel + 1) / 127 * height) };
}
/** Inverse of zoneBox: the key and velocity under a point of the zone map. */
export function zoneAt(x: number, y: number, low: number, high: number, width: number, height: number) {
  const key = Math.max(low, Math.min(high, low + Math.floor(x / width * (high - low + 1))));
  const velocity = Math.max(1, Math.min(127, Math.round(127 * (1 - y / height))));
  return { key, velocity };
}

/** Piano layout: white keys share the width; black keys sit centred on the boundary, 60% wide. */
export function keyboardLayout(low: number, high: number, width: number) {
  const whites: number[] = [];
  for (let k = low; k <= high; k++) if (!isBlack(k)) whites.push(k);
  const w = width / Math.max(1, whites.length);
  return Array.from({ length: high - low + 1 }, (_, i) => {
    const key = low + i;
    if (!isBlack(key)) return { key, x: whites.indexOf(key) * w, width: w, black: false };
    const left = whites.indexOf(key - 1);
    return { key, x: (left + 1) * w - w * .3, width: w * .6, black: true };
  });
}
