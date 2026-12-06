// Browser preview of afm_epiano telemetry: a slow chord progression lighting the keys, so the panel can be designed
// without the native host.
import type { BuiltinTelemetry } from "./types";
import { mockScope } from "./mockScope";
import { EPIANO_BELL_RATIO, EPIANO_MODELS } from "./epianoSpecs";

const CHORDS = [[48, 55, 60, 64, 67], [45, 52, 57, 60, 64], [41, 48, 53, 57, 60], [43, 50, 55, 59, 62]];

export function mockEPianoTelemetry(id: string): BuiltinTelemetry {
  const now = performance.now() / 1000, bar = now / 2, chord = CHORDS[Math.floor(bar) % CHORDS.length], phase = bar - Math.floor(bar);
  const notes = chord.map((note, i) => [note, Math.exp(-phase * (1.2 + i * .3))] as [number, number]);
  return { instanceId: id, type: "afm_epiano", latencySamples: 23, sampleRate: 48000, voices: notes.length, peak: .3 + .3 * Math.exp(-phase * 3),
    pedal: phase < .8, notes, models: EPIANO_MODELS.map(({ name, low, high }) => ({ name, low, high })), bellRatio: EPIANO_BELL_RATIO, polyphony: 32, ...mockScope("epiano") };
}
