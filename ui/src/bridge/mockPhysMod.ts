// Browser preview of afm_physmod telemetry: an arpeggio whose notes ring and fade, with the live scope, so the panel
// can be designed without the native host.
import type { BuiltinTelemetry } from "./types";
import { mockScope } from "./mockScope";

const ARPEGGIO = [48, 55, 60, 64, 67, 72];

export function mockPhysModTelemetry(id: string): BuiltinTelemetry {
  const now = performance.now() / 1000, step = now * 3, index = Math.floor(step);
  const notes = ARPEGGIO.map((note, i) => {
    const age = (index - i + ARPEGGIO.length * 100) % ARPEGGIO.length + (step - index);
    return [note, Math.exp(-age * 1.1)] as [number, number];
  }).filter(([, level]) => level > .03);
  return { instanceId: id, type: "afm_physmod", latencySamples: 0, sampleRate: 48000, voices: notes.length, peak: .3 + .2 * Math.exp(-(step - index) * 3),
    pedal: false, notes, polyphony: 32, ...mockScope("epiano") };
}
