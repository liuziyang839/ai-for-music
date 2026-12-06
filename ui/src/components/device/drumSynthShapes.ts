// afm_drumsynth panel maths: the same laws as the engine (src/DrumSynthDSP.h), so the screens draw what plays.

/** Body pitch at t seconds: f0 * 2^(sweep/12 * exp(-t / tau)), tau = sweep time. */
export function pitchAt(f0: number, sweepSt: number, sweepTimeMs: number, t: number) {
  return f0 * 2 ** (sweepSt / 12 * Math.exp(-t / Math.max(.001, sweepTimeMs / 1000)));
}

/** Amplitude at t seconds of a hit whose decay is a T60 (-60 dB at decayMs). */
export function amplitudeAt(decayMs: number, t: number) {
  return 10 ** (-3 * t / Math.max(.001, decayMs / 1000));
}

/** Velocity gain (v in 0..1): v^(2 * sensitivity). */
export const velocityGain = (velocity: number, sensitivity: number) => Math.max(0, Math.min(1, velocity)) ** (2 * Math.max(0, sensitivity));

/** Seconds until a hit falls below -100 dB (the engine's end of a hit). */
export const ringSeconds = (decayMs: number) => decayMs / 1000 * 5 / 3;

/** Points [t, value] over `seconds` for a curve function. */
export function sampleCurve(fn: (t: number) => number, seconds: number, points = 160): [number, number][] {
  return Array.from({ length: points + 1 }, (_, i) => { const t = i / points * seconds; return [t, fn(t)]; });
}

/** A preview waveform of the tonal body (sine with the pitch law and the T60 envelope), for the drum screens. */
export function bodyWave(f0: number, sweepSt: number, sweepTimeMs: number, decayMs: number, seconds: number, samples = 600): [number, number][] {
  const out: [number, number][] = [];
  let phase = 0;
  const dt = seconds / samples;
  for (let i = 0; i <= samples; i++) {
    const t = i * dt;
    out.push([t, Math.sin(2 * Math.PI * phase) * amplitudeAt(decayMs, t)]);
    phase += pitchAt(f0, sweepSt, sweepTimeMs, t) * dt;
  }
  return out;
}

/** Display window for a drum's screen: long enough to show the sweep and most of the decay. */
export function screenSeconds(decayMs: number, sweepTimeMs: number, hasSweep: boolean) {
  const decay = Math.min(1.2, Math.max(.06, decayMs / 1000 * .6));
  return hasSweep ? Math.max(decay, Math.min(1.2, 5 * sweepTimeMs / 1000)) : decay;
}
