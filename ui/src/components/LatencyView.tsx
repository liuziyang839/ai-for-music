// Whole signal-chain latency view: every track's plugin latency, the path through buses to the master,
// the delay compensation the engine adds, the master chain and the audio device. Read-only (routing.latency).
import { useEffect, useState } from "react";
import { createPortal } from "react-dom";
import { create } from "zustand";
import { cmd, useStore } from "../store";
import { engineMismatch, largestPlugins, latencyRows, samplesText, type LatencyPlugin, type LatencyReport } from "../lib/latency";
import { leafPlugins, openPluginEditor } from "../plugins";
import * as I from "./Icons";

const panel = create<{ open: boolean }>(() => ({ open: false }));
export const openLatencyView = () => panel.setState({ open: true });

/** Compact readout for toolbars: total plugin delay compensation, opens the full view. */
export function LatencyBadge() {
  const report = useLatencyReport(true);
  if (!report) return null;
  const ms = report.totalSamples * 1000 / report.sampleRate;
  return <button type="button" className={"btn small latency-badge" + (ms >= 20 ? " high" : "")} onClick={openLatencyView}
    title="整条信号链的插件延迟（引擎自动补偿）· 点击查看每条轨道">
    <I.Chain size={12} />延迟 {ms.toFixed(ms >= 10 ? 0 : 1)} ms
  </button>;
}

/** Opens a plugin from the report by its instance id (built-in devices open in the device dock). */
function openById(id: string) {
  const session = useStore.getState().session;
  const plugin = [...(session?.tracks ?? []).flatMap((t) => leafPlugins(t.plugins)), ...leafPlugins(session?.master.plugins ?? [])].find((p) => p.id === id);
  if (plugin) void openPluginEditor(plugin);
}

function useLatencyReport(enabled: boolean) {
  const revision = useStore((st) => st.session?.revision);
  const [report, setReport] = useState<LatencyReport | null>(null);
  useEffect(() => {
    if (!enabled) return;
    let live = true;
    void cmd<LatencyReport>("routing.latency").then((r) => { if (live && r) setReport(r); });
    return () => { live = false; };
  }, [enabled, revision]);
  return report;
}

export function LatencyDialog() {
  const open = panel((st) => st.open);
  return open ? <LatencyPanel close={() => panel.setState({ open: false })} /> : null;
}

function LatencyPanel({ close }: { close: () => void }) {
  const report = useLatencyReport(true);
  const [unit, setUnit] = useState<"ms" | "samples">("ms");
  const [expanded, setExpanded] = useState<Set<string>>(new Set());
  const rows = latencyRows(report);
  const rate = report?.sampleRate ?? 48000;
  const fmt = (samples: number) => samplesText(samples, rate, unit) + (unit === "ms" ? " ms" : "");
  const toggle = (id: string) => setExpanded((old) => { const next = new Set(old); if (next.has(id)) next.delete(id); else next.add(id); return next; });
  const worst = largestPlugins(report);
  return createPortal(
    <div className="modal-back" onPointerDown={close}>
      <section className="modal latency-dialog" role="dialog" aria-modal="true" aria-label="信号链延迟"
        onPointerDown={(e) => e.stopPropagation()} onKeyDown={(e) => { if (e.key === "Escape") { e.stopPropagation(); close(); } }}>
        <div className="phead"><I.Chain size={14} /><span className="title">信号链延迟与补偿</span>
          <span className="latency-units" role="group" aria-label="单位">
            <button type="button" className="dev-toggle" aria-pressed={unit === "ms"} onClick={() => setUnit("ms")}>毫秒</button>
            <button type="button" className="dev-toggle" aria-pressed={unit === "samples"} onClick={() => setUnit("samples")}>样本</button>
          </span>
          <button className="btn icon flat" autoFocus title="关闭" onClick={close}><I.X size={14} /></button></div>
        {!report ? <div className="latency-body"><div className="empty">正在读取…</div></div> : <div className="latency-body">
          <div className="latency-summary">
            <div><span className="label">整体延迟（引擎补偿）</span><b>{fmt(report.totalSamples)}</b>
              {engineMismatch(report) && <span className="latency-warn" title="宿主按路由推算的数值和正在运行的引擎不一致">引擎报告 {fmt(report.engineSamples ?? 0)}</span>}</div>
            <div><span className="label">音频设备</span><b>输入 {fmt(report.device.inputSamples)} · 输出 {fmt(report.device.outputSamples)}</b>
              <span className="label">缓冲 {report.device.blockSamples} 样本 · {Math.round(rate)} Hz</span></div>
            <div><span className="label">实时监听往返（估计）</span><b>{report.device.monitorRoundTripMs.toFixed(1)} ms</b>
              <span className="label">设备输入 + 输出 + 两个缓冲 + 插件</span></div>
          </div>
          {worst.length > 0 && <div className="latency-worst"><span className="label">延迟最大的插件</span>
            {worst.map((p) => <button key={p.instanceId} className="btn flat small" title="打开插件" onClick={() => openById(p.instanceId)}>
              {p.name} <span className="label">· {p.trackName} · {fmt(p.latencySamples)}</span></button>)}</div>}
          <div className="latency-table" role="table" aria-label="每条轨道的延迟">
            <div className="latency-row head" role="row">
              <span role="columnheader">轨道</span><span role="columnheader">本轨插件</span><span role="columnheader">到主输出的路径</span>
              <span role="columnheader">补偿延迟</span><span role="columnheader" className="latency-bar-head">
                <i className="own" />本轨 <i className="downstream" />下游母线 <i className="comp" />补偿</span>
            </div>
            {rows.map((row) => <div key={row.trackId} role="rowgroup">
              <div className={"latency-row" + (row.critical && report.totalSamples > 0 ? " critical" : "")} role="row"
                title={row.critical && report.totalSamples > 0 ? "这条路径决定了整体延迟" : undefined}>
                <span role="cell" className="latency-name" style={{ paddingLeft: 6 + row.depth * 14 }}>
                  {row.plugins.length > 0 ? <button className="btn icon flat" aria-expanded={expanded.has(row.trackId)} title="展开插件"
                    onClick={() => toggle(row.trackId)}><I.Chevron size={10} /></button> : <span className="latency-spacer" />}
                  {row.name}</span>
                <span role="cell">{fmt(row.ownSamples)}</span>
                <span role="cell">{fmt(row.pathSamples)}</span>
                <span role="cell">{fmt(row.compensationSamples)}</span>
                <span role="cell" className="latency-bar" aria-hidden>
                  <i className="own" style={{ width: `${row.bar.own * 100}%` }} />
                  <i className="downstream" style={{ width: `${row.bar.downstream * 100}%` }} />
                  <i className="comp" style={{ width: `${row.bar.compensation * 100}%` }} />
                </span>
              </div>
              {expanded.has(row.trackId) && <PluginRows plugins={row.plugins} fmt={fmt} depth={row.depth} />}
              {expanded.has(row.trackId) && row.joins.filter((j) => j.kind !== "output" && j.delaySamples > 0).map((j, i) =>
                <div key={i} className="latency-row join" role="row">
                  <span role="cell" style={{ paddingLeft: 26 + row.depth * 14 }}>
                    {j.kind === "send" ? "发送汇入" : "侧链"}：{report.tracks.find((t) => t.trackId === j.fromTrackId)?.name ?? "?"}</span>
                  <span role="cell" /><span role="cell">到达 {fmt(j.tapSamples)}</span><span role="cell">+{fmt(j.delaySamples)}</span><span role="cell" />
                </div>)}
            </div>)}
            <div className="latency-row master" role="row">
              <span role="cell" className="latency-name">
                {report.master.plugins.length > 0 ? <button className="btn icon flat" aria-expanded={expanded.has("master")} title="展开插件"
                  onClick={() => toggle("master")}><I.Chevron size={10} /></button> : <span className="latency-spacer" />}主输出</span>
              <span role="cell">{fmt(report.master.ownSamples)}</span><span role="cell">{fmt(report.totalSamples)}</span>
              <span role="cell" /><span role="cell" />
            </div>
            {expanded.has("master") && <PluginRows plugins={report.master.plugins} fmt={fmt} depth={0} />}
          </div>
          <p className="latency-note">引擎在信号汇合处（母线、返回轨、侧链、主输出）把先到的信号延后对齐，所以每条轨道离开主输出的时间都等于整体延迟。
            旁通的插件在播放时仍保留延迟以免跳变；离线导出时旁通插件不参与。</p>
        </div>}
      </section>
    </div>, document.body);
}

function PluginRows({ plugins, fmt, depth }: { plugins: LatencyPlugin[]; fmt: (samples: number) => string; depth: number }) {
  return <>{plugins.map((p) => <div key={p.instanceId} className={"latency-row plugin" + (p.bypassed ? " bypassed" : "")} role="row">
    <span role="cell" style={{ paddingLeft: 26 + depth * 14 }}>
      <button className="btn flat small" title="打开插件" onClick={() => openById(p.instanceId)}>{p.name}</button>
      {p.bypassed && <span className="label"> · 已旁通</span>}</span>
    <span role="cell">{fmt(p.latencySamples)}</span>
    <span role="cell">{p.waitSamples > 0 ? `等侧链 +${fmt(p.waitSamples)}` : ""}</span>
    <span role="cell" /><span role="cell" />
  </div>)}</>;
}
