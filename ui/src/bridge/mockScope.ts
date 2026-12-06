// Browser preview of the instrument windows' live scope (InstrumentScope.h): two cycles of a plausible output for each
// instrument, breathing with time, so the header LCD can be designed without the native host.
export type ScopeKind = "multisample" | "drums" | "epiano" | "organ";

export function mockScope(kind: ScopeKind): { scope: number[]; scopeHz: number } {
  const now = performance.now() / 1000;
  if (kind === "drums") {   // a decaying kick: a falling sine under an exponential envelope, restarting each beat
    const phase = (now * 2) % 1;
    return { scope: Array.from({ length: 192 }, (_, i) => { const t = phase * .5 + i / 192 * .04; return .8 * Math.exp(-t * 9) * Math.sin(2 * Math.PI * (55 * t + 40 * (1 - Math.exp(-t * 30)) / 30)); }), scopeHz: 0 };
  }
  // harmonic recipes: [harmonic, amplitude]
  const recipe: Record<Exclude<ScopeKind, "drums">, [number, number][]> = {
    multisample: [[1, 1], [2, .35], [3, .18], [5, .06]],
    epiano: [[1, 1], [2, .22 + .1 * Math.sin(now * 1.7)], [3, .05]],
    organ: [[.5, .7], [1, 1], [1.5, .7]],   // 16' + 5 1/3' + 8' (888 000 000), in units of the 8' pitch
  };
  const partials = recipe[kind], level = .45 + .12 * Math.sin(now * 1.3);
  const peak = partials.reduce((sum, [, a]) => sum + a, 0);
  const cycles = kind === "organ" ? 1 : 2;   // the organ's period is its 16': one sub-octave cycle = two at the key's pitch
  const scope = Array.from({ length: 192 }, (_, i) => {
    const x = i / 192 * cycles;
    return level * partials.reduce((sum, [k, a]) => sum + a * Math.sin(2 * Math.PI * k * x * (kind === "organ" ? 2 : 1)), 0) / peak;
  });
  return { scope, scopeHz: kind === "organ" ? 130.8 : kind === "epiano" ? 261.6 : 220 };
}
