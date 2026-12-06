// Drum synthesiser (afm_drumsynth) UI:
// * DrumSynthPanel: the docked device panel (300 px dock): eight playable pads, the selected drum's screen and
//   controls, and the global controls.
// * DrumSynthWindow: the floating instrument window in the instrument family's moulded-plastic skin, laid out like a
//   drum machine's front panel: a kit screen and global controls on top, then one channel strip per drum (its own
//   screen, a fixed grid of knobs, and a pad with a light).
// The screens draw the engine's laws (drumSynthShapes.ts): the pitch sweep, the T60 envelope, the clap bursts.
import { useState } from "react";
import type { BuiltinTelemetry } from "../../bridge/types";
import { DRUMSYNTH_DRUMS, DRUMSYNTH_PRESETS } from "../../bridge/drumSynthSpecs";
import { useCanvas } from "../../lib/canvas";
import { LiveScope } from "./instrumentLcd";
import type { Param } from "../Devices";
import { DeviceKnob, formatDb, paramMap, Toggle, valueOf, type DeviceContext } from "./kit";
import { Card, paint, peakDbOf, scaleText, StyleBar, useMultisampleTelemetry, usePreview, useTrackId } from "./MultisamplePanel";
import { noteName } from "./multisampleShapes";
import { amplitudeAt, bodyWave, pitchAt, screenSeconds } from "./drumSynthShapes";
import { tracePath } from "./theme";

export const DRUMSYNTH_WIDTH = "max-content";
type Lookup = (id: string) => Param | undefined;
type Drum = typeof DRUMSYNTH_DRUMS[number];
type Preview = ReturnType<typeof usePreview>;

const isHat = (drum: Drum) => drum.id === "hatClosed" || drum.id === "hatOpen";
/** Knob labels per drum (the clap's pitch is its band centre, the kick's noise is its click, the clap's noise its tail). */
function label(drum: Drum, field: string) {
  if (field === "Pitch") return drum.id === "clap" ? "频带" : "音高";
  if (field === "Noise") return drum.id === "kick" ? "咔嗒" : drum.id === "clap" ? "尾音" : "噪声";
  return ({ Sweep: "扫频", SweepTime: "扫时", Decay: "衰减", Tone: "音色", Drive: "推动", Pan: "声像", Level: "音量" } as Record<string, string>)[field] ?? field;
}

// ---------------- screens ----------------
function DrumScreen({ drum, p, className }: { drum: Drum; p: Lookup; className: string }) {
  const v = (field: string, fallback = 0) => valueOf(p(drum.id + field), fallback);
  const pitch = v("Pitch", 100), sweep = drum.sweep ? v("Sweep") : 0, sweepTime = v("SweepTime", 30), decay = v("Decay", 300);
  const seconds = screenSeconds(decay, sweepTime, drum.sweep);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, mid = plot / 2;
    const x = (t: number) => t / seconds * w;
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, Math.round(mid) + .5); g.lineTo(w, Math.round(mid) + .5); g.stroke();
    // amplitude envelope (mirrored)
    const envelope = (t: number) => {
      if (drum.id !== "clap") return amplitudeAt(decay, t);
      const bursts = [0, .011, .022].map((s) => t >= s ? amplitudeAt(9, t - s) : 0);
      return Math.max(...bursts, t >= .022 ? v("Noise") / 100 * amplitudeAt(decay, t - .022) : 0);
    };
    g.fillStyle = paint(g, "--ms-env"); g.globalAlpha = .16;
    g.beginPath(); g.moveTo(0, mid);
    for (let i = 0; i <= 120; i++) { const t = i / 120 * seconds; g.lineTo(x(t), mid - envelope(t) * (mid - 3)); }
    for (let i = 120; i >= 0; i--) { const t = i / 120 * seconds; g.lineTo(x(t), mid + envelope(t) * (mid - 3)); }
    g.closePath(); g.fill(); g.globalAlpha = 1;
    if (drum.sweep) {
      // the tonal body itself, then its pitch law as a line across the top half
      g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 1.2;
      if (tracePath(g, bodyWave(pitch, sweep, sweepTime, decay, seconds, Math.max(200, Math.round(w * 2))).map(([t, y]) => [x(t), mid - y * (mid - 3)]))) g.stroke();
      const top = pitch * 2 ** (sweep / 12), span = Math.max(1e-6, Math.log2(top / pitch) || 1);
      g.strokeStyle = paint(g, "--ms-switch"); g.lineWidth = 1.5; g.setLineDash([4, 3]);   // the pitch law dashed, over the solid wave
      const curve: [number, number][] = [];
      for (let i = 0; i <= 80; i++) { const t = i / 80 * seconds; curve.push([x(t), 3 + (1 - Math.log2(pitchAt(pitch, sweep, sweepTime, t) / pitch) / span) * (mid - 6)]); }
      if (sweep > 0 && tracePath(g, curve)) g.stroke();
      g.setLineDash([]);
    } else {
      g.strokeStyle = paint(g, "--ms-env"); g.lineWidth = 1.5;
      for (const sign of [1, -1]) {
        const outline: [number, number][] = [];
        for (let i = 0; i <= 200; i++) { const t = i / 200 * seconds; outline.push([x(t), mid - sign * envelope(t) * (mid - 3)]); }
        if (tracePath(g, outline)) g.stroke();
      }
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    if (w >= 200) {  // narrow strip screens show only the pitch
      scaleText(g, "0", 3, h - 2.5, "left");
      scaleText(g, `${Math.round(seconds * 1000)} ms`, w - 3, h - 2.5, "right");
    }
    if (drum.sweep && sweep > 0) scaleText(g, `${Math.round(pitch * 2 ** (sweep / 12))}→${Math.round(pitch)} Hz`, w / 2, h - 2.5, "center", true);
    else scaleText(g, `${Math.round(pitch)} Hz`, w / 2, h - 2.5, "center", true);
  }, { followZoom: true, signature: () => [drum.id, pitch.toFixed(2), sweep.toFixed(2), sweepTime.toFixed(2), decay.toFixed(1), v("Noise").toFixed(1)] });
  return <div className={"dev-display " + className} title={drum.sweep ? "音色形状：波形、音高扫频（虚线）与衰减包络" : "衰减包络"}><canvas ref={canvas} /></div>;
}

// ---------------- pads ----------------
function Pad({ drum, level, preview, trackId, selected, onSelect, className }: {
  drum: Drum; level: number; preview: Preview; trackId?: string; selected?: boolean; onSelect?: () => void; className: string;
}) {
  const press = (event: React.PointerEvent<HTMLButtonElement>) => {
    if (event.button !== 0) return;
    event.preventDefault();
    onSelect?.();
    const rect = event.currentTarget.getBoundingClientRect();
    preview.press(drum.note, Math.max(20, Math.min(127, Math.round(30 + 97 * (event.clientY - rect.top) / rect.height))));
  };
  const light = Math.max(0, Math.min(1, level));
  return <button type="button" className={className + (selected ? " selected" : "") + (light > .02 ? " lit" : "")}
    style={{ "--light": light.toFixed(3) } as React.CSSProperties} onPointerDown={press}
    title={trackId ? `${drum.name}（${noteName(drum.note)}）：点击试听，越靠下越响` : `${drum.name}：放到乐器轨上才能试听`} aria-label={`${drum.name} 打击垫`}>
    <i className="dsy-led" aria-hidden />
    <strong>{drum.name}</strong>
    <small>{noteName(drum.note)}</small>
  </button>;
}

// ---------------- docked panel ----------------
export function DrumSynthPanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  const trackId = useTrackId(ctx.plugin);
  const preview = usePreview(trackId);
  const [selected, setSelected] = useState(0);
  const drum = DRUMSYNTH_DRUMS[selected];
  const levels = telemetry?.drumLevels ?? [];
  return <div className="ms-panel dsy-panel">
    <div className="dsy-pads" role="group" aria-label="打击垫">
      {DRUMSYNTH_DRUMS.map((d, i) => <Pad key={d.id} drum={d} level={levels[i] ?? 0} preview={preview} trackId={trackId}
        selected={i === selected} onSelect={() => setSelected(i)} className="dsy-pad small" />)}
    </div>
    <Card title={`${drum.name} · ${noteName(drum.note)}`} className="dsy-edit">
      <DrumScreen drum={drum} p={p} className="dsy-screen" />
      <div className="ms-knobs dsy-edit-knobs">
        {(["Pitch", "Sweep", "SweepTime", "Decay", "Tone", "Noise", "Drive", "Pan", "Level"] as const)
          .filter((field) => drum.sweep || (field !== "Sweep" && field !== "SweepTime"))
          .map((field) => <DeviceKnob key={drum.id + field} ctx={ctx} param={p(drum.id + field)} label={label(drum, field)} size="s"
            scale={field === "Pitch" || field === "Tone" || field === "Decay" || field === "SweepTime" ? "log" : "linear"} bipolar={field === "Pan"} />)}
      </div>
    </Card>
    <Card title="全局" className="dsy-global">
      <div className="ms-knobs">
        <DeviceKnob ctx={ctx} param={p("gain")} label="总音量" size="s" />
        <DeviceKnob ctx={ctx} param={p("tune")} label="总音高" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="s" />
      </div>
      <Toggle ctx={ctx} param={p("choke")} label="镲片切断" />
      <span className="ms-meta">发声 {telemetry?.voices ?? 0} · {formatDb(peakDbOf(telemetry))} dB</span>
    </Card>
  </div>;
}

// ---------------- window ----------------
const GRID = [["Pitch", "Decay"], ["Sweep", "SweepTime"], ["Tone", "Noise"], ["Drive", "Pan"], ["Level", null]] as const;

function Strip({ ctx, p, drum, level, preview, trackId }: { ctx: DeviceContext; p: Lookup; drum: Drum; level: number; preview: Preview; trackId?: string }) {
  return <section className={"ms-card dsy-strip" + (isHat(drum) ? " hat" : "")} aria-label={drum.name}>
    <header className="ms-card-head"><strong>{drum.name}</strong><span className="dsy-note">{noteName(drum.note)}</span></header>
    <DrumScreen drum={drum} p={p} className="dsy-mini" />
    <div className="dsy-grid">
      {GRID.flat().map((field, i) => {
        if (!field) return <span key={i} className="dsy-blank" aria-hidden />;
        const unused = !drum.sweep && (field === "Sweep" || field === "SweepTime");
        if (unused) return <span key={i} className="dsy-blank unused" aria-hidden title="这个鼓没有音高扫频">—</span>;
        return <DeviceKnob key={i} ctx={ctx} param={p(drum.id + field)} label={label(drum, field)} size="s"
          scale={field === "Pitch" || field === "Tone" || field === "Decay" || field === "SweepTime" ? "log" : "linear"} bipolar={field === "Pan"} />;
      })}
    </div>
    <Pad drum={drum} level={level} preview={preview} trackId={trackId} className="dsy-pad" />
  </section>;
}

export function DrumSynthWindow({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  const trackId = useTrackId(ctx.plugin);
  const preview = usePreview(trackId);
  const levels = telemetry?.drumLevels ?? [];
  const peakDb = peakDbOf(telemetry as BuiltinTelemetry | null);
  return <div className="ms-window dsy-window">
    <div className="ms-top">
      <div className="ms-brand" aria-hidden><b>AFM</b><span>DRUMS</span><i className="ms-stripes"><em /><em /><em /></i></div>
      <StyleBar ctx={ctx} fallback={DRUMSYNTH_PRESETS} caption="鼓组" initial="808 经典" hint="鼓组：出厂与已保存的整套鼓声音"
        scope={<LiveScope trace={telemetry?.scope} hz={telemetry?.scopeHz} pitch={false} />} />
      <div className="dsy-globals" role="group" aria-label="全局">
        <DeviceKnob ctx={ctx} param={p("tune")} label="总音高" size="m" bipolar />
        <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="m" />
        <div className="ms-switches-row dsy-choke"><Toggle ctx={ctx} param={p("choke")} label="闭镲切断开镲" /></div>
        <DeviceKnob ctx={ctx} param={p("gain")} label="总音量" size="m" />
      </div>
      <div className="ms-out" aria-live="off">
        <div className="ms-out-meter" role="meter" aria-label="输出峰值" aria-valuemin={-60} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
          <i style={{ height: `${Math.max(0, Math.min(1, (peakDb + 60) / 66)) * 100}%` }} className={peakDb >= 0 ? "over" : ""} />
        </div>
        <div><b>{formatDb(peakDb)}</b><small>dB</small><br /><b>{telemetry?.voices ?? 0}</b><small>发声</small></div>
      </div>
    </div>
    <div className="ms-window-main">
      <div className="dsy-strips">
        {DRUMSYNTH_DRUMS.map((drum, i) => <Strip key={drum.id} ctx={ctx} p={p} drum={drum} level={levels[i] ?? 0} preview={preview} trackId={trackId} />)}
      </div>
    </div>
  </div>;
}
