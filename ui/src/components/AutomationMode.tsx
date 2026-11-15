import type { Track } from "../bridge/types";
import { cmd, useStore } from "../store";
import { openMenu, type MenuItem } from "./Menu";

/** Automation modes as Cubase/Logic name them; the colour is the mode everywhere. */
export const AUTOMATION_MODES = [
  { id: "off", label: "关闭", color: "#8d939c", note: "不读也不写，控件保持手动设定" },
  { id: "read", label: "读取", color: "#5aa9e6", note: "播放时跟随已画好的自动化曲线" },
  { id: "touch", label: "触碰", color: "#e6c05a", note: "按住控件时写入，松手回到原曲线" },
  { id: "latch", label: "锁存", color: "#e8955a", note: "触碰后一直写入当前值，直到停止" },
  { id: "write", label: "写入", color: "#ec5b62", note: "播放期间从头覆盖写入，慎用" },
] as const;

export function automationModeItems(track: Track): MenuItem[] {
  const mode = track.automationMode ?? "read";
  return [
    { header: `${track.name} · 自动化模式` },
    ...AUTOMATION_MODES.map((entry) => ({
      label: entry.label, note: entry.note, color: entry.color, checked: entry.id === mode,
      action: () => { if (entry.id !== mode) void cmd("track.automation_mode", { trackId: track.id, mode: entry.id }); },
    })),
  ];
}

export function AutomationMode({ track }: { track: Track }) {
  const playing = useStore((s) => !!s.session?.playing);
  const mode = track.automationMode ?? "read";
  const entry = AUTOMATION_MODES.find((item) => item.id === mode) ?? AUTOMATION_MODES[1];
  return <button type="button" className={`automation-mode mode-${mode}${track.automationWriting ? " writing" : ""}`}
    aria-label={`${track.name} 自动化模式`} aria-haspopup="menu"
    title={track.automationWriting ? "正在写入自动化" : `自动化：${entry.label} · ${entry.note}${playing ? "（停止后可更改）" : ""}`}
    disabled={playing} onPointerDown={(e) => e.stopPropagation()}
    onClick={(event) => openMenu(event, automationModeItems(track))}>
    <i className="automation-dot" />{entry.label}
  </button>;
}

export function GlobalAutomationModes() {
  const playing = useStore((s) => !!s.session?.playing);
  return <>
    <button className="btn small" disabled={playing} onClick={() => cmd("track.automation_mode", { all: true, mode: "read" })}>全部设为读取</button>
    <button className="btn small" disabled={playing} onClick={() => cmd("track.automation_mode", { all: true, mode: "off" })}>全部关闭自动化</button>
  </>;
}
