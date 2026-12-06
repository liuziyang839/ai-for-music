// The tonewheel organ's laws (src/OrganDSP.h), for the panel's screens: wheel frequencies from the gear ratios, the
// B-3 foldback, drawbar levels, a registration's spectrum and waveform, and the Leslie's rotor speeds.
export const GEARS: readonly [number, number][] = [[85, 104], [71, 82], [67, 73], [105, 108], [103, 100], [84, 77], [74, 64], [98, 80], [96, 74],
  [88, 64], [67, 46], [108, 70]];
export const FOOTAGE_SEMITONES = [-12, 7, 0, 12, 19, 24, 28, 31, 36] as const;
export const BUSBAR = .25;
export const LOWEST_NOTE = 36, KEY_COUNT = 61;
export const HORN_RPM = { slow: 48, fast: 400 } as const, DRUM_RPM = { slow: 40, fast: 340 } as const;

/** Wheel 1..91: 20 rev/s x teeth x driving/driven (wheels 85..91 have 192 teeth on the F..B gears). */
export function wheelHz(wheel: number) {
  if (wheel <= 84) { const [a, b] = GEARS[(wheel - 1) % 12]; return 20 * 2 ** (Math.floor((wheel - 1) / 12) + 1) * a / b; }
  const [a, b] = GEARS[5 + wheel - 85];
  return 20 * 192 * a / b;
}
/** Wheel a key (0..60) plays for a drawbar (0..8): the 16' of the lowest octave folds up, anything above 91 folds down. */
export function wheelFor(key: number, drawbar: number) {
  let wheel = 13 + key + FOOTAGE_SEMITONES[drawbar];
  if (wheel < 13) wheel += 12;
  while (wheel > 91) wheel -= 12;
  return wheel;
}
export const folded = (key: number, drawbar: number) => wheelFor(key, drawbar) !== 13 + key + FOOTAGE_SEMITONES[drawbar];
export function keyForNote(note: number) {
  while (note < LOWEST_NOTE) note += 12;
  while (note > LOWEST_NOTE + KEY_COUNT - 1) note -= 12;
  return note - LOWEST_NOTE;
}
/** Busbar gain of a drawbar at n (0..8): 3 dB a step, 0 is off. */
export const drawbarGain = (n: number) => { const s = Math.max(0, Math.min(8, Math.round(n))); return s === 0 ? 0 : 10 ** (-3 * (8 - s) / 20); };
/** Cents between a wheel and the equal-tempered pitch it stands for. */
export const centsFromEqual = (wheel: number) => {
  const note = 23 + wheel;   // wheel 1 = C1 (MIDI 24) ... wheel 91 = F#8
  return 1200 * Math.log2(wheelHz(wheel) / (440 * 2 ** ((note - 69) / 12)));
};

export type WheelPartial = { wheel: number; hz: number; amplitude: number; drawbars: number[]; folded: boolean };
/** The wheels a key sounds with a registration (drawbars 0..8 each), coinciding wheels added. */
export function registrationSpectrum(key: number, drawbars: readonly number[], percussionOn = false): WheelPartial[] {
  const byWheel = new Map<number, WheelPartial>();
  drawbars.forEach((setting, bar) => {
    const gain = bar === 8 && percussionOn ? 0 : drawbarGain(setting);
    if (gain <= 0) return;
    const wheel = wheelFor(key, bar);
    const entry = byWheel.get(wheel) ?? { wheel, hz: wheelHz(wheel), amplitude: 0, drawbars: [], folded: false };
    entry.amplitude += BUSBAR * gain;
    entry.drawbars.push(bar);
    entry.folded ||= folded(key, bar);
    byWheel.set(wheel, entry);
  });
  return [...byWheel.values()].sort((a, b) => a.hz - b.hz);
}
/** n samples of a registration's waveform over one period of its 16' (sub-octave) pitch, as ideal harmonics of it. */
export function registrationWave(drawbars: readonly number[], n = 256) {
  const ratios = FOOTAGE_SEMITONES.map((s) => 2 ** ((s + 12) / 12));   // relative to the 16' (ideal intervals for the picture)
  const out: number[] = [];
  for (let i = 0; i < n; i++) {
    const t = i / n;
    let v = 0;
    drawbars.forEach((setting, bar) => { v += BUSBAR * drawbarGain(setting) * Math.sin(2 * Math.PI * ratios[bar] * t); });
    out.push(v);
  }
  return out;
}
/** Rotor speed after t seconds of a change from a to b with a 90 % ramp time: exponential approach. */
export const rotorSpeed = (a: number, b: number, ramp: number, t: number) => b + (a - b) * Math.exp(-Math.log(10) * t / Math.max(.01, ramp));
