// Browser-mock implementation of track modulators (modulator.get / configure /
// remove / values). Validation and error texts follow the host brief; the host
// is authoritative.
import {
  DEFAULTS, MAX_MODULATORS, MAX_STEPS, MAX_TARGETS, RANGES, applyDepth, evaluate, nextName,
  type Modulator, type ModulatorTarget, type ModulatorType,
} from "../lib/modulators";

type Ctx = {
  state: () => any;
  beat: () => number;
  bpm: () => number;
  /** Base normalized value of a device parameter, or undefined when it does not exist. */
  param: (instanceId: string, parameterId: string) => { normalized: number; macroId?: string } | undefined;
  trackOf: (instanceId: string) => string | undefined;
};

let counter = 0;
const id = () => `mod-${Date.now().toString(36)}-${(counter++).toString(36)}`;
const SHAPES = ["sine", "triangle", "saw_up", "saw_down", "square", "sample_hold", "smooth_random"];

function range(name: string, v: unknown, [lo, hi]: readonly [number, number], unit = "") {
  if (typeof v !== "number" || !Number.isFinite(v) || v < lo || v > hi) throw new Error(`${name} must be between ${lo} and ${hi}${unit}`);
}

export function mockModulatorHandlers(ctx: Ctx) {
  const track = (trackId: string) => {
    const t = ctx.state().tracks.find((x: any) => x.id === trackId);
    if (!t) throw new Error(`Track not found: ${trackId}`);
    return t;
  };
  const bank = (t: any): Modulator[] => (t.modulators ??= []);
  const find = (t: any, modulatorId: string) => {
    const m = bank(t).find((x) => x.id === modulatorId);
    if (!m) throw new Error("Track modulator not found");
    return m;
  };
  const sync = (t: any) => { t.modulatorCount = bank(t).length || undefined; };

  function validateSettings(type: ModulatorType, s: Record<string, unknown>, trackId: string) {
    for (const [k, v] of Object.entries(s)) {
      if (k === "bipolar") { if (typeof v !== "boolean") throw new Error("bipolar must be true or false"); continue; }
      if (type === "lfo") {
        if (k === "shape") { if (!SHAPES.includes(v as string)) throw new Error("Invalid LFO shape; expected sine, triangle, saw_up, saw_down, square, sample_hold or smooth_random"); }
        else if (k === "sync") { if (v !== "tempo" && v !== "free") throw new Error("Invalid LFO sync mode; expected tempo or free"); }
        else if (k === "retrigger") { if (v !== "transport" && v !== "note") throw new Error("Invalid LFO retrigger mode; expected transport or note"); }
        else if (k === "rate") (s.sync ?? "tempo") === "free" ? range("LFO free rate", v, RANGES.rateHz, " Hz") : range("LFO tempo rate", v, RANGES.rateBeats, " beats");
        else if (k === "phase") range("LFO phase", v, RANGES.phase);
        else if (k === "smooth") range("LFO smooth", v, RANGES.smooth);
        else throw new Error(`Unknown setting '${k}' for lfo modulator`);
      } else if (type === "envelope") {
        if (k === "source") {
          if (typeof v !== "string") throw new Error("Envelope source must be a track ID string or empty string");
          if (v === trackId) throw new Error("Use an empty source string for the current track; sidechain source cannot be the track itself");
          if (v) track(v);
        } else if (k === "attackMs") range("Envelope attackMs", v, RANGES.attackMs, " ms");
        else if (k === "releaseMs") range("Envelope releaseMs", v, RANGES.releaseMs, " ms");
        else if (k === "gainDb") range("Envelope gainDb", v, RANGES.gainDb, " dB");
        else throw new Error(`Unknown setting '${k}' for envelope modulator`);
      } else {
        if (k === "steps") {
          if (!Array.isArray(v) || !v.length || v.length > MAX_STEPS) throw new Error("Step modulator steps must be an array of 1 to 32 values");
          v.forEach((x, i) => range(`steps[${i}]`, x, [0, 1]));
        } else if (k === "stepBeats") range("Step modulator stepBeats", v, RANGES.stepBeats, " beats");
        else if (k === "glide") range("Step modulator glide", v, RANGES.glide);
        else throw new Error(`Unknown setting '${k}' for step modulator`);
      }
    }
  }

  function validateTargets(t: any, m: Modulator, targets: ModulatorTarget[]) {
    if (!Array.isArray(targets) || targets.length > MAX_TARGETS) throw new Error("Use an array of up to 32 modulator targets");
    const seen = new Set<string>();
    for (const target of targets) {
      range("Target depth", target.depth, RANGES.depth);
      let key: string;
      if (target.macroId) key = `macro:${target.macroId}`;
      else {
        if (!target.instanceId || !target.parameterId) throw new Error("Each modulator target must specify either {instanceId, parameterId, depth} or {macroId, depth}");
        if (ctx.trackOf(target.instanceId) !== t.id) throw new Error("Target device not found on this track");
        const p = ctx.param(target.instanceId, target.parameterId);
        if (!p) throw new Error("Target plugin parameter not found");
        if (p.macroId) throw new Error("Target parameter is controlled by a track macro; modulate that macro instead");
        key = `${target.instanceId}:${target.parameterId}`;
      }
      if (seen.has(key)) throw new Error("Duplicate modulator target in the same modulator");
      seen.add(key);
    }
    void m;
  }

  const read = {
    "modulator.get": (p: any) => {
      const t = track(p.trackId);
      return { trackId: t.id, revision: ctx.state().revision, modulators: structuredClone(bank(t)) };
    },
    "modulator.values": (p: any) => {
      const t = track(p.trackId);
      const beat = ctx.beat(), bpm = ctx.bpm(), playing = !!ctx.state().playing;
      const values: Record<string, number> = {};
      const sums = new Map<string, { t: ModulatorTarget; base: number; delta: number }>();
      for (const m of bank(t)) {
        let v = 0;
        if (m.enabled) {
          if (m.type === "envelope") {
            const phase = beat % 1;
            const env = playing ? Math.exp(-phase * 1000 / Math.max(20, m.releaseMs ?? 150) * 0.35) : 0;
            v = m.bipolar ? env * 2 - 1 : env;
          } else v = evaluate(m, beat, bpm);
        }
        values[m.id] = v;
        if (!m.enabled) continue;
        for (const target of m.targets) {
          const key = target.macroId ? `macro:${target.macroId}` : `${target.instanceId}:${target.parameterId}`;
          const base = target.macroId ? 0.5 : ctx.param(target.instanceId!, target.parameterId!)?.normalized ?? 0;
          const entry = sums.get(key) ?? { t: target, base, delta: 0 };
          entry.delta += v * target.depth;
          sums.set(key, entry);
        }
      }
      return {
        values,
        targets: [...sums.values()].map(({ t: target, base, delta }) => ({
          ...(target.macroId ? { macroId: target.macroId } : { instanceId: target.instanceId, parameterId: target.parameterId }),
          base, modulated: applyDepth(base, 1, delta),
        })),
      };
    },
  };

  const write = {
    "modulator.configure": (p: any) => {
      const t = track(p.trackId);
      if (t.frozen) throw new Error("Unfreeze the track before editing modulators");
      let m: Modulator;
      if (!p.modulatorId) {
        if (!["lfo", "envelope", "step"].includes(p.type)) throw new Error("Unknown modulator type; expected lfo, envelope or step");
        if (bank(t).length >= MAX_MODULATORS) throw new Error(`This track already has ${MAX_MODULATORS} modulators`);
        m = { id: id(), type: p.type, name: nextName(p.type, bank(t)), enabled: true, targets: [], ...structuredClone(DEFAULTS[p.type as ModulatorType]) };
      } else {
        m = structuredClone(find(t, p.modulatorId));
        if (p.type && p.type !== m.type) throw new Error("Cannot change the type of an existing modulator");
      }
      if (p.name !== undefined) {
        const name = String(p.name).trim();
        if (!name || name.length > 80 || /[\r\n\t]/.test(name)) throw new Error("Modulator name must be 1 to 80 single-line characters");
        m.name = name;
      }
      if (p.enabled !== undefined) m.enabled = !!p.enabled;
      if (p.settings) {
        const merged = { ...p.settings };
        if (m.type === "lfo" && merged.rate === undefined && merged.sync && merged.sync !== m.sync) merged.rate = merged.sync === "free" ? 1 : 1;
        if (m.type === "lfo" && merged.rate !== undefined && merged.sync === undefined) merged.sync = m.sync;
        validateSettings(m.type, merged, t.id);
        Object.assign(m, merged);
      }
      if (p.targets) { validateTargets(t, m, p.targets); m.targets = structuredClone(p.targets); }
      const list = bank(t), at = list.findIndex((x) => x.id === m.id);
      if (at >= 0) list[at] = m; else list.push(m);
      sync(t);
      return { modulatorId: m.id, modulator: structuredClone(m) };
    },
    "modulator.remove": (p: any) => {
      const t = track(p.trackId);
      if (t.frozen) throw new Error("Unfreeze the track before editing modulators");
      find(t, p.modulatorId);
      t.modulators = bank(t).filter((x) => x.id !== p.modulatorId);
      sync(t);
      return { removed: p.modulatorId };
    },
  };

  /** Modulator ids that target one device parameter (for plugin.parameters). */
  const modulatorIds = (trackId: string | undefined, instanceId: string, parameterId: string) => {
    if (!trackId) return undefined;
    const t = ctx.state().tracks.find((x: any) => x.id === trackId);
    const ids = (t?.modulators ?? []).filter((m: Modulator) => m.targets.some((x) => x.instanceId === instanceId && x.parameterId === parameterId)).map((m: Modulator) => m.id);
    return ids.length ? ids : undefined;
  };

  return { read, write, modulatorIds };
}
