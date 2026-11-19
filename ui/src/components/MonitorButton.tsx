// Input monitoring, tri-state and independent of record-arm (Cubase / Ableton "In · Auto · Off").
import type { Track, TrackMonitorMode } from "../bridge/types";
import { cmd } from "../store";
import { openMenu, type MenuItem } from "./Menu";

const LABEL: Record<TrackMonitorMode, string> = { in: "监听：始终 (In)", auto: "监听：自动 (Auto)", off: "监听：关闭 (Off)" };
const NOTE: Record<TrackMonitorMode, string> = {
  in: "不布防也能听到输入",
  auto: "布防录音时才听到输入",
  off: "布防时也不听输入（用硬件直通耳返时）",
};

export const SpeakerIcon = ({ size = 12 }: { size?: number }) => (
  <svg width={size} height={size} viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round">
    <path d="M2.5 6.2h2.3L8 3.5v9L4.8 9.8H2.5z" fill="currentColor" stroke="none" /><path d="M10.6 5.6a3.4 3.4 0 0 1 0 4.8M12.4 3.9a5.8 5.8 0 0 1 0 8.2" />
  </svg>
);

export function monitorMenuItems(track: Track, ids: () => string[]): MenuItem[] {
  const mode: TrackMonitorMode = track.monitor ?? "auto";
  return [
    { header: "输入监听" },
    ...(["in", "auto", "off"] as const).map((m) => ({ label: LABEL[m], note: NOTE[m], checked: mode === m,
      action: () => { for (const id of ids()) void cmd("track.monitor", { trackId: id, mode: m }); } })),
  ];
}

export function MonitorButton({ track, ids }: { track: Track; ids: () => string[] }) {
  const mode: TrackMonitorMode = track.monitor ?? "auto";
  const set = (next: TrackMonitorMode) => { for (const id of ids()) void cmd("track.monitor", { trackId: id, mode: next }); };
  const live = mode === "in" || (mode === "auto" && track.armed);
  return (
    <button type="button" className={`toggle mon ${mode}${live ? " live" : ""}`}
      title={`${LABEL[mode]} · ${NOTE[mode]}。点击在 In / Auto 之间切换，右键选择 Off`}
      aria-label={LABEL[mode]}
      onClick={(e) => { e.stopPropagation(); set(mode === "in" ? "auto" : "in"); }}
      onContextMenu={(e) => { e.stopPropagation(); openMenu(e, monitorMenuItems(track, ids)); }}>
      <SpeakerIcon />
    </button>
  );
}
