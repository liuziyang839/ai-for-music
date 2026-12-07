// Limiter, gate, saturator and multiband compressor panels (compressor, de-esser,
// transient shaper, imager and reverb live in MixingPanels.tsx). Each leads with a
// display that shows what the device is doing and doubles as its main control.
import { useState } from "react";
import type { BuiltinTelemetry } from "../../bridge/types";
import { useCanvas } from "../../lib/canvas";
import type { Param } from "../Devices";
import { useDisplayDrag } from "./gesture";
import {
  DeviceKnob, formatDb, Group, logPosition, logValue, normalize, paramMap, range, Readout, Segmented, Toggle,
  valueOf, type DeviceContext,
} from "./kit";
import { AXIS_BOTTOM, AXIS_LEFT, bandColor, bandVar, drawFrequencyGrid, FONT_AXIS, token, tracePath } from "./theme";
import { latencyText, useHistory } from "./history";
import { CompressorPanel, DeesserPanel, ImagerPanel, ReverbPanel, TransientPanel } from "./MixingPanels";
import { AmpPanel, AutoFilterPanel, ConvolutionPanel, DelayPanel, DynamicEqPanel, LofiPanel, ModulationPanel, TapePanel,
  TremoloPanel, UtilityPanel } from "./EffectsPanels";

export type PanelProps = { ctx: DeviceContext; params: Param[]; telemetry: BuiltinTelemetry | null };

export const DYNAMICS_TYPES = ["afm_limiter", "afm_gate", "afm_saturator", "afm_multiband", "afm_compressor", "afm_deesser",
  "afm_transient", "afm_imager", "afm_reverb", "afm_delay", "afm_modulation", "afm_utility", "afm_dynamic_eq",
  "afm_convolution", "afm_amp", "afm_tape", "afm_auto_filter", "afm_tremolo", "afm_lofi"] as const;
export const isDynamicsType = (type?: string) => (DYNAMICS_TYPES as readonly string[]).includes(type ?? "");
export const DYNAMICS_WIDTH: Record<string, number> = { afm_limiter: 680, afm_gate: 820, afm_saturator: 640, afm_multiband: 900,
  afm_compressor: 1020, afm_deesser: 740, afm_transient: 620, afm_imager: 640, afm_reverb: 1180,
  afm_delay: 1040, afm_modulation: 900, afm_utility: 720, afm_dynamic_eq: 980,
  afm_convolution: 1020, afm_amp: 1040, afm_tape: 1000, afm_auto_filter: 1080, afm_tremolo: 760, afm_lofi: 700 };

export function DynamicsPanel(props: PanelProps) {
  switch (props.ctx.plugin.builtinType) {
    case "afm_limiter": return <LimiterPanel {...props} />;
    case "afm_gate": return <GatePanel {...props} />;
    case "afm_saturator": return <SaturatorPanel {...props} />;
    case "afm_multiband": return <MultibandPanel {...props} />;
    case "afm_compressor": return <CompressorPanel {...props} />;
    case "afm_deesser": return <DeesserPanel {...props} />;
    case "afm_transient": return <TransientPanel {...props} />;
    case "afm_imager": return <ImagerPanel {...props} />;
    case "afm_reverb": return <ReverbPanel {...props} />;
    case "afm_delay": return <DelayPanel {...props} />;
    case "afm_modulation": return <ModulationPanel {...props} />;
    case "afm_utility": return <UtilityPanel {...props} />;
    case "afm_dynamic_eq": return <DynamicEqPanel {...props} />;
    case "afm_convolution": return <ConvolutionPanel {...props} />;
    case "afm_amp": return <AmpPanel {...props} />;
    case "afm_tape": return <TapePanel {...props} />;
    case "afm_auto_filter": return <AutoFilterPanel {...props} />;
    case "afm_tremolo": return <TremoloPanel {...props} />;
    case "afm_lofi": return <LofiPanel {...props} />;
    default: return null;
  }
}


// ---------------- limiter ----------------
function LimiterPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const reduction = Math.max(0, telemetry?.gainReductionDb?.[0] ?? 0);
  const history = useHistory(reduction);
  const drag = useDisplayDrag(ctx);
  const ceiling = drag.view(p("ceiling"));
  const span = 12;
  const canvas = useCanvas((g, w, h) => {
    // reduction (dB) down the left gutter, the history to its right
    const top = 6, plot = h - top - 8, left = AXIS_LEFT;
    const y = (db: number) => top + Math.min(1, db / span) * plot;
    for (const db of [0, 3, 6, 9, 12]) {
      g.strokeStyle = token(db === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(left, Math.round(y(db)) + .5); g.lineTo(w, Math.round(y(db)) + .5); g.stroke();
      g.font = FONT_AXIS; g.fillStyle = token("--dev-axis"); g.textBaseline = "middle";
      const label = db ? `−${db}` : "0 dB"; g.fillText(label, left - 4 - g.measureText(label).width, y(db));
    }
    g.textBaseline = "alphabetic";
    const step = (w - left) / Math.max(1, history.length - 1);
    g.fillStyle = token("--dev-gr"); g.globalAlpha = .22;
    g.beginPath(); g.moveTo(left, top);
    history.forEach((value, i) => g.lineTo(left + i * step, y(value)));
    g.lineTo(left + (history.length - 1) * step, top); g.closePath(); g.fill(); g.globalAlpha = 1;
    g.strokeStyle = token("--dev-gr"); g.lineWidth = 1.5;
    if (tracePath(g, history.map((value, i): [number, number] => [left + i * step, y(value)]))) g.stroke();
  }, { followZoom: true, signature: () => [history.length, history[history.length - 1]] });
  const dragCeiling = (event: React.PointerEvent) => {
    const param = p("ceiling"); if (!param) return;
    const [min, max] = range(param), start = valueOf(param);
    drag.begin(event, [param], (_dx, dy, fine) => [normalize(param, start - dy * (fine ? .02 : .1) * (max - min) / 24)]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-y" onPointerDown={dragCeiling} aria-label="增益衰减历史，上下拖动调整天花板"
      onDoubleClick={() => { const param = p("ceiling"); if (param?.defaultValue !== undefined) void ctx.set(param, normalize(param, param.defaultValue)); }}>
      <canvas ref={canvas} />
      <div className="dev-overlay"><Readout label="衰减" value={reduction.toFixed(1)} unit="dB" tone="gr" /></div>
      <span className="dev-tag">天花板 {formatDb(valueOf(ceiling, -1))} dB<small> · {latencyText(telemetry)}</small></span>
    </div>
    <div className="dev-controls">
      <Group title="输入"><DeviceKnob ctx={ctx} param={p("gain")} label="增益" size="l" bipolar /></Group>
      <Group title="输出"><DeviceKnob ctx={ctx} param={ceiling} label="天花板" size="l" />
        <Segmented ctx={ctx} param={p("truePeak")} labels={["采样峰值", "真峰值"]} /></Group>
      <Group title="释放"><DeviceKnob ctx={ctx} param={p("release")} label="时间" scale="log" size="l" />
        <Toggle ctx={ctx} param={p("autoRelease")} label="自动" /></Group>
      <Group title="检测"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("lookahead")} label="前瞻" size="s" />
        <DeviceKnob ctx={ctx} param={p("link")} label="联动" size="s" /></div></Group>
    </div>
  </div>;
}

// ---------------- gate ----------------
function GatePanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const threshold = drag.view(p("threshold")), hysteresis = p("hysteresis"), depth = p("range");
  const duck = (p("duck")?.normalized ?? 0) >= .5;
  const reduction = Math.max(0, telemetry?.gainReductionDb?.[0] ?? 0);
  const open = reduction < 1;
  const thresholdDb = valueOf(threshold, -36), closeDb = thresholdDb - valueOf(hysteresis, 6), rangeDb = valueOf(depth, 80);
  const canvas = useCanvas((g, w, h) => {
    // input level (dB) along the bottom gutter; the transfer curve stays above it
    const min = -90, pad = 6, plot = h - AXIS_BOTTOM;
    const x = (db: number) => (db - min) / -min * w;
    const y = (db: number) => pad + (1 - (db - min) / -min) * (plot - pad * 2);
    for (const db of [-80, -60, -40, -20, 0]) {
      g.strokeStyle = token(db === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(Math.round(x(db)) + .5, 0); g.lineTo(Math.round(x(db)) + .5, plot); g.stroke();
      g.beginPath(); g.moveTo(0, Math.round(y(db)) + .5); g.lineTo(w, Math.round(y(db)) + .5); g.stroke();
      g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
      const label = String(db); g.fillText(label, Math.min(w - g.measureText(label).width - 2, x(db) + 3), h - 3);
    }
    // hysteresis band
    g.fillStyle = token("--dev-curve-fill");
    g.fillRect(x(closeDb), 0, x(thresholdDb) - x(closeDb), plot);
    // identity
    g.strokeStyle = token("--dev-grid-strong"); g.setLineDash([2, 3]);
    g.beginPath(); g.moveTo(x(min), y(min)); g.lineTo(x(0), y(0)); g.stroke(); g.setLineDash([]);
    // transfer: below threshold attenuated by range (gate) or above threshold (duck)
    const out = (db: number) => duck ? (db >= thresholdDb ? db - rangeDb : db) : (db < thresholdDb ? db - rangeDb : db);
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    const points: [number, number][] = [];
    for (let i = 0; i <= 180; i++) { const db = min + i / 180 * -min; points.push([x(db), y(Math.max(min, out(db)))]); }
    if (tracePath(g, points)) g.stroke();
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(Math.round(x(thresholdDb)) + .5, 0); g.lineTo(Math.round(x(thresholdDb)) + .5, plot); g.stroke();
  }, { followZoom: true, signature: () => [thresholdDb, closeDb, rangeDb, duck] });
  const dragThreshold = (event: React.PointerEvent<HTMLDivElement>) => {
    const param = p("threshold"); if (!param) return;
    const width = event.currentTarget.getBoundingClientRect().width, start = valueOf(param);
    drag.begin(event, [param], (dx, _dy, fine) => [normalize(param, start + dx / width * 90 * (fine ? .2 : 1))]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-x" onPointerDown={dragThreshold} aria-label="门限传输曲线，左右拖动调整阈值">
      <canvas ref={canvas} />
      <span className="dev-tag">{duck ? "闪避" : "门限"} · 阈值 {thresholdDb.toFixed(1)} dB<small> · {latencyText(telemetry)}</small></span>
      <div className="dev-overlay"><Readout label={open ? "打开" : "衰减"} value={open ? "0.0" : reduction.toFixed(1)} unit="dB" tone={open ? "ok" : "gr"} /></div>
    </div>
    <div className="dev-controls">
      <Group title="阈值"><div className="dev-row"><DeviceKnob ctx={ctx} param={threshold} label="阈值" size="l" />
        <DeviceKnob ctx={ctx} param={hysteresis} label="回差" size="s" />
        <DeviceKnob ctx={ctx} param={depth} label="深度" size="s" /></div></Group>
      <Group title="时间"><div className="dev-row">
        <DeviceKnob ctx={ctx} param={p("attack")} label="启动" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("hold")} label="保持" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("release")} label="释放" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("lookahead")} label="前瞻" size="s" /></div></Group>
      <Group title="侧链"><div className="dev-row">
        <DeviceKnob ctx={ctx} param={p("highpass")} label="高通" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("lowpass")} label="低通" scale="log" size="s" /></div>
        <div className="dev-row"><Toggle ctx={ctx} param={p("listen")} label="监听" tone="warn" />
          <Segmented ctx={ctx} param={p("duck")} /></div></Group>
    </div>
  </div>;
}

// ---------------- saturator ----------------
const SHAPES: ((x: number) => number)[] = [
  Math.tanh,
  (x) => Math.max(-1, Math.min(1, x)),
  (x) => { const v = Math.max(-1, Math.min(1, x)); return (3 * v - v ** 3) / 2; },
  (x) => x >= 0 ? Math.tanh(x) : .5 * Math.tanh(2 * x),
  (x) => { const wrapped = ((x + 1) % 4 + 4) % 4; return 1 - Math.abs(wrapped - 2); },
];
function SaturatorPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const drive = drag.view(p("drive"));
  const shape = SHAPES[Math.round(valueOf(p("curve")))] ?? SHAPES[0];
  const gain = 10 ** (valueOf(drive, 6) / 20), bias = valueOf(p("bias")), mix = valueOf(p("mix"), 1);
  const output = 10 ** (valueOf(p("output")) / 20);
  const canvas = useCanvas((g, w, h) => {
    const x = (v: number) => (v + 1) / 2 * w, y = (v: number) => (1 - (v + 1) / 2) * h;
    for (const v of [-1, -.5, 0, .5, 1]) {
      g.strokeStyle = token(v === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(Math.round(x(v)) + .5, 0); g.lineTo(Math.round(x(v)) + .5, h); g.stroke();
      g.beginPath(); g.moveTo(0, Math.round(y(v)) + .5); g.lineTo(w, Math.round(y(v)) + .5); g.stroke();
    }
    g.strokeStyle = token("--dev-grid-strong"); g.setLineDash([2, 3]);
    g.beginPath(); g.moveTo(x(-1), y(-1)); g.lineTo(x(1), y(1)); g.stroke(); g.setLineDash([]);
    const dc = shape(bias);
    const points: [number, number][] = [];
    for (let i = 0; i <= 240; i++) {
      const input = -1 + i / 120;
      const wet = shape(input * gain + bias) - dc;
      points.push([x(input), y(Math.max(-1.05, Math.min(1.05, ((1 - mix) * input + mix * wet) * output)))]);
    }
    g.fillStyle = token("--dev-curve-fill");
    if (tracePath(g, [[x(-1), y(0)], ...points, [x(1), y(0)]])) g.fill();
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    if (tracePath(g, points)) g.stroke();
  }, { followZoom: true, signature: () => [shape, gain, bias, mix, output] });
  const dragDrive = (event: React.PointerEvent) => {
    const param = p("drive"); if (!param) return;
    const start = valueOf(param);
    drag.begin(event, [param], (_dx, dy, fine) => [normalize(param, start - dy * (fine ? .03 : .15))]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-y" style={{ maxWidth: 220, aspectRatio: "1 / 1", flex: "none", height: "100%" }}
      onPointerDown={dragDrive} aria-label="饱和传输曲线，上下拖动调整驱动">
      <canvas ref={canvas} />
      <span className="dev-tag">驱动 {valueOf(drive, 6).toFixed(1)} dB</span>
    </div>
    <div className="dev-controls" style={{ flexDirection: "column", gap: 8, flex: 1 }}>
      <Segmented ctx={ctx} param={p("curve")} />
      <div className="dev-controls">
        <Group title="驱动"><div className="dev-row"><DeviceKnob ctx={ctx} param={drive} label="驱动" size="l" />
          <DeviceKnob ctx={ctx} param={p("bias")} label="偏置" bipolar /></div></Group>
        <Group title="输出"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("output")} label="输出" bipolar />
          <DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" /></div></Group>
        <Group title="质量"><Segmented ctx={ctx} param={p("oversampling")} labels={["关", "2×", "4×"]} ariaLabel="过采样" />
          <Toggle ctx={ctx} param={p("autoGain")} label="自动增益" />
          <small className="label">{latencyText(telemetry)}</small></Group>
      </div>
    </div>
  </div>;
}

// ---------------- multiband ----------------
const MB_MIN = 20, MB_MAX = 20000;
const bandName = (index: number, count: number) => (count === 3 ? ["低频", "中频", "高频"] : ["低频", "中低", "中高", "高频"])[index] ?? `${index + 1} 段`;
function MultibandPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const [selected, setSelected] = useState(0);
  const count = Math.round(valueOf(p("bands"), 3));
  const crossovers = [1, 2, 3].slice(0, count - 1).map((n) => drag.view(p(`crossover${n}`)));
  const edges = [MB_MIN, ...crossovers.map((c) => valueOf(c, 1000)), MB_MAX];
  const gr = telemetry?.gainReductionDb ?? [], up = telemetry?.upwardGainDb ?? [];
  const band = Math.min(selected, count - 1);
  const bp = (n: number, name: string) => p(`b${n + 1}.${name}`);
  const x = (f: number, w: number) => logPosition(f, MB_MIN, MB_MAX) * w;
  const canvas = useCanvas((g, w, h) => {
    const labels = drawFrequencyGrid(g, w, h, (f) => x(f, w), MB_MAX);
    const plot = h - AXIS_BOTTOM;
    for (let i = 0; i < count; i++) {
      const left = x(edges[i], w), right = x(edges[i + 1], w), color = bandColor(i);
      g.fillStyle = color; g.globalAlpha = i === band ? .10 : .04; g.fillRect(left, 0, right - left, plot); g.globalAlpha = 1;
      const reduction = Math.min(24, Math.max(0, gr[i] ?? 0)), lift = Math.min(24, Math.max(0, up[i] ?? 0));
      const down = reduction / 24 * plot * .5, rise = lift / 24 * plot * .5;
      g.fillStyle = token("--dev-gr"); g.globalAlpha = .5; g.fillRect(left + 1, 0, right - left - 2, down);
      g.fillStyle = color; g.globalAlpha = .45; g.fillRect(left + 1, plot - rise, right - left - 2, rise); g.globalAlpha = 1;
      // the reduction edge only while the band is reducing: at rest it would be a coloured strip along the top
      if (down > .75) {
        g.strokeStyle = token("--dev-gr"); g.lineWidth = 1.5;
        g.beginPath(); g.moveTo(left + 1, down); g.lineTo(right - 1, down); g.stroke();
      }
    }
    labels();
  }, { followZoom: true, signature: () => [count, band, ...edges, ...gr.slice(0, count), ...up.slice(0, count)] });
  const dragCrossover = (event: React.PointerEvent<HTMLDivElement>, index: number) => {
    const param = p(`crossover${index + 1}`); if (!param) return;
    const width = event.currentTarget.parentElement!.getBoundingClientRect().width;
    const start = logPosition(valueOf(param), MB_MIN, MB_MAX);
    const low = index > 0 ? logPosition(edges[index], MB_MIN, MB_MAX) + .02 : .01;
    const high = index < count - 2 ? logPosition(edges[index + 2], MB_MIN, MB_MAX) - .02 : .99;
    drag.begin(event, [param], (dx, _dy, fine) => {
      const position = Math.max(low, Math.min(high, start + dx / width * (fine ? .2 : 1)));
      return [normalize(param, logValue(position, MB_MIN, MB_MAX))];
    });
  };
  const pick = (event: React.MouseEvent<HTMLDivElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    const f = logValue((event.clientX - rect.left) / rect.width, MB_MIN, MB_MAX);
    setSelected(Math.max(0, edges.findIndex((edge, i) => f >= edge && f < edges[i + 1])));
  };
  const solo = bp(band, "solo"), bypass = bp(band, "bypass");
  return <div className="dev-body">
    <div className="dev-col" style={{ flex: 1, minWidth: 300 }}>
      <div className="dev-row" style={{ alignItems: "center", justifyContent: "space-between" }}>
        <div className="dev-row" role="tablist" aria-label="选择频段">
          {Array.from({ length: count }, (_, i) => <button key={i} type="button" role="tab" aria-selected={i === band}
            className="dev-toggle" aria-pressed={i === band} style={{ ["--accent" as string]: bandVar(i) }}
            onClick={() => setSelected(i)}>{bandName(i, count)}</button>)}
        </div>
        <Segmented ctx={ctx} param={p("bands")} labels={["3 段", "4 段"]} ariaLabel="频段数" />
      </div>
      <div className="dev-display" onClick={pick} aria-label="多段增益衰减，拖动分频线调整分频点">
        <canvas ref={canvas} />
        {crossovers.map((c, i) => <div key={i} className="dev-line-handle vertical"
          style={{ left: `${logPosition(valueOf(c, 1000), MB_MIN, MB_MAX) * 100}%` }}
          title={`${c?.name ?? "分频"}：${valueOf(c, 1000).toFixed(0)} Hz · 左右拖动`}
          onPointerDown={(event) => dragCrossover(event, i)} onClick={(event) => event.stopPropagation()} />)}
        <div className="dev-overlay"><Readout label="衰减" value={Math.max(0, gr[band] ?? 0).toFixed(1)} unit="dB" tone="gr" />
          {(up[band] ?? 0) > .05 && <Readout label="提升" value={(up[band] ?? 0).toFixed(1)} unit="dB" tone="ok" />}</div>
        <span className="dev-tag">{bandName(band, count)} · {Math.round(edges[band])}–{edges[band + 1] >= 1000 ? `${(edges[band + 1] / 1000).toFixed(1)}k` : Math.round(edges[band + 1])} Hz<small> · {latencyText(telemetry)}</small></span>
      </div>
    </div>
    <div className="dev-band" style={{ ["--band" as string]: bandVar(band), flex: "none" }}>
      <div className="dev-band-head"><span>{bandName(band, count)}</span>
        <div className="chips">
          {solo && <button type="button" className="dev-chip solo" aria-pressed={solo.normalized >= .5} title="独奏此频段"
            onClick={() => void ctx.set(solo, solo.normalized >= .5 ? 0 : 1)}>S</button>}
          {bypass && <button type="button" className="dev-chip bypass" aria-pressed={bypass.normalized >= .5} title="旁路此频段"
            onClick={() => void ctx.set(bypass, bypass.normalized >= .5 ? 0 : 1)}>B</button>}
        </div></div>
      <div className="dev-controls">
        <Group title="向下压缩"><div className="dev-row"><DeviceKnob ctx={ctx} param={bp(band, "downThreshold")} label="阈值" size="s" color={bandVar(band)} />
          <DeviceKnob ctx={ctx} param={bp(band, "downRatio")} label="比率" size="s" color={bandVar(band)} /></div></Group>
        <Group title="向上压缩"><div className="dev-row"><DeviceKnob ctx={ctx} param={bp(band, "upThreshold")} label="阈值" size="s" color={bandVar(band)} />
          <DeviceKnob ctx={ctx} param={bp(band, "upRatio")} label="比率" size="s" color={bandVar(band)} /></div></Group>
        <Group title="时间与增益"><div className="dev-row"><DeviceKnob ctx={ctx} param={bp(band, "attack")} label="启动" scale="log" size="s" color={bandVar(band)} />
          <DeviceKnob ctx={ctx} param={bp(band, "release")} label="释放" scale="log" size="s" color={bandVar(band)} />
          <DeviceKnob ctx={ctx} param={bp(band, "gain")} label="增益" bipolar size="s" color={bandVar(band)} /></div></Group>
        <Group title="此频段"><Readout label="衰减" value={(gr[band] ?? 0) > .05 ? "−" + (gr[band] ?? 0).toFixed(1) : "0.0"} unit="dB" tone="gr" />
          <Readout label="提升" value={(up[band] ?? 0) > .05 ? "+" + (up[band] ?? 0).toFixed(1) : "0.0"} unit="dB" /></Group>
      </div>
    </div>
  </div>;
}
