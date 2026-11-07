import { PRESETS, useTheme, type ThemeBase } from "../lib/theme";
import { useStore } from "../store";
import * as I from "./Icons";

const EDITABLE: [keyof ThemeBase, string][] = [
  ["accent", "强调色"], ["bg", "背景"], ["panel", "面板"], ["text", "文字"],
  ["playhead", "播放头"], ["cycle", "循环区"], ["mute", "静音按钮"], ["solo", "独奏按钮"],
];

export function Settings() {
  const show = useStore((s) => s.showSettings);
  const set = useStore((s) => s.set);
  const theme = useTheme();
  if (!show) return null;
  const base = theme.base;
  return (
    <div className="modal-back" onPointerDown={() => set({ showSettings: false })}>
      <div className="modal" style={{ width: 720 }} onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead"><span className="title">外观</span><button className="btn flat icon small" onClick={() => set({ showSettings: false })}><I.X size={13} /></button></div>
        <div className="settings">
          <div>
            <div className="label" style={{ marginBottom: 8 }}>预设方案</div>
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
          <div style={{ color: "var(--text-3)", fontSize: 11 }}>设置会自动保存，下次启动沿用。已有轨道的颜色可以在检查器里逐条修改。</div>
        </div>
      </div>
    </div>
  );
}
