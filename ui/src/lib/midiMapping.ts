import type { LiveTarget } from "./liveParameter";

export type MidiTarget = Pick<LiveTarget, "method" | "params">;
export interface MidiMap {
  id: string; name: string; scope: "project" | "global";
  source: { device: string; channel: number; type: string; number: number; encoding: string };
  target: MidiTarget; min: number; max: number; takeover: string; buttonMode: string;
  curve: string; invert: boolean; forward: boolean; enabled: boolean; timeoutMs: number;
  missing?: boolean; conflict?: boolean; direction?: number; status?: string; error?: string; active?: boolean;
  resolvedTarget?: MidiTarget;
}
export function targetKey(target: MidiTarget) {
  return JSON.stringify([target.method, Object.entries(target.params).sort(([a], [b]) => a.localeCompare(b))]);
}
export function midiProps(target?: MidiTarget) {
  if (!target || target.method === "rack.branch_set") return {};
  return { "data-midi-target": JSON.stringify({ method: target.method, params: target.params }) };
}
export function sourceLabel(source: MidiMap["source"]) {
  const label = ({ cc: "CC", cc14: "14 位 CC", nrpn: "NRPN", pitch: "弯音", pressure: "通道触后", note: "音符" } as Record<string, string>)[source.type] ?? source.type;
  return `${label}${["pitch", "pressure"].includes(source.type) ? "" : ` ${source.number}`} · 通道 ${source.channel}`;
}
