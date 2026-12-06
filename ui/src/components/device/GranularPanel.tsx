// Granular texture instrument (afm_granular) UI:
// * GranularPanel: the docked device panel (300 px dock): the source with the read window and the live grains, the
//   grain timeline, and the pitch/pan/output controls.
// * GranularWindow: the floating instrument window in the instrument family's skin (the electric piano's layout): the
//   sound nameplate with the live scope; three screens (the source: its waveform, the read centre, the spray range and
//   the sounding grains' read heads; the grains: one second of windows at the density, scaled by the overlap gain; the
//   cloud: every sounding grain by pan and pitch); the envelope and output; a name rail and a 61-key keyboard.
// The screens draw the engine's laws (granularShapes.ts) and its telemetry.
import { backend, cmd } from "../../store";
import type { BuiltinTelemetry } from "../../bridge/types";
import { GRANULAR_HIGH, GRANULAR_LATIN, GRANULAR_LOW, GRANULAR_MAX_GRAINS, GRANULAR_PRESETS, GRANULAR_SOURCES } from "../../bridge/granularSpecs";
import { useCanvas } from "../../lib/canvas";
import { LiveScope } from "./instrumentLcd";
import type { Param } from "../Devices";
import { choiceIndex, DeviceKnob, formatDb, paramMap, Segmented, valueOf, type DeviceContext } from "./kit";
import { Card, paint, peakDbOf, scaleText, StyleBar, useMultisampleTelemetry, usePreview, useTrackId } from "./MultisamplePanel";
import { noteName } from "./multisampleShapes";
import { Keyboard } from "./EPianoPanel";
import { grainGain, grainTimes, intervalRange, overlap, tukey } from "./granularShapes";
import { tracePath } from "./theme";

export const GRANULAR_WIDTH = "max-content";
type Lookup = (id: string) => Param | undefined;
const LOADED = 6;

async function importAudio(ctx: DeviceContext) {
  const path = await backend.dialog("import_audio", "选择一段音频作为颗粒音源");
  if (!path) return;
  await cmd("granular.load", { instanceId: ctx.plugin.id, path });
  void ctx.reload();
}

// ---------------- screens ----------------
/** The source: its waveform (min/max columns), the read centre, the spray range around it, and the grains' read heads. */
function SourceScreen({ p, telemetry, className }: { p: Lookup; telemetry: BuiltinTelemetry | null; className: string }) {
  const which = choiceIndex(p("source")), position = valueOf(p("position"), 30), spray = valueOf(p("spray"), 10), scan = valueOf(p("scan"), 0);
  const overview = telemetry?.overview ?? [], grains = telemetry?.grains ?? [];
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, mid = plot / 2, x = (u: number) => 2 + u * (w - 4);
    // spray range (wrapping), then the waveform, the centre line and the grains
    g.fillStyle = paint(g, "--ms-zone"); g.globalAlpha = .12;
    const from = position / 100 - spray / 200, to = position / 100 + spray / 200;
    for (const [a, b] of [[from, to], [from + 1, to + 1], [from - 1, to - 1]]) {
      const lo = Math.max(0, a), hi = Math.min(1, b);
      if (hi > lo) g.fillRect(x(lo), 2, x(hi) - x(lo), plot - 4);
    }
    g.globalAlpha = 1;
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, Math.round(mid) + .5); g.lineTo(w, Math.round(mid) + .5); g.stroke();
    if (overview.length) {
      g.fillStyle = paint(g, "--ms-curve"); g.globalAlpha = .55;
      overview.forEach(([lo, hi], i) => {
        const left = x(i / overview.length), width = Math.max(1, (w - 4) / overview.length);
        g.fillRect(left, mid - hi * 2 * (mid - 4), width, Math.max(1, (hi - lo) * 2 * (mid - 4)));
      });
      g.globalAlpha = 1;
    } else scaleText(g, which === LOADED ? "NO FILE" : "…", w / 2, mid + 3, "center", true);
    g.strokeStyle = paint(g, "--ms-zone"); g.lineWidth = 1.6;
    g.beginPath(); g.moveTo(x(position / 100), 2); g.lineTo(x(position / 100), plot - 2); g.stroke();
    if (Math.abs(scan) > .01) {   // the scan direction
      const tip = x(position / 100) + Math.sign(scan) * 10;
      g.beginPath(); g.moveTo(x(position / 100), 8); g.lineTo(tip, 8); g.lineTo(tip - Math.sign(scan) * 4, 5); g.moveTo(tip, 8); g.lineTo(tip - Math.sign(scan) * 4, 11); g.stroke();
    }
    g.fillStyle = paint(g, "--dev-display"); g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 1.1;
    for (const [head, , pan] of grains) {
      const px = x(head), py = mid - pan * (mid - 8);
      g.beginPath(); g.arc(px, py, 2.2, 0, 2 * Math.PI); g.fill(); g.stroke();
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    const name = which === LOADED ? (telemetry?.loadedName ?? "NO FILE") : GRANULAR_LATIN[which] ?? "";
    scaleText(g, name, 3, h - 2.5, "left", true);
    scaleText(g, `${Math.round(position)}% ±${Math.round(spray / 2)}%`, w / 2, h - 2.5, "center");
    scaleText(g, `${(telemetry?.sourceSeconds ?? 0).toFixed(1)} s`, w - 3, h - 2.5, "right");
  }, { followZoom: true, signature: () => [which, position.toFixed(2), spray.toFixed(2), scan.toFixed(2), overview.length, grains.map((q) => q.join(",")).join(";")] });
  return <div className={"dev-display " + className} title="音源：波形、读取位置（竖线）、随机位置范围（阴影）和正在发声的颗粒（圆点，高低为声像）"><canvas ref={canvas} /></div>;
}

/** One second of grains: a window every 1 / density (the jitter range faint around each start), scaled by the overlap gain. */
function GrainScreen({ p, className }: { p: Lookup; className: string }) {
  const size = valueOf(p("size"), 120), density = valueOf(p("density"), 24), jitter = valueOf(p("jitter"), 30), shape = valueOf(p("shape"), 100);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, seconds = 1, x = (t: number) => 2 + t / seconds * (w - 4);
    const gain = grainGain(density, size), top = 6, height = plot - top - 3;
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (const t of [.25, .5, .75]) { g.beginPath(); g.moveTo(Math.round(x(t)) + .5, 2); g.lineTo(Math.round(x(t)) + .5, plot); g.stroke(); }
    const [early, late] = intervalRange(density, jitter);
    const times = grainTimes(density, seconds).slice(0, 200);
    if (jitter > 0 && times.length < 60) {
      g.fillStyle = paint(g, "--ms-switch"); g.globalAlpha = .12;
      for (const t of times) g.fillRect(x(t - (1 / density - early)), plot - 4, Math.max(1, x(late - early) - x(0)), 4);
      g.globalAlpha = 1;
    }
    g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = times.length > 60 ? .8 : 1.3;
    for (const t of times) {
      const points: [number, number][] = [];
      for (let i = 0; i <= 40; i++) { const u = i / 40; points.push([x(t + u * size / 1000), plot - 2 - tukey(u, shape / 100) * gain * height]); }
      if (tracePath(g, points)) g.stroke();
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, "0", 3, h - 2.5, "left");
    scaleText(g, `×${overlap(density, size).toFixed(1)} · ${(20 * Math.log10(gain)).toFixed(1)} dB`, w / 2, h - 2.5, "center", true);
    scaleText(g, "1 s", w - 3, h - 2.5, "right");
  }, { followZoom: true, signature: () => [size.toFixed(1), density.toFixed(2), jitter.toFixed(1), shape.toFixed(1)] });
  return <div className={"dev-display " + className} title="颗粒：一秒内的颗粒窗（每 1/密度 一个，高度乘以重叠增益），底部阴影是时间抖动范围"><canvas ref={canvas} /></div>;
}

/** The cloud: each sounding grain by pan (across) and pitch in semitones from C4 (up), the detune band around the notes. */
function CloudScreen({ p, telemetry, className }: { p: Lookup; telemetry: BuiltinTelemetry | null; className: string }) {
  const detune = valueOf(p("detune"), 10), spread = valueOf(p("spread"), 50), pitch = valueOf(p("pitch"), 0);
  const grains = telemetry?.grains ?? [];
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, x = (pan: number) => w / 2 + pan * (w / 2 - 8);
    const y = (st: number) => 4 + (1 - (Math.max(-36, Math.min(48, st)) + 36) / 84) * (plot - 8);
    g.fillStyle = paint(g, "--ms-zone"); g.globalAlpha = .1;
    g.fillRect(x(-spread / 100), 2, x(spread / 100) - x(-spread / 100), plot - 4); g.globalAlpha = 1;
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (const st of [-24, -12, 0, 12, 24, 36]) { const yy = Math.round(y(st)) + .5; g.beginPath(); g.moveTo(0, yy); g.lineTo(w, yy); g.stroke(); }
    g.beginPath(); g.moveTo(Math.round(w / 2) + .5, 2); g.lineTo(Math.round(w / 2) + .5, plot); g.stroke();
    g.fillStyle = paint(g, "--ms-curve");
    for (const [, rate, pan] of grains) {
      const st = 12 * Math.log2(Math.max(1e-6, rate));
      g.beginPath(); g.arc(x(pan), y(st), 2.4, 0, 2 * Math.PI); g.fill();
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, "L", 3, h - 2.5, "left");
    scaleText(g, `${grains.length}/${GRANULAR_MAX_GRAINS} · ${pitch >= 0 ? "+" : ""}${pitch.toFixed(1)} st ±${Math.round(detune / 2)} ct`, w / 2, h - 2.5, "center", true);
    scaleText(g, "R", w - 3, h - 2.5, "right");
    scaleText(g, "C4", 3, y(0) - 2, "left");
  }, { followZoom: true, signature: () => [detune.toFixed(1), spread.toFixed(1), pitch.toFixed(2), grains.map((q) => q.join(",")).join(";")] });
  return <div className={"dev-display " + className} title="声云：每个正在发声的颗粒，横轴声像、纵轴音高（以 C4 为 0），阴影是声像展开范围"><canvas ref={canvas} /></div>;
}

// ---------------- docked panel ----------------
export function GranularPanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  return <div className="ms-panel ep-panel gr-panel">
    <Card title="音源" className="gr-source" extra={<Segmented ctx={ctx} param={p("source")} ariaLabel="音源" />}>
      <SourceScreen p={p} telemetry={telemetry} className="ep-screen-docked" />
      <div className="ms-knobs">
        <DeviceKnob ctx={ctx} param={p("position")} label="位置" size="s" />
        <DeviceKnob ctx={ctx} param={p("spray")} label="随机" size="s" />
        <DeviceKnob ctx={ctx} param={p("scan")} label="扫描" size="s" bipolar />
      </div>
    </Card>
    <Card title="颗粒" className="gr-grains">
      <GrainScreen p={p} className="ep-screen-docked" />
      <div className="ms-knobs">
        <DeviceKnob ctx={ctx} param={p("size")} label="长度" size="s" scale="log" />
        <DeviceKnob ctx={ctx} param={p("density")} label="密度" size="s" scale="log" />
        <DeviceKnob ctx={ctx} param={p("jitter")} label="抖动" size="s" />
      </div>
    </Card>
    <Card title="音高与输出" className="gr-out">
      <div className="ep-grid three">
        <DeviceKnob ctx={ctx} param={p("pitch")} label="移调" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("detune")} label="随机音高" size="s" />
        <DeviceKnob ctx={ctx} param={p("spread")} label="展开" size="s" />
        <DeviceKnob ctx={ctx} param={p("release")} label="释放" size="s" scale="log" />
        <DeviceKnob ctx={ctx} param={p("tone")} label="音色" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size="s" />
      </div>
    </Card>
  </div>;
}

// ---------------- window ----------------
export function GranularWindow({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  const trackId = useTrackId(ctx.plugin);
  const preview = usePreview(trackId);
  const peakDb = peakDbOf(telemetry);
  const which = choiceIndex(p("source"));
  return <div className="ms-window ep-window gr-window">
    <div className="ms-top">
      <div className="ms-brand" aria-hidden><b>AFM</b><span>GRANULAR</span><i className="ms-stripes"><em /><em /><em /></i></div>
      <StyleBar ctx={ctx} fallback={GRANULAR_PRESETS} caption="音色" initial="弦乐云" hint="音色：出厂与已保存的颗粒纹理音色"
        scope={<LiveScope trace={telemetry?.scope} hz={telemetry?.scopeHz} />} />
      <div className="ms-out" aria-live="off">
        <div className="ms-out-meter" role="meter" aria-label="输出峰值" aria-valuemin={-60} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
          <i style={{ height: `${Math.max(0, Math.min(1, (peakDb + 60) / 66)) * 100}%` }} className={peakDb >= 0 ? "over" : ""} />
        </div>
        <div><b>{formatDb(peakDb)}</b><small>dB</small><br /><b>{telemetry?.voices ?? 0}</b><small>发声</small></div>
      </div>
    </div>
    <div className="ms-window-main">
      <div className="ep-row">
        <Card title="音源" className="ep-card" extra={<button type="button" className="ms-button gr-import" onClick={() => void importAudio(ctx)}
          title={telemetry?.loadedPath ? `已导入：${telemetry.loadedPath}\n点击换一段音频` : "导入一段音频（WAV / AIFF / FLAC / MP3 / OGG，最长 30 秒）作为音源"}>
          导入音频{telemetry?.loadedName ? `：${telemetry.loadedName}` : "…"}</button>}>
          <div className="gr-sources"><Segmented ctx={ctx} param={p("source")} labels={[...GRANULAR_SOURCES]} ariaLabel="音源" /></div>
          <SourceScreen p={p} telemetry={telemetry} className="ep-screen" />
          {telemetry?.loadError ? <span className="ms-error">{telemetry.loadError}</span> : null}
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("position")} label="位置" size="m" />
            <DeviceKnob ctx={ctx} param={p("spray")} label="随机位置" size="m" />
            <DeviceKnob ctx={ctx} param={p("scan")} label="扫描速度" size="m" bipolar />
          </div>
        </Card>
        <Card title="颗粒" className="ep-card">
          <GrainScreen p={p} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("size")} label="长度" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("density")} label="密度" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("jitter")} label="时间抖动" size="m" />
            <DeviceKnob ctx={ctx} param={p("shape")} label="窗形" size="m" />
          </div>
        </Card>
        <Card title="声云" className="ep-card">
          <CloudScreen p={p} telemetry={telemetry} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("pitch")} label="移调" size="m" bipolar />
            <DeviceKnob ctx={ctx} param={p("detune")} label="随机音高" size="m" />
            <DeviceKnob ctx={ctx} param={p("spread")} label="声像展开" size="m" />
          </div>
        </Card>
      </div>
      <div className="ep-row gr-row-one">
        <Card title="包络与输出" className="ep-card wide">
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("attack")} label="起音" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("release")} label="释放" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="m" />
            <DeviceKnob ctx={ctx} param={p("tone")} label="音色" size="m" bipolar />
            <DeviceKnob ctx={ctx} param={p("gain")} label="总音量" size="m" />
          </div>
        </Card>
      </div>
    </div>
    <div className="ms-keyboard ep-keyboard" aria-label="试音键盘">
      <div className="ep-rail">
        <span className="ep-rail-plate">AFM</span>
        <span className={"ep-lamp" + (telemetry?.pedal ? " on" : "")} title="延音踏板（CC 64）" />
        <small>SUSTAIN</small>
        <small className="ep-range">{GRANULAR_LATIN[which] ?? ""} · ROOT C4 · {noteName(GRANULAR_LOW)}–{noteName(GRANULAR_HIGH)} · 61 KEYS</small>
      </div>
      <Keyboard telemetry={telemetry} low={GRANULAR_LOW} high={GRANULAR_HIGH} preview={preview} trackId={trackId} />
    </div>
  </div>;
}
