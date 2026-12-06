// Tonewheel organ (afm_organ) UI:
// * OrganPanel: the docked device panel (300 px dock): the nine drawbars, percussion, scanner and Leslie.
// * OrganWindow: the floating instrument window in the instrument family's moulded-plastic skin, laid out after the
//   B-3 console: the registration nameplate and the Leslie half-moon switch on top; the drawbars (brown, white and
//   black tips, pulled out 0-8) beside two screens (the wheels a key sounds, and the Leslie's rotors from above);
//   percussion tablets, the V1-C3 scanner selector, cabinet and generator controls; a name rail and the 61-key manual.
// The screens draw the engine's laws (organShapes.ts).
import { useRef } from "react";
import type { BuiltinTelemetry } from "../../bridge/types";
import { ORGAN_DRAWBARS, ORGAN_PRESETS } from "../../bridge/organSpecs";
import { useCanvas } from "../../lib/canvas";
import { LiveScope } from "./instrumentLcd";
import type { Param } from "../Devices";
import { choiceIndex, DeviceKnob, formatDb, paramMap, Segmented, Toggle, valueOf, type DeviceContext } from "./kit";
import { Card, paint, peakDbOf, scaleText, StyleBar, useMultisampleTelemetry, usePreview, useTrackId } from "./MultisamplePanel";
import { isBlack, noteName } from "./multisampleShapes";
import { DRUM_RPM, HORN_RPM, keyForNote, LOWEST_NOTE, KEY_COUNT, registrationSpectrum, wheelFor, wheelHz } from "./organShapes";

export const ORGAN_WIDTH = "max-content";
type Lookup = (id: string) => Param | undefined;
type Preview = ReturnType<typeof usePreview>;
const TIP_COLOUR = { brown: "--ms-release", white: "--ms-curve", black: "--ms-switch" } as const;
const settingsOf = (p: Lookup) => ORGAN_DRAWBARS.map((bar) => Math.round(valueOf(p(bar.id), 0)));
/** "88 8000 000": the organist's way of writing a registration. */
const registrationText = (bars: number[]) => `${bars.slice(0, 2).join("")} ${bars.slice(2, 6).join("")} ${bars.slice(6).join("")}`;

// ---------------- drawbars ----------------
function Drawbar({ ctx, param, footage, tip, size }: { ctx: DeviceContext; param?: Param; footage: string; tip: string; size: "s" | "m" }) {
  const step = size === "m" ? 17 : 12;
  const value = Math.round(valueOf(param, 0));
  const drag = useRef<{ y: number; value: number } | null>(null);
  if (!param) return null;
  const set = (next: number) => { const v = Math.max(0, Math.min(8, Math.round(next))); if (v !== value) void ctx.set(param, v / 8); };
  return <div className={"og-bar " + size} title={`${footage}：${value}（拖动拉出或推入 · 滚轮调节 · 双击归零）`}
    onContextMenu={(event) => ctx.menu?.(event, param)}>
    <div className="og-slot" role="slider" aria-label={`拉杆 ${footage}`} aria-valuemin={0} aria-valuemax={8} aria-valuenow={value} tabIndex={0}
      style={{ height: step * 8 + (size === "m" ? 26 : 20) }}
      onPointerDown={(event) => { if (event.button !== 0) return; event.currentTarget.setPointerCapture(event.pointerId); drag.current = { y: event.clientY, value }; }}
      onPointerMove={(event) => { if (drag.current) set(drag.current.value + (event.clientY - drag.current.y) / step); }}
      onPointerUp={() => { drag.current = null; }}
      onWheel={(event) => set(value + (event.deltaY > 0 ? 1 : -1))}
      onDoubleClick={() => set(0)}
      onKeyDown={(event) => { if (event.key === "ArrowDown") set(value + 1); if (event.key === "ArrowUp") set(value - 1); }}>
      <div className="og-shaft" style={{ height: value * step }}>
        {Array.from({ length: value }, (_, i) => <span key={i} style={{ height: step }}>{i + 1}</span>)}
      </div>
      <div className={"og-tip " + tip}><b>{footage}</b></div>
    </div>
  </div>;
}

function Drawbars({ ctx, p, size }: { ctx: DeviceContext; p: Lookup; size: "s" | "m" }) {
  return <div className={"og-bars " + size} role="group" aria-label="拉杆">
    {ORGAN_DRAWBARS.map((bar) => <Drawbar key={bar.id} ctx={ctx} param={p(bar.id)} footage={bar.footage} tip={bar.tip} size={size} />)}
  </div>;
}

// ---------------- screens ----------------
/** The wheels one key sounds with the registration: frequency (log) against level, coloured by drawbar tip. */
function WheelScreen({ p, telemetry, className }: { p: Lookup; telemetry: BuiltinTelemetry | null; className: string }) {
  const bars = settingsOf(p), percussion = choiceIndex(p("perc")) >= 1;
  const held = telemetry?.keysHeld ?? [];
  const note = held.length ? Math.min(...held) : 60, key = keyForNote(note);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip;
    // the axis spans this key's nine drawbar wheels (16' to 1') with a little room on both sides
    const span = ORGAN_DRAWBARS.map((_, index) => wheelHz(wheelFor(key, index)));
    const lo = Math.log10(Math.min(...span) / 1.35), hi = Math.log10(Math.max(...span) * 1.35);
    const x = (hz: number) => 4 + (Math.log10(hz) - lo) / (hi - lo) * (w - 8);
    const y = (amp: number) => { const d = 20 * Math.log10(Math.max(amp / .25, 1e-4)); return 14 + (1 - (Math.max(-30, Math.min(6, d)) + 30) / 36) * (plot - 17); };
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    const decades = [50, 100, 200, 500, 1000, 2000, 5000].filter((hz) => Math.log10(hz) > lo + .02 && Math.log10(hz) < hi - .02);
    for (const hz of decades) { g.beginPath(); g.moveTo(Math.round(x(hz)) + .5, 12); g.lineTo(Math.round(x(hz)) + .5, plot); g.stroke(); }
    for (const d of [0, -12, -24]) { const yy = Math.round(y(.25 * 10 ** (d / 20))) + .5; g.beginPath(); g.moveTo(0, yy); g.lineTo(w, yy); g.stroke(); }
    // every drawbar's wheel for this key, faint, with its footage on top (so pushed-in drawbars show where they would sound)
    ORGAN_DRAWBARS.forEach((bar, index) => {
      const px = x(wheelHz(wheelFor(key, index)));
      g.strokeStyle = paint(g, TIP_COLOUR[bar.tip]); g.globalAlpha = .22; g.lineWidth = 1;
      g.beginPath(); g.moveTo(px, 12); g.lineTo(px, plot); g.stroke(); g.globalAlpha = 1;
      scaleText(g, bar.footage.replace("'", ""), px, 9, "center");
    });
    for (const partial of registrationSpectrum(key, bars, percussion)) {
      const tip = ORGAN_DRAWBARS[partial.drawbars[0]].tip;
      const px = x(partial.hz), py = y(partial.amplitude);
      g.strokeStyle = paint(g, TIP_COLOUR[tip]); g.fillStyle = g.strokeStyle; g.lineWidth = 3;
      if (partial.folded) g.setLineDash([3, 2]);
      g.beginPath(); g.moveTo(px, plot); g.lineTo(px, py); g.stroke(); g.setLineDash([]);
      g.beginPath(); g.arc(px, py, 2.5, 0, 2 * Math.PI); g.fill();
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, noteName(LOWEST_NOTE + key), 3, h - 2.5, "left", true);
    for (const hz of decades) if (x(hz) > 40 && x(hz) < w - 30) scaleText(g, hz >= 1000 ? `${hz / 1000}k` : `${hz}`, x(hz), h - 2.5, "center");
    scaleText(g, "Hz", w - 3, h - 2.5, "right");
  }, { followZoom: true, signature: () => [bars.join(""), percussion, key] });
  return <div className={"dev-display " + className} title="音轮：当前最低的按键（没按键时为 C4）发声的音轮，横轴频率、纵轴电平；虚线是折返的音轮"><canvas ref={canvas} /></div>;
}

/** The Leslie from above: the bass drum's baffle and the treble horn turning at their measured speeds, the two mics. */
function LeslieScreen({ p, telemetry, className }: { p: Lookup; telemetry: BuiltinTelemetry | null; className: string }) {
  const mode = choiceIndex(p("leslie")), width = valueOf(p("width"), 120);
  const state = useRef({ horn: 0, drum: 0, last: 0 });
  const canvas = useCanvas((g, w, h) => {
    const now = performance.now() / 1000, s = state.current;
    const dt = s.last ? Math.min(.1, now - s.last) : 0;
    s.last = now;
    const fast = mode === 2;
    const hornHz = telemetry?.hornHz ?? (fast ? HORN_RPM.fast : HORN_RPM.slow) / 60, drumHz = telemetry?.drumHz ?? (fast ? DRUM_RPM.fast : DRUM_RPM.slow) / 60;
    if (mode > 0) { s.horn += 2 * Math.PI * hornHz * dt; s.drum += 2 * Math.PI * drumHz * dt; }
    const strip = 12, plot = h - strip, cx = w / 2, cy = plot / 2 + 1, r = Math.min(plot / 2 - 6, w / 3);
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    g.strokeRect(cx - r - 5.5, cy - r - 5.5, 2 * r + 11, 2 * r + 11);
    // drum: a circle with its rotating baffle opening
    g.strokeStyle = paint(g, "--ms-release"); g.lineWidth = 1.5;
    g.beginPath(); g.arc(cx, cy, r, 0, 2 * Math.PI); g.stroke();
    g.fillStyle = paint(g, "--ms-release"); g.globalAlpha = .35;
    g.beginPath(); g.moveTo(cx, cy); g.arc(cx, cy, r, s.drum - .5, s.drum + .5); g.closePath(); g.fill(); g.globalAlpha = 1;
    // horn: two arms (one mouth, one dummy) on top
    g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 3;
    const hx = Math.cos(s.horn) * r * .82, hy = Math.sin(s.horn) * r * .82;
    g.beginPath(); g.moveTo(cx - hx, cy - hy); g.lineTo(cx + hx, cy + hy); g.stroke();
    g.fillStyle = paint(g, "--ms-curve");
    g.beginPath(); g.arc(cx + hx, cy + hy, 4, 0, 2 * Math.PI); g.fill();
    // microphones at -/+ width / 2 (0 deg points down, towards the listener)
    g.fillStyle = paint(g, "--ms-switch");
    for (const side of [-1, 1]) {
      const a = Math.PI / 2 + side * width / 2 * Math.PI / 180;
      g.beginPath(); g.arc(cx + Math.cos(a) * (r + 10), cy + Math.sin(a) * (r + 10), 2.5, 0, 2 * Math.PI); g.fill();
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, mode === 0 ? "HORN —" : `HORN ${Math.round(hornHz * 60)} RPM`, 3, h - 2.5, "left");
    scaleText(g, mode === 0 ? "DRUM —" : `DRUM ${Math.round(drumHz * 60)} RPM`, w - 3, h - 2.5, "right");
  }, { followZoom: true, pauseOffscreen: true });
  return <div className={"dev-display " + className} title="Leslie 俯视：扇形是低音转筒的开口，长杆是高音号角（圆头是号口），两侧小点是两支话筒"><canvas ref={canvas} /></div>;
}

// ---------------- control groups ----------------
function PercussionControls({ ctx, p, size }: { ctx: DeviceContext; p: Lookup; size: "s" | "m" }) {
  return <>
    <div className="og-tablets" role="group" aria-label="打击泛音">
      <Toggle ctx={ctx} param={p("perc")} label="打击 PERC" />
      <Segmented ctx={ctx} param={p("percHarmonic")} labels={["二次 2ND", "三次 3RD"]} ariaLabel="打击泛音音高" />
    </div>
    <div className="ms-knobs og-knobs">
      <DeviceKnob ctx={ctx} param={p("percDecay")} label="衰减" size={size} scale="log" />
      <DeviceKnob ctx={ctx} param={p("percLevel")} label="音量" size={size} />
    </div>
  </>;
}

// ---------------- docked panel ----------------
export function OrganPanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  return <div className="ms-panel og-panel">
    <Card title={`拉杆 ${registrationText(settingsOf(p))}`} className="og-drawbars">
      <Drawbars ctx={ctx} p={p} size="s" />
    </Card>
    <Card title="打击泛音" className="og-perc"><PercussionControls ctx={ctx} p={p} size="s" /></Card>
    <Card title="扫描颤音" className="og-vib">
      <Segmented ctx={ctx} param={p("vibrato")} ariaLabel="颤音/合唱" />
      <div className="ms-knobs og-knobs">
        <DeviceKnob ctx={ctx} param={p("click")} label="键击" size="s" />
        <DeviceKnob ctx={ctx} param={p("leakage")} label="串音" size="s" />
        <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size="s" />
      </div>
    </Card>
    <Card title="Leslie" className="og-leslie" extra={<Segmented ctx={ctx} param={p("leslie")} ariaLabel="Leslie" />}>
      <div className="og-leslie-row">
        <LeslieScreen p={p} telemetry={telemetry} className="og-screen-docked" />
        <div className="og-grid">
          <DeviceKnob ctx={ctx} param={p("drive")} label="推动" size="s" />
          <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size="s" />
        </div>
      </div>
    </Card>
  </div>;
}

// ---------------- window: manual ----------------
function Manual({ telemetry, preview, trackId }: { telemetry: BuiltinTelemetry | null; preview: Preview; trackId?: string }) {
  const keys = Array.from({ length: KEY_COUNT }, (_, i) => LOWEST_NOTE + i);
  const whites = keys.filter((n) => !isBlack(n));
  const whiteWidth = 100 / whites.length;
  const held = new Set(telemetry?.keysHeld ?? []);
  const down = (note: number) => (event: React.PointerEvent<HTMLElement>) => {
    if (event.button !== 0) return;
    event.preventDefault();
    preview.press(note, 100);
  };
  const enter = (note: number) => (event: React.PointerEvent<HTMLElement>) => {
    if (preview.held !== null && event.buttons & 1 && note !== preview.held) preview.play(note, 100);
  };
  const classes = (note: number, black: boolean) => "ms-key sampled " + (black ? "black" : "white") + (preview.held === note ? " down" : held.has(note) ? " held" : "");
  const title = (note: number) => trackId ? `${noteName(note)}：点击试音` : `${noteName(note)}（放到乐器轨上才能试音）`;
  return <div className="ms-keybed og-keybed">
    <div className="ms-leds" aria-hidden>{keys.map((note) => {
      const black = isBlack(note), before = whites.filter((w) => w < note).length;
      const centre = black ? before * whiteWidth : (before + .5) * whiteWidth;
      return <i key={note} style={{ left: `${centre}%` }} className={(black ? "b" : "") + " on" + (held.has(note) || preview.held === note ? " hot" : "")} />;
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
export function OrganWindow({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  const trackId = useTrackId(ctx.plugin);
  const preview = usePreview(trackId);
  const peakDb = peakDbOf(telemetry);
  const percussion = telemetry?.percussion ?? 0;
  return <div className="ms-window og-window">
    <div className="ms-top">
      <div className="ms-brand" aria-hidden><b>AFM</b><span>TONEWHEEL</span><i className="ms-stripes"><em /><em /><em /></i></div>
      <StyleBar ctx={ctx} fallback={ORGAN_PRESETS} caption="音栓" initial="爵士 888 打击" hint="音栓组合：出厂与已保存的拉杆和效果设置"
        scope={<LiveScope trace={telemetry?.scope} hz={telemetry?.scopeHz} />} />
      <div className="og-halfmoon" role="group" aria-label="Leslie 速度">
        <small>LESLIE</small>
        <Segmented ctx={ctx} param={p("leslie")} labels={["关 OFF", "慢 SLOW", "快 FAST"]} ariaLabel="Leslie" />
      </div>
      <div className="ms-out" aria-live="off">
        <div className="ms-out-meter" role="meter" aria-label="输出峰值" aria-valuemin={-60} aria-valuemax={6} aria-valuenow={Math.round(peakDb)}>
          <i style={{ height: `${Math.max(0, Math.min(1, (peakDb + 60) / 66)) * 100}%` }} className={peakDb >= 0 ? "over" : ""} />
        </div>
        <div><b>{formatDb(peakDb)}</b><small>dB</small><br /><b>{telemetry?.voices ?? 0}</b><small>按键</small></div>
      </div>
    </div>
    <div className="ms-window-main">
      <div className="og-row">
        <Card title="拉杆" className="og-card og-drawbar-card" extra={<span className="og-registration">{registrationText(settingsOf(p))}</span>}>
          <Drawbars ctx={ctx} p={p} size="m" />
        </Card>
        <Card title="音轮" className="og-card">
          <WheelScreen p={p} telemetry={telemetry} className="og-screen" />
        </Card>
        <Card title="Leslie" className="og-card">
          <LeslieScreen p={p} telemetry={telemetry} className="og-screen" />
        </Card>
      </div>
      <div className="og-row four">
        <Card title="打击泛音" className="og-card" extra={<span className={"og-lamp" + (percussion > .05 ? " on" : "")} style={{ opacity: .35 + .65 * Math.min(1, percussion) }} aria-hidden />}>
          <PercussionControls ctx={ctx} p={p} size="m" />
        </Card>
        <Card title="扫描颤音" className="og-card">
          <Segmented ctx={ctx} param={p("vibrato")} ariaLabel="颤音/合唱" />
          <div className="ms-knobs og-knobs">
            <DeviceKnob ctx={ctx} param={p("click")} label="键击" size="m" />
            <DeviceKnob ctx={ctx} param={p("leakage")} label="串音" size="m" />
          </div>
        </Card>
        <Card title="箱体" className="og-card">
          <div className="ms-knobs og-knobs">
            <DeviceKnob ctx={ctx} param={p("drive")} label="推动" size="m" />
            <DeviceKnob ctx={ctx} param={p("hornRamp")} label="号角加速" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("drumRamp")} label="转筒加速" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("width")} label="宽度" size="m" />
          </div>
        </Card>
        <Card title="输出" className="og-card">
          <div className="ms-knobs og-knobs">
            <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size="m" />
            <DeviceKnob ctx={ctx} param={p("tune")} label="微调" size="m" bipolar />
          </div>
        </Card>
      </div>
    </div>
    <div className="ms-keyboard og-keyboard" aria-label="试音键盘">
      <div className="ep-rail og-rail">
        <span className="ep-rail-plate">AFM</span>
        <small>UPPER MANUAL · C2–C7 · 61 KEYS</small>
        <small className="ep-range">MOTOR 20 REV/S · 91 WHEELS · A 440</small>
      </div>
      <Manual telemetry={telemetry} preview={preview} trackId={trackId} />
    </div>
  </div>;
}
