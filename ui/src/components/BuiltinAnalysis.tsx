import { useEffect, useState } from "react";
import type { BuiltinTelemetry, Plugin } from "../bridge/types";
import { useCanvas } from "../lib/canvas";
import { backend, useStore } from "../store";
import { EqualiserPanel } from "./device/EqualiserPanel";
import type { Param } from "./Devices";
import { DeviceKnob, Group, Readout, Segmented, Toggle, type DeviceContext } from "./device/kit";
import { AXIS_BOTTOM, AXIS_LEFT, drawFrequencyGrid, FONT_AXIS, token, tracePath } from "./device/theme";

export function isAnalysisType(type?: string) {
  return type === "afm_spectral_eq" || type === "afm_lufs" || type === "afm_spectrum";
}
export const frequencyToPosition = (frequency: number, maximum = 23520) => Math.log(Math.max(20, frequency) / 20) / Math.log(maximum / 20);
export const positionToFrequency = (position: number, maximum = 23520) => 20 * (maximum / 20) ** Math.max(0, Math.min(1, position));
export function normalizedParameter(parameter: Param, value: number) {
  const minimum = parameter.minimum ?? 0, maximum = parameter.maximum ?? 1;
  return Math.max(0, Math.min(1, (value - minimum) / (maximum - minimum)));
}
const formatLevel = (value?: number) => value === undefined || value <= -119 ? "−∞" : value.toFixed(1);

function useAnalysis(instanceId: string, spectrum: boolean) {
  const [data, setData] = useState<BuiltinTelemetry>();
  const project = useStore((state) => state.session?.projectPath);
  useEffect(() => {
    let active = true;
    const subscriptionId = crypto.randomUUID();
    const subscription = { instanceId, subscriptionId };
    let lastMeterAt = -Infinity;
    const refresh = async () => {
      if (spectrum) await backend.request("plugin.analysis_subscribe", { ...subscription, enabled: true });
      // Live meter events already carry the display data. Fetching full FFT
      // telemetry here would serialise thousands of bins again every second.
      if (performance.now() - lastMeterAt < 1500) return;
      const response = await backend.request<BuiltinTelemetry>("plugin.telemetry", { instanceId });
      if (active && response.ok && response.result) setData(response.result);
    };
    void refresh();
    // The browser mock has no meter stream, so previews poll faster.
    const timer = setInterval(refresh, backend.native === false ? 100 : 1000);
    const unsubscribe = backend.on("afm_meters", (meters) => {
      const value = instanceId === "master" ? meters.masterLoudness : meters.plugins?.[instanceId];
      if (value) { lastMeterAt = performance.now(); setData(value); }
    });
    return () => {
      active = false; clearInterval(timer); unsubscribe();
      if (spectrum) void backend.request("plugin.analysis_subscribe", { ...subscription, enabled: false });
    };
  }, [instanceId, spectrum, project]);
  return data;
}
export function MasterLoudness() {
  const data = useAnalysis("master", false);
  return <output className="master-loudness" title="主输出积分响度">{formatLevel(data?.loudness?.integrated)} LUFS</output>;
}

type Props = { plugin: Plugin; params: Param[]; setParameter: (parameter: Param, normalized: number) => Promise<unknown>;
  reload: () => Promise<void>; selectBand: (band: number) => void; menu?: DeviceContext["menu"] };
const deviceContext = (props: Props): DeviceContext =>
  ({ plugin: props.plugin, set: props.setParameter, reload: props.reload, menu: props.menu });
const lookup = (params: Param[]) => (id: string) => params.find((entry) => entry.id === id);

/** Colour of a loudness reading relative to the target: on target, a little hot, or over. */
const loudnessTone = (value: number | undefined, target: number) =>
  value === undefined || value <= -119 ? undefined : value > target + 2 ? "over" : value > target + .5 ? "warn" : value >= target - 1 ? "ok" : undefined;

function Loudness({ data, props }: { data?: BuiltinTelemetry; props: Props }) {
  const value = data?.loudness;
  const ctx = deviceContext(props), p = lookup(props.params);
  const target = data?.targetLUFS ?? -14;
  const canvas = useCanvas((ctx2d, width, height) => {
    // loudness (LUFS) in the left gutter, the last minute to its right
    const top = -6, bottom = -42, left = AXIS_LEFT, pad = 6;
    const y = (lufs: number) => pad + (top - Math.max(bottom, Math.min(top, lufs))) / (top - bottom) * (height - pad * 2);
    ctx2d.font = FONT_AXIS;
    for (let lufs = -6; lufs >= -42; lufs -= 6) {
      ctx2d.strokeStyle = token("--dev-grid"); ctx2d.lineWidth = 1;
      ctx2d.beginPath(); ctx2d.moveTo(left, Math.round(y(lufs)) + .5); ctx2d.lineTo(width, Math.round(y(lufs)) + .5); ctx2d.stroke();
      ctx2d.fillStyle = token("--dev-axis"); ctx2d.textBaseline = "middle";
      ctx2d.fillText(String(lufs), left - 4 - ctx2d.measureText(String(lufs)).width, y(lufs));
    }
    ctx2d.textBaseline = "alphabetic";
    ctx2d.fillStyle = token("--dev-curve-fill");
    ctx2d.fillRect(left, y(target + 1), width - left, y(target - 1) - y(target + 1));
    ctx2d.strokeStyle = token("--dev-curve"); ctx2d.setLineDash([3, 4]); ctx2d.lineWidth = 1;
    ctx2d.beginPath(); ctx2d.moveTo(left, Math.round(y(target)) + .5); ctx2d.lineTo(width, Math.round(y(target)) + .5); ctx2d.stroke(); ctx2d.setLineDash([]);
    const history = value?.history ?? [];
    const x = (index: number) => left + index / Math.max(1, history.length - 1) * (width - left);
    ctx2d.strokeStyle = token("--dev-signal-peak"); ctx2d.lineWidth = 1;
    if (tracePath(ctx2d, history.map((row, index): [number, number] => [x(index), y(row[1])]))) ctx2d.stroke();
    if (history[0]?.length > 2) {
      ctx2d.strokeStyle = token("--text"); ctx2d.lineWidth = 1.75;
      if (tracePath(ctx2d, history.map((row, index): [number, number] => [x(index), y(row[2])]))) ctx2d.stroke();
    }
  }, { followZoom: true, signature: () => [data] });
  const truePeakTone = (value?.truePeakDbTP ?? -120) > -1 ? "over" : undefined;
  return <section className="loudness-panel dev-body" aria-label="响度测量">
    <div className="dev-col" style={{ gap: 10, flex: "none" }}>
      <div className="dev-row" style={{ gap: 18 }}>
        <Readout label="短期" value={formatLevel(value?.shortTerm)} unit="LUFS" size="large" tone={loudnessTone(value?.shortTerm, target)} />
        <Readout label="积分" value={formatLevel(value?.integrated)} unit="LUFS" size="large" tone={loudnessTone(value?.integrated, target)} />
      </div>
      <div className="dev-row" style={{ gap: 18 }}>
        <Readout label="瞬时" value={formatLevel(value?.momentary)} unit="LUFS" />
        <Readout label="LRA" value={(value?.lra ?? 0).toFixed(1)} unit="LU" />
        <Readout label="真峰值" value={formatLevel(value?.truePeakDbTP)} unit="dBTP" tone={truePeakTone} />
      </div>
    </div>
    <div className="dev-display">
      <canvas ref={canvas} className="loudness-history" aria-label="最近一分钟瞬时响度历史" />
      <span className="dev-tag">最近一分钟 · 目标 {target.toFixed(0)} LUFS</span>
    </div>
    <div className="dev-controls">
      <Group title="目标"><DeviceKnob ctx={ctx} param={p("target")} label="目标" size="l" />
        <div className="dev-seg" role="group" aria-label="目标预设">
          {([["流媒体", -14], ["Apple", -16], ["广播", -23]] as const).map(([label, lufs]) => {
            const param = p("target");
            return <button key={label} type="button" aria-pressed={Math.abs(target - lufs) < .05} disabled={!param || !!param.macroId}
              onClick={() => { if (param) void ctx.set(param, normalizedParameter(param, lufs)); }}>{label}</button>;
          })}
        </div></Group>
      <Group title="测量"><Segmented ctx={ctx} param={p("running")} labels={["暂停", "测量"]} />
        <button className="btn small" onClick={() => void backend.request("plugin.analysis_reset", { instanceId: props.plugin.id })}>重置测量</button>
      </Group>
    </div>
  </section>;
}

export function BuiltinAnalysis(props: Props) {
  const data = useAnalysis(props.plugin.id, props.plugin.builtinType !== "afm_lufs");
  return props.plugin.builtinType === "afm_lufs" ? <Loudness data={data} props={props} />
    : props.plugin.builtinType === "afm_spectral_eq" ? <EqualiserPanel {...props} data={data} />
    : <SpectrumPanel {...props} data={data} />;
}

function SpectrumPanel({ plugin, params, setParameter, reload, menu, data }: Props & { data?: BuiltinTelemetry }) {
  const maximum = Math.min(24000, (data?.sampleRate ?? 48000) * .49);
  const canvas = useCanvas((ctx, width, height) => {
    const x = (frequency: number) => frequencyToPosition(frequency, maximum) * width;
    const plot = height - AXIS_BOTTOM;
    const rows = [-12, -24, -36, -48, -60, -72, -84].map((db) => ({ y: plot * (-db / 100), label: db % 24 === 0 ? String(db) : undefined }));
    const labels = drawFrequencyGrid(ctx, width, height, x, maximum, rows);
    for (const spectrum of data?.spectrum?.channels ?? []) {
      const points = (values: number[]) => {
        const list: [number, number][] = [];
        for (let bin = 0; bin < values.length; bin++) {
          const frequency = data!.spectrum!.frequenciesHz?.[bin] ?? bin * data!.spectrum!.binWidthHz;
          if (frequency < 20 || frequency > maximum) continue;
          list.push([x(frequency), plot * (1 - Math.max(0, Math.min(1, (values[bin] + 100) / 100)))]);
        }
        return list;
      };
      const average = points(spectrum.averageDb);
      if (average.length) {
        ctx.fillStyle = token("--dev-signal");
        if (tracePath(ctx, [[average[0][0], plot], ...average, [average[average.length - 1][0], plot]])) ctx.fill();
      }
      ctx.strokeStyle = token("--dev-signal-peak"); ctx.lineWidth = 1;
      if (tracePath(ctx, points(spectrum.peakHoldDb))) ctx.stroke();
    }
    labels();
  }, { followZoom: true, signature: () => [data, maximum] });
  const ctx: DeviceContext = { plugin, set: setParameter, reload, menu };
  const p = lookup(params);
  const peak = data?.spectrum?.channels.at(-1);
  return <div className="analysis-panel">
    <div className="analysis-plot">
      <canvas ref={canvas} aria-label="实时频谱" />
      {peak && <div className="dev-overlay" style={{ right: 40 }}>
        <Readout label="峰值" value={peak.peakFrequencyHz >= 1000 ? (peak.peakFrequencyHz / 1000).toFixed(2) : peak.peakFrequencyHz.toFixed(0)}
          unit={peak.peakFrequencyHz >= 1000 ? "kHz" : "Hz"} />
        <Readout label="电平" value={formatLevel(peak.peakLevelDbFS)} unit="dBFS" />
      </div>}
    </div>
    <div className="dev-controls analysis-toolbar">
      <Group title="分析"><Segmented ctx={ctx} param={p("fftSize")} labels={["1k", "2k", "4k", "8k", "16k"]} ariaLabel="FFT 大小" /></Group>
      <Group title="显示"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("averageMs")} label="平均" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("slope")} label="斜率" size="s" /></div></Group>
      <Group title="声道"><Segmented ctx={ctx} param={p("channelMode")} /><Segmented ctx={ctx} param={p("source")} /></Group>
      <Group title="保持"><div className="dev-row"><Toggle ctx={ctx} param={p("peakHold")} label="峰值保持" />
        <Toggle ctx={ctx} param={p("freeze")} label="冻结" tone="warn" /></div>
        <button className="btn small" onClick={() => void backend.request("plugin.analysis_reset", { instanceId: plugin.id })}>重置保持</button></Group>
    </div>
  </div>;
}
