import { MidiMappingSettings } from "./MidiMapping";
import { Recovery } from "./Recovery";
import { StartupSettings } from "./ProjectHub";
import { PluginScanSettings } from "./PluginScanSettings";
import { PRESETS, useTheme, type ThemeBase } from "../lib/theme";
import { updatePreferences, usePreferences } from "../lib/preferences";
import { useEffect, useState } from "react";
import { backend, useStore } from "../store";
import * as I from "./Icons";
import { AnalysisNotices } from "./AudioAnalysis";
import { SmartTempoSettings } from "./SmartTempo";
import { RecordingSettings } from "./RecordingSettings";
import { ScoreLookPicker } from "./ScoreLook";

const EDITABLE: [keyof ThemeBase, string][] = [
  ["accent", "强调色"], ["bg", "背景"], ["panel", "面板"], ["text", "文字"],
  ["playhead", "播放头"], ["cycle", "循环区"], ["mute", "静音按钮"], ["solo", "独奏按钮"],
];

const UI_SIZES = [0.8, 0.9, 1, 1.1, 1.25, 1.5];

/** Interface size, like the zoom setting in Live/Bitwig preferences: one fixed choice, not a gesture. */
function InterfaceSize() {
  const [zoom, setZoom] = useState<number | null>(null);
  useEffect(() => { void backend.uiZoom?.().then(setZoom); }, []);
  if (!backend.uiZoom) return null;
  const pick = (f: number) => { setZoom(f); void backend.uiZoom?.(f).then(setZoom); };
  return <div>
    <div className="label" style={{ marginBottom: 8 }}>界面大小</div>
    <div className="seg ui-size" role="radiogroup" aria-label="界面大小">
      {UI_SIZES.map((f) => <button key={f} role="radio" aria-checked={zoom !== null && Math.abs(zoom - f) < 0.001}
        className={"btn small" + (zoom !== null && Math.abs(zoom - f) < 0.001 ? " on" : "")} onClick={() => pick(f)}>{Math.round(f * 100)}%</button>)}
    </div>
    <div className="settings-hint">100% 跟随 Windows 显示缩放。Ctrl+滚轮只缩放鼠标下的时间轴，不改变界面大小。</div>
  </div>;
}

export function Settings() {
  const show = useStore((s) => s.showSettings);
  const set = useStore((s) => s.set);
  const theme = useTheme();
  const returnToPlayStart = usePreferences((s) => s.returnToPlayStart);
  if (!show) return null;
  const base = theme.base;
  return (
    <div className="modal-back" onPointerDown={() => set({ showSettings: false })}>
      <div className="modal" role="dialog" aria-modal="true" aria-label="播放与外观设置"
        style={{ width: "min(720px, calc(100vw - 32px))" }} onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead"><span className="title">设置</span><button className="btn flat icon small" aria-label="关闭设置" onClick={() => set({ showSettings: false })}><I.X size={13} /></button></div>
        <div className="settings"><InterfaceSize /><StartupSettings /><Recovery settings /><PluginScanSettings /><MidiMappingSettings />
          <div>
            <div className="label" style={{ marginBottom: 8 }}>播放</div>
            <label className="addtrack-check">
              <input type="checkbox" checked={returnToPlayStart}
                onChange={(e) => updatePreferences({ returnToPlayStart: e.target.checked })} />
              暂停后返回本次播放起点
            </label>
            <div className="settings-hint">关闭后，播放头停在按下暂停时的位置。</div>
          </div>
          <RecordingSettings />
          <div>
            <div className="label" style={{ marginBottom: 8 }}>外观预设</div>
            <div className="presets">
              {PRESETS.map((p) => (
                <div key={p.id} className={"preset" + (theme.preset === p.id ? " on" : "")} onClick={() => theme.setPreset(p.id)}>
                  <div className="sw" style={{ background: p.base.bg }}>
                    <div style={{ position: "absolute", left: 0, top: 0, bottom: 0, width: "30%", background: p.base.panel }} />
                    {p.base.trackColors.slice(0, 3).map((c, i) => <i key={c} style={{ left: `${36 + i * 8}%`, top: 8 + i * 14, width: "38%", background: c }} />)}
                    <span style={{ position: "absolute", right: 5, bottom: 5, width: 12, height: 12, borderRadius: 3, background: p.base.accent }} />
                  </div>
                  <span className="nm" style={{ color: theme.preset === p.id ? "var(--accent)" : undefined }}>{p.name}</span>
                  <span className="nt">{p.note}</span>
                </div>
              ))}
            </div>
          </div>
          <div>
            <div style={{ display: "flex", alignItems: "center", marginBottom: 8 }}>
              <span className="label" style={{ flex: 1 }}>自定义颜色（在预设基础上修改）</span>
              {Object.keys(theme.overrides).length > 0 && <button className="btn small" onClick={theme.reset}>恢复预设</button>}
            </div>
            <div className="colors">
              {EDITABLE.map(([k, label]) => (
                <label key={k} className="cpick">
                  <input type="color" value={base[k] as string} onChange={(e) => theme.override({ [k]: e.target.value })} />
                  <span>{label}</span>
                </label>
              ))}
            </div>
          </div>
          <div>
            <div className="label" style={{ marginBottom: 8 }}>新轨道颜色</div>
            <div className="palette-edit">
              {base.trackColors.map((c, i) => (
                <label key={i} className="cpick" title={`第 ${i + 1} 个颜色`}>
                  <input type="color" value={c} onChange={(e) => {
                    const next = [...base.trackColors]; next[i] = e.target.value;
                    theme.override({ trackColors: next });
                  }} />
                </label>
              ))}
            </div>
          </div>
          <div>
            <div className="label" style={{ marginBottom: 8 }}>乐谱配色</div>
            <ScoreLookPicker />
            <div className="settings-hint">“跟随主题”会随外观预设和自定义颜色一起变化；换预设不会改掉白纸或自定义的选择。</div>
          </div>
          <SmartTempoSettings /><AnalysisNotices />
          <div style={{ color: "var(--text-3)", fontSize: 11 }}>设置会自动保存，下次启动沿用。已有轨道的颜色可以在检查器里逐条修改。</div>
        </div>
      </div>
    </div>
  );
}
