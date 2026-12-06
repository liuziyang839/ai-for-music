// Browser preview of afm_granular telemetry: a held chord making a cloud of grains around the read position, the source
// overview and the live scope, so the panel can be designed without the native host.
import type { BuiltinTelemetry } from "./types";
import { mockScope } from "./mockScope";

const CHORD = [48, 55, 60, 64];
const overview = Array.from({ length: 256 }, (_, i) => {
  const a = .5 * (.55 + .45 * Math.sin(i / 256 * Math.PI * 6)) * (.7 + .3 * Math.sin(i * 1.7));
  return [-Math.abs(a), Math.abs(a)] as [number, number];
});

export function mockGranularTelemetry(id: string): BuiltinTelemetry {
  const now = performance.now() / 1000;
  const grains = Array.from({ length: 36 }, (_, i) => {
    const r = Math.sin(i * 12.9898 + Math.floor(now * 6 + i * .37) * 78.233) * 43758.5453, u = r - Math.floor(r);
    const note = CHORD[i % CHORD.length];
    return [(.3 + (u - .5) * .12 + 1) % 1, 2 ** ((note - 60) / 12 + (u - .5) * .1 / 12), Math.sin(i * 2.1 + now) * .5] as [number, number, number];
  });
  return { instanceId: id, type: "afm_granular", latencySamples: 0, sampleRate: 48000, voices: CHORD.length, peak: .3 + .05 * Math.sin(now * 3),
    pedal: false, notes: CHORD.map((n) => [n, .8] as [number, number]), grains, overview, sourceSeconds: 4, loadedName: null, loadedPath: "",
    loadError: "", polyphony: 16, ...mockScope("multisample") };
}
