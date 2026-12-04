// Compressor, de-esser, transient shaper, stereo imager and reverb panels. Same
// pattern as DynamicsPanels: a display that shows what the device does and
// doubles as its main control, then grouped knobs in physical units.
import { useCanvas } from "../../lib/canvas";
import type { PanelProps } from "./DynamicsPanels";
import { useDisplayDrag } from "./gesture";
import { latencyText, useHistory } from "./history";
import { DeviceKnob, Group, logPosition, logValue, normalize, paramMap, Readout, Segmented, Toggle, valueOf } from "./kit";
import { FONT_AXIS, token, tracePath } from "./theme";

/** Mirrors CompressorDSP::staticGainDb in src/BuiltinMixingDSP.cpp. */
export function compressorGainDb(level: number, threshold: number, ratio: number, knee: number) {
  const over = level - threshold, slope = 1 / Math.max(1, ratio) - 1;
  if (2 * over <= -knee) return 0;
  if (knee > 0 && 2 * Math.abs(over) <= knee) { const d = over + knee / 2; return slope * d * d / (2 * knee); }
  return slope * over;
}

function grid(g: CanvasRenderingContext2D, w: number, h: number, x: (db: number) => number, y: (db: number) => number, min: number) {
  for (let db = min; db <= 0; db += 12) {
    g.strokeStyle = token(db === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(Math.round(x(db)) + .5, 0); g.lineTo(Math.round(x(db)) + .5, h); g.stroke();
    g.beginPath(); g.moveTo(0, Math.round(y(db)) + .5); g.lineTo(w, Math.round(y(db)) + .5); g.stroke();
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis"); g.fillText(String(db), x(db) + 3, h - 4);
  }
}

/** Gain-reduction history strip drawn from the top, shared by the compressor and de-esser. */
function drawHistory(g: CanvasRenderingContext2D, w: number, top: number, plot: number, history: number[], span: number) {
  const step = w / Math.max(1, history.length - 1), y = (db: number) => top + Math.min(1, db / span) * plot;
  g.fillStyle = token("--dev-gr"); g.globalAlpha = .22;
  g.beginPath(); g.moveTo(0, top);
  history.forEach((value, i) => g.lineTo(i * step, y(value)));
  g.lineTo((history.length - 1) * step, top); g.closePath(); g.fill(); g.globalAlpha = 1;
  g.strokeStyle = token("--dev-gr"); g.lineWidth = 1.5;
  if (tracePath(g, history.map((value, i): [number, number] => [i * step, y(value)]))) g.stroke();
}

// ---------------- compressor ----------------
export function CompressorPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const threshold = drag.view(p("threshold")), ratio = drag.view(p("ratio"));
  const t = valueOf(threshold, -18), r = valueOf(ratio, 4), knee = valueOf(p("knee"), 6);
  const reduction = Math.max(0, telemetry?.gainReductionDb?.[0] ?? 0);
  const history = useHistory(reduction);
  const makeup = valueOf(p("makeup")) + ((p("autoMakeup")?.normalized ?? 0) >= .5 ? telemetry?.autoMakeupDb ?? -.5 * compressorGainDb(0, t, r, knee) : 0);
  const canvas = useCanvas((g, w, h) => {
    const min = -60, side = Math.min(w * .5, h);
    const x = (db: number) => (db - min) / -min * side, y = (db: number) => (1 - (db - min) / -min) * h;
    grid(g, side, h, x, y, min);
    g.strokeStyle = token("--dev-grid-strong"); g.setLineDash([2, 3]);
    g.beginPath(); g.moveTo(x(min), y(min)); g.lineTo(x(0), y(0)); g.stroke(); g.setLineDash([]);
    if (knee > 0) { g.fillStyle = token("--dev-curve-fill"); g.fillRect(x(t - knee / 2), 0, x(t + knee / 2) - x(t - knee / 2), h); }
    const points: [number, number][] = [];
    for (let i = 0; i <= 180; i++) { const db = min + i / 180 * -min; points.push([x(db), y(Math.max(min, db + compressorGainDb(db, t, r, knee)))]); }
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    if (tracePath(g, points)) g.stroke();
    g.lineWidth = 1; g.beginPath(); g.moveTo(Math.round(x(t)) + .5, 0); g.lineTo(Math.round(x(t)) + .5, h); g.stroke();
    // reduction history to the right of the transfer curve
    const left = side + 10;
    g.save(); g.translate(left, 0);
    drawHistory(g, w - left, 14, h - 28, history, 24);
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    const label = "衰减历史 0–24 dB"; g.fillText(label, w - left - g.measureText(label).width - 4, h - 4);
    g.restore();
  }, { signature: () => [t, r, knee, history.length, history[history.length - 1]] });
  const dragCurve = (event: React.PointerEvent<HTMLDivElement>) => {
    const tp = p("threshold"), rp = p("ratio"); if (!tp || !rp) return;
    const rect = event.currentTarget.getBoundingClientRect(), startT = valueOf(tp), startR = valueOf(rp);
    drag.begin(event, [tp, rp], (dx, dy, fine) => [
      normalize(tp, startT + dx / rect.width * 100 * (fine ? .2 : 1)),
      normalize(rp, Math.max(1, startR * 2 ** (-dy / 60 * (fine ? .2 : 1)))),
    ]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-x" onPointerDown={dragCurve} aria-label="压缩传输曲线：左右拖动调整阈值，上下拖动调整比率" style={{ minWidth: 300 }}>
      <canvas ref={canvas} />
      <span className="dev-tag">阈值 {t.toFixed(1)} dB · {r.toFixed(1)}:1</span>
      <div className="dev-overlay"><Readout label="衰减" value={reduction.toFixed(1)} unit="dB" tone="gr" /></div>
      <span className="dev-hint">补偿 {makeup >= 0 ? "+" : ""}{makeup.toFixed(1)} dB · {latencyText(telemetry)}</span>
    </div>
    <div className="dev-controls">
      <Group title="压缩"><div className="dev-row"><DeviceKnob ctx={ctx} param={threshold} label="阈值" size="l" />
        <DeviceKnob ctx={ctx} param={ratio} label="比率" size="s" />
        <DeviceKnob ctx={ctx} param={p("knee")} label="拐点" size="s" /></div></Group>
      <Group title="时间"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("attack")} label="启动" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("release")} label="释放" scale="log" size="s" /></div>
        <Toggle ctx={ctx} param={p("autoRelease")} label="自动释放" /></Group>
      <Group title="输出"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("makeup")} label="补偿" bipolar size="s" />
        <DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="s" /></div>
        <Toggle ctx={ctx} param={p("autoMakeup")} label="自动补偿" /></Group>
      <Group title="侧链"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("highpass")} label="高通" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("link")} label="联动" size="s" /></div>
        <div className="dev-row"><Segmented ctx={ctx} param={p("detector")} />
          <Toggle ctx={ctx} param={p("listen")} label="监听" tone="warn" /></div></Group>
    </div>
  </div>;
}

// ---------------- de-esser ----------------
const DE_MIN = 1000, DE_MAX = 20000;
export function DeesserPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const frequency = drag.view(p("frequency"));
  const f = valueOf(frequency, 6000), range = valueOf(p("range"), 8);
  const split = (p("mode")?.normalized ?? 0) < .5;
  const reduction = Math.max(0, telemetry?.gainReductionDb?.[0] ?? 0);
  const history = useHistory(reduction);
  const canvas = useCanvas((g, w, h) => {
    const x = (hz: number) => logPosition(hz, DE_MIN, DE_MAX) * w;
    for (const hz of [1000, 2000, 5000, 10000, 20000]) {
      g.strokeStyle = token("--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(Math.round(x(hz)) + .5, 0); g.lineTo(Math.round(x(hz)) + .5, h); g.stroke();
      g.font = FONT_AXIS; g.fillStyle = token("--dev-axis"); g.fillText(hz >= 1000 ? `${hz / 1000}k` : String(hz), x(hz) + 3, h - 4);
    }
    // the processed region: everything above the crossover (split) or the whole spectrum (wideband)
    const from = split ? x(f) : 0;
    g.fillStyle = token("--dev-curve-fill"); g.fillRect(from, 0, w - from, h);
    drawHistory(g, w, 14, h - 30, history, Math.max(6, range));
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    g.beginPath(); g.moveTo(Math.round(x(f)) + .5, 0); g.lineTo(Math.round(x(f)) + .5, h); g.stroke();
  }, { signature: () => [f, split, range, history.length, history[history.length - 1]] });
  const dragFrequency = (event: React.PointerEvent<HTMLDivElement>) => {
    const param = p("frequency"); if (!param) return;
    const width = event.currentTarget.getBoundingClientRect().width, start = logPosition(valueOf(param), DE_MIN, DE_MAX);
    drag.begin(event, [param], (dx, _dy, fine) => [normalize(param, logValue(start + dx / width * (fine ? .2 : 1), DE_MIN, DE_MAX))]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-x" onPointerDown={dragFrequency} aria-label="齿音频段与衰减历史，左右拖动调整频率">
      <canvas ref={canvas} />
      <span className="dev-tag">{split ? "分频" : "全频"} · {f >= 1000 ? (f / 1000).toFixed(1) + " kHz" : Math.round(f) + " Hz"}</span>
      <div className="dev-overlay"><Readout label="衰减" value={reduction.toFixed(1)} unit="dB" tone="gr" /></div>
    </div>
    <div className="dev-controls">
      <Group title="检测"><div className="dev-row"><DeviceKnob ctx={ctx} param={frequency} label="频率" scale="log" size="l" />
        <DeviceKnob ctx={ctx} param={p("threshold")} label="阈值" size="l" /></div></Group>
      <Group title="处理"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("range")} label="最大衰减" size="s" />
        <DeviceKnob ctx={ctx} param={p("release")} label="释放" scale="log" size="s" /></div>
        <div className="dev-row"><Segmented ctx={ctx} param={p("mode")} />
          <Toggle ctx={ctx} param={p("listen")} label="监听" tone="warn" /></div></Group>
    </div>
  </div>;
}

// ---------------- transient shaper ----------------
export function TransientPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const boost = Math.max(0, telemetry?.upwardGainDb?.[0] ?? 0), cut = Math.max(0, telemetry?.gainReductionDb?.[0] ?? 0);
  const ups = useHistory(boost), downs = useHistory(cut);
  const canvas = useCanvas((g, w, h) => {
    const span = 12, mid = h / 2, scale = (h / 2 - 10) / span;
    for (const db of [-12, -6, 0, 6, 12]) {
      g.strokeStyle = token(db === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      const y = Math.round(mid - db * scale) + .5;
      g.beginPath(); g.moveTo(0, y); g.lineTo(w, y); g.stroke();
      g.font = FONT_AXIS; g.fillStyle = token("--dev-axis"); g.fillText(db > 0 ? `+${db}` : String(db), 4, y - 3);
    }
    const step = w / Math.max(1, ups.length - 1);
    g.fillStyle = token("--dev-curve"); g.globalAlpha = .5;
    ups.forEach((value, i) => { const v = Math.min(span, value) * scale; g.fillRect(i * step, mid - v, Math.max(1, step - .5), v); });
    g.fillStyle = token("--dev-gr");
    downs.forEach((value, i) => { const v = Math.min(span, value) * scale; g.fillRect(i * step, mid, Math.max(1, step - .5), v); });
    g.globalAlpha = 1;
  }, { signature: () => [ups.length, ups[ups.length - 1], downs[downs.length - 1]] });
  return <div className="dev-body">
    <div className="dev-display" aria-label="增益历史：上方为起音提升，下方为衰减">
      <canvas ref={canvas} />
      <span className="dev-tag">起音 {valueOf(p("attack")).toFixed(0)}% · 延音 {valueOf(p("sustain")).toFixed(0)}%</span>
      <div className="dev-overlay"><Readout label="提升" value={boost.toFixed(1)} unit="dB" tone="ok" />
        <Readout label="衰减" value={cut.toFixed(1)} unit="dB" tone="gr" /></div>
    </div>
    <div className="dev-controls">
      <Group title="形状"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("attack")} label="起音" size="l" bipolar />
        <DeviceKnob ctx={ctx} param={p("sustain")} label="延音" size="l" bipolar /></div></Group>
      <Group title="输出"><DeviceKnob ctx={ctx} param={p("output")} label="增益" bipolar size="s" /></Group>
    </div>
  </div>;
}

// ---------------- stereo imager ----------------
export function ImagerPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const width = drag.view(p("width"));
  const w100 = valueOf(width, 100) / 100, mono = valueOf(p("monoBelow"), 20);
  const correlation = telemetry?.correlation ?? 1;
  const canvas = useCanvas((g, w, h) => {
    // Stylised stereo field: the mid axis is vertical, side spreads horizontally with width.
    const cx = w / 2, cy = h - 22, radius = Math.min(w / 2 - 10, h - 34);
    g.strokeStyle = token("--dev-grid"); g.lineWidth = 1;
    g.beginPath(); g.arc(cx, cy, radius, Math.PI, 2 * Math.PI); g.stroke();
    for (const a of [-45, 0, 45]) {
      const rad = (a - 90) * Math.PI / 180;
      g.beginPath(); g.moveTo(cx, cy); g.lineTo(cx + Math.cos(rad) * radius, cy + Math.sin(rad) * radius); g.stroke();
    }
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    g.fillText("L", cx - radius * .72 - 8, cy - radius * .72); g.fillText("R", cx + radius * .72 + 2, cy - radius * .72);
    const spread = Math.min(90, 45 * w100) * Math.PI / 180;
    g.fillStyle = token("--dev-curve-fill");
    g.beginPath(); g.moveTo(cx, cy); g.arc(cx, cy, radius * .9, -Math.PI / 2 - spread, -Math.PI / 2 + spread); g.closePath(); g.fill();
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2; g.stroke();
    // correlation bar along the bottom: -1 (out of phase) .. +1 (mono)
    const barY = h - 8, x = (c: number) => 10 + (c + 1) / 2 * (w - 20);
    g.strokeStyle = token("--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(x(-1), barY); g.lineTo(x(1), barY); g.stroke();
    g.fillStyle = token(correlation < 0 ? "--dev-gr" : "--dev-curve");
    g.fillRect(Math.min(x(0), x(correlation)), barY - 3, Math.abs(x(correlation) - x(0)), 6);
  }, { signature: () => [w100, correlation] });
  const dragWidth = (event: React.PointerEvent<HTMLDivElement>) => {
    const param = p("width"); if (!param) return;
    const rect = event.currentTarget.getBoundingClientRect(), start = valueOf(param);
    drag.begin(event, [param], (dx, _dy, fine) => [normalize(param, start + dx / rect.width * 200 * (fine ? .2 : 1))]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-x" onPointerDown={dragWidth} aria-label="立体声场，左右拖动调整宽度">
      <canvas ref={canvas} />
      <span className="dev-tag">宽度 {Math.round(w100 * 100)}%{mono > 20.5 ? ` · ${Math.round(mono)} Hz 以下单声道` : ""}</span>
      <div className="dev-overlay"><Readout label="相关度" value={correlation.toFixed(2)} tone={correlation < 0 ? "over" : "ok"} /></div>
    </div>
    <div className="dev-controls">
      <Group title="声场"><DeviceKnob ctx={ctx} param={width} label="宽度" size="l" /></Group>
      <Group title="低频"><DeviceKnob ctx={ctx} param={p("monoBelow")} label="单声道" scale="log" size="s" /></Group>
      <Group title="输出"><DeviceKnob ctx={ctx} param={p("output")} label="增益" bipolar size="s" /></Group>
    </div>
  </div>;
}

// ---------------- reverb ----------------
export function ReverbPanel({ ctx, params }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const decay = drag.view(p("decay"));
  const rt = valueOf(decay, 2), predelay = valueOf(p("predelay"), 20) / 1000, damping = valueOf(p("damping"), .5);
  const rtHigh = Math.max(.05, rt * (1 - .92 * damping));
  const canvas = useCanvas((g, w, h) => {
    // Energy decay in dB: -60 dB at the decay time (low end) and at the damped high-frequency time.
    const span = Math.max(1, predelay + rt * 1.2), top = 12, plot = h - top - 16;
    const x = (s: number) => s / span * w, y = (db: number) => top + Math.min(1, -db / 72) * plot;
    for (const db of [0, -20, -40, -60]) {
      g.strokeStyle = token(db === -60 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(0, Math.round(y(db)) + .5); g.lineTo(w, Math.round(y(db)) + .5); g.stroke();
      g.font = FONT_AXIS; g.fillStyle = token("--dev-axis"); g.fillText(`${db} dB`, 4, y(db) - 3);
    }
    g.fillText(`${span.toFixed(1)} s`, w - 34, h - 4);
    const curve = (time: number) => {
      const points: [number, number][] = [[0, y(-72)], [x(predelay), y(-72)], [x(predelay), y(0)]];
      for (let i = 1; i <= 120; i++) { const s = i / 120 * (span - predelay); points.push([x(predelay + s), y(-60 * s / time)]); }
      return points;
    };
    const low = curve(rt);
    g.fillStyle = token("--dev-curve-fill");
    if (tracePath(g, [...low, [w, y(-72)]])) g.fill();
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    if (tracePath(g, low)) g.stroke();
    g.setLineDash([3, 3]); g.lineWidth = 1.5;
    if (tracePath(g, curve(rtHigh))) g.stroke();
    g.setLineDash([]);
  }, { signature: () => [rt, predelay, rtHigh] });
  const dragDecay = (event: React.PointerEvent<HTMLDivElement>) => {
    const param = p("decay"); if (!param) return;
    const width = event.currentTarget.getBoundingClientRect().width, start = logPosition(valueOf(param), .1, 20);
    drag.begin(event, [param], (dx, _dy, fine) => [normalize(param, logValue(start + dx / width * (fine ? .2 : 1), .1, 20))]);
  };
  return <div className="dev-body">
    <div className="dev-display drag-x" onPointerDown={dragDecay} aria-label="混响衰减曲线，左右拖动调整衰减时间；虚线为高频衰减">
      <canvas ref={canvas} />
      <span className="dev-tag">RT60 {rt.toFixed(2)} s · 高频 {rtHigh.toFixed(2)} s</span>
    </div>
    <div className="dev-controls">
      <Group title="衰减"><div className="dev-row"><DeviceKnob ctx={ctx} param={decay} label="时间" scale="log" size="l" />
        <DeviceKnob ctx={ctx} param={p("damping")} label="高频" size="s" /></div></Group>
      <Group title="空间"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("size")} label="大小" size="s" />
        <DeviceKnob ctx={ctx} param={p("predelay")} label="预延迟" size="s" />
        <DeviceKnob ctx={ctx} param={p("modulation")} label="调制" size="s" /></div></Group>
      <Group title="湿声"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("lowCut")} label="低切" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("highCut")} label="高切" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size="s" /></div></Group>
      <Group title="输出"><DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="l" /></Group>
    </div>
  </div>;
}
