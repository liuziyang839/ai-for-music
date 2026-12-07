// Compressor, de-esser, transient shaper, stereo imager and reverb panels. Same
// pattern as DynamicsPanels: a display that shows what the device does and
// doubles as its main control, then grouped knobs in physical units.
import { useCanvas } from "../../lib/canvas";
import type { PanelProps } from "./DynamicsPanels";
import { useDisplayDrag } from "./gesture";
import { latencyText, useHistory } from "./history";
import { DeviceKnob, Group, logPosition, logValue, MeterBar, normalize, paramMap, Readout, Segmented, Toggle, valueOf } from "./kit";
import { AXIS_BOTTOM, AXIS_LEFT, drawFrequencyGrid, FONT_AXIS, token, tracePath } from "./theme";

/** Mirrors CompressorDSP::staticGainDb in src/BuiltinMixingDSP.cpp. */
export function compressorGainDb(level: number, threshold: number, ratio: number, knee: number) {
  const over = level - threshold, slope = 1 / Math.max(1, ratio) - 1;
  if (2 * over <= -knee) return 0;
  if (knee > 0 && 2 * Math.abs(over) <= knee) { const d = over + knee / 2; return slope * d * d / (2 * knee); }
  return slope * over;
}

/** Level grid of a transfer figure: the input dB labels sit in the bottom gutter under `plot`, off the curve. */
function grid(g: CanvasRenderingContext2D, w: number, h: number, plot: number, x: (db: number) => number, y: (db: number) => number, min: number) {
  for (let db = min; db <= 0; db += 12) {
    g.strokeStyle = token(db === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(Math.round(x(db)) + .5, 0); g.lineTo(Math.round(x(db)) + .5, plot); g.stroke();
    g.beginPath(); g.moveTo(0, Math.round(y(db)) + .5); g.lineTo(w, Math.round(y(db)) + .5); g.stroke();
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    const label = String(db); g.fillText(label, Math.min(w - g.measureText(label).width - 2, x(db) + 3), h - 3);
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
    const min = -60, plot = h - AXIS_BOTTOM, side = Math.min(w * .5, plot);
    const x = (db: number) => (db - min) / -min * side, y = (db: number) => (1 - (db - min) / -min) * plot;
    grid(g, side, h, plot, x, y, min);
    g.strokeStyle = token("--dev-grid-strong"); g.setLineDash([2, 3]);
    g.beginPath(); g.moveTo(x(min), y(min)); g.lineTo(x(0), y(0)); g.stroke(); g.setLineDash([]);
    if (knee > 0) { g.fillStyle = token("--dev-curve-fill"); g.fillRect(x(t - knee / 2), 0, x(t + knee / 2) - x(t - knee / 2), plot); }
    const points: [number, number][] = [];
    for (let i = 0; i <= 180; i++) { const db = min + i / 180 * -min; points.push([x(db), y(Math.max(min, db + compressorGainDb(db, t, r, knee)))]); }
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    if (tracePath(g, points)) g.stroke();
    g.lineWidth = 1; g.beginPath(); g.moveTo(Math.round(x(t)) + .5, 0); g.lineTo(Math.round(x(t)) + .5, plot); g.stroke();
    // reduction history to the right of the transfer curve; its caption sits in the bottom gutter under it
    const left = side + 10;
    g.save(); g.translate(left, 0);
    drawHistory(g, w - left, 6, plot - 10, history, 24);
    g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
    const label = "衰减历史 0–24 dB"; g.fillText(label, w - left - g.measureText(label).width - 4, h - 3);
    g.restore();
  }, { followZoom: true, signature: () => [t, r, knee, history.length, history[history.length - 1]] });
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
      <span className="dev-tag">阈值 {t.toFixed(1)} dB · {r.toFixed(1)}:1<small> · 补偿 {makeup >= 0 ? "+" : ""}{makeup.toFixed(1)} dB · {latencyText(telemetry)}</small></span>
      <div className="dev-overlay"><Readout label="衰减" value={reduction.toFixed(1)} unit="dB" tone="gr" /></div>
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
    const x = (hz: number) => logPosition(hz, DE_MIN, DE_MAX) * w, plot = h - AXIS_BOTTOM;
    for (const hz of [1000, 2000, 5000, 10000, 20000]) {
      g.strokeStyle = token("--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(Math.round(x(hz)) + .5, 0); g.lineTo(Math.round(x(hz)) + .5, plot); g.stroke();
      g.font = FONT_AXIS; g.fillStyle = token("--dev-axis");
      const label = hz >= 1000 ? `${hz / 1000}k` : String(hz); g.fillText(label, Math.min(w - g.measureText(label).width - 2, x(hz) + 3), h - 3);
    }
    // the processed region: everything above the crossover (split) or the whole spectrum (wideband)
    const from = split ? x(f) : 0;
    g.fillStyle = token("--dev-curve-fill"); g.fillRect(from, 0, w - from, plot);
    drawHistory(g, w, 6, plot - 10, history, Math.max(6, range));
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    g.beginPath(); g.moveTo(Math.round(x(f)) + .5, 0); g.lineTo(Math.round(x(f)) + .5, plot); g.stroke();
  }, { followZoom: true, signature: () => [f, split, range, history.length, history[history.length - 1]] });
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
    // gain (dB) in the left gutter, the history to its right
    const span = 12, mid = h / 2, scale = (h / 2 - 8) / span, left = AXIS_LEFT;
    g.font = FONT_AXIS;
    for (const db of [-12, -6, 0, 6, 12]) {
      g.strokeStyle = token(db === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      const y = Math.round(mid - db * scale) + .5;
      g.beginPath(); g.moveTo(left, y); g.lineTo(w, y); g.stroke();
      g.fillStyle = token("--dev-axis"); g.textBaseline = "middle";
      const label = db > 0 ? `+${db}` : String(db); g.fillText(label, left - 4 - g.measureText(label).width, y);
    }
    g.textBaseline = "alphabetic";
    const step = (w - left) / Math.max(1, ups.length - 1);
    g.fillStyle = token("--dev-curve"); g.globalAlpha = .5;
    ups.forEach((value, i) => { const v = Math.min(span, value) * scale; g.fillRect(left + i * step, mid - v, Math.max(1, step - .5), v); });
    g.fillStyle = token("--dev-gr");
    downs.forEach((value, i) => { const v = Math.min(span, value) * scale; g.fillRect(left + i * step, mid, Math.max(1, step - .5), v); });
    g.globalAlpha = 1;
  }, { followZoom: true, signature: () => [ups.length, ups[ups.length - 1], downs[downs.length - 1]] });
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
  }, { followZoom: true, signature: () => [w100, correlation] });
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
/** Mirrors the early-reflection taps and room types in src/BuiltinMixingDSP.cpp (ReverbDSP). */
const EARLY_TAPS: [number, number][][] = [
  [[7.1, .84], [11.9, -.72], [17.3, .63], [23.8, -.55], [31.6, .47], [41.2, -.4], [52.9, .33], [67.4, -.27]],
  [[8.3, -.8], [13.1, .7], [19.6, -.6], [26.2, .52], [35.0, -.45], [44.7, .38], [57.3, -.31], [71.9, .25]],
];
const EARLY_NORM = .63;
const TYPE_LINE_SCALE = [1, .5, .72, .6], TYPE_EARLY_SCALE = [1, .35, .6, .16];
const REVERB_TYPES = ["大厅", "房间", "混响室", "板式"];
/** RT60 at `frequency` of a mean-length FDN line: low shelf (bass multiplier) x one-pole absorption, as the DSP sets them. */
export function reverbRt60(frequency: number, decay: number, damping: number, bass: number, crossover: number, scale: number, rate = 48000) {
  const length = 51 * scale * .001 * rate;  // mean of the eight line lengths, samples
  const passGain = (rt: number) => 10 ** (-3 * length / (Math.max(.05, rt) * rate));
  const low = passGain(decay), high = passGain(Math.max(.05, decay * (1 - .92 * damping)));
  const shelf = passGain(decay * bass) / low;
  const pole = (low - high) / (low + high), b = low * (1 - pole);
  const w = 2 * Math.PI * frequency / rate;
  const absorb = b / Math.hypot(1 - pole * Math.cos(w), pole * Math.sin(w));
  const a = 1 - Math.exp(-2 * Math.PI * crossover / rate);  // one-pole low-pass of the shelf
  const lpRe = a * (1 - (1 - a) * Math.cos(w)), lpIm = -a * (1 - a) * Math.sin(w), lpDen = (1 - (1 - a) * Math.cos(w)) ** 2 + ((1 - a) * Math.sin(w)) ** 2;
  const gain = Math.hypot(1 + (shelf - 1) * lpRe / lpDen, (shelf - 1) * lpIm / lpDen) * absorb;
  return -3 * length / (rate * Math.log10(Math.min(.999999, gain)));
}

export function ReverbPanel({ ctx, params, telemetry }: PanelProps) {
  const p = paramMap(params);
  const drag = useDisplayDrag(ctx);
  const decay = drag.view(p("decay")), bassParam = drag.view(p("bassMultiplier")), crossoverParam = drag.view(p("crossover"));
  const rt = valueOf(decay, 2), predelay = valueOf(p("predelay"), 20) / 1000, damping = valueOf(p("damping"), .5);
  const bass = valueOf(bassParam, 1), crossover = valueOf(crossoverParam, 300), size = valueOf(p("size"), .5);
  const type = Math.max(0, Math.min(3, Math.round(valueOf(p("type"), 0)))), early = valueOf(p("early"), 0);
  const frozen = valueOf(p("freeze"), 0) >= .5, lowCut = valueOf(p("lowCut"), 100), highCut = valueOf(p("highCut"), 12000);
  const rtHigh = Math.max(.05, rt * (1 - .92 * damping)), rtBass = rt * bass;
  const duckDb = Math.max(0, telemetry?.gainReductionDb?.[0] ?? 0);
  const earlyScale = (.6 + .8 * size) * TYPE_EARLY_SCALE[type];
  // a: energy-time figure. Early reflections as stems (dB of each tap), then the tail at the mid, bass and treble decay.
  const timeCanvas = useCanvas((g, w, h) => {
    const longest = frozen ? 3 : Math.max(rt, rtBass);
    // Broken time axis: the first 120 ms after the pre-delay get a quarter of the width so the reflections read
    // as separate stems; a dashed line marks the break.
    // level (dB) in the left gutter, time along the bottom one; the figure keeps to the plot between them
    const span = Math.max(.4, predelay + longest * 1.15), top = 6, plot = h - top - AXIS_BOTTOM - 2, left = AXIS_LEFT + 6;
    const near = Math.min(span, predelay + .12), split = left + (w - left - 4) * (early > .001 ? .28 : near / span);
    const x = (s: number) => s <= near ? left + s / near * (split - left) : split + (s - near) / Math.max(1e-6, span - near) * (w - 4 - split);
    const y = (db: number) => top + Math.min(1, -db / 72) * plot;
    g.font = FONT_AXIS;
    for (const db of [0, -20, -40, -60]) {
      g.strokeStyle = token(db === -60 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(left, Math.round(y(db)) + .5); g.lineTo(w, Math.round(y(db)) + .5); g.stroke();
      g.fillStyle = token("--dev-axis"); g.textBaseline = "middle";
      const label = db ? `${db} dB` : "0 dB"; g.fillText(label, left - 4 - g.measureText(label).width, y(db));
    }
    g.textBaseline = "alphabetic";
    const end = `${span.toFixed(span < 2 ? 2 : 1)} s`;
    g.fillText("0", left, h - 3); g.fillText(end, w - g.measureText(end).width - 3, h - 3);
    if (early > .001) {
      g.fillText(`${Math.round(near * 1000)} ms`, split + 3, h - 3);
      g.strokeStyle = token("--dev-grid-strong"); g.setLineDash([2, 3]);
      g.beginPath(); g.moveTo(Math.round(split) + .5, top); g.lineTo(Math.round(split) + .5, top + plot); g.stroke(); g.setLineDash([]);
    }
    const tail = (time: number): [number, number][] => {
      const points: [number, number][] = [[x(predelay), y(-72)], [x(predelay), y(0)]];
      for (let i = 1; i <= 160; i++) { const s = (i / 160) ** 2 * (span - predelay); points.push([x(predelay + s), y(frozen ? -60 * s / 40 : -60 * s / time)]); }
      return points;
    };
    const mid = tail(rt);
    g.fillStyle = token("--dev-curve-fill");
    if (tracePath(g, [...mid, [w, y(-72)]])) g.fill();
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    if (tracePath(g, mid)) g.stroke();
    if (!frozen) {
      g.lineWidth = 1.4; g.setLineDash([3, 3]);
      if (tracePath(g, tail(rtHigh))) g.stroke();
      if (Math.abs(bass - 1) > .02) { g.setLineDash([1, 2.5]); if (tracePath(g, tail(rtBass))) g.stroke(); }
      g.setLineDash([]);
    }
    if (early > .001) {
      for (const side of [0, 1]) for (const [ms, gain] of EARLY_TAPS[side]) {
        const at = x(predelay + ms * earlyScale / 1000), level = 20 * Math.log10(Math.abs(gain) * early * EARLY_NORM * 2.2);
        // stems: left taps solid markers, right taps open markers (journal style, ink not colour)
        g.strokeStyle = token("--dev-curve"); g.lineWidth = 1; g.globalAlpha = .75;
        g.beginPath(); g.moveTo(Math.round(at) + .5, y(-72)); g.lineTo(Math.round(at) + .5, y(level)); g.stroke();
        g.globalAlpha = 1; g.fillStyle = side ? token("--dev-display") : token("--dev-curve");
        g.beginPath(); g.arc(at, y(level), 2.2, 0, Math.PI * 2); g.fill(); g.stroke();
      }
    }
  }, { followZoom: true, signature: () => [rt, rtHigh, rtBass, predelay, early, earlyScale, frozen] });
  // b: decay against frequency. The shaded ends are cut by the wet filters.
  const lineScale = (.35 + 1.3 * size) * TYPE_LINE_SCALE[type];
  const fx = (f: number, w: number) => 4 + logPosition(f, 20, 20000) * (w - 8);
  const frequencyCanvas = useCanvas((g, w, h) => {
    const curve: [number, number][] = [];
    let longest = .1;
    for (let i = 0; i <= 160; i++) {
      const f = 20 * 1000 ** (i / 160), value = frozen ? 40 : reverbRt60(f, rt, damping, bass, crossover, lineScale);
      longest = Math.max(longest, value); curve.push([f, value]);
    }
    const top = frozen ? 50 : Math.max(1, Math.ceil(longest * 1.15 * 2) / 2), plotTop = 8, plot = h - plotTop - AXIS_BOTTOM - 2;
    const y = (s: number) => plotTop + (1 - Math.min(1, s / top)) * plot;
    const rows = [0, .25, .5, .75, 1].map((k) => ({ y: y(top * k), label: k ? `${(top * k).toFixed(top * k < 10 ? 1 : 0)} s` : undefined, strong: !k }));
    const labels = drawFrequencyGrid(g, w, h, (f) => fx(f, w), 20000, rows);
    g.fillStyle = token("--dev-grid"); g.globalAlpha = .9;
    g.fillRect(0, 0, fx(lowCut, w), h - AXIS_BOTTOM); g.fillRect(fx(highCut, w), 0, w - fx(highCut, w), h - AXIS_BOTTOM); g.globalAlpha = 1;
    const points = curve.map(([f, s]): [number, number] => [fx(f, w), y(Math.min(top, s))]);
    g.fillStyle = token("--dev-curve-fill");
    if (tracePath(g, [[fx(20, w), y(0)], ...points, [fx(20000, w), y(0)]])) g.fill();
    g.strokeStyle = token("--dev-curve"); g.lineWidth = 2;
    if (tracePath(g, points)) g.stroke();
    const at = Math.round(fx(crossover, w)) + .5;
    g.strokeStyle = token("--dev-axis"); g.lineWidth = 1; g.setLineDash([3, 3]);
    g.beginPath(); g.moveTo(at, plotTop); g.lineTo(at, h - AXIS_BOTTOM); g.stroke(); g.setLineDash([]);
    labels();
  }, { followZoom: true, signature: () => [rt, damping, bass, crossover, lineScale, lowCut, highCut, frozen] });
  const dragDecay = (event: React.PointerEvent<HTMLDivElement>) => {
    const param = p("decay"); if (!param) return;
    const width = event.currentTarget.getBoundingClientRect().width, start = logPosition(valueOf(param), .1, 20);
    drag.begin(event, [param], (dx, _dy, fine) => [normalize(param, logValue(start + dx / width * (fine ? .2 : 1), .1, 20))]);
  };
  const dragBass = (event: React.PointerEvent<HTMLDivElement>) => {
    const cross = p("crossover"), multiplier = p("bassMultiplier"); if (!cross || !multiplier) return;
    const rect = event.currentTarget.getBoundingClientRect(), from = logPosition(valueOf(cross), 80, 1000), level = valueOf(multiplier);
    drag.begin(event, [cross, multiplier], (dx, dy, fine) => {
      const k = fine ? .2 : 1;
      return [normalize(cross, logValue(from + dx / rect.width * 3.4 * k, 80, 1000)), normalize(multiplier, level - dy / rect.height * 2 * k)];
    });
  };
  const typeParam = p("type");
  return <div className="dev-body reverb-body">
    <div className="dev-display drag-x reverb-time" onPointerDown={dragDecay} aria-label="混响能量随时间的衰减：竖线为早期反射，实线为中频衰减，虚线为高频，点线为低频；左右拖动调整衰减时间">
      <canvas ref={timeCanvas} />
      <span className="dev-tag">{frozen ? "冻结 · 尾音保持" : `RT60 ${rt.toFixed(2)} s · 低频 ${rtBass.toFixed(2)} s · 高频 ${rtHigh.toFixed(2)} s`}</span>
    </div>
    <div className="dev-display reverb-frequency" style={{ cursor: "move" }} onPointerDown={dragBass}
      aria-label="各频率的衰减时间；左右拖动调整低频分频点，上下拖动调整低频倍率">
      <canvas ref={frequencyCanvas} />
      <span className="dev-tag">低频 ×{bass.toFixed(2)} · 分频 {Math.round(crossover)} Hz</span>
    </div>
    <div className="dev-controls reverb-controls">
      <Group title="空间"><div className="reverb-stack">
        <Segmented ctx={ctx} param={typeParam} labels={REVERB_TYPES} ariaLabel="空间类型" />
        <div className="dev-row"><DeviceKnob ctx={ctx} param={p("size")} label="大小" size="s" />
          <DeviceKnob ctx={ctx} param={p("predelay")} label="预延迟" size="s" /></div>
        <div className="dev-row"><DeviceKnob ctx={ctx} param={p("early")} label="早期反射" size="s" />
          <DeviceKnob ctx={ctx} param={p("diffusion")} label="扩散" size="s" /></div>
      </div></Group>
      <Group title="衰减"><div className="reverb-stack"><div className="dev-row"><DeviceKnob ctx={ctx} param={decay} label="时间" scale="log" size="l" />
        <DeviceKnob ctx={ctx} param={p("damping")} label="高频衰减" size="s" /></div>
        <div className="dev-row"><DeviceKnob ctx={ctx} param={bassParam} label="低频倍率" size="s" />
          <DeviceKnob ctx={ctx} param={crossoverParam} label="低频分频" scale="log" size="s" /></div></div></Group>
      <Group title="湿声"><div className="reverb-stack"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("lowCut")} label="低切" scale="log" size="s" />
        <DeviceKnob ctx={ctx} param={p("highCut")} label="高切" scale="log" size="s" /></div>
        <div className="dev-row"><DeviceKnob ctx={ctx} param={p("modulation")} label="调制" size="s" />
          <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size="s" /></div></div></Group>
      <Group title="输出"><div className="reverb-stack"><div className="dev-row"><DeviceKnob ctx={ctx} param={p("mix")} label="干湿比" size="l" />
        <MeterBar value={duckDb} range={24} gr label="闪避" ariaLabel="闪避衰减" height={74} /></div>
        <div className="dev-row" style={{ alignItems: "center" }}><DeviceKnob ctx={ctx} param={p("duck")} label="闪避" size="s" />
          <Toggle ctx={ctx} param={p("freeze")} label="冻结" /></div></div></Group>
    </div>
  </div>;
}
