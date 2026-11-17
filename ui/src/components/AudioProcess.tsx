// Non-destructive audio clip processing (clip.audio_set / clip.normalize): transpose with
// fine tune, reverse, polarity, channel mode, clip pan and normalize. Modelled on Cubase's
// Direct Offline Processing set and Ableton's clip Transpose/Detune, but every change is a
// clip property: one undo step, the source file is never rewritten.
import type { Clip } from "../bridge/types";
import { cmd, useStore } from "../store";
import type { MenuItem } from "./Menu";
import { ValueKnob } from "./device/kit";
import { Select } from "./Select";

export type ChannelMode = "stereo" | "left" | "right" | "mono" | "swap";
type Processed = Clip & { transpose?: number; reversed?: boolean; polarityInverted?: boolean; channels?: ChannelMode; pan?: number; sourceChannels?: 1 | 2 };

export const CHANNEL_MODES: { id: ChannelMode; label: string; tip: string }[] = [
  { id: "stereo", label: "立体声", tip: "保持原样" },
  { id: "left", label: "仅左", tip: "只用左声道，放到两边" },
  { id: "right", label: "仅右", tip: "只用右声道，放到两边" },
  { id: "mono", label: "单声道", tip: "左右合并为单声道" },
  { id: "swap", label: "交换", tip: "左右声道互换" },
];

const set = (clip: Clip, fields: Record<string, unknown>) => cmd("clip.audio_set", { clipId: clip.id, ...fields });
export const normalize = async (clip: Clip, targetDb = -0.1) => {
  const r = await cmd<{ gainDb: number; peakDb: number }>("clip.normalize", { clipId: clip.id, targetDb });
  if (r) useStore.getState().toast(`已标准化：峰值 ${r.peakDb.toFixed(1)} dB → ${targetDb} dB（增益 ${r.gainDb >= 0 ? "+" : ""}${r.gainDb.toFixed(1)} dB）`, "info");
};

/** Split a transpose value into whole semitones and cents (−50..+50) for display. */
export function splitTranspose(value: number) {
  const semis = Math.round(value);
  return { semis, cents: Math.round((value - semis) * 100) };
}
export const transposeText = (value: number) => {
  const { semis, cents } = splitTranspose(value);
  if (!semis && !cents) return "原调";
  return `${semis > 0 ? "+" : ""}${semis} 半音${cents ? ` ${cents > 0 ? "+" : ""}${cents} 音分` : ""}`;
};
const clampSemis = (v: number) => Math.max(-24, Math.min(24, v));

export function audioProcessItems(raw: Clip, locked = false): MenuItem[] {
  const clip = raw as Processed;
  const t = clip.transpose ?? 0;
  return [
    { header: "音频处理" },
    { label: "升高半音", kbd: transposeText(t), disabled: locked || t >= 24, action: () => void set(clip, { transpose: clampSemis(Math.round(t) + 1) }) },
    { label: "降低半音", disabled: locked || t <= -24, action: () => void set(clip, { transpose: clampSemis(Math.round(t) - 1) }) },
    ...(t ? [{ label: "恢复原调", disabled: locked, action: () => void set(clip, { transpose: 0 }) }] : []),
    { label: "反转", checked: !!clip.reversed, disabled: locked, action: () => void set(clip, { reversed: !clip.reversed }) },
    { label: "相位反转", checked: !!clip.polarityInverted, disabled: locked, action: () => void set(clip, { polarityInverted: !clip.polarityInverted }) },
    { label: "标准化到 −0.1 dB", note: "调整片段增益，不改原文件", disabled: locked, action: () => void normalize(clip) },
  ];
}

export function AudioProcess({ clip: raw, locked }: { clip: Clip; locked: boolean }) {
  const clip = raw as Processed;
  const t = clip.transpose ?? 0;
  const { semis, cents } = splitTranspose(t);
  const mono = clip.sourceChannels === 1;
  const channels = clip.channels ?? "stereo";
  const pan = clip.pan ?? 0;
  return <div className="aproc">
    <div className="aproc-row">
      <span className="label">转调</span>
      <span className="aproc-stepper" role="group" aria-label="转调（半音）">
        <button type="button" disabled={locked || semis <= -24} aria-label="降低半音" onClick={() => void set(clip, { transpose: clampSemis(semis - 1) + cents / 100 })}>−</button>
        <span title="双击恢复原调" onDoubleClick={() => !locked && t && void set(clip, { transpose: 0 })}>{semis > 0 ? "+" : ""}{semis}</span>
        <button type="button" disabled={locked || semis >= 24} aria-label="升高半音" onClick={() => void set(clip, { transpose: clampSemis(semis + 1) + cents / 100 })}>+</button>
      </span>
      <span className="aproc-unit">半音</span>
    </div>
    <div className="aproc-row">
      <span className="label">声道</span>
      <Select className="aproc-channels" aria-label="声道" value={channels} disabled={locked}
        title={mono ? "单声道音频只能使用立体声模式" : CHANNEL_MODES.find((m) => m.id === channels)?.tip}
        onChange={(e) => void set(clip, { channels: e.target.value })}>
        {CHANNEL_MODES.map((m) => <option key={m.id} value={m.id} disabled={mono && m.id !== "stereo"} title={m.tip}>{m.label}</option>)}
      </Select>
    </div>
    <div className="aproc-knobs">
      <ValueKnob label="微调" size="s" value={cents} min={-50} max={50} defaultValue={0} bipolar disabled={locked}
        format={(v) => `${v > 0 ? "+" : ""}${Math.round(v)} 音分`} title="以音分微调音高（100 音分 = 1 半音），保持时长"
        onCommit={(v) => void set(clip, { transpose: Math.max(-24, Math.min(24, semis + Math.round(v) / 100)) })} />
      <ValueKnob label="声像" size="s" value={pan * 100} min={-100} max={100} defaultValue={0} bipolar disabled={locked}
        format={(v) => Math.round(v) === 0 ? "居中" : `${Math.abs(Math.round(v))}${v < 0 ? " 左" : " 右"}`}
        title="片段声像，叠加在轨道声像之前" onCommit={(v) => void set(clip, { pan: Math.round(v) / 100 })} />
    </div>
    <div className="aproc-actions">
      <button type="button" className={"btn small" + (clip.reversed ? " on" : "")} aria-pressed={!!clip.reversed} disabled={locked}
        title="倒着播放这个片段（不改原文件）" onClick={() => void set(clip, { reversed: !clip.reversed })}>反转</button>
      <button type="button" className={"btn small" + (clip.polarityInverted ? " on" : "")} aria-pressed={!!clip.polarityInverted} disabled={locked}
        title="相位反转（极性取反），用于修正多麦克风录音的相位抵消" onClick={() => void set(clip, { polarityInverted: !clip.polarityInverted })}>Ø 相位</button>
      <button type="button" className="btn small" disabled={locked} title="把片段增益调到峰值为 −0.1 dB（不改原文件）"
        onClick={() => void normalize(clip)}>标准化</button>
    </div>
  </div>;
}
