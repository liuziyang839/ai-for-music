// Delay, modulation, utility and dynamic EQ panels. Same pattern as the other
// built-in panels: a display that shows what the device does (and doubles as a
// control where that is natural), then grouped knobs in physical units.
import { useState } from "react";
import { useCanvas } from "../../lib/canvas";
import { backend, cmd } from "../../store";
import type { PanelProps } from "./DynamicsPanels";
import { useDisplayDrag } from "./gesture";
import { DeviceKnob, Group, logPosition, logValue, normalize, paramMap, Readout, Segmented, Toggle, valueOf } from "./kit";
import { AXIS_BOTTOM, AXIS_LEFT, bandColor, bandVar, drawFrequencyGrid, FONT_AXIS, token, tracePath } from "./theme";

// ---------------- delay ----------------
/** Quarter notes per "division" choice; mirrors delayDivisions in src/BuiltinDynamicsDSP.h. */
export const DELAY_DIVISIONS = [1 / 8, 1 / 6, 1 / 4, 3 / 8, 1 / 3, 1 / 2, 3 / 4, 2 / 3, 1, 3 / 2, 2, 4];
/** Mirrors DelayDSP::delayMs. */
export function delayMs(sync: boolean, timeMs: number, division: number, bpm: number) {
  const ms = sync ? DELAY_DIVISIONS[Math.max(0, Math.min(11, Math.round(division)))] * 60000 / Math.max(20, bpm) : timeMs;
  return Math.max(1, Math.min(4000, ms));
}

export function DelayPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const feedbackParam = drag.view(p("feedback"));
  const sync = (p("sync")?.normalized ?? 1) >= .5, pingPong = (p("pingPong")?.normalized ?? 0) >= .5;
  // The delay's telemetry adds tempoBpm/delayMs to the shared BuiltinTelemetry shape.
  const bpm = (telemetry as { tempoBpm?: number } | null)?.tempoBpm ?? 120;
  const ms = delayMs(sync, valueOf(p("time"), 375), valueOf(p("division"), 6), bpm);
  const feedback = valueOf(feedbackParam, 35) / 100, mix = valueOf(p("mix"), .3);
  const duck = Math.max(0, telemetry?.gainReductionDb?.[0] ?? 0);
  const canvas = useCanvas((g, w, h) => {
    // Echo train: repeat k arrives at k x time with amplitude feedback^(k-1) (before the loop filters),
    // drawn relative to the first echo and shown until it has fallen 40 dB (at least four repeats).
    const audible = feedback > .01 ? Math.ceil(Math.log(.01) / Math.log(feedback)) + 1 : 1;
    const repeats = Math.max(4, Math.min(24, audible)), span = ms * (repeats + .6), top = 6, plot = h - top - AXIS_BOTTOM;
    const x = (t: number) => t / span * w, y = (amplitude: number) => top + (1 - amplitude) * plot;
    g.strokeStyle = token("--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, y(0) + .5); g.lineTo(w, y(0) + .5); g.stroke();
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    const step = Math.max(1, Math.ceil(repeats / 6));
    for (let k = 0; k <= repeats; k += step) {
      const label = k * ms >= 1000 ? `${(k * ms / 1000).toFixed(2)} s` : `${Math.round(k * ms)} ms`;
      g.fillText(label, Math.min(w - g.measureText(label).width - 2, x(k * ms) + 2), h - 3);
    }
    g.fillStyle = token("--dev-grid-strong"); g.fillRect(x(0), y(1), 3, y(0) - y(1));
    for (let k = 1; k <= repeats; k++) {
      const amplitude = feedback ** (k - 1);
      if (amplitude < .01) break;
      const right = pingPong && k % 2 === 0;
      g.fillStyle = right ? bandColor(1) : token("--dev-curve");
      g.fillRect(x(k * ms) - 2, y(amplitude), 4, y(0) - y(amplitude));
    }
  }, { followZoom: true, signature: () => [ms, feedback, mix, pingPong] });
  const dragFeedback = (event: React.PointerEvent) => {
    const param = p("feedback"); if (!param) return;
    const start = valueOf(param);
    drag.begin(event, [param], (_dx, dy, fine) => [normalize(param, start - dy * (fine ? .1 : .5))]);
  };
  const division = p("division");
  return <div className="dev-body">
    <div className="dev-display drag-y" onPointerDown={dragFeedback} aria-label="回声序列，上下拖动调整反馈">
      <canvas ref={canvas} />
      <span className="dev-tag">{sync ? `${division?.text ?? ""} · ` : ""}{ms.toFixed(ms < 100 ? 1 : 0)} ms{sync ? ` @ ${bpm.toFixed(0)} BPM` : ""} · 反馈 {Math.round(feedback * 100)}%</span>
      {(pingPong || duck > .05) && <div className="dev-overlay">
        {pingPong && <span className="dev-legend"><i style={{ background: "var(--dev-curve)" }} />L<i style={{ background: bandVar(1) }} />R</span>}
        {duck > .05 && <Readout label="闪避" value={duck.toFixed(1)} unit="dB" tone="gr" />}</div>}
    </div>
    <div className="dev-controls">
      <Group title="时间"><div className="dev-row">
        {sync ? <DeviceKnob ctx={ctx} param={division} label="音符" size="l" />
          : <DeviceKnob ctx={ctx} param={p("time")} label="时间" scale="log" size="l" />}</div>
        <Toggle ctx={ctx} param={p("sync")} label="跟随速度" /></Group>
      <Group title="反馈"><div className="dev-row"><DeviceKnob ctx={ctx} param={feedbackParam} label="反馈" size="s" />
        <DeviceKnob ctx={ctx} param={p("lowCut")} label="低切" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("highCut")} label="高切" scale="log" size="s" /></div>
        <Toggle ctx={ctx} param={p("pingPong")} label="乒乓" /></Group>
      <Group title="调制"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("modDepth")} label="深度" size="s" />
        <DeviceKnob ctx={ctx} param={p("modRate")} label="速度" scale="log" size="s" /></div></Group>
      <Group title="输出"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("duck")} label="闪避" size="s" />
        <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size="s" />
        <DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="l" /></div></Group>
    </div>
  </div>;
}

// ---------------- chorus / flanger / phaser ----------------
export function ModulationPanel({ ctx, params }: PanelProps) {
  const p = paramMap(params);
  const mode = Math.round(valueOf(p("mode"), 0));
  const rate = valueOf(p("rate"), .8), depth = valueOf(p("depth"), .5), base = valueOf(p("delay"), 7);
  const spread = valueOf(p("spread"), 90) * Math.PI / 180, voices = mode === 0 ? Math.round(valueOf(p("voices"), 2)) : 1;
  const canvas = useCanvas((g, w, h) => {
    // Two seconds of what the LFO sweeps: delay time (chorus/flanger) or allpass frequency (phaser), L and R.
    const top = 6, plot = h - top - AXIS_BOTTOM - 2, seconds = 2;
    const value = (t: number, offset: number) => {
      const sweep = .5 + .5 * Math.sin(2 * Math.PI * rate * t + offset);
      if (mode === 2) return Math.log2(Math.min(100 * 2 ** (1 + 6 * depth * sweep), 21600) / 100) / 7.8;   // log frequency, 0..1
      const ms = mode === 0 ? base + 8 * depth * sweep : .1 + (base - .1) * depth * sweep;
      return ms / (mode === 0 ? 38 : 30);
    };
    g.strokeStyle = token("--dev-grid"); g.lineWidth = 1;
    for (const f of [0, .5, 1]) { const yy = top + (1 - f) * plot; g.beginPath(); g.moveTo(0, yy + .5); g.lineTo(w, yy + .5); g.stroke(); }
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    g.fillText(mode === 2 ? "移相频率" : "延迟时间", 4, h - 3); g.fillText(`${seconds} s`, w - g.measureText(`${seconds} s`).width - 3, h - 3);
    for (let channel = 0; channel < 2; channel++) for (let v = 0; v < voices; v++) {
      const points: [number, number][] = [];
      for (let i = 0; i <= 200; i++) {
        const t = i / 200 * seconds;
        points.push([i / 200 * w, top + (1 - value(t, channel * spread + 2 * Math.PI * v / voices)) * plot]);
      }
      g.strokeStyle = channel ? bandColor(1) : token("--dev-curve"); g.lineWidth = v === 0 ? 2 : 1;
      if (tracePath(g, points)) g.stroke();
    }
  }, { followZoom: true, signature: () => [mode, rate, depth, base, spread, voices] });
  return <div className="dev-body">
    <div className="dev-display" aria-label="调制曲线：左右声道">
      <canvas ref={canvas} />
      <span className="dev-tag">{["合唱", "镶边", "移相"][mode]} · {rate.toFixed(2)} Hz</span>
    </div>
    <div className="dev-controls">
      <Group title="模式"><Segmented ctx={ctx} param={p("mode")} /></Group>
      <Group title="LFO"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("rate")} label="速度" scale="log" size="l" />
        <DeviceKnob ctx={ctx} param={p("depth")} label="深度" size="s" />
        <DeviceKnob ctx={ctx} param={p("spread")} label="相位差" size="s" /></div></Group>
      <Group title="声音"><div className="dev-row">
        {mode !== 2 && <DeviceKnob ctx={ctx} param={p("delay")} label="基础延迟" size="s" />}
        {mode === 0 && <DeviceKnob ctx={ctx} param={p("voices")} label="声部" size="s" />}
        {mode === 2 && <DeviceKnob ctx={ctx} param={p("stages")} label="级数" size="s" />}
        <DeviceKnob ctx={ctx} param={p("feedback")} label="反馈" bipolar size="s" /></div></Group>
      <Group title="输出"><DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="l" /></Group>
    </div>
  </div>;
}

// ---------------- utility ----------------
export function UtilityPanel({ ctx, params }: PanelProps) {
  const p = paramMap(params);
  const gain = valueOf(p("gain")), pan = valueOf(p("pan")) / 100;
  const left = gain + 20 * Math.log10(Math.max(1e-6, pan > 0 ? Math.cos(pan * Math.PI / 2) : 1));
  const right = gain + 20 * Math.log10(Math.max(1e-6, pan < 0 ? Math.cos(-pan * Math.PI / 2) : 1));
  const flipL = (p("invertLeft")?.normalized ?? 0) >= .5, flipR = (p("invertRight")?.normalized ?? 0) >= .5;
  const routing = p("channels")?.text ?? "立体声";
  const fmt = (db: number) => db <= -100 ? "−∞" : `${db > 0 ? "+" : ""}${db.toFixed(1)}`;
  return <div className="dev-body">
    <div className="dev-display" aria-label="左右声道最终增益" style={{ display: "flex", alignItems: "center", justifyContent: "space-around", maxWidth: 220 }}>
      <Readout label={`左${flipL ? " Ø" : ""}`} value={fmt(left)} unit="dB" tone={flipL ? "warn" : undefined} />
      <Readout label={`右${flipR ? " Ø" : ""}`} value={fmt(right)} unit="dB" tone={flipR ? "warn" : undefined} />
      <span className="dev-tag">{routing}</span>
    </div>
    <div className="dev-controls">
      <Group title="电平"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("gain")} label="增益" bipolar size="l" />
        <DeviceKnob ctx={ctx} param={p("pan")} label="平衡" bipolar size="l" /></div></Group>
      <Group title="相位"><div className="dev-row"><Toggle ctx={ctx} param={p("invertLeft")} label="左 Ø" />
        <Toggle ctx={ctx} param={p("invertRight")} label="右 Ø" /></div>
        <Toggle ctx={ctx} param={p("dcBlock")} label="去直流" /></Group>
      <Group title="声道"><Segmented ctx={ctx} param={p("channels")} labels={["立体声", "只用左", "只用右", "互换", "单声道"]} /></Group>
    </div>
  </div>;
}

// ---------------- dynamic EQ ----------------
type EqBand = { enabled: boolean; type: number; frequency: number; q: number; gain: number };
/** Magnitude (dB) of one Simper trapezoidal SVF band at `f`; mirrors svfDesign in src/BuiltinMixingDSP.cpp. */
export function dynamicEqBandDb(band: EqBand, f: number, rate = 48000) {
  if (!band.enabled) return 0;
  const A = 10 ** (band.gain / 40), tanW = Math.tan(Math.PI * Math.min(band.frequency, rate * .45) / rate);
  const omega = Math.tan(Math.PI * Math.min(f, rate * .499) / rate);
  const k = band.type === 0 ? 1 / (band.q * A) : 1 / band.q;
  const scale = band.type === 1 ? tanW / Math.sqrt(A) : band.type === 2 ? tanW * Math.sqrt(A) : tanW;
  const s = omega / scale;                    // s' = j s
  const denominator = Math.hypot(1 - s * s, k * s);
  const numerator = band.type === 0 ? Math.hypot(1 - s * s, s * A / band.q)
    : band.type === 1 ? Math.hypot(A * A - s * s, k * A * s)
    : Math.hypot(1 - A * A * s * s, k * A * s);
  return 20 * Math.log10(numerator / denominator);
}

const DEQ_MIN = 20, DEQ_MAX = 20000, DEQ_PAD = 8;
export function DynamicEqPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const [selected, setSelected] = useState(0);
  const bandParam = (n: number, id: string) => p(`b${n + 1}.${id}`);
  const bands = [0, 1, 2, 3].map((n) => ({
    enabled: (bandParam(n, "enabled")?.normalized ?? 0) >= .5, type: Math.round(valueOf(bandParam(n, "type"))),
    frequency: valueOf(drag.view(bandParam(n, "frequency")), 1000), q: valueOf(bandParam(n, "q"), 1),
    gain: valueOf(drag.view(bandParam(n, "gain"))), range: valueOf(bandParam(n, "range"), -6),
  }));
  const dynamic = [0, 1, 2, 3].map((n) => (telemetry?.upwardGainDb?.[n] ?? 0) - (telemetry?.gainReductionDb?.[n] ?? 0));
  const canvas = useCanvas((g, w, h) => {
    const x = (f: number) => logPosition(f, DEQ_MIN, DEQ_MAX) * w;
    const plot = h - AXIS_BOTTOM, span = 24, y = (db: number) => plot / 2 - db / span * (plot / 2 - DEQ_PAD);
    const labels = drawFrequencyGrid(g, w, h, x, DEQ_MAX);
    g.strokeStyle = token("--dev-grid-strong"); g.beginPath(); g.moveTo(0, y(0) + .5); g.lineTo(w, y(0) + .5); g.stroke();
    const curve = (withDynamic: boolean) => Array.from({ length: 241 }, (_, i): [number, number] => {
      const f = logValue(i / 240, DEQ_MIN, DEQ_MAX);
      const db = bands.reduce((sum, band, n) => sum + dynamicEqBandDb({ ...band, gain: band.gain + (withDynamic ? dynamic[n] : 0) }, f), 0);
      return [x(f), y(Math.max(-span, Math.min(span, db)))];
    });
    // Static curve dashed; the live curve (static + current dynamic gain) solid.
    g.setLineDash([3, 3]); g.strokeStyle = token("--dev-grid-strong"); g.lineWidth = 1.5;
    if (tracePath(g, curve(false))) g.stroke();
    g.setLineDash([]); g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    if (tracePath(g, curve(true))) g.stroke();
    bands.forEach((band, n) => {
      if (!band.enabled) return;
      const cx = x(band.frequency), cy = y(band.gain), reach = y(band.gain + band.range) - cy;
      g.strokeStyle = bandColor(n); g.lineWidth = 3; g.globalAlpha = .55;
      g.beginPath(); g.moveTo(cx, cy); g.lineTo(cx, cy + reach); g.stroke(); g.globalAlpha = 1;
      g.fillStyle = bandColor(n); g.beginPath(); g.arc(cx, cy, n === selected ? 6 : 4.5, 0, Math.PI * 2); g.fill();
    });
    labels();
  }, { followZoom: true, signature: () => [selected, ...bands.flatMap((b) => [b.enabled, b.type, b.frequency, b.q, b.gain, b.range]), ...dynamic] });
  const dragNode = (event: React.PointerEvent<HTMLDivElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    const px = event.clientX - rect.left, py = event.clientY - rect.top;
    // the plot keeps a margin and the axis gutter in its own pixels; a window's corner zoom scales them on screen
    const scale = rect.width / (event.currentTarget.offsetWidth || rect.width);
    const pad = DEQ_PAD * scale, plot = rect.height - AXIS_BOTTOM * scale;
    const yOf = (db: number) => plot / 2 - db / 24 * (plot / 2 - pad);
    let nearest = selected, best = Infinity;
    bands.forEach((band, n) => {
      if (!band.enabled) return;
      const d = Math.hypot(logPosition(band.frequency, DEQ_MIN, DEQ_MAX) * rect.width - px, yOf(band.gain) - py);
      if (d < best) { best = d; nearest = n; }
    });
    setSelected(nearest);
    const fp = bandParam(nearest, "frequency"), gp = bandParam(nearest, "gain");
    if (!fp || !gp || best > 24) return;
    const startF = logPosition(valueOf(fp), DEQ_MIN, DEQ_MAX), startG = valueOf(gp);
    drag.begin(event, [fp, gp], (dx, dy, fine) => [
      normalize(fp, logValue(startF + dx / rect.width * (fine ? .2 : 1), DEQ_MIN, DEQ_MAX)),
      normalize(gp, startG - dy / (plot / 2 - pad) * 24 * (fine ? .2 : 1)),
    ]);
  };
  const b = (id: string) => bandParam(selected, id);
  return <div className="dev-body">
    <div className="dev-col" style={{ flex: 1, minWidth: 320 }}>
      <div className="dev-row" role="tablist" aria-label="选择频段">
        {[0, 1, 2, 3].map((n) => <button key={n} type="button" role="tab" aria-selected={n === selected} className="dev-toggle"
          aria-pressed={n === selected} style={{ ["--accent" as string]: bandVar(n) }} onClick={() => setSelected(n)}>
          {n + 1} 段{bands[n].enabled ? "" : "（关）"}</button>)}
      </div>
      <div className="dev-display" onPointerDown={dragNode} aria-label="动态均衡曲线，拖动节点调整频率与静态增益"
        title="虚线：静态曲线 · 实线：当前（含动态增益）· 竖条：动态范围 · 拖动节点调整频率与静态增益">
        <canvas ref={canvas} />
      </div>
    </div>
    <div className="dev-band" style={{ ["--band" as string]: bandVar(selected), flex: "none" }}>
      <div className="dev-band-head"><span>{selected + 1} 段</span>
        <div className="chips"><Toggle ctx={ctx} param={b("enabled")} label="启用" /></div></div>
      <div className="dev-controls">
        <Group title="形状"><Segmented ctx={ctx} param={b("type")} labels={["钟形", "低架", "高架"]} />
          <div className="dev-row"><DeviceKnob ctx={ctx} param={b("frequency")} label="频率" scale="log" size="s" color={bandVar(selected)} />
            <DeviceKnob ctx={ctx} param={b("q")} label="Q" scale="log" size="s" color={bandVar(selected)} />
            <DeviceKnob ctx={ctx} param={b("gain")} label="静态" bipolar size="s" color={bandVar(selected)} /></div></Group>
        <Group title="动态"><div className="dev-row"><DeviceKnob ctx={ctx} param={b("threshold")} label="阈值" size="s" color={bandVar(selected)} />
          <DeviceKnob ctx={ctx} param={b("ratio")} label="比率" size="s" color={bandVar(selected)} />
          <DeviceKnob ctx={ctx} param={b("range")} label="范围" bipolar size="s" color={bandVar(selected)} /></div></Group>
        <Group title="全局"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("attack")} label="启动" scale="log" size="s" />
          <DeviceKnob ctx={ctx} param={p("release")} label="释放" scale="log" size="s" />
          <DeviceKnob ctx={ctx} param={p("output")} label="输出" bipolar size="s" /></div></Group>
      </div>
    </div>
  </div>;
}


// ---------------- shared helpers for the batch-2 panels ----------------
type Telemetry = Record<string, unknown> | null;
const field = <T,>(telemetry: unknown, key: string) => (telemetry as Telemetry)?.[key] as T | undefined;
/** |H| in dB of an RBJ-cookbook biquad at f (mirrors Biquad::design in src/BuiltinMixingDSP.cpp). */
export function biquadDb(type: "lowPass" | "highPass" | "peak" | "lowShelf" | "highShelf", f0: number, q: number, gainDb: number, f: number, rate = 48000) {
  const w = 2 * Math.PI * Math.min(f0, rate * .49) / rate, cos = Math.cos(w), alpha = Math.sin(w) / (2 * q), A = 10 ** (gainDb / 40);
  const beta = 2 * Math.sqrt(A) * alpha;
  let n: number[], d: number[];
  switch (type) {
    case "lowPass": n = [(1 - cos) / 2, 1 - cos, (1 - cos) / 2]; d = [1 + alpha, -2 * cos, 1 - alpha]; break;
    case "highPass": n = [(1 + cos) / 2, -(1 + cos), (1 + cos) / 2]; d = [1 + alpha, -2 * cos, 1 - alpha]; break;
    case "peak": n = [1 + alpha * A, -2 * cos, 1 - alpha * A]; d = [1 + alpha / A, -2 * cos, 1 - alpha / A]; break;
    case "lowShelf": n = [A * ((A + 1) - (A - 1) * cos + beta), 2 * A * ((A - 1) - (A + 1) * cos), A * ((A + 1) - (A - 1) * cos - beta)];
      d = [(A + 1) + (A - 1) * cos + beta, -2 * ((A - 1) + (A + 1) * cos), (A + 1) + (A - 1) * cos - beta]; break;
    default: n = [A * ((A + 1) + (A - 1) * cos + beta), -2 * A * ((A - 1) + (A + 1) * cos), A * ((A + 1) + (A - 1) * cos - beta)];
      d = [(A + 1) - (A - 1) * cos + beta, 2 * ((A - 1) - (A + 1) * cos), (A + 1) - (A - 1) * cos - beta];
  }
  const t = 2 * Math.PI * f / rate;
  const magnitude = (c: number[]) => Math.hypot(c[0] + c[1] * Math.cos(t) + c[2] * Math.cos(2 * t), -(c[1] * Math.sin(t) + c[2] * Math.sin(2 * t)));
  return 20 * Math.log10(magnitude(n) / magnitude(d));
}
/** |H| in dB of the auto filter's Simper SVF (0 low-pass, 1 high-pass, 2 band-pass, 3 notch). */
export function svfDb(type: number, cutoff: number, q: number, f: number, rate = 48000) {
  const s = Math.tan(Math.PI * Math.min(f, rate * .499) / rate) / Math.tan(Math.PI * Math.min(cutoff, rate * .45) / rate), k = 1 / q;
  const denominator = Math.hypot(1 - s * s, k * s);
  const numerator = type === 0 ? 1 : type === 1 ? s * s : type === 2 ? k * s : Math.abs(1 - s * s);
  return 20 * Math.log10(Math.max(1e-9, numerator) / denominator);
}
/** Mirrors lfoValue in src/BuiltinMixingDSP.cpp (shape 3, sample-and-hold, uses the same xorshift hash). */
export function lfoValue(shape: number, phase: number, seed = 0) {
  const cycle = Math.floor(phase), t = phase - cycle;
  if (shape === 1) return 1 - 4 * Math.abs(t - .5);
  if (shape === 2) return Math.tanh(8 * Math.sin(2 * Math.PI * t)) / Math.tanh(8);
  if (shape === 3) {
    let h = (Math.imul(cycle >>> 0, 2654435761) ^ seed) >>> 0;
    h = (h ^ (h << 13)) >>> 0; h = (h ^ (h >>> 17)) >>> 0; h = (h ^ (h << 5)) >>> 0;
    return (h >>> 8) / 16777216 * 2 - 1;
  }
  return Math.sin(2 * Math.PI * t);
}
function frequencyCurve(g: CanvasRenderingContext2D, w: number, h: number, response: (f: number) => number, span = 24, dashed?: (f: number) => number) {
  const plot = h - AXIS_BOTTOM;
  const x = (f: number) => logPosition(f, 20, 20000) * w, y = (db: number) => plot / 2 - Math.max(-span, Math.min(span, db)) / span * (plot / 2 - 8);
  const labels = drawFrequencyGrid(g, w, h, x, 20000);
  g.strokeStyle = token("--dev-grid-strong"); g.beginPath(); g.moveTo(0, y(0) + .5); g.lineTo(w, y(0) + .5); g.stroke();
  const trace = (fn: (f: number) => number) => Array.from({ length: 241 }, (_, i): [number, number] => { const f = logValue(i / 240, 20, 20000); return [x(f), y(fn(f))]; });
  if (dashed) { g.setLineDash([3, 3]); g.strokeStyle = token("--dev-grid-strong"); g.lineWidth = 1.5; if (tracePath(g, trace(dashed))) g.stroke(); g.setLineDash([]); }
  g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
  const points = trace(response);
  if (tracePath(g, points)) g.stroke();
  labels();
}

// ---------------- convolution reverb ----------------
export function ConvolutionPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const source = Math.round(valueOf(p("source"), 2));
  const envelope = field<number[]>(telemetry, "impulseEnvelopeDb") ?? [];
  const seconds = field<number>(telemetry, "impulseSeconds") ?? 0, file = field<string>(telemetry, "impulseFile") ?? "";
  const [error, setError] = useState("");
  const canvas = useCanvas((g, w, h) => {
    // level (dB) in the left gutter, time along the bottom one; the envelope keeps to the plot between them
    const top = 6, left = AXIS_LEFT + 6, plot = h - top - AXIS_BOTTOM - 2, y = (db: number) => top + Math.min(1, -db / 72) * plot;
    g.font = FONT_AXIS;
    for (const db of [0, -24, -48, -72]) {
      g.strokeStyle = token(db === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(left, Math.round(y(db)) + .5); g.lineTo(w, Math.round(y(db)) + .5); g.stroke();
      g.fillStyle = token("--dev-axis"); g.textBaseline = "middle";
      const label = `${db} dB`; g.fillText(label, left - 4 - g.measureText(label).width, y(db));
    }
    g.textBaseline = "alphabetic";
    if (!envelope.length) { g.fillStyle = token("--dev-axis"); g.fillText("没有脉冲响应：选择内置空间或载入文件", left + 8, top + plot / 2); return; }
    const points = envelope.map((db, i): [number, number] => [left + i / (envelope.length - 1) * (w - left), y(db)]);
    g.fillStyle = token("--dev-curve-fill");
    if (tracePath(g, [[left, y(-72)], ...points, [w, y(-72)]])) g.fill();
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 1.5;
    if (tracePath(g, points)) g.stroke();
    g.fillStyle = token("--dev-axis");
    g.fillText("0", left, h - 3);
    const end = `${seconds.toFixed(2)} s`; g.fillText(end, w - g.measureText(end).width - 3, h - 3);
  }, { followZoom: true, signature: () => [envelope.length, envelope[0], envelope[envelope.length >> 1], seconds] });
  const load = async () => {
    const path = await backend.dialog("import_audio", "选择脉冲响应文件（WAV / AIFF / FLAC）");
    if (!path) return;
    setError("");
    const result = await cmd("plugin.state_set", { instanceId: ctx.plugin.id, properties: { impulse: path } });
    if (result === undefined) setError("无法载入这个文件");
    await ctx.reload();
  };
  const names = ["载入的文件", "小房间", "中厅", "大厅", "板式"];
  return <div className="dev-body">
    <div className="dev-display" aria-label="脉冲响应包络">
      <canvas ref={canvas} />
      <span className="dev-tag">{source === 0 ? (file || "未载入文件") : names[source]}{error ? ` · ${error}` : ""}</span>
    </div>
    <div className="dev-controls">
      <Group title="脉冲响应"><Segmented ctx={ctx} param={p("source")} labels={["文件", "小房间", "中厅", "大厅", "板式"]} />
        <div className="dev-row"><button type="button" className="dev-toggle" onClick={() => void load()}>载入文件…</button>
          <Toggle ctx={ctx} param={p("reverse")} label="反向" /></div></Group>
      <Group title="形状"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("length")} label="长度" size="s" />
        <DeviceKnob ctx={ctx} param={p("predelay")} label="预延迟" size="s" /></div></Group>
      <Group title="湿声"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("lowCut")} label="低切" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("highCut")} label="高切" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size="s" />
        <DeviceKnob ctx={ctx} param={p("gain")} label="增益" bipolar size="s" /></div></Group>
      <Group title="输出"><DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="l" /></Group>
    </div>
  </div>;
}

// ---------------- guitar amp ----------------
const tube = (x: number) => x >= 0 ? Math.tanh(x) : Math.tanh(1.4 * x) / 1.4;
export function AmpPanel({ ctx, params }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const gainParam = drag.view(p("gain"));
  const model = Math.round(valueOf(p("model"), 1)), gain = 10 ** (valueOf(gainParam, 18) / 20);
  const cab = Math.round(valueOf(p("cabinet"), 2));
  const canvas = useCanvas((g, w, h) => {
    // Left: preamp transfer curve (DC view, interstage filters ignored). Right: tone stack + cabinet response.
    const side = Math.min(h, w * .38);
    const x = (v: number) => (v + 1) / 2 * side, y = (v: number) => (1 - (v + 1) / 2) * h;
    g.strokeStyle = token("--dev-grid"); g.lineWidth = 1;
    for (const v of [-1, 0, 1]) { g.beginPath(); g.moveTo(x(v), 0); g.lineTo(x(v), h); g.stroke(); g.beginPath(); g.moveTo(0, y(v)); g.lineTo(side, y(v)); g.stroke(); }
    const shape = (v: number) => model === 0 ? 1.5 * Math.tanh(v / 1.5) : model === 1 ? tube(2.2 * tube(v)) : tube(3 * tube(2.2 * tube(v)));
    const points: [number, number][] = [];
    for (let i = 0; i <= 160; i++) { const input = -1 + i / 80; points.push([x(input), y(Math.max(-1.05, Math.min(1.05, shape(input * gain * .3))))]); }
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2; if (tracePath(g, points)) g.stroke();
    const left = side + 12;
    g.save(); g.translate(left, 0);
    const cabinets: [Parameters<typeof biquadDb>[0], number, number, number][][] = [
      [["highPass", 90, .7, 0], ["peak", 1800, 1, 3], ["lowPass", 5500, .7, 0], ["lowPass", 7000, .6, 0]],
      [["highPass", 80, .7, 0], ["peak", 2200, 1.2, 4], ["lowPass", 5000, .7, 0], ["lowPass", 6000, .6, 0]],
      [["highPass", 70, 1.1, 0], ["peak", 2500, 1.5, 5], ["lowPass", 4500, .8, 0], ["lowPass", 5000, .6, 0]]];
    const response = (f: number) => biquadDb("lowShelf", 120, .7, valueOf(p("bass")), f) + biquadDb("peak", 750, .7, valueOf(p("mid")), f)
      + biquadDb("highShelf", 3200, .7, valueOf(p("treble")), f) + biquadDb("highShelf", 5000, .7, valueOf(p("presence"), 3), f)
      + (cab > 0 ? cabinets[cab - 1].reduce((sum, [type, f0, q, gainDb]) => sum + biquadDb(type, f0, q, gainDb, f), 0) : 0);
    frequencyCurve(g, w - left, h, response, 30);
    g.restore();
  }, { followZoom: true, signature: () => [model, gain, cab, valueOf(p("bass")), valueOf(p("mid")), valueOf(p("treble")), valueOf(p("presence"))] });
  const dragGain = (event: React.PointerEvent) => {
    const param = p("gain"); if (!param) return;
    const start = valueOf(param);
    drag.begin(event, [param], (_dx, dy, fine) => [normalize(param, start - dy * (fine ? .05 : .25))]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-y" onPointerDown={dragGain} aria-label="前级传输曲线与音色响应，上下拖动调整增益" style={{ minWidth: 360 }}>
      <canvas ref={canvas} />
      <span className="dev-tag">{["清音", "轻失真", "高增益"][model]} · 增益 {valueOf(gainParam, 18).toFixed(0)} dB</span>
    </div>
    <div className="dev-controls">
      <Group title="前级"><Segmented ctx={ctx} param={p("model")} />
        <DeviceKnob ctx={ctx} param={gainParam} label="增益" size="l" /></Group>
      <Group title="音色"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("bass")} label="低音" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("mid")} label="中音" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("treble")} label="高音" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("presence")} label="临场" size="s" /></div></Group>
      <Group title="箱体"><Segmented ctx={ctx} param={p("cabinet")} labels={["关", "1x12", "2x12", "4x12"]} /></Group>
      <Group title="输出"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("output")} label="输出" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="s" /></div></Group>
    </div>
  </div>;
}

// ---------------- tape / vinyl ----------------
export function TapePanel({ ctx, params }: PanelProps) {
  const p = paramMap(params);
  const vinyl = (p("mode")?.normalized ?? 0) >= .5, speed = Math.round(valueOf(p("speed"), 1)), wear = valueOf(p("wear"), .3);
  const canvas = useCanvas((g, w, h) => {
    const top = [9000, 15000, 20000][speed] * (1 - .6 * wear), bump = [50, 70, 100][speed];
    const response = (f: number) => vinyl
      ? biquadDb("highPass", 25 + 120 * wear, .7, 0, f) + biquadDb("lowPass", 18000 - 12000 * wear, .7, 0, f)
      : biquadDb("peak", bump, 1.2, 2.5, f) + biquadDb("lowPass", top, .7, 0, f) + biquadDb("lowPass", top, .55, 0, f);
    frequencyCurve(g, w, h, response, 18);
  }, { followZoom: true, signature: () => [vinyl, speed, wear] });
  return <div className="dev-body">
    <div className="dev-display" aria-label="频率响应">
      <canvas ref={canvas} />
      <span className="dev-tag">{vinyl ? "黑胶" : `磁带 · ${["7.5", "15", "30"][speed]} ips`} · 种子 {valueOf(p("seed"), 1).toFixed(0)}</span>
    </div>
    <div className="dev-controls">
      <Group title="类型"><Segmented ctx={ctx} param={p("mode")} />
        {!vinyl && <Segmented ctx={ctx} param={p("speed")} labels={["7.5", "15", "30 ips"]} />}</Group>
      <Group title="染色"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("drive")} label="驱动" size="l" />
        <DeviceKnob ctx={ctx} param={p("wear")} label="磨损" size="s" /></div></Group>
      <Group title="抖晃"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("wow")} label="慢" size="s" />
        <DeviceKnob ctx={ctx} param={p("flutter")} label="快" size="s" /></div></Group>
      <Group title="噪声"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("noise")} label="底噪" size="s" />
        {vinyl && <DeviceKnob ctx={ctx} param={p("crackle")} label="爆豆" size="s" />}
        <DeviceKnob ctx={ctx} param={p("seed")} label="种子" size="s" /></div></Group>
      <Group title="输出"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("output")} label="输出" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="s" /></div></Group>
    </div>
  </div>;
}

// ---------------- auto filter ----------------
export function AutoFilterPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const cutoffParam = drag.view(p("cutoff"));
  const type = Math.round(valueOf(p("type"))), q = valueOf(p("resonance"), .7071), cutoff = valueOf(cutoffParam, 1000);
  const octaves = telemetry?.upwardGainDb?.[0] ?? 0;
  const live = Math.max(20, Math.min(21600, cutoff * 2 ** octaves));
  const sync = (p("sync")?.normalized ?? 0) >= .5;
  const canvas = useCanvas((g, w, h) => frequencyCurve(g, w, h, (f) => svfDb(type, live, q, f), 24, (f) => svfDb(type, cutoff, q, f)),
    { followZoom: true, signature: () => [type, q, cutoff, live] });
  const dragCutoff = (event: React.PointerEvent<HTMLDivElement>) => {
    const param = p("cutoff"); if (!param) return;
    const width = event.currentTarget.getBoundingClientRect().width, start = logPosition(valueOf(param), 20, 20000);
    drag.begin(event, [param], (dx, _dy, fine) => [normalize(param, logValue(start + dx / width * (fine ? .2 : 1), 20, 20000))]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-x" onPointerDown={dragCutoff} aria-label="滤波响应：虚线为设定，实线为当前；左右拖动调整截止频率">
      <canvas ref={canvas} />
      <span className="dev-tag">{["低通", "高通", "带通", "陷波"][type]} · {live >= 1000 ? (live / 1000).toFixed(2) + " kHz" : Math.round(live) + " Hz"}</span>
    </div>
    <div className="dev-controls">
      <Group title="滤波"><Segmented ctx={ctx} param={p("type")} />
        <div className="dev-row"><DeviceKnob ctx={ctx} param={cutoffParam} label="截止" scale="log" size="l" />
          <DeviceKnob ctx={ctx} param={p("resonance")} label="共振" scale="log" size="s" />
          <DeviceKnob ctx={ctx} param={p("drive")} label="驱动" size="s" /></div></Group>
      <Group title="LFO"><div className="dev-row">
        {sync ? <DeviceKnob ctx={ctx} param={p("division")} label="音符" size="s" /> : <DeviceKnob ctx={ctx} param={p("rate")} label="速度" scale="log" size="s" />}
        <DeviceKnob ctx={ctx} param={p("depth")} label="深度" size="s" />
        <DeviceKnob ctx={ctx} param={p("spread")} label="相位差" size="s" /></div>
        <div className="dev-row"><Segmented ctx={ctx} param={p("shape")} labels={["正弦", "三角", "方", "随机"]} />
          <Toggle ctx={ctx} param={p("sync")} label="同步" /></div></Group>
      <Group title="包络"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("envelope")} label="量" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("attack")} label="启动" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("release")} label="释放" scale="log" size="s" /></div></Group>
      <Group title="输出"><DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="s" /></Group>
    </div>
  </div>;
}

// ---------------- tremolo / auto-pan ----------------
export function TremoloPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const pan = (p("mode")?.normalized ?? 0) >= .5, sync = (p("sync")?.normalized ?? 0) >= .5;
  const shape = Math.round(valueOf(p("shape"))), depth = valueOf(p("depth"), .5), spread = valueOf(p("spread")) / 360;
  const bpm = field<number>(telemetry, "tempoBpm") ?? 120;
  const rate = sync ? bpm / 60 / DELAY_DIVISIONS[Math.round(valueOf(p("division"), 5))] : valueOf(p("rate"), 4);
  const canvas = useCanvas((g, w, h) => {
    const top = 6, plot = h - top - AXIS_BOTTOM - 2, y = (v: number) => top + (1 - v) * plot;   // v: gain 0..1
    g.strokeStyle = token("--dev-grid"); for (const v of [0, .5, 1]) { g.beginPath(); g.moveTo(0, y(v) + .5); g.lineTo(w, y(v) + .5); g.stroke(); }
    for (let channel = 0; channel < 2; channel++) {
      const points: [number, number][] = [];
      for (let i = 0; i <= 240; i++) {
        const t = i / 240, lfo = lfoValue(shape, t * rate + (pan ? 0 : channel * spread));
        const gain = pan ? (channel === 0 ? (depth * lfo > 0 ? Math.cos(depth * lfo * Math.PI / 2) : 1) : (depth * lfo < 0 ? Math.cos(-depth * lfo * Math.PI / 2) : 1))
          : 1 - depth * (1 + lfo) / 2;
        points.push([t * w, y(gain)]);
      }
      g.strokeStyle = channel ? bandColor(1) : token("--dev-curve"); g.lineWidth = 2; if (tracePath(g, points)) g.stroke();
    }
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis"); g.fillText("0", 3, h - 3); g.fillText("1 s", w - g.measureText("1 s").width - 3, h - 3);
  }, { followZoom: true, signature: () => [pan, shape, depth, spread, rate] });
  return <div className="dev-body">
    <div className="dev-display" aria-label="左右声道增益，1 秒">
      <canvas ref={canvas} />
      <span className="dev-tag">{pan ? "自动声像" : "颤音"} · {rate.toFixed(2)} Hz</span>
    </div>
    <div className="dev-controls">
      <Group title="模式"><Segmented ctx={ctx} param={p("mode")} /><Segmented ctx={ctx} param={p("shape")} /></Group>
      <Group title="速度"><div className="dev-row">
        {sync ? <DeviceKnob ctx={ctx} param={p("division")} label="音符" size="l" /> : <DeviceKnob ctx={ctx} param={p("rate")} label="速度" scale="log" size="l" />}</div>
        <Toggle ctx={ctx} param={p("sync")} label="跟随速度" /></Group>
      <Group title="深度"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("depth")} label="深度" size="l" />
        {!pan && <DeviceKnob ctx={ctx} param={p("spread")} label="相位差" size="s" />}</div></Group>
    </div>
  </div>;
}

// ---------------- lo-fi ----------------
export function LofiPanel({ ctx, params }: PanelProps) {
  const p = paramMap(params);
  const bits = valueOf(p("bits"), 8), rate = valueOf(p("rate"), 11025);
  const canvas = useCanvas((g, w, h) => {
    // One cycle of a 440 Hz sine through the current bit depth and sample rate.
    const y = (v: number) => h / 2 - v * (h / 2 - 12), steps = 2 ** Math.max(0, bits - 1), hold = Math.max(1, 48000 / rate);
    g.strokeStyle = token("--dev-grid"); g.beginPath(); g.moveTo(0, y(0) + .5); g.lineTo(w, y(0) + .5); g.stroke();
    const exact: [number, number][] = [], crushed: [number, number][] = [];
    let held = 0;
    for (let i = 0; i <= 218; i++) {
      const v = .9 * Math.sin(2 * Math.PI * i / 218);
      if (i % hold < 1) held = v;
      const q = bits < 23.99 ? Math.round(held * steps) / steps : held;
      exact.push([i / 218 * w, y(v)]); crushed.push([i / 218 * w, y(q)]);
    }
    g.strokeStyle = token("--dev-grid-strong"); g.setLineDash([3, 3]); if (tracePath(g, exact)) g.stroke(); g.setLineDash([]);
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2; if (tracePath(g, crushed)) g.stroke();
  }, { followZoom: true, signature: () => [bits, rate] });
  return <div className="dev-body">
    <div className="dev-display" aria-label="一个 440 Hz 正弦周期的处理结果" style={{ maxWidth: 300 }}>
      <canvas ref={canvas} />
      <span className="dev-tag">{bits.toFixed(1)} bit · {rate >= 1000 ? (rate / 1000).toFixed(1) + " kHz" : Math.round(rate) + " Hz"}</span>
    </div>
    <div className="dev-controls">
      <Group title="降质"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("bits")} label="位深" size="l" />
        <DeviceKnob ctx={ctx} param={p("rate")} label="采样率" scale="log" size="l" /></div>
        <Toggle ctx={ctx} param={p("antiAlias")} label="抗混叠" /></Group>
      <Group title="输出"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("drive")} label="驱动" size="s" />
        <DeviceKnob ctx={ctx} param={p("output")} label="输出" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="s" /></div></Group>
    </div>
  </div>;
}
