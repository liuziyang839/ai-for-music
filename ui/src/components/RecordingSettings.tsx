// Settings → 录音: the host's global recording preferences (recording.settings / recording.settings_set), kept outside
// any project like Logic's and Cubase's recording preferences.
import { useEffect, useState } from "react";
import { backend, useStore } from "../store";
import { Select } from "./Select";

export type RecordingPreferences = { returnToStart: boolean; bitDepth: 16 | 24 | 32; offsetMs: number; audioFolder: boolean };
const DEFAULTS: RecordingPreferences = { returnToStart: true, bitDepth: 24, offsetMs: 0, audioFolder: true };

export function RecordingSettings() {
  const [prefs, setPrefs] = useState<RecordingPreferences>(DEFAULTS);
  const [offset, setOffset] = useState("0");
  const [pending, setPending] = useState(false);
  useEffect(() => {
    void backend.request<RecordingPreferences>("recording.settings").then((response) => {
      if (response.ok && response.result) { setPrefs({ ...DEFAULTS, ...response.result }); setOffset(String(response.result.offsetMs ?? 0)); }
    });
  }, []);
  const save = async (change: Partial<RecordingPreferences>) => {
    setPending(true);
    try {
      const response = await backend.request<RecordingPreferences>("recording.settings_set", change);
      if (response.ok && response.result) { setPrefs({ ...DEFAULTS, ...response.result }); setOffset(String(response.result.offsetMs ?? 0)); }
      else useStore.getState().toast(response.error || "无法保存录音设置", "error");
    } finally { setPending(false); }
  };
  const commitOffset = () => {
    const value = Math.round(Math.max(-200, Math.min(200, Number(offset) || 0)) * 10) / 10;
    if (value !== prefs.offsetMs) void save({ offsetMs: value }); else setOffset(String(value));
  };
  return (
    <div className="recording-settings">
      <div className="label" style={{ marginBottom: 8 }}>录音</div>
      <div className="recording-settings-row">
        <button type="button" className="dev-toggle" aria-pressed={prefs.returnToStart} disabled={pending}
          onClick={() => void save({ returnToStart: !prefs.returnToStart })}>录完后回到开始录音的位置</button>
        <button type="button" className="dev-toggle" aria-pressed={prefs.audioFolder} disabled={pending}
          onClick={() => void save({ audioFolder: !prefs.audioFolder })}>录音文件放进工程的 Audio Files 文件夹</button>
      </div>
      <div className="recording-settings-grid">
        <span>录音格式</span>
        <Select className="input" value={prefs.bitDepth} disabled={pending} aria-label="录音位深"
          onChange={(e) => void save({ bitDepth: Number(e.target.value) as RecordingPreferences["bitDepth"] })}>
          <option value={24}>WAV 24 位（推荐）</option>
          <option value={32}>WAV 32 位浮点（余量最大，文件更大）</option>
          <option value={16}>WAV 16 位</option>
        </Select>
        <span>录音偏移</span>
        <label className="recording-offset">
          <input className="input" type="number" min={-200} max={200} step={0.1} value={offset} disabled={pending} aria-label="录音偏移（毫秒）"
            onChange={(e) => setOffset(e.target.value)} onBlur={commitOffset}
            onKeyDown={(e) => { e.stopPropagation(); if (e.key === "Enter") (e.target as HTMLInputElement).blur(); }} />
          <span>毫秒</span>
        </label>
      </div>
      <div className="settings-hint">
        停止录音后，播放头回到按下录音时的位置（和 Logic、Cubase 一样）；关闭后停在录音结束的地方。
        声卡驱动报告的延迟会自动补偿；如果用回环线测出录进来的声音仍然偏早或偏晚，在“录音偏移”里填正数让录音往后移、负数往前移。
        这些设置对所有工程生效，下一次开始录音时应用。
      </div>
    </div>
  );
}
