import { useEffect, useRef, useState } from "react";
import type { BuiltinTelemetry, Plugin } from "../bridge/types";
import { dragPointer, useCanvas } from "../lib/canvas";
import { LiveParameterGesture } from "../lib/liveParameter";
import { backend, refreshSession, useStore } from "../store";
import type { Param } from "./Devices";
import { DeviceKnob, Group, Readout, Segmented, Toggle, type DeviceContext } from "./device/kit";
import { bandVar, drawFrequencyGrid, token, tracePath } from "./device/theme";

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
const reportError = (error: unknown) => useStore.getState().toast(error instanceof Error ? error.message : String(error));
const BAND_TYPES = ["钟形", "低架", "高架", "低切", "高切", "带阻", "带通", "倾斜"];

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
    const top = -6, bottom = -42;
    const y = (lufs: number) => (top - Math.max(bottom, Math.min(top, lufs))) / (top - bottom) * height;
    for (let lufs = -6; lufs >= -42; lufs -= 6) {
      ctx2d.strokeStyle = token("--dev-grid"); ctx2d.lineWidth = 1;
      ctx2d.beginPath(); ctx2d.moveTo(0, Math.round(y(lufs)) + .5); ctx2d.lineTo(width, Math.round(y(lufs)) + .5); ctx2d.stroke();
      ctx2d.font = '9px "JetBrains Mono", monospace'; ctx2d.fillStyle = token("--dev-axis"); ctx2d.fillText(String(lufs), 4, y(lufs) - 3);
    }
    ctx2d.fillStyle = token("--dev-curve-fill");
    ctx2d.fillRect(0, y(target + 1), width, y(target - 1) - y(target + 1));
    ctx2d.strokeStyle = token("--dev-curve"); ctx2d.setLineDash([3, 4]); ctx2d.lineWidth = 1;
    ctx2d.beginPath(); ctx2d.moveTo(0, Math.round(y(target)) + .5); ctx2d.lineTo(width, Math.round(y(target)) + .5); ctx2d.stroke(); ctx2d.setLineDash([]);
    const history = value?.history ?? [];
    const x = (index: number) => index / Math.max(1, history.length - 1) * width;
    ctx2d.strokeStyle = token("--dev-signal-peak"); ctx2d.lineWidth = 1;
    if (tracePath(ctx2d, history.map((row, index): [number, number] => [x(index), y(row[1])]))) ctx2d.stroke();
    if (history[0]?.length > 2) {
      ctx2d.strokeStyle = token("--text"); ctx2d.lineWidth = 1.75;
      if (tracePath(ctx2d, history.map((row, index): [number, number] => [x(index), y(row[2])]))) ctx2d.stroke();
    }
  }, { signature: () => [data] });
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
      <span className="dev-tag" style={{ left: "auto", right: 8 }}>目标 {target.toFixed(0)} LUFS</span>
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
    : <SpectrumPanel {...props} data={data} />;
}

function SpectrumPanel({ plugin, params, setParameter, reload, selectBand, menu, data }: Props & { data?: BuiltinTelemetry }) {
  const equaliser = plugin.builtinType === "afm_spectral_eq";
  const [selected, setSelected] = useState(0);
  const [channel, setChannel] = useState<"leftDb" | "rightDb" | "midDb" | "sideDb">("leftDb");
  const [preview, setPreview] = useState<Record<string, number>>({});
  const wrapper = useRef<HTMLDivElement>(null);
  const cancelGesture = useRef<(() => void) | undefined>();
  const maximum = Math.min(24000, (data?.sampleRate ?? 48000) * .49);
  const parameter = (band: number, name: string) => params.find((entry) => entry.id === `b${band + 1}.${name}`);
  const physical = (band: number, name: string, fallback: number) => {
    const entry = parameter(band, name);
    if (!entry) return fallback;
    const live = data?.response?.bands?.[band]?.[name];
    if (live !== undefined && preview[entry.id] === undefined) return live;
    return (entry.minimum ?? 0) + (preview[entry.id] ?? entry.normalized) * ((entry.maximum ?? 1) - (entry.minimum ?? 0));
  };
  const choose = (band: number) => {
    setSelected(band); selectBand(band);
    const target = Math.round(physical(band, "channel", 0));
    setChannel(target === 1 ? "midDb" : target === 2 ? "sideDb" : target === 4 ? "rightDb" : "leftDb");
  };
  const latest = useRef({ parameter, physical, choose, setParameter });
  latest.current = { parameter, physical, choose, setParameter };
  useEffect(() => {
    const element = wrapper.current;
    if (!element) return;
    const wheel = (event: WheelEvent) => {
      const node = (event.target as HTMLElement).closest<HTMLElement>("[data-eq-band]");
      if (!node) return;
      const band = Number(node.dataset.eqBand), current = latest.current;
      const q = current.parameter(band, "q");
      if (!q || q.macroId) return;
      event.preventDefault(); event.stopPropagation(); current.choose(band);
      void current.setParameter(q, normalizedParameter(q, current.physical(band, "q", .707) * Math.exp(-event.deltaY * .002)));
    };
    element.addEventListener("wheel", wheel, { passive: false });
    return () => { element.removeEventListener("wheel", wheel); cancelGesture.current?.(); };
  }, [plugin.id]);
  const canvas = useCanvas((ctx, width, height) => {
    const x = (frequency: number) => frequencyToPosition(frequency, maximum) * width;
    const plot = height - 14;
    const rows = equaliser
      ? [24, 18, 12, 6, 0, -6, -12, -18, -24].map((db) => ({ y: height * (.5 - db / 60), label: db % 12 === 0 ? `${db > 0 ? "+" : ""}${db}` : undefined, strong: db === 0 }))
      : [-12, -24, -36, -48, -60, -72, -84].map((db) => ({ y: plot * (-db / 100), label: db % 24 === 0 ? String(db) : undefined }));
    drawFrequencyGrid(ctx, width, height, x, maximum, rows);
    const spectra = data?.spectrum?.channels ?? [];
    for (const [index, spectrum] of spectra.entries()) {
      const points = (values: number[]) => {
        const list: [number, number][] = [];
        for (let bin = 0; bin < values.length; bin++) {
          const frequency = data!.spectrum!.frequenciesHz?.[bin] ?? bin * data!.spectrum!.binWidthHz;
          if (frequency < 20 || frequency > maximum) continue;
          list.push([x(frequency), plot * (1 - Math.max(0, Math.min(1, (values[bin] + 100) / 100)))]);
        }
        return list;
      };
      const input = equaliser && spectra.length > 1 && index === 0;
      const average = points(spectrum.averageDb);
      if (average.length) {
        ctx.fillStyle = token("--dev-signal"); ctx.globalAlpha = input ? .45 : 1;
        if (tracePath(ctx, [[average[0][0], plot], ...average, [average[average.length - 1][0], plot]])) ctx.fill();
        ctx.globalAlpha = 1;
      }
      if (!input) {
        ctx.strokeStyle = token("--dev-signal-peak"); ctx.lineWidth = 1;
        if (tracePath(ctx, points(spectrum.peakHoldDb))) ctx.stroke();
      }
    }
    if (equaliser) {
      const response = data?.response;
      if (response) {
        const curve = response.frequenciesHz.map((frequency, index): [number, number] => [x(frequency), height * (.5 - response[channel][index] / 60)]);
        ctx.fillStyle = token("--dev-curve-fill");
        if (curve.length && tracePath(ctx, [[curve[0][0], height / 2], ...curve, [curve[curve.length - 1][0], height / 2]])) ctx.fill();
        ctx.strokeStyle = token("--dev-curve"); ctx.lineWidth = 2;
        if (tracePath(ctx, curve)) ctx.stroke();
      }
    }
  }, { signature: () => [data, maximum, equaliser, channel] });
  const gesture = (entry: Param | Param[]) => {
    const target = (parameter: Param) => ({ method: "plugin.parameter_set",
      params: { instanceId: plugin.id, parameterId: parameter.id } });
    return new LiveParameterGesture(Array.isArray(entry) ? entry.map(target) : target(entry), {
    send: async (payload) => {
      const result = await backend.request("parameter.live", payload);
      if (!result.ok) throw new Error(result.error ?? "均衡器调节失败");
    }, refresh: async () => { await refreshSession(); await reload(); },
    frame: (callback) => requestAnimationFrame(callback), cancelFrame: (id) => cancelAnimationFrame(id),
    });
  };
  const beginNode = (event: React.PointerEvent<HTMLButtonElement>, band: number) => {
    if (event.button !== 0) return;
    event.stopPropagation(); event.preventDefault(); choose(band); cancelGesture.current?.();
    const frequency = parameter(band, "frequency"), gain = parameter(band, "gain"), solo = parameter(band, "solo");
    if (!frequency || !gain || !solo) return;
    if (event.altKey) {
      if (solo.macroId) return;
      const others = Array.from({ length: 8 }, (_, index) => index)
        .filter((index) => index !== band && physical(index, "solo", 0) >= .5)
        .map((index) => parameter(index, "solo")!).filter(Boolean);
      if (others.some((entry) => entry.macroId)) { reportError("其他段的独奏由宏控制"); return; }
      const audition = [solo, ...others].map((entry) => gesture(entry));
      audition.forEach((control, index) => control.update(index === 0 ? 1 : 0));
      const finish = () => {
        cancelGesture.current = undefined;
        void Promise.allSettled(audition.map((control) => control.finish(0, true))).then((results) => {
          for (const result of results) if (result.status === "rejected") reportError(result.reason);
        });
      };
      cancelGesture.current = dragPointer(event, () => {}, finish, finish);
      return;
    }
    if (frequency.macroId || gain.macroId) return;
    const rect = event.currentTarget.parentElement!.getBoundingClientRect();
    const startFrequency = physical(band, "frequency", 1000), startGain = physical(band, "gain", 0);
    const control = gesture([frequency, gain]);
    let finalFrequency = frequency.normalized, finalGain = gain.normalized;
    const move = (dx: number, dy: number) => {
      finalFrequency = normalizedParameter(frequency, positionToFrequency(frequencyToPosition(startFrequency, maximum) + dx / rect.width, maximum));
      finalGain = normalizedParameter(gain, startGain - dy / rect.height * 60);
      setPreview({ [frequency.id]: finalFrequency, [gain.id]: finalGain });
      control.update([finalFrequency, finalGain]);
    };
    const finish = (cancel: boolean) => {
      cancelGesture.current = undefined;
      void control.finish([finalFrequency, finalGain], cancel).catch(reportError).finally(() => setPreview({}));
    };
    cancelGesture.current = dragPointer(event, move, () => finish(false), () => finish(true));
  };
  const add = async (event: React.MouseEvent<HTMLCanvasElement>) => {
    if (!equaliser) return;
    const band = Array.from({ length: 8 }, (_, i) => i).find((i) => physical(i, "enabled", 0) < .5);
    if (band === undefined) return;
    const frequency = parameter(band, "frequency"), gain = parameter(band, "gain"), enabled = parameter(band, "enabled");
    if (!frequency || !gain || !enabled || frequency.macroId || gain.macroId || enabled.macroId) return;
    const rect = event.currentTarget.getBoundingClientRect();
    await setParameter(frequency, normalizedParameter(frequency, positionToFrequency((event.clientX - rect.left) / rect.width, maximum)));
    await setParameter(gain, normalizedParameter(gain, (.5 - (event.clientY - rect.top) / rect.height) * 60));
    await setParameter(enabled, 1); choose(band);
  };
  const ctx: DeviceContext = { plugin, set: setParameter, reload, menu };
  const p = lookup(params);
  const peak = data?.spectrum?.channels.at(-1);
  return <div className="analysis-panel" ref={wrapper}>
    <div className="analysis-plot">
      <canvas ref={canvas} aria-label={equaliser ? "均衡器响应与实时频谱" : "实时频谱"} onDoubleClick={(event) => void add(event)} />
      {equaliser && Array.from({ length: 8 }, (_, band) => physical(band, "enabled", 0) >= .5 &&
        <button key={band} data-eq-band={band} className={"eq-node dev-handle" + (band === selected ? " selected" : "")}
          style={{ left: `${100 * Math.max(0, Math.min(1, frequencyToPosition(physical(band, "frequency", 1000), maximum)))}%`,
            top: `${100 * Math.max(0, Math.min(1, .5 - physical(band, "gain", 0) / 60))}%`, ["--handle" as string]: bandVar(band) }}
          aria-label={`第 ${band + 1} 段，${physical(band, "frequency", 1000).toFixed(0)} Hz，${physical(band, "gain", 0).toFixed(1)} dB`}
          title="拖动频率与增益，滚轮调整 Q，Alt 按住试听" onPointerDown={(event) => beginNode(event, band)}>{band + 1}</button>)}
      {!equaliser && peak && <div className="dev-overlay" style={{ right: 40 }}>
        <Readout label="峰值" value={peak.peakFrequencyHz >= 1000 ? (peak.peakFrequencyHz / 1000).toFixed(2) : peak.peakFrequencyHz.toFixed(0)}
          unit={peak.peakFrequencyHz >= 1000 ? "kHz" : "Hz"} />
        <Readout label="电平" value={formatLevel(peak.peakLevelDbFS)} unit="dBFS" />
      </div>}
      {equaliser && <span className="dev-hint" style={{ position: "absolute", left: 8, top: 6, bottom: "auto" }}>双击添加 · 拖动 · 滚轮 Q · Alt 试听</span>}
      {equaliser && <div className="dev-seg" role="group" aria-label="响应声道" style={{ position: "absolute", right: 34, top: 5 }}>
        {([["leftDb", "左"], ["rightDb", "右"], ["midDb", "M"], ["sideDb", "S"]] as const).map(([value, label]) =>
          <button key={value} type="button" aria-pressed={channel === value} onClick={() => setChannel(value)}>{label}</button>)}
      </div>}
    </div>
    {equaliser
      ? <EqBandStrip ctx={ctx} band={selected} parameter={parameter} choose={choose} physical={physical} />
      : <div className="dev-controls analysis-toolbar">
        <Group title="分析"><Segmented ctx={ctx} param={p("fftSize")} labels={["1k", "2k", "4k", "8k", "16k"]} ariaLabel="FFT 大小" /></Group>
        <Group title="显示"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("averageMs")} label="平均" scale="log" size="s" />
          <DeviceKnob ctx={ctx} param={p("slope")} label="斜率" size="s" /></div></Group>
        <Group title="声道"><Segmented ctx={ctx} param={p("channelMode")} /><Segmented ctx={ctx} param={p("source")} /></Group>
        <Group title="保持"><div className="dev-row"><Toggle ctx={ctx} param={p("peakHold")} label="峰值保持" />
          <Toggle ctx={ctx} param={p("freeze")} label="冻结" tone="warn" /></div>
          <button className="btn small" onClick={() => void backend.request("plugin.analysis_reset", { instanceId: plugin.id })}>重置保持</button></Group>
      </div>}
  </div>;
}

function EqBandStrip({ ctx, band, parameter, choose, physical }: {
  ctx: DeviceContext; band: number; parameter: (band: number, name: string) => Param | undefined; choose: (band: number) => void;
  physical: (band: number, name: string, fallback: number) => number;
}) {
  const type = Math.round(physical(band, "type", 0));
  const cut = type === 3 || type === 4;
  const enabled = parameter(band, "enabled");
  return <div className="dev-controls analysis-toolbar" style={{ ["--accent" as string]: bandVar(band) }}>
    <Group title="频段"><div className="dev-row" role="tablist" aria-label="选择频段" style={{ gap: 3 }}>
      {Array.from({ length: 8 }, (_, index) => <button key={index} type="button" role="tab" aria-selected={index === band}
        className={"dev-chip" + (physical(index, "enabled", 0) >= .5 ? " on" : "")} aria-pressed={index === band}
        style={{ ["--band" as string]: bandVar(index) }} onClick={() => choose(index)}>{index + 1}</button>)}
    </div>
      <div className="dev-row" style={{ gap: 4 }}><Toggle ctx={ctx} param={enabled} label={(enabled?.normalized ?? 0) >= .5 ? "启用" : "已关闭"} />
        <Toggle ctx={ctx} param={parameter(band, "solo")} label="独奏" tone="warn" /></div></Group>
    <Group title="类型"><Segmented ctx={ctx} param={parameter(band, "type")} labels={BAND_TYPES} ariaLabel={`第 ${band + 1} 段类型`} />
      <Segmented ctx={ctx} param={parameter(band, "channel")} labels={["立体声", "Mid", "Side", "左", "右"]} ariaLabel={`第 ${band + 1} 段声道`} /></Group>
    <Group title="参数"><div className="dev-row">
      <DeviceKnob ctx={ctx} param={parameter(band, "frequency")} label="频率" scale="log" size="s" color={bandVar(band)} />
      {!cut && <DeviceKnob ctx={ctx} param={parameter(band, "gain")} label="增益" bipolar size="s" color={bandVar(band)} />}
      <DeviceKnob ctx={ctx} param={parameter(band, "q")} label="Q" scale="log" size="s" color={bandVar(band)} />
      {cut && <DeviceKnob ctx={ctx} param={parameter(band, "slope")} label="斜率" size="s" color={bandVar(band)} />}
    </div></Group>
  </div>;
}
