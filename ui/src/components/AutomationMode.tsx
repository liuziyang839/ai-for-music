import type { Track } from "../bridge/types";
import { cmd, useStore } from "../store";

export function AutomationMode({ track }: { track: Track }) {
  const playing = useStore((s) => !!s.session?.playing);
  const mode = track.automationMode ?? "read";
  return <select className={`automation-mode mode-${mode}${track.automationWriting ? " writing" : ""}`}
    aria-label={`${track.name} 自动化模式`} title={track.automationWriting ? "正在写入自动化" : "自动化模式"}
    value={mode} disabled={playing} onPointerDown={(e) => e.stopPropagation()}
    onChange={(e) => cmd("track.automation_mode", { trackId: track.id, mode: e.target.value })}>
    <option value="off">关闭</option>
    <option value="read">读取</option>
    <option value="touch">触碰</option>
    <option value="latch">锁存</option>
    <option value="write">写入</option>
  </select>;
}

export function GlobalAutomationModes() {
  const playing = useStore((s) => !!s.session?.playing);
  return <>
    <button className="btn small" disabled={playing} onClick={() => cmd("track.automation_mode", { all: true, mode: "read" })}>全部设为读取</button>
    <button className="btn small" disabled={playing} onClick={() => cmd("track.automation_mode", { all: true, mode: "off" })}>全部关闭自动化</button>
  </>;
}
