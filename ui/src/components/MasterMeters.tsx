// Master metering beyond the peak meter: a phase-correlation bar on the master strip, and a panel with
// momentary / short-term / integrated loudness, LRA, true peak, K-System RMS meters and the loudness history.
// Data: the host's master loudness analyser (afm_meters.masterLoudness, or plugin.telemetry {instanceId: "master"}).
import { useEffect, useState } from "react";
import { createPortal } from "react-dom";
import { create } from "zustand";
import type { BuiltinTelemetry } from "../bridge/types";
import { useCanvas } from "../lib/canvas";
import { K_SCALES, correlationText, historyWindow, kPosition, kReading, kZone, levelText, type KScale } from "../lib/masterMeters";
import { backend, cmd, useStore } from "../store";
import { token } from "./device/theme";
import * as I from "./Icons";
import { Select } from "./Select";

const panelStore = create<{ open: boolean }>(() => ({ open: false }));
const PREFS_KEY = "afm.masterMeters";
type Prefs = { scale: KScale; target: number; seconds: number };
function loadPrefs(): Prefs {
  try { return { scale: 14, target: -14, seconds: 60, ...JSON.parse(localStorage.getItem(PREFS_KEY) ?? "{}") }; }
  catch { return { scale: 14, target: -14, seconds: 60 }; }
}

function useMasterLoudness() {
  const [data, setData] = useState<BuiltinTelemetry>();
  const project = useStore((st) => st.session?.projectPath);
  useEffect(() => {
    let active = true, lastMeterAt = -Infinity;
    const poll = async () => {
      if (performance.now() - lastMeterAt < 1500) return;   // the meter stream already carries it
      const response = await backend.request<BuiltinTelemetry>("plugin.telemetry", { instanceId: "master" });
      if (active && response.ok && response.result) setData(response.result);
    };
    void poll();
    const timer = setInterval(poll, backend.native === false ? 250 : 1000);
    const off = backend.on("afm_meters", (meters) => {
      if (meters.masterLoudness) { lastMeterAt = performance.now(); setData(meters.masterLoudness); }
    });
    return () => { active = false; clearInterval(timer); off(); };
  }, [project]);
  return data;
}

/** Compact strip readout: correlation bar and the K-System reading; click opens the panel. */
export function MasterMeters() {
  const data = useMasterLoudness();
  const playing = useStore((st) => !!st.session?.playing);
  const [prefs] = useState(loadPrefs);
  const loudness = data?.loudness;
  const silent = !playing || (loudness?.momentary ?? -120) <= -70;
  const correlation = loudness?.correlation;
  const tone = correlationText(correlation, silent);
  const rms = loudness?.rmsDb ? Math.max(loudness.rmsDb[0], loudness.rmsDb[1]) : undefined;
  const k = kReading(silent ? undefined : rms, prefs.scale);
  return <button type="button" className="master-meters" title="主输出表：相位相关、K-System、响度历史（点击展开）" onClick={() => panelStore.setState({ open: true })}>
    <span className={"corr-bar " + tone.tone} aria-label={`相位相关 ${silent || correlation === undefined ? "—" : correlation.toFixed(2)}`}>
      <span className="corr-mark" style={{ left: `${((silent ? 0 : correlation ?? 0) + 1) * 50}%` }} />
    </span>
    <span className={"k-read " + kZone(k)}>K{prefs.scale} {k === null ? "—" : `${k > 0 ? "+" : ""}${k.toFixed(1)}`}</span>
  </button>;
}

export function MasterMetersDialog() {
  const open = panelStore((st) => st.open);
  return open ? <MasterMetersPanel close={() => panelStore.setState({ open: false })} /> : null;
}

function MasterMetersPanel({ close }: { close: () => void }) {
  const data = useMasterLoudness();
  const playing = useStore((st) => !!st.session?.playing);
  const [prefs, setPrefsState] = useState(loadPrefs);
  const setPrefs = (patch: Partial<Prefs>) => {
    const next = { ...prefs, ...patch };
    setPrefsState(next);
    try { localStorage.setItem(PREFS_KEY, JSON.stringify(next)); } catch { /* per-viewer convenience only */ }
  };
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape") close(); };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [close]);
  const l = data?.loudness;
  const silent = !playing || (l?.momentary ?? -120) <= -70;
  const correlation = silent ? undefined : l?.correlation;
  const tone = correlationText(l?.correlation, silent);
  const rows = historyWindow(l?.history, prefs.seconds);
  const history = useCanvas((g, w, h) => {
    const top = -6, bottom = -42;
    const y = (lufs: number) => (top - Math.max(bottom, Math.min(top, lufs))) / (top - bottom) * (h - 22) + 8;
    g.font = '9px "JetBrains Mono", monospace';
    for (let lufs = top; lufs >= bottom; lufs -= 6) {
      g.strokeStyle = token("--dev-grid"); g.lineWidth = 1; g.setLineDash([1, 2.5]);
      g.beginPath(); g.moveTo(26, Math.round(y(lufs)) + .5); g.lineTo(w, Math.round(y(lufs)) + .5); g.stroke();
      g.setLineDash([]); g.fillStyle = token("--dev-axis"); g.fillText(String(lufs), 2, y(lufs) + 3);
    }
    g.fillStyle = token("--dev-curve-fill");
    g.fillRect(26, y(prefs.target + 1), w - 26, y(prefs.target - 1) - y(prefs.target + 1));
    if (rows.length < 2) return;
    const start = rows[rows.length - 1][0] - prefs.seconds;
    const x = (t: number) => 26 + (t - start) / prefs.seconds * (w - 28);
    const trace = (column: number, colour: string, width: number) => {
      g.strokeStyle = colour; g.lineWidth = width; g.lineJoin = "round"; g.beginPath();
      let pen = false;
      for (const row of rows) {
        if (row[column] <= -69) { pen = false; continue; }
        if (pen) g.lineTo(x(row[0]), y(row[column])); else g.moveTo(x(row[0]), y(row[column]));
        pen = true;
      }
      g.stroke();
    };
    trace(1, token("--dev-signal-peak"), 1);
    trace(2, token("--dev-curve"), 1.6);
    const last = rows[rows.length - 1][3];
    if (last > -69) {
      g.strokeStyle = token("--dev-ok"); g.setLineDash([4, 3]); g.lineWidth = 1;
      g.beginPath(); g.moveTo(26, y(last)); g.lineTo(w, y(last)); g.stroke(); g.setLineDash([]);
    }
    g.fillStyle = token("--dev-axis");
    g.fillText(`${prefs.seconds >= 60 ? prefs.seconds / 60 + " 分钟" : prefs.seconds + " 秒"}`, w - 46, h - 2);
  }, { signature: () => [data, prefs.seconds, prefs.target] });
  const k = (index: 0 | 1) => kReading(silent ? undefined : l?.rmsDb?.[index], prefs.scale);
  const kMeter = (index: 0 | 1) => {
    const reading = k(index);
    return <div className="k-meter" aria-label={`${index ? "右" : "左"} K-${prefs.scale} ${reading ?? "—"}`}>
      <span className={"k-fill " + kZone(reading)} style={{ height: `${kPosition(reading, prefs.scale) * 100}%` }} />
      <span className="k-zero" style={{ bottom: `${kPosition(0, prefs.scale) * 100}%` }} />
    </div>;
  };
  const readout = (label: string, value: number | undefined, unit: string, title: string, warn?: boolean) =>
    <div className={"mm-readout" + (warn ? " warn" : "")} title={title}><span className="label">{label}</span><b>{levelText(value)}</b><small>{unit}</small></div>;
  return createPortal(
    <div className="modal-back" onPointerDown={close}>
      <section className="modal master-meters-dialog" role="dialog" aria-modal="true" aria-label="主输出表" onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead"><I.Sliders size={14} /><span>主输出表</span>
          <span className="mixer-fill" />
          <button className="btn small flat" title="从现在开始重新累计积分响度、LRA 和最大值" onClick={() => void cmd("plugin.analysis_reset", { instanceId: "master" })}>重置测量</button>
          <button className="btn icon flat" autoFocus title="关闭" onClick={close}><I.X size={14} /></button></div>
        <div className="mm-body">
          <div className="mm-readouts">
            {readout("瞬时 M", l?.momentary, "LUFS", "400 ms 窗口的响度")}
            {readout("短期 S", l?.shortTerm, "LUFS", "3 秒窗口的响度")}
            {readout("积分 I", l?.integrated, "LUFS", "从开始测量起的整体响度（带门限）", (l?.integrated ?? -120) > prefs.target + 1)}
            {readout("LRA", l?.lra, "LU", "响度范围：动态大小")}
            {readout("真峰值", l?.truePeakDbTP, "dBTP", "4 倍过采样的峰值，超过 −1 dBTP 转码后可能失真", (l?.truePeakDbTP ?? -120) > -1)}
            {readout("最大短期", l?.maximumShortTerm, "LUFS", "测量期间短期响度的最大值")}
          </div>
          <div className="mm-main">
            <div className="mm-history">
              <div className="mm-head"><span className="label">响度历史（橙：短期，浅色：瞬时，绿虚线：积分）</span>
                <span className="mixer-fill" />
                {[60, 300].map((s) => <button key={s} type="button" className="dev-toggle" aria-pressed={prefs.seconds === s} onClick={() => setPrefs({ seconds: s })}>{s >= 60 ? `${s / 60} 分钟` : `${s} 秒`}</button>)}
                <Select className="input" aria-label="目标响度" value={prefs.target} onChange={(e) => setPrefs({ target: Number(e.target.value) })}>
                  {[-9, -11, -14, -16, -23].map((t) => <option key={t} value={t}>目标 {t} LUFS</option>)}
                </Select>
              </div>
              <canvas ref={history} className="dev-display mm-history-canvas" />
            </div>
            <div className="mm-k">
              <div className="mm-head"><span className="label">K-System</span></div>
              <div className="mm-k-scales" role="group" aria-label="K-System 刻度">
                {K_SCALES.map((s) => <button key={s.scale} type="button" className="dev-toggle" aria-pressed={prefs.scale === s.scale} title={s.note}
                  onClick={() => setPrefs({ scale: s.scale })}>{s.label}</button>)}
              </div>
              <div className="mm-k-pair">{kMeter(0)}{kMeter(1)}</div>
              <div className={"mm-k-value " + kZone(Math.max(k(0) ?? -99, k(1) ?? -99) > -99 ? Math.max(k(0) ?? -99, k(1) ?? -99) : null)}>
                {(() => { const v = Math.max(k(0) ?? -99, k(1) ?? -99); return v <= -99 ? "—" : `${v > 0 ? "+" : ""}${v.toFixed(1)}`; })()}</div>
            </div>
          </div>
          <div className="mm-corr">
            <span className="label">相位相关</span>
            <div className={"corr-scale " + tone.tone}>
              <span className="corr-tick" style={{ left: "0%" }}>−1</span><span className="corr-tick" style={{ left: "50%" }}>0</span><span className="corr-tick" style={{ left: "100%" }}>+1</span>
              <span className="corr-mark" style={{ left: `${((correlation ?? 0) + 1) * 50}%` }} />
            </div>
            <b className={"corr-value " + tone.tone}>{correlation === undefined ? "—" : correlation.toFixed(2)}</b>
            <span className="label">{tone.label}</span>
          </div>
        </div>
      </section>
    </div>, document.body);
}
