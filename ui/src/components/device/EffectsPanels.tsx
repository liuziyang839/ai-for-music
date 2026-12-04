// Delay, modulation, utility and dynamic EQ panels. Same pattern as the other
// built-in panels: a display that shows what the device does (and doubles as a
// control where that is natural), then grouped knobs in physical units.
import { useState } from "react";
import { useCanvas } from "../../lib/canvas";
import type { PanelProps } from "./DynamicsPanels";
import { useDisplayDrag } from "./gesture";
import { DeviceKnob, Group, logPosition, logValue, normalize, paramMap, Readout, Segmented, Toggle, valueOf } from "./kit";
import { bandColor, bandVar, drawFrequencyGrid, FONT_AXIS, token, tracePath } from "./theme";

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
    const repeats = Math.max(4, Math.min(24, audible)), span = ms * (repeats + .6), top = 14, plot = h - top - 16;
    const x = (t: number) => t / span * w, y = (amplitude: number) => top + (1 - amplitude) * plot;
    g.strokeStyle = token("--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, y(0) + .5); g.lineTo(w, y(0) + .5); g.stroke();
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    const step = Math.max(1, Math.ceil(repeats / 6));
    for (let k = 0; k <= repeats; k += step) g.fillText(k * ms >= 1000 ? `${(k * ms / 1000).toFixed(2)} s` : `${Math.round(k * ms)} ms`, x(k * ms) + 2, h - 4);
    g.fillStyle = token("--dev-grid-strong"); g.fillRect(x(0), y(1), 3, y(0) - y(1));
    for (let k = 1; k <= repeats; k++) {
      const amplitude = feedback ** (k - 1);
      if (amplitude < .01) break;
      const right = pingPong && k % 2 === 0;
      g.fillStyle = right ? bandColor(1) : token("--dev-curve");
      g.fillRect(x(k * ms) - 2, y(amplitude), 4, y(0) - y(amplitude));
    }
    if (pingPong) {
      g.fillStyle = token("--dev-curve"); g.fillText("L", w - 34, top + 8);
      g.fillStyle = bandColor(1); g.fillText("R", w - 20, top + 8);
    }
  }, { signature: () => [ms, feedback, mix, pingPong] });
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
      {duck > .05 && <div className="dev-overlay"><Readout label="闪避" value={duck.toFixed(1)} unit="dB" tone="gr" /></div>}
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
    const top = 14, plot = h - top - 16, seconds = 2;
    const value = (t: number, offset: number) => {
      const sweep = .5 + .5 * Math.sin(2 * Math.PI * rate * t + offset);
      if (mode === 2) return Math.log2(Math.min(100 * 2 ** (1 + 6 * depth * sweep), 21600) / 100) / 7.8;   // log frequency, 0..1
      const ms = mode === 0 ? base + 8 * depth * sweep : .1 + (base - .1) * depth * sweep;
      return ms / (mode === 0 ? 38 : 30);
    };
    g.strokeStyle = token("--dev-grid"); g.lineWidth = 1;
    for (const f of [0, .5, 1]) { const yy = top + (1 - f) * plot; g.beginPath(); g.moveTo(0, yy + .5); g.lineTo(w, yy + .5); g.stroke(); }
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    g.fillText(mode === 2 ? "移相频率" : "延迟时间", 4, h - 4); g.fillText(`${seconds} s`, w - 22, h - 4);
    for (let channel = 0; channel < 2; channel++) for (let v = 0; v < voices; v++) {
      const points: [number, number][] = [];
      for (let i = 0; i <= 200; i++) {
        const t = i / 200 * seconds;
        points.push([i / 200 * w, top + (1 - value(t, channel * spread + 2 * Math.PI * v / voices)) * plot]);
      }
      g.strokeStyle = channel ? bandColor(1) : token("--dev-curve"); g.lineWidth = v === 0 ? 2 : 1;
      if (tracePath(g, points)) g.stroke();
    }
  }, { signature: () => [mode, rate, depth, base, spread, voices] });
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

const DEQ_MIN = 20, DEQ_MAX = 20000;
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
    const span = 24, y = (db: number) => h / 2 - db / span * (h / 2 - 12);
    drawFrequencyGrid(g, w, h, x, DEQ_MAX);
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
  }, { signature: () => [selected, ...bands.flatMap((b) => [b.enabled, b.type, b.frequency, b.q, b.gain, b.range]), ...dynamic] });
  const dragNode = (event: React.PointerEvent<HTMLDivElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    const px = event.clientX - rect.left, py = event.clientY - rect.top;
    const yOf = (db: number) => rect.height / 2 - db / 24 * (rect.height / 2 - 12);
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
      normalize(gp, startG - dy / (rect.height / 2 - 12) * 24 * (fine ? .2 : 1)),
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
