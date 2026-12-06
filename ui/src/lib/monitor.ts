// Monitor section (monitor.*) and mixer snapshots (mixer.snapshot*): types and pure display helpers,
// unit-tested in ui/tests/monitor-snapshots.mjs.
import type { Session } from "../bridge/types";

export type MonitorMode = "stereo" | "mono" | "side" | "left" | "right" | "swap";
export type MonitorState = {
  mode: MonitorMode; levelDb: number; dim: boolean; dimDb: number; cut: boolean;
  referenceOn: boolean; referenceMatch: boolean; referenceOffsetSeconds: number;
  reference: { name: string; path: string; durationSeconds: number; lufs: number; sampleRate: number; sampleRateMismatch: boolean } | null;
  mixLufs: number | null; referenceGainDb: number;
  /** Channel listen: AFL (after fader) or PFL (before fader), and the tracks being listened to. */
  listenMode?: "afl" | "pfl"; listening?: string[];
};
export type MixerSnapshotSummary = { id: string; name: string; createdAt: number; tracks: number; plugins: number };
export type MixerSnapshotList = { snapshots: MixerSnapshotSummary[]; activeId: string | null };
export type MixerSnapshotChange = { trackId: string; trackName: string; field: string; current?: unknown; stored?: unknown; parameters?: number };
export type MixerSnapshotDiff = { snapshotId: string; changes: MixerSnapshotChange[]; steps: number; matches: boolean;
  skipped: { track: string; item: string; reason: string }[] };
export type SnapshotScope = "levels" | "pans" | "mutes" | "polarity" | "delay" | "sends" | "plugins";

export const MONITOR_MODES: { mode: MonitorMode; label: string; title: string }[] = [
  { mode: "stereo", label: "立体声", title: "正常立体声监听" },
  { mode: "mono", label: "单声道", title: "(L+R)/2：检查单声道兼容（手机、俱乐部音箱）" },
  { mode: "side", label: "侧声道", title: "(L−R)/2：只听左右差异，检查宽度与相位问题" },
  { mode: "left", label: "仅左", title: "只听左声道（两只音箱都放左声道）" },
  { mode: "right", label: "仅右", title: "只听右声道（两只音箱都放右声道）" },
  { mode: "swap", label: "左右互换", title: "左右声道对调" },
];

export const SNAPSHOT_SCOPES: { scope: SnapshotScope; label: string }[] = [
  { scope: "levels", label: "推子" }, { scope: "pans", label: "声像" }, { scope: "mutes", label: "静音/独奏" },
  { scope: "polarity", label: "极性" }, { scope: "delay", label: "时间偏移" }, { scope: "sends", label: "发送" }, { scope: "plugins", label: "插件" },
];

/** True when the monitor is doing anything but plain stereo at unity: worth flagging so nobody mixes in mono by accident. */
export function monitorAltered(m: MonitorState | null | undefined): boolean {
  return !!m && (m.mode !== "stereo" || m.dim || m.cut || m.referenceOn || Math.abs(m.levelDb) > .05 || (m.listening?.length ?? 0) > 0);
}

export function lufsText(value: number | null | undefined): string {
  return value === null || value === undefined || value <= -70 ? "—" : `${value.toFixed(1)} LUFS`;
}

const dbText = (v: unknown) => typeof v === "number" ? (v <= -99 ? "-∞ dB" : `${v > 0 ? "+" : ""}${v.toFixed(1)} dB`) : String(v);
const panText = (v: unknown) => typeof v !== "number" ? String(v) : Math.abs(v) < .005 ? "居中" : `${v < 0 ? "左" : "右"} ${Math.round(Math.abs(v) * 100)}`;
const onOff = (v: unknown, on: string, off: string) => v ? on : off;
/** Track time offset, e.g. "+12.5 ms", "0 ms". */
export const delayText = (v: unknown) => typeof v !== "number" || Math.abs(v) < .005 ? "0 ms" : `${v > 0 ? "+" : "−"}${Math.abs(v).toFixed(Math.abs(v) < 10 ? 2 : 1)} ms`;

/** One readable line per change, e.g. "Vox · 推子 −3.0 dB → 0.0 dB". Names come from the session where possible. */
export function describeChange(change: MixerSnapshotChange, session: Session | null | undefined): { channel: string; what: string; from: string; to: string } {
  const trackName = (id: string) => id === "master" ? "主输出" : session?.tracks.find((t) => t.id === id)?.name ?? id;
  const pluginName = (id: string) => [...(session?.tracks ?? []).flatMap((t) => t.plugins), ...(session?.master.plugins ?? [])]
    .find((p) => p.id === id)?.name ?? "插件";
  const channel = change.trackId === "master" ? "主输出" : change.trackName || trackName(change.trackId);
  const [kind, id, part] = change.field.split(":");
  if (change.field === "gainDb") return { channel, what: "推子", from: dbText(change.current), to: dbText(change.stored) };
  if (change.field === "pan") return { channel, what: "声像", from: panText(change.current), to: panText(change.stored) };
  if (change.field === "muted") return { channel, what: "静音", from: onOff(change.current, "开", "关"), to: onOff(change.stored, "开", "关") };
  if (change.field === "solo") return { channel, what: "独奏", from: onOff(change.current, "开", "关"), to: onOff(change.stored, "开", "关") };
  if (change.field === "delayMs") return { channel, what: "时间偏移", from: delayText(change.current), to: delayText(change.stored) };
  if (change.field === "polarityInverted") return { channel, what: "极性", from: onOff(change.current, "反相", "正常"), to: onOff(change.stored, "反相", "正常") };
  if (kind === "send") {
    const cur = change.current as { db?: number } | number | undefined, old = change.stored as { db?: number } | number | undefined;
    const level = (v: typeof cur) => typeof v === "number" ? dbText(v) : v && typeof v.db === "number" ? dbText(v.db) : "";
    return { channel, what: `发送 → ${trackName(id)}`, from: level(cur), to: level(old) };
  }
  if (kind === "plugin" && part === "enabled")
    return { channel, what: pluginName(id), from: onOff(change.current, "开", "旁通"), to: onOff(change.stored, "开", "旁通") };
  if (kind === "plugin" && part === "parameters")
    return { channel, what: pluginName(id), from: "", to: `${change.parameters ?? 0} 个参数` };
  return { channel, what: change.field, from: String(change.current ?? ""), to: String(change.stored ?? "") };
}

/** Next snapshot name that is not taken: 快照 1, 快照 2, … */
export function nextSnapshotName(list: MixerSnapshotSummary[]): string {
  const taken = new Set(list.map((s) => s.name));
  for (let n = list.length + 1; ; n++) if (!taken.has(`快照 ${n}`)) return `快照 ${n}`;
}
