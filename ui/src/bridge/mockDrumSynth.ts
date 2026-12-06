// Browser preview of afm_drumsynth telemetry: pad lights pulsing in a simple beat, so the panel can be designed
// without the native host.
import type { BuiltinTelemetry } from "./types";
import { mockScope } from "./mockScope";
import { DRUMSYNTH_DRUMS } from "./drumSynthSpecs";

const PATTERN: Record<string, number[]> = { kick: [0, 8], snare: [4, 12], hatClosed: [0, 2, 4, 6, 8, 10, 12, 14], hatOpen: [14], clap: [12] };

export function mockDrumSynthTelemetry(id: string): BuiltinTelemetry {
  const now = performance.now() / 1000, step = now * 8, at = Math.floor(step) % 16, phase = step - Math.floor(step);
  const levels = DRUMSYNTH_DRUMS.map((drum) => (PATTERN[drum.id] ?? []).includes(at) ? Math.exp(-phase * 4) : 0);
  return { instanceId: id, type: "afm_drumsynth", latencySamples: 0, sampleRate: 48000, voices: levels.filter((l) => l > .01).length,
    peak: .4 + .2 * Math.max(...levels), drumLevels: levels, drumHits: DRUMSYNTH_DRUMS.map((_, i) => Math.floor(now * 2) + i),
    drums: DRUMSYNTH_DRUMS.map((drum) => ({ id: drum.id, name: drum.name, note: drum.note, notes: [drum.note], sweep: drum.sweep })), ...mockScope("drums") };
}
