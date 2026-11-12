import { useEffect, useRef, useState } from "react";
import type { BuiltinTelemetry, Plugin } from "../bridge/types";
import { dragPointer, useCanvas } from "../lib/canvas";
import { LiveParameterGesture } from "../lib/liveParameter";
import { backend, refreshSession, useStore } from "../store";
import type { Param } from "./Devices";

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
    const timer = setInterval(refresh, 1000);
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
function Loudness({ data, instanceId }: { data?: BuiltinTelemetry; instanceId: string }) {
  const value = data?.loudness;
  const canvas = useCanvas((ctx, width, height) => {
    const history = value?.history ?? [];
    ctx.strokeStyle = "#83b4d5"; ctx.lineWidth = 1.5; ctx.beginPath();
    history.forEach((row, index) => {
      const x = index / Math.max(1, history.length - 1) * width;
      const y = height * (1 - Math.max(0, Math.min(1, (row[1] + 60) / 60)));
      if (index === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    });
    ctx.stroke();
    const y = -(data?.targetLUFS ?? -14) / 60 * height;
    ctx.strokeStyle = "#c7995c"; ctx.setLineDash([3, 4]); ctx.beginPath();
    ctx.moveTo(0, y); ctx.lineTo(width, y); ctx.stroke(); ctx.setLineDash([]);
  }, { signature: () => [data] });
  return <section className="loudness-panel" aria-label="响度测量">
    <div className="loudness-values">
      {([["瞬时", value?.momentary], ["短期", value?.shortTerm], ["积分", value?.integrated]] as const).map(([label, level]) =>
        <div key={label}><span>{label}</span><output>{formatLevel(level)}</output><small>LUFS</small></div>)}
      <div><span>LRA</span><output>{(value?.lra ?? 0).toFixed(1)}</output><small>LU</small></div>
      <div><span>真峰值</span><output>{formatLevel(value?.truePeakDbTP)}</output><small>dBTP</small></div>
    </div>
    <canvas ref={canvas} className="loudness-history" aria-label="最近一分钟瞬时响度历史" />
    <div className="analysis-toolbar"><span>目标 {data?.targetLUFS ?? -14} LUFS</span>
      <button className="btn small" onClick={() => void backend.request("plugin.analysis_reset", { instanceId })}>重置测量</button>
    </div>
  </section>;
}
type Props = { plugin: Plugin; params: Param[]; setParameter: (parameter: Param, normalized: number) => Promise<unknown>;
  reload: () => Promise<void>; selectBand: (band: number) => void };
export function BuiltinAnalysis(props: Props) {
  const data = useAnalysis(props.plugin.id, props.plugin.builtinType !== "afm_lufs");
  return props.plugin.builtinType === "afm_lufs" ? <Loudness data={data} instanceId={props.plugin.id} />
    : <SpectrumPanel {...props} data={data} />;
}
function SpectrumPanel({ plugin, params, setParameter, reload, selectBand, data }: Props & { data?: BuiltinTelemetry }) {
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
    ctx.fillStyle = "#111820"; ctx.fillRect(0, 0, width, height);
    ctx.font = "10px Inter, sans-serif"; ctx.strokeStyle = "#2a3540"; ctx.fillStyle = "#8b99a7";
    for (const frequency of [20, 100, 1000, 10000, 20000]) {
      if (frequency > maximum) continue;
      const at = x(frequency);
      ctx.beginPath(); ctx.moveTo(at, 0); ctx.lineTo(at, height); ctx.stroke();
      ctx.fillText(frequency < 1000 ? String(frequency) : `${frequency / 1000}k`, Math.max(2, at - 12), height - 5);
    }
    const colors = ["#657f96", "#7c738c", "#80aebc", "#c5a06d"];
    for (const [index, spectrum] of (data?.spectrum?.channels ?? []).entries()) {
      const draw = (values: number[], alpha: number) => {
        ctx.globalAlpha = alpha; ctx.strokeStyle = colors[index % colors.length]; ctx.lineWidth = 1; ctx.beginPath();
        let first = true;
        for (let bin = 0; bin < values.length; bin++) {
          const frequency = data!.spectrum!.frequenciesHz?.[bin] ?? bin * data!.spectrum!.binWidthHz;
          if (frequency < 20 || frequency > maximum) continue;
          const at = x(frequency), y = height * (1 - Math.max(0, Math.min(1, (values[bin] + 100) / 100)));
          if (first) { ctx.moveTo(at, y); first = false; } else ctx.lineTo(at, y);
        }
        ctx.stroke(); ctx.globalAlpha = 1;
      };
      draw(spectrum.peakHoldDb, .25); draw(spectrum.averageDb, .7);
    }
    if (equaliser) {
      ctx.strokeStyle = "#455263"; ctx.beginPath(); ctx.moveTo(0, height / 2); ctx.lineTo(width, height / 2); ctx.stroke();
      const response = data?.response;
      if (response) {
        ctx.strokeStyle = "#dfb779"; ctx.lineWidth = 2; ctx.beginPath();
        response.frequenciesHz.forEach((frequency, index) => {
          const y = height * (.5 - response[channel][index] / 60);
          if (index === 0) ctx.moveTo(x(frequency), y); else ctx.lineTo(x(frequency), y);
        });
        ctx.stroke();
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
  return <div className="analysis-panel" ref={wrapper}>
    <div className="analysis-plot">
      <canvas ref={canvas} aria-label={equaliser ? "均衡器响应与实时频谱" : "实时频谱"} onDoubleClick={(event) => void add(event)} />
      {equaliser && Array.from({ length: 8 }, (_, band) => physical(band, "enabled", 0) >= .5 &&
        <button key={band} data-eq-band={band} className={"eq-node" + (band === selected ? " selected" : "")}
          style={{ left: `${100 * Math.max(0, Math.min(1, frequencyToPosition(physical(band, "frequency", 1000), maximum)))}%`,
            top: `${100 * Math.max(0, Math.min(1, .5 - physical(band, "gain", 0) / 60))}%` }}
          aria-label={`第 ${band + 1} 段，${physical(band, "frequency", 1000).toFixed(0)} Hz，${physical(band, "gain", 0).toFixed(1)} dB`}
          title="拖动频率与增益，滚轮调整 Q，Alt 按住试听" onPointerDown={(event) => beginNode(event, band)}>{band + 1}</button>)}
    </div>
    <div className="analysis-toolbar">
      {equaliser ? <><select className="input" aria-label="响应声道" value={channel} onChange={(event) => setChannel(event.target.value as typeof channel)}>
        <option value="leftDb">左响应</option><option value="rightDb">右响应</option><option value="midDb">Mid 响应</option><option value="sideDb">Side 响应</option>
      </select><span>双击添加 · 拖动节点 · 滚轮 Q · Alt 试听</span></>
        : <span>{data?.spectrum?.channels.map((entry) => `${entry.name} ${entry.peakFrequencyHz.toFixed(1)} Hz / ${formatLevel(entry.peakLevelDbFS)} dBFS`).join(" · ")}</span>}
      <button className="btn small" onClick={() => void backend.request("plugin.analysis_reset", { instanceId: plugin.id })}>重置保持</button>
    </div>
  </div>;
}
