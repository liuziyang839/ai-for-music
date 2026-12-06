// Browser preview of afm_organ telemetry: a held chord changing every two seconds, the percussion envelope on each
// change, and the Leslie spinning at its slow speeds, so the panel can be designed without the native host.
import type { BuiltinTelemetry } from "./types";
import { mockScope } from "./mockScope";
import { ORGAN_KEY_COUNT, ORGAN_LOWEST_NOTE, ORGAN_WHEELS } from "./organSpecs";

const CHORDS = [[48, 55, 60, 64, 67], [53, 57, 60, 65], [50, 57, 62, 65, 69], [55, 59, 62, 67]];

export function mockOrganTelemetry(id: string): BuiltinTelemetry {
  const now = performance.now() / 1000, bar = now / 2, chord = CHORDS[Math.floor(bar) % CHORDS.length], phase = bar - Math.floor(bar);
  const hornHz = 48 / 60, drumHz = 40 / 60;
  return { instanceId: id, type: "afm_organ", latencySamples: 0, sampleRate: 48000, voices: chord.length, peak: .35 + .05 * Math.sin(now * 5),
    keysHeld: chord, percussion: Math.exp(-phase * 2 * 6.9 / .5), hornHz, drumHz,
    hornAngle: (2 * Math.PI * hornHz * now) % (2 * Math.PI), drumAngle: (2 * Math.PI * drumHz * now) % (2 * Math.PI),
    wheels: ORGAN_WHEELS, lowestNote: ORGAN_LOWEST_NOTE, keyCount: ORGAN_KEY_COUNT, ...mockScope("organ") };
}
