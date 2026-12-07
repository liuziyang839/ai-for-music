// Electric piano (afm_epiano) UI:
// * EPianoPanel: the docked device panel (300 px dock): pickup screen and controls, decay screen, amp and tremolo.
// * EPianoWindow: the floating instrument window in the instrument family's moulded-plastic skin, laid out after the
//   real instruments' front panels: the sound nameplate and the tine/reed switch on top; three screens (the pickup's
//   field with the tine's swing, one cycle of the output with its harmonics, the decay times across the keyboard);
//   the Suitcase-style amp (bass, treble, drive, volume) and tremolo (rate, depth, stereo or level); a name rail with
//   the sustain-pedal lamp and the model's own keyboard (73 keys E1-E7 for the tine, 64 keys A1-C7 for the reed).
// The screens draw the engine's laws (epianoShapes.ts).
import type { BuiltinTelemetry } from "../../bridge/types";
import { EPIANO_BELL_RATIO, EPIANO_MODELS, EPIANO_PRESETS } from "../../bridge/epianoSpecs";
import { useCanvas } from "../../lib/canvas";
import { LiveScope } from "./instrumentLcd";
import type { Param } from "../Devices";
import { choiceIndex, DeviceKnob, formatDb, paramMap, Segmented, valueOf, type DeviceContext } from "./kit";
import { Card, paint, peakDbOf, scaleText, StyleBar, useMultisampleTelemetry, usePreview, useTrackId } from "./MultisamplePanel";
import { isBlack, noteName } from "./multisampleShapes";
import { cycle, field, hammerOf, harmonics, restOf, swingOf, t60At, type EPianoModel } from "./epianoShapes";
import { tracePath } from "./theme";

export const EPIANO_WIDTH = "max-content";
type Lookup = (id: string) => Param | undefined;
type Preview = ReturnType<typeof usePreview>;
const modelOf = (p: Lookup) => (choiceIndex(p("model")) >= 1 ? 1 : 0) as EPianoModel;

// ---------------- screens ----------------
/** The pickup's field against the tine's (reed's) displacement, the rest offset, and the swing of a full and a half strike. */
function PickupScreen({ p, className }: { p: Lookup; className: string }) {
  const model = modelOf(p), voicing = valueOf(p("voicing"), 40), bark = valueOf(p("bark"), 30), sensitivity = valueOf(p("velocity"), 1.5);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip;
    const span = model === 1 ? [-1.2, 1] : [-2.4, 2.4];
    const x = (y: number) => (y - span[0]) / (span[1] - span[0]) * w;
    const top = model === 1 ? 6 : 1;   // field scale: the reed's 1/(1-y) climbs steeply near the plate
    const yOf = (value: number) => plot - 3 - Math.min(1, value / top) * (plot - 17);   // the top 14 px are the label's
    const rest = restOf(model, voicing), swing = swingOf(model, bark);
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(Math.round(x(0)) + .5, 2); g.lineTo(Math.round(x(0)) + .5, plot); g.stroke();
    if (model === 1) {   // the plate
      g.strokeStyle = paint(g, "--dev-grid-strong"); g.setLineDash([3, 3]);
      g.beginPath(); g.moveTo(Math.round(x(1)) - .5, 2); g.lineTo(Math.round(x(1)) - .5, plot); g.stroke(); g.setLineDash([]);
    }
    for (const [hammer, alpha] of [[1, .22], [hammerOf(.5, sensitivity), .3]] as const) {
      const a = swing * hammer;
      g.fillStyle = paint(g, "--ms-zone"); g.globalAlpha = alpha;
      g.fillRect(x(rest - a), 2, Math.max(1, x(rest + a) - x(rest - a)), plot - 2);
    }
    g.globalAlpha = 1;
    g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 1.6;
    const curve: [number, number][] = [];
    for (let i = 0; i <= 200; i++) { const y = span[0] + (span[1] - span[0]) * i / 200; curve.push([x(y), yOf(field(model, y))]); }
    if (tracePath(g, curve)) g.stroke();
    g.strokeStyle = paint(g, "--ms-switch"); g.lineWidth = 1.5;
    g.beginPath(); g.moveTo(Math.round(x(rest)) + .5, 2); g.lineTo(Math.round(x(rest)) + .5, plot); g.stroke();
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, model === 1 ? "PLATE" : "POLE", x(model === 1 ? 1 : 0) - 4, 10, "right");   // left of the line, clear of the swing
    scaleText(g, model === 1 ? "REED" : "TINE", 3, h - 2.5, "left");
    scaleText(g, `y0 ${rest.toFixed(2)} · ±${swing.toFixed(2)}`, w - 3, h - 2.5, "right", true);
  }, { followZoom: true, signature: () => [model, voicing.toFixed(1), bark.toFixed(1), sensitivity.toFixed(2)] });
  return <div className={"dev-display " + className} title="拾音：磁场（或电容）随位移的曲线，竖线是静止偏移，阴影是满力度和半力度敲击时的摆动范围"><canvas ref={canvas} /></div>;
}

/** One steady cycle of the output at full and half strength, and the harmonic levels of the full strike. */
function WaveScreen({ p, className }: { p: Lookup; className: string }) {
  const model = modelOf(p), voicing = valueOf(p("voicing"), 40), bark = valueOf(p("bark"), 30), sensitivity = valueOf(p("velocity"), 1.5);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, mid = plot / 2, split = Math.round(w * .55);
    const full = cycle(model, voicing, bark, 1), half = cycle(model, voicing, bark, hammerOf(.5, sensitivity));
    const scale = Math.max(1e-6, ...full.map(Math.abs));
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, Math.round(mid) + .5); g.lineTo(split - 6, Math.round(mid) + .5); g.stroke();
    for (const [samples, colour, width, dash] of [[half, "--ms-env", 1.1, [3, 2]], [full, "--ms-curve", 1.6, []]] as const) {
      g.strokeStyle = paint(g, colour); g.lineWidth = width; g.setLineDash(dash);   // half strength dashed: tells apart on the one-ink LCD
      const points = samples.concat(samples[0]).map((v, i) => [i / samples.length * (split - 8) + 2, mid - v / scale * (mid - 4)] as [number, number]);
      if (tracePath(g, points)) g.stroke();
    }
    g.setLineDash([]);
    const levels = harmonics(full, 8), reference = Math.max(1e-9, ...levels);
    const columns = 8, gap = 3, bar = (w - split - gap * (columns - 1) - 4) / columns;
    g.fillStyle = paint(g, "--ms-zone");
    levels.forEach((level, i) => {
      const db = 20 * Math.log10(Math.max(level / reference, 1e-6));
      const height = Math.max(0, (db + 60) / 60) * (plot - 6);
      g.fillRect(split + i * (bar + gap), plot - height, bar, height);
    });
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, "1 CYCLE", 3, h - 2.5, "left");
    for (const k of [1, 2, 4, 8]) scaleText(g, `H${k}`, split + (k - 1) * (bar + gap) + bar / 2, h - 2.5, "center");
  }, { followZoom: true, signature: () => [model, voicing.toFixed(1), bark.toFixed(1), sensitivity.toFixed(2)] });
  return <div className={"dev-display " + className} title="波形：一个周期的输出（实线满力度，虚线半力度）和满力度的谐波（0 到 -60 dB）"><canvas ref={canvas} /></div>;
}

/** Decay times across the model's keyboard: the fundamental, the bell, the damper; sounding keys as dots. */
function DecayScreen({ p, telemetry, className }: { p: Lookup; telemetry: BuiltinTelemetry | null; className: string }) {
  const model = modelOf(p), { low, high } = EPIANO_MODELS[model];
  const decay = valueOf(p("decay"), 9), bellDecay = valueOf(p("bellDecay"), 300) / 1000, release = valueOf(p("release"), 160) / 1000;
  const notes = telemetry?.notes ?? [];
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, gutter = w >= 200 ? 38 : 0;   // wide screens keep a right margin for the time scale
    const x = (note: number) => 3 + (note - low) / (high - low) * (w - 6 - gutter);
    const lo = Math.log10(.01), hi = Math.log10(100);
    const y = (seconds: number) => 3 + (1 - (Math.log10(Math.max(.01, Math.min(100, seconds))) - lo) / (hi - lo)) * (plot - 6);
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (const s of [.1, 1, 10]) { g.beginPath(); g.moveTo(0, Math.round(y(s)) + .5); g.lineTo(w - gutter, Math.round(y(s)) + .5); g.stroke(); }
    for (let n = low; n <= high; n++) if (n % 12 === 0) { g.beginPath(); g.moveTo(Math.round(x(n)) + .5, 2); g.lineTo(Math.round(x(n)) + .5, plot); g.stroke(); }
    g.strokeStyle = paint(g, "--ms-release"); g.lineWidth = 1.2; g.setLineDash([4, 3]);
    g.beginPath(); g.moveTo(0, y(release)); g.lineTo(w - gutter, y(release)); g.stroke(); g.setLineDash([]);
    for (const [seconds, colour, dash] of [[bellDecay, "--ms-switch", [1.5, 2.5]], [decay, "--ms-curve", []]] as const) {
      g.strokeStyle = paint(g, colour); g.lineWidth = 1.6; g.setLineDash(dash);   // the bell dotted
      g.beginPath(); g.moveTo(x(low), y(t60At(seconds, low))); g.lineTo(x(high), y(t60At(seconds, high))); g.stroke();
    }
    g.setLineDash([]);
    g.fillStyle = paint(g, "--ms-curve");
    for (const [note, level] of notes) {
      if (note < low || note > high) continue;
      g.globalAlpha = .35 + .65 * Math.min(1, level);
      g.beginPath(); g.arc(x(note), y(t60At(decay, note)), 2.5 + 2 * Math.min(1, level), 0, 2 * Math.PI); g.fill();
    }
    g.globalAlpha = 1;
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, noteName(low), 3, h - 2.5, "left");
    scaleText(g, noteName(high), w - 3 - gutter, h - 2.5, "right");
    scaleText(g, "T60", (w - gutter) / 2, h - 2.5, "center", true);
    if (gutter) for (const s of [.1, 1, 10]) scaleText(g, s >= 1 ? `${s} s` : `${s * 1000} ms`, w - 3, y(s) + 3, "right");
  }, { followZoom: true, signature: () => [model, decay.toFixed(2), bellDecay.toFixed(3), release.toFixed(3), notes.map(([n, l]) => n + ":" + l.toFixed(2)).join(",")] });
  return <div className={"dev-display " + className} title="延音：每个键的 -60 dB 时间（实线基音、点线钟声泛音、虚线放键后的制音），圆点是正在发声的键"><canvas ref={canvas} /></div>;
}

// ---------------- cards ----------------
function TremoloKnobs({ ctx, p, size }: { ctx: DeviceContext; p: Lookup; size: "s" | "m" }) {
  return <>
    <DeviceKnob ctx={ctx} param={p("tremRate")} label="速度" size={size} scale="log" />
    <DeviceKnob ctx={ctx} param={p("tremDepth")} label="深度" size={size} />
  </>;
}

// ---------------- docked panel ----------------
export function EPianoPanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  return <div className="ms-panel ep-panel">
    <Card title="拾音" className="ep-pickup" extra={<Segmented ctx={ctx} param={p("model")} ariaLabel="模型" />}>
      <PickupScreen p={p} className="ep-screen-docked" />
      <div className="ms-knobs">
        <DeviceKnob ctx={ctx} param={p("voicing")} label="偏移" size="s" />
        <DeviceKnob ctx={ctx} param={p("bark")} label="驱动" size="s" />
        <DeviceKnob ctx={ctx} param={p("bell")} label="钟声" size="s" />
        <DeviceKnob ctx={ctx} param={p("bellDecay")} label="钟声衰减" size="s" scale="log" />
      </div>
    </Card>
    <Card title="延音" className="ep-decay">
      <DecayScreen p={p} telemetry={telemetry} className="ep-screen-docked" />
      <div className="ms-knobs">
        <DeviceKnob ctx={ctx} param={p("decay")} label="延音" size="s" scale="log" />
        <DeviceKnob ctx={ctx} param={p("release")} label="制音" size="s" scale="log" />
        <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="s" />
      </div>
    </Card>
    <Card title="功放" className="ep-amp">
      <div className="ep-grid">
        <DeviceKnob ctx={ctx} param={p("bass")} label="低音" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("treble")} label="高音" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("drive")} label="推动" size="s" />
        <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size="s" />
      </div>
    </Card>
    <Card title="颤音" className="ep-trem" extra={<Segmented ctx={ctx} param={p("tremMode")} ariaLabel="颤音方式" />}>
      <div className="ep-grid">
        <TremoloKnobs ctx={ctx} p={p} size="s" />
        <DeviceKnob ctx={ctx} param={p("tune")} label="微调" size="s" bipolar />
        <div className="ep-status" aria-live="off">
          <span className={"ep-lamp" + (telemetry?.pedal ? " on" : "")} aria-label={telemetry?.pedal ? "延音踏板踩下" : "延音踏板抬起"} />
          <span className="ms-meta">踏板</span>
          <span className="ms-meta">发声 {telemetry?.voices ?? 0}</span>
        </div>
      </div>
    </Card>
  </div>;
}

// ---------------- window: name rail + keyboard ----------------
export function Keyboard({ telemetry, low, high, preview, trackId }: {
  telemetry: BuiltinTelemetry | null; low: number; high: number; preview: Preview; trackId?: string;
}) {
  const keys = Array.from({ length: high - low + 1 }, (_, i) => low + i);
  const whites = keys.filter((n) => !isBlack(n));
  const whiteWidth = 100 / whites.length;
  const sounding = new Map((telemetry?.notes ?? []).map(([note, level]) => [note, level]));
  const velocityAt = (event: React.PointerEvent<HTMLElement>) => {
    const rect = event.currentTarget.getBoundingClientRect();
    return Math.max(20, Math.min(127, Math.round(30 + 97 * (event.clientY - rect.top) / rect.height)));
  };
  const down = (note: number) => (event: React.PointerEvent<HTMLElement>) => {
    if (event.button !== 0) return;
    event.preventDefault();
    preview.press(note, velocityAt(event));
  };
  const enter = (note: number) => (event: React.PointerEvent<HTMLElement>) => {
    if (preview.held !== null && event.buttons & 1 && note !== preview.held) preview.play(note, velocityAt(event));
  };
  const classes = (note: number, black: boolean) => "ms-key sampled " + (black ? "black" : "white")
    + (preview.held === note ? " down" : (sounding.get(note) ?? 0) > .02 ? " held" : "");
  const title = (note: number) => trackId ? `${noteName(note)}：点击试音，越靠下越响` : `${noteName(note)}（放到乐器轨上才能试音）`;
  return <div className="ms-keybed ep-keybed">
    <div className="ms-leds" aria-hidden>{keys.map((note) => {
      const black = isBlack(note), before = whites.filter((w) => w < note).length;
      const centre = black ? before * whiteWidth : (before + .5) * whiteWidth;
      const level = sounding.get(note) ?? 0;
      return <i key={note} style={{ left: `${centre}%`, opacity: level > .02 ? .45 + .55 * Math.min(1, level) : undefined }}
        className={(black ? "b" : "") + " on" + (level > .02 || preview.held === note ? " hot" : "")} />;
    })}</div>
    <div className="ms-keys-row">
      {whites.map((note, index) => <button key={note} type="button" className={classes(note, false)} title={title(note)} aria-label={title(note)}
        style={{ left: `${index * whiteWidth}%`, width: `${whiteWidth}%` }} onPointerDown={down(note)} onPointerEnter={enter(note)}>
        {note % 12 === 0 && <span>{noteName(note)}</span>}
      </button>)}
      {keys.filter((n) => isBlack(n)).map((note) => {
        const before = whites.filter((w) => w < note).length;
        return <button key={note} type="button" className={classes(note, true)} title={title(note)} aria-label={title(note)}
          style={{ left: `${(before - .32) * whiteWidth}%`, width: `${whiteWidth * .64}%` }} onPointerDown={down(note)} onPointerEnter={enter(note)} />;
      })}
    </div>
  </div>;
}

// ---------------- window ----------------
export function EPianoWindow({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  const trackId = useTrackId(ctx.plugin);
  const preview = usePreview(trackId);
  const model = modelOf(p), keyboard = EPIANO_MODELS[model];
  const peakDb = peakDbOf(telemetry);
  return <div className="ms-window ep-window">
    <div className="ms-top">
      <div className="ms-brand" aria-hidden><b>AFM</b><span>EPIANO</span><i className="ms-stripes"><em /><em /><em /></i></div>
      <StyleBar ctx={ctx} fallback={EPIANO_PRESETS} caption="音色" initial="舞台经典" hint="音色：出厂与已保存的电钢琴音色"
        scope={<LiveScope trace={telemetry?.scope} hz={telemetry?.scopeHz} />} />
      <div className="ep-model" role="group" aria-label="模型">
        <Segmented ctx={ctx} param={p("model")} labels={["音叉 TINE", "簧片 REED"]} vertical ariaLabel="模型" />
      </div>
      <div className="ms-out" aria-live="off">
        <div className="ms-out-meter" role="meter" aria-label="输出峰值" aria-valuemin={-60} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
          <i style={{ height: `${Math.max(0, Math.min(1, (peakDb + 60) / 66)) * 100}%` }} className={peakDb >= 0 ? "over" : ""} />
        </div>
        <div><b>{formatDb(peakDb)}</b><small>dB</small><br /><b>{telemetry?.voices ?? 0}</b><small>发声</small></div>
      </div>
    </div>
    <div className="ms-window-main">
      <div className="ep-row">
        <Card title="拾音" className="ep-card">
          <PickupScreen p={p} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("voicing")} label="偏移" size="m" />
            <DeviceKnob ctx={ctx} param={p("bark")} label="驱动" size="m" />
            <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="m" />
          </div>
        </Card>
        <Card title="音色" className="ep-card">
          <WaveScreen p={p} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("bell")} label="钟声" size="m" />
            <DeviceKnob ctx={ctx} param={p("bellDecay")} label="钟声衰减" size="m" scale="log" />
          </div>
        </Card>
        <Card title="延音" className="ep-card">
          <DecayScreen p={p} telemetry={telemetry} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("decay")} label="延音" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("release")} label="制音" size="m" scale="log" />
          </div>
        </Card>
      </div>
      <div className="ep-row two">
        <Card title="功放" className="ep-card wide">
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("bass")} label="低音" size="m" bipolar />
            <DeviceKnob ctx={ctx} param={p("treble")} label="高音" size="m" bipolar />
            <DeviceKnob ctx={ctx} param={p("drive")} label="推动" size="m" />
            <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size="m" />
          </div>
        </Card>
        <Card title="颤音" className="ep-card wide" extra={<Segmented ctx={ctx} param={p("tremMode")} labels={["声像 PAN", "音量 LEVEL"]} ariaLabel="颤音方式" />}>
          <div className="ms-knobs ep-knobs">
            <TremoloKnobs ctx={ctx} p={p} size="m" />
            <DeviceKnob ctx={ctx} param={p("tune")} label="微调" size="m" bipolar />
          </div>
        </Card>
      </div>
    </div>
    <div className="ms-keyboard ep-keyboard" aria-label="试音键盘">
      <div className="ep-rail">
        <span className="ep-rail-plate">AFM</span>
        <span className={"ep-lamp" + (telemetry?.pedal ? " on" : "")} title="延音踏板（CC 64）" />
        <small>SUSTAIN</small>
        <small className="ep-range">{noteName(keyboard.low)}–{noteName(keyboard.high)} · {keyboard.high - keyboard.low + 1} KEYS · BELL ×{EPIANO_BELL_RATIO}</small>
      </div>
      <Keyboard telemetry={telemetry} low={keyboard.low} high={keyboard.high} preview={preview} trackId={trackId} />
    </div>
  </div>;
}
