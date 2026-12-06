// Browser preview of afm_multisample: a fake instrument library and the
// multisample.* commands, so the panel can be designed without the native host.
import type { BuiltinTelemetry, MultisampleInfo, MultisampleSummary } from "./types";
import { mockScope } from "./mockScope";

const ROOT = "E:/Workplace/AI for music/AIForMusic-Dev/.runtime/instruments";
export const MOCK_INSTRUMENT_LIBRARY = [
  { path: `${ROOT}/SalamanderGrandPiano/Salamander Grand Piano V3.sfz`, name: "Salamander Grand Piano V3", format: "sfz", relativePath: "SalamanderGrandPiano/Salamander Grand Piano V3.sfz" },
  { path: `${ROOT}/VSCO-2-CE/CelloEns-KS.sfz`, name: "CelloEns-KS", format: "sfz", relativePath: "VSCO-2-CE/CelloEns-KS.sfz" },
  { path: `${ROOT}/VSCO-2-CE/ViolinSect-KS.sfz`, name: "ViolinSect-KS", format: "sfz", relativePath: "VSCO-2-CE/ViolinSect-KS.sfz" },
  { path: `${ROOT}/FluidR3_GM/FluidR3_GM.sf2`, name: "FluidR3_GM", format: "sf2", relativePath: "FluidR3_GM/FluidR3_GM.sf2" },
];
const GM = ["Yamaha Grand Piano", "Bright Yamaha Grand", "Electric Piano", "Honky Tonk", "Rhodes EP", "Legend EP 2", "Harpsichord", "Clavinet"];

interface State { path: string; program: number; loadedAt: number }
function summary(state: State): MultisampleSummary | null {
  const entry = MOCK_INSTRUMENT_LIBRARY.find((item) => item.path === state.path);
  if (!entry) return null;
  const sf2 = entry.format === "sf2";
  return { name: sf2 ? GM[state.program] ?? `Preset ${state.program}` : entry.name, format: entry.format as "sfz" | "sf2", path: entry.path,
    regions: sf2 ? 24 : entry.name.startsWith("Salamander") ? 1123 : 96, samples: sf2 ? 24 : 600, streamedSamples: sf2 ? 0 : 520,
    missingSamples: 0, memoryMB: sf2 ? 9.6 : 214.5, program: state.program, programs: sf2 ? GM.length : 0, problems: 0 };
}
function keyMap(state: State): [number, number, number][] {
  const entry = MOCK_INSTRUMENT_LIBRARY.find((item) => item.path === state.path);
  return Array.from({ length: 128 }, (_, key): [number, number, number] => {
    if (!entry) return [0, 0, 0];
    if (entry.format === "sf2") return key >= 21 && key <= 108 ? [1, 1, 0] : [0, 0, 0];
    if (entry.name.startsWith("Salamander")) return key >= 21 && key <= 108 ? [16, 32, 2] : [0, 0, 0];
    return key >= 36 && key <= 76 ? [key % 3 + 2, 4, 0] : [0, 0, 0];
  });
}

/** Zone rectangles like the native multisample.get: Salamander-style velocity layers every 3 keys plus release zones,
 *  keyswitched articulations for the "-KS" libraries, one full-range zone per SF2 split. */
function zones(state: State): [number, number, number, number, number, number][] {
  const entry = MOCK_INSTRUMENT_LIBRARY.find((item) => item.path === state.path);
  if (!entry) return [];
  const out: [number, number, number, number, number, number][] = [];
  if (entry.format === "sf2") { for (let k = 21; k <= 108; k += 8) out.push([k, Math.min(108, k + 7), 1, 127, 0, -1]); return out; }
  if (entry.name.startsWith("Salamander")) {
    const bands = [1, 27, 35, 37, 44, 47, 51, 57, 65, 73, 81, 89, 97, 105, 113, 121, 128];
    for (let k = 21; k <= 108; k += 3) {
      for (let b = 0; b < 16; b++) out.push([k, Math.min(108, k + 2), bands[b], bands[b + 1] - 1, 0, 12]);
      out.push([k, Math.min(108, k + 2), 1, 127, 1, -1]);
    }
    return out;
  }
  for (let sw = 24; sw <= 27; sw++) for (let k = 36; k <= 76; k += 4) for (const [lo, hi] of [[1, 63], [64, 127]]) out.push([k, k + 3, lo, hi, 0, sw]);
  return out;
}

export function mockMultisampleHandlers() {
  const states = new Map<string, State>();
  const state = (id: string) => { if (!states.has(id)) states.set(id, { path: "", program: 0, loadedAt: 0 }); return states.get(id)!; };
  const status = (s: State) => !s.path ? "empty" : performance.now() - s.loadedAt < 900 ? "loading" : "ready";
  const telemetry = (id: string): BuiltinTelemetry => {
    const s = state(id), t = performance.now() / 1000;
    const keys = Array.from({ length: 128 }, (_, k) => (k === 60 || k === 64 || k === 67) && Math.sin(t * 1.3) > 0 ? 3 : k === 48 && Math.sin(t) > -.2 ? 2 : 0);
    const st = status(s);
    return { instanceId: id, type: "afm_multisample", latencySamples: 0, sampleRate: 48000, voices: keys.filter(Boolean).length * 2,
      peak: .3 + .1 * Math.sin(t * 2), underruns: 0, keys, keyswitch: s.path.includes("-KS") ? 24 : s.path.includes("Salamander") ? 12 : -1, status: st,
      progress: st === "loading" ? Math.min(.99, (performance.now() - s.loadedAt) / 900) : st === "ready" ? 1 : 0, error: "",
      instrument: st === "ready" ? summary(s) : null, keyMap: st === "ready" ? keyMap(s) : undefined, ...(st === "ready" ? mockScope("multisample") : {}) };
  };
  return {
    telemetry,
    snapshot: (id: string) => { const s = state(id); return { status: status(s), name: summary(s)?.name ?? null, format: summary(s)?.format ?? null, path: s.path, program: s.program }; },
    read: {
      "multisample.get": (p: any): MultisampleInfo => {
        const s = state(p.instanceId), base = telemetry(p.instanceId);
        const entry = MOCK_INSTRUMENT_LIBRARY.find((item) => item.path === s.path);
        return { ...base, keyMap: keyMap(s), presets: entry?.format === "sf2" ? GM.map((name, index) => ({ index, name, bank: 0, program: index })) : [],
          keyswitches: s.path.includes("-KS") ? [{ key: 24, label: "Sustain Vibrato" }, { key: 25, label: "Staccato" }, { key: 26, label: "Pizzicato" }, { key: 27, label: "Tremolo" }]
            : s.path.includes("Salamander") ? [{ key: 12, label: "Natural" }, { key: 13, label: "Retuned" }] : [],
          keyswitchDefault: s.path.includes("-KS") ? 24 : s.path.includes("Salamander") ? 12 : -1,
          controllers: entry?.name.startsWith("Salamander") ? [{ cc: 64, label: "Sus Pedal" }, { cc: 72, label: "Release" }] : [],
          zones: zones(s), problems: [], unsupported: entry?.name.startsWith("Salamander") ? [{ opcode: "xfin_locc", count: 4 }] : [] };
      },
      "multisample.library": (p: any) => ({ roots: [ROOT], truncated: false,
        instruments: MOCK_INSTRUMENT_LIBRARY.filter((item) => !p.query || item.relativePath.toLowerCase().includes(String(p.query).toLowerCase()))
          .map((item) => ({ ...item, library: ROOT, sizeBytes: 1024 })) }),
      "multisample.presets": (p: any) => ({ path: p.path, presets: GM.map((name, index) => ({ index, name, bank: 0, program: index })) }),
    },
    write: {
      "multisample.load": (p: any) => {
        const s = state(p.instanceId);
        s.path = p.path ?? ""; s.program = p.program ?? 0; s.loadedAt = performance.now();
        return { instanceId: p.instanceId, path: s.path, program: s.program, status: s.path ? "loading" : "empty" };
      },
    },
  };
}
