// Independent cue (headphone) mixes, see docs/bridge-protocol.md cue.*.
// Each cue is its own mix of per-track sends; it never reaches the main output, exports, stems or freeze.
import type { Cue, CueSend, Session, Track } from "../bridge/types";

export const MAX_CUES = 4;

/** Tracks that can feed a cue: everything with audio except VCAs and organisational folders. */
export function cueSourceTracks(s: Session | null): Track[] {
  if (!s) return [];
  return s.tracks.filter((t) => t.kind !== "vca" && !(t.kind === "folder" && t.folderType !== "summing"));
}

export const sendFor = (cue: Cue, trackId: string): CueSend | undefined => cue.sends.find((x) => x.trackId === trackId);

export interface OutputPair { channels: [number, number]; label: string; takenBy?: string }

/** Stereo pairs a cue may use: 3/4, 5/6 … (1/2 is the main output). `takenBy` names another cue on that pair. */
export function outputPairs(channelNames: string[], cues: Cue[], cueId?: string): OutputPair[] {
  const out: OutputPair[] = [];
  for (let l = 3; l + 1 <= channelNames.length; l += 2) {
    const r = l + 1;
    const a = channelNames[l - 1], b = channelNames[r - 1];
    const generic = (name: string, n: number) => !name || name === String(n) || /^out(put)?\s*\d+$/i.test(name);
    const named = generic(a, l) && generic(b, r) ? "" : ` · ${a} / ${b}`;
    const other = cues.find((c) => c.id !== cueId && c.output && c.output.channels.some((ch) => ch === l || ch === r));
    out.push({ channels: [l, r], label: `${l}/${r}${named}`, takenBy: other?.name });
  }
  return out;
}

export const outputText = (cue: Cue) => cue.output ? `${cue.output.channels[0]}/${cue.output.channels[1]}` : "未接声卡";

/** What a cue currently carries, for the column subtitle. */
export function cueSummary(cue: Cue, s: Session | null): string {
  const live = cue.sends.filter((x) => x.enabled && x.db > -100 && s?.tracks.some((t) => t.id === x.trackId));
  return live.length ? `${live.length} 条轨` : "还没有声音";
}

export const formatSendDb = (db: number) => db <= -99.5 ? "-∞" : `${db > 0 ? "+" : ""}${db.toFixed(1)}`;

export function metronomeTargetText(target: Session["metronomeTarget"]) {
  return target === "main" ? "只在主输出" : target === "cues" ? "只在耳返" : "主输出和耳返";
}
