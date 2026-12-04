// Whole signal-chain latency view: turns the host's routing.latency report into display rows (mixer order,
// nested under the bus each track feeds) with bar segments. Pure functions, unit-tested in ui/tests/latency-view.mjs.

export type LatencyPlugin = {
  instanceId: string; name: string; latencySamples: number; bypassed: boolean;
  startSamples: number; waitSamples: number; sidechainSources: { trackId: string; tapSamples: number }[];
};
export type LatencyJoin = { kind: "output" | "send" | "sidechain"; fromTrackId: string; tapSamples: number; delaySamples: number };
export type LatencyTrack = {
  trackId: string; name: string; outputId: string;
  inputSamples: number; ownSamples: number; outputSamples: number; outputDelaySamples: number;
  pathSamples: number; compensationSamples: number; critical: boolean;
  plugins: LatencyPlugin[]; joins: LatencyJoin[];
};
export type LatencyReport = {
  sampleRate: number; tracks: LatencyTrack[];
  master: { inputSamples: number; ownSamples: number; outputSamples: number; plugins: LatencyPlugin[]; joins: LatencyJoin[] };
  totalSamples: number; totalMs: number; engineSamples: number | null;
  device: { name: string; blockSamples: number; inputSamples: number; outputSamples: number; monitorRoundTripMs: number };
};

export type LatencyRow = LatencyTrack & {
  depth: number;
  /** Bar segments as fractions of the total: plugins on this track, plugins further down the path, compensation. */
  bar: { own: number; downstream: number; compensation: number };
};

/** Tracks in mixer order, each bus followed by the tracks that feed it (indented). */
export function latencyRows(report: LatencyReport | null | undefined): LatencyRow[] {
  if (!report) return [];
  const byId = new Map(report.tracks.map((t) => [t.trackId, t]));
  const children = new Map<string, LatencyTrack[]>();
  const roots: LatencyTrack[] = [];
  for (const track of report.tracks) {
    const parent = track.outputId !== "master" && byId.has(track.outputId) ? track.outputId : null;
    if (parent) children.set(parent, [...(children.get(parent) ?? []), track]); else roots.push(track);
  }
  const total = Math.max(1, report.totalSamples);
  const rows: LatencyRow[] = [];
  const seen = new Set<string>();
  const visit = (track: LatencyTrack, depth: number) => {
    if (seen.has(track.trackId)) return;
    seen.add(track.trackId);
    const downstream = Math.max(0, track.pathSamples - track.ownSamples);
    rows.push({ ...track, depth, bar: {
      own: track.ownSamples / total, downstream: downstream / total,
      compensation: Math.max(0, report.totalSamples - track.pathSamples) / total,
    } });
    for (const child of children.get(track.trackId) ?? []) visit(child, depth + 1);
  };
  roots.forEach((track) => visit(track, 0));
  report.tracks.forEach((track) => visit(track, 0));   // anything left over (should not happen)
  return rows;
}

export function samplesText(samples: number, sampleRate: number, unit: "ms" | "samples"): string {
  if (unit === "samples") return `${Math.round(samples)}`;
  const ms = samples * 1000 / Math.max(1, sampleRate);
  return ms >= 10 ? ms.toFixed(1) : ms.toFixed(2);
}

/** The plugins that add the most latency anywhere in the project (master included), largest first. */
export function largestPlugins(report: LatencyReport | null | undefined, count = 3): (LatencyPlugin & { trackName: string })[] {
  if (!report) return [];
  const all = [
    ...report.tracks.flatMap((t) => t.plugins.map((p) => ({ ...p, trackName: t.name }))),
    ...report.master.plugins.map((p) => ({ ...p, trackName: "主输出" })),
  ];
  return all.filter((p) => p.latencySamples > 0).sort((a, b) => b.latencySamples - a.latencySamples).slice(0, count);
}

/** The host's model of the graph and the running engine should agree; a mismatch is worth flagging.
 *  0 from the engine means its graph is not prepared yet (no audio device), so there is nothing to compare. */
export function engineMismatch(report: LatencyReport | null | undefined): boolean {
  return !!report && !!report.engineSamples && Math.abs(report.engineSamples - report.totalSamples) > 1;
}
