// Browser mock of routing.latency: the host's model (src/CommandsRouting.cpp latencyReport) for outputs into
// buses and the master. Built-in devices report the same latencies as the mock telemetry.
import type { Plugin, Session, Track } from "./types";
import type { LatencyPlugin, LatencyReport, LatencyTrack } from "../lib/latency";

const RATE = 48000;
const BUILTIN_LATENCY: Record<string, number> = { afm_limiter: 24, afm_convolution: 256, afm_multiband: 512, afm_pitch_tune: 480 };

function pluginLatency(plugin: Plugin): number {
  if (plugin.builtinType) return BUILTIN_LATENCY[plugin.builtinType] ?? 0;
  // Third-party plugins in the mock: a look-ahead/linear-phase name gets a typical figure.
  return /linear|look-?ahead|pro-l|ozone/i.test(plugin.name) ? 2048 : 0;
}

function chain(plugins: Plugin[], at: number) {
  const rows: LatencyPlugin[] = [];
  let own = 0;
  for (const plugin of plugins) {
    const latency = pluginLatency(plugin);
    rows.push({ instanceId: plugin.id, name: plugin.name, latencySamples: latency, bypassed: !plugin.enabled,
      startSamples: at, waitSamples: 0, sidechainSources: [] });
    at += latency;
    own += latency;
  }
  return { rows, own, end: at };
}

export function mockLatencyReport(s: Session): LatencyReport {
  const audio = s.tracks.filter((t) => t.kind !== "vca");
  const done = new Map<string, { input: number; own: number; output: number; plugins: LatencyPlugin[]; joins: LatencyTrack["joins"] }>();
  const walk = (track: Track, depth = 0): { input: number; own: number; output: number; plugins: LatencyPlugin[]; joins: LatencyTrack["joins"] } => {
    const cached = done.get(track.id);
    if (cached) return cached;
    if (depth > 32) return { input: 0, own: 0, output: 0, plugins: [], joins: [] };
    const inputs = audio.filter((t) => t.id !== track.id && t.outputId === track.id).map((t) => [t, walk(t, depth + 1).output] as const);
    const input = Math.max(0, ...inputs.map(([, arrival]) => arrival));
    const { rows, own, end } = chain(track.plugins, input);
    const result = { input, own, output: end, plugins: rows,
      joins: inputs.map(([t, arrival]) => ({ kind: "output" as const, fromTrackId: t.id, tapSamples: arrival, delaySamples: input - arrival })) };
    done.set(track.id, result);
    return result;
  };
  audio.forEach((t) => walk(t));
  const toMaster = audio.filter((t) => !t.outputId || t.outputId === "master" || !audio.some((o) => o.id === t.outputId));
  const masterInput = Math.max(0, ...toMaster.map((t) => walk(t).output));
  const master = chain(s.master.plugins, masterInput);
  const total = master.end;
  const delay = new Map<string, number>();
  for (const t of audio) for (const j of walk(t).joins) delay.set(j.fromTrackId, j.delaySamples);
  for (const t of toMaster) delay.set(t.id, masterInput - walk(t).output);
  const tracks: LatencyTrack[] = audio.map((t) => {
    const w = walk(t);
    let path = w.own + master.own;
    for (let hop = audio.find((o) => o.id === t.outputId), n = 0; hop && n < 32; hop = audio.find((o) => o.id === hop!.outputId), n++) path += walk(hop).own;
    return { trackId: t.id, name: t.name, outputId: t.outputId ?? "master", inputSamples: w.input, ownSamples: w.own, outputSamples: w.output,
      outputDelaySamples: delay.get(t.id) ?? 0, pathSamples: path, compensationSamples: Math.max(0, total - path), critical: path === total,
      plugins: w.plugins, joins: w.joins };
  });
  return {
    sampleRate: RATE, tracks, totalSamples: total, totalMs: total * 1000 / RATE, engineSamples: total,
    master: { inputSamples: masterInput, ownSamples: master.own, outputSamples: total, plugins: master.rows,
      joins: toMaster.map((t) => ({ kind: "output", fromTrackId: t.id, tapSamples: walk(t).output, delaySamples: masterInput - walk(t).output })) },
    device: { name: "浏览器预览", blockSamples: 256, inputSamples: 0, outputSamples: 0, monitorRoundTripMs: (512 + total) * 1000 / RATE },
  };
}
