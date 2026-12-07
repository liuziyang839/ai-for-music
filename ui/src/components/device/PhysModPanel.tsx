// Physical-model instrument (afm_physmod) UI:
// * PhysModPanel: the docked device panel (300 px dock): the excitation screen and its knobs, the partials' decay
//   screen with the loss controls, the body and output.
// * PhysModWindow: the floating instrument window in the instrument family's skin (the electric piano's layout): the
//   sound nameplate with the live scope, the pluck/strike switch and the material; three screens (the excitation: the
//   string's pluck shape or the struck body's mode shapes and the mallet; the partials the note sounds with; each
//   partial's T60); the body and output; a name rail and a 61-key keyboard.
// The screens draw the engine's laws (physmodShapes.ts).
import type { BuiltinTelemetry } from "../../bridge/types";
import { PHYSMOD_HIGH, PHYSMOD_LOW, PHYSMOD_MATERIALS, PHYSMOD_PRESETS } from "../../bridge/physmodSpecs";
import { useCanvas } from "../../lib/canvas";
import { LiveScope } from "./instrumentLcd";
import type { Param } from "../Devices";
import { choiceIndex, DeviceKnob, formatDb, paramMap, Segmented, valueOf, type DeviceContext } from "./kit";
import { Card, paint, peakDbOf, scaleText, StyleBar, useMultisampleTelemetry, usePreview, useTrackId } from "./MultisamplePanel";
import { noteName } from "./multisampleShapes";
import { Keyboard } from "./EPianoPanel";
import { effectiveHardness, modeWeight, partials, pluckShape, t60At, type Settings } from "./physmodShapes";
import { tracePath } from "./theme";

export const PHYSMOD_WIDTH = "max-content";
type Lookup = (id: string) => Param | undefined;

const settingsOf = (p: Lookup): Settings => ({
  model: choiceIndex(p("model")), material: choiceIndex(p("material")), decay: valueOf(p("decay"), 4), damping: valueOf(p("damping"), 40),
  hardness: valueOf(p("hardness"), 50), position: valueOf(p("position"), 18), body: valueOf(p("body"), 30), release: valueOf(p("release"), 250),
  velocity: valueOf(p("velocity"), 1), tone: valueOf(p("tone"), 0), tune: valueOf(p("tune"), 0),
});
const signatureOf = (s: Settings) => Object.values(s).map((v) => v.toFixed(3)).join(",");
/** The note the screens describe: the lowest sounding note, else middle C. */
const noteOf = (telemetry: BuiltinTelemetry | null) => {
  const notes = (telemetry?.notes ?? []).filter(([, level]) => level > .02).map(([note]) => note);
  return notes.length ? Math.min(...notes) : 60;
};

// ---------------- screens ----------------
/** The excitation: the string pulled to the pick's rounded triangle, or the struck body's first mode shapes and the mallet. */
function ExciteScreen({ p, className }: { p: Lookup; className: string }) {
  const s = settingsOf(p);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, x = (u: number) => 6 + u * (w - 12), where = s.position / 100;
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    const rest = Math.round(s.model < .5 ? plot - 8 : plot / 2) + .5;
    g.beginPath(); g.moveTo(x(0), rest); g.lineTo(x(1), rest); g.stroke();
    if (s.model < .5) {
      // the string between nut and bridge, displaced into the pluck shape
      const shape = pluckShape(where, effectiveHardness(s.hardness));
      const y = (v: number) => rest - v * (plot - 26);   // the top 14 px are PICK's
      g.fillStyle = paint(g, "--ms-curve"); g.globalAlpha = .1;
      g.beginPath(); g.moveTo(x(0), rest); shape.forEach((v, i) => g.lineTo(x((i + .5) / shape.length), y(v))); g.lineTo(x(1), rest); g.closePath(); g.fill();
      g.globalAlpha = 1; g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 1.8;
      if (tracePath(g, [[x(0), rest], ...shape.map((v, i) => [x((i + .5) / shape.length), y(v)] as [number, number]), [x(1), rest]])) g.stroke();
      g.fillStyle = paint(g, "--ms-zone");
      for (const end of [0, 1]) g.fillRect(x(end) - 2, rest - 6, 4, 12);   // nut and bridge
      g.strokeStyle = paint(g, "--ms-zone"); g.setLineDash([3, 2]); g.lineWidth = 1;
      g.beginPath(); g.moveTo(x(where), 12); g.lineTo(x(where), rest); g.stroke(); g.setLineDash([]);
      scaleText(g, "PICK", x(where), 9, "center", true);
    } else {
      // the first three mode shapes (idealised |sin(pi k u)|), dashed by order, and the mallet at the strike position
      const modes = PHYSMOD_MATERIALS[s.material]?.modes ?? PHYSMOD_MATERIALS[0].modes;
      const amp = (plot - 24) / 2;
      [[], [4, 3], [1.5, 2.5]].forEach((dash, index) => {
        if (index >= modes.length) return;
        g.strokeStyle = paint(g, index === 0 ? "--ms-curve" : "--dev-axis"); g.lineWidth = index === 0 ? 1.8 : 1.1; g.setLineDash(dash);
        const points: [number, number][] = [];
        for (let i = 0; i <= 120; i++) { const u = i / 120; points.push([x(u), rest - amp * Math.sin(Math.PI * (index + 1) * u)]); }
        if (tracePath(g, points)) g.stroke();
        g.setLineDash([]);
      });
      g.fillStyle = paint(g, "--ms-zone");
      g.beginPath(); g.arc(x(where), 14, 4, 0, 2 * Math.PI); g.fill();
      g.strokeStyle = paint(g, "--ms-zone"); g.lineWidth = 1.5;
      g.beginPath(); g.moveTo(x(where), 18); g.lineTo(x(where), rest - 2); g.stroke();
      const weights = modes.slice(0, 3).map((_, i) => modeWeight(i + 1, where));
      // the mode weights in the top corner away from the mallet
      const right = x(where) < w / 2;
      scaleText(g, weights.map((v, i) => `M${i + 1} ${Math.round(v * 100)}`).join("  "), right ? w - 4 : 4, 9, right ? "right" : "left");
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, s.model < .5 ? "NUT" : PHYSMOD_MATERIALS[s.material]?.latin ?? "", 3, h - 2.5, "left");
    scaleText(g, `${s.model < .5 ? "β" : "P"} ${Math.round(s.position)}%`, w / 2, h - 2.5, "center", true);
    scaleText(g, s.model < .5 ? "BRIDGE" : `${Math.round(effectiveHardness(s.hardness) * 100)}% HARD`, w - 3, h - 2.5, "right");
  }, { followZoom: true, signature: () => [signatureOf(s)] });
  return <div className={"dev-display " + className}
    title={s.model < .5 ? "激励：弦被拨成的形状（拨弦位置的三角形，被拨片硬度磨圆），虚线是拨弦位置" : "激励：前三个振动模态的形状（实线、虚线、点线）和槌的敲击位置"}><canvas ref={canvas} /></div>;
}

/** The partials the note sounds with: frequency (log) against level (dB), stems in the ink, the note's own pitch marked. */
function PartialScreen({ p, telemetry, className }: { p: Lookup; telemetry: BuiltinTelemetry | null; className: string }) {
  const s = settingsOf(p), note = noteOf(telemetry);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, list = partials(s, note);
    const lo = Math.log10(Math.min(...list.map((q) => q.hz)) / 1.4), hi = Math.log10(Math.max(...list.map((q) => q.hz)) * 1.4);
    const x = (f: number) => 4 + (Math.log10(f) - lo) / (hi - lo) * (w - 8);
    const y = (level: number) => { const d = 20 * Math.log10(Math.max(level, 1e-4)); return 6 + (1 - (Math.max(-48, d) + 48) / 48) * (plot - 8); };
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (const d of [0, -12, -24, -36]) { const yy = Math.round(y(10 ** (d / 20))) + .5; g.beginPath(); g.moveTo(0, yy); g.lineTo(w, yy); g.stroke(); }
    for (const q of list) {
      const px = x(q.hz), py = y(q.level);
      g.strokeStyle = paint(g, s.model < .5 ? "--ms-curve" : "--ms-zone"); g.fillStyle = g.strokeStyle; g.lineWidth = 2.2;
      g.beginPath(); g.moveTo(px, plot); g.lineTo(px, py); g.stroke();
      g.beginPath(); g.arc(px, py, 2.4, 0, 2 * Math.PI); g.fill();
    }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, noteName(note), 3, h - 2.5, "left", true);
    scaleText(g, `${list.length} ${s.model < .5 ? "HARMONICS" : "MODES"}`, w / 2, h - 2.5, "center");
    scaleText(g, "0 / -24 / -48 dB", w - 3, h - 2.5, "right");
  }, { followZoom: true, signature: () => [signatureOf(s), note] });
  return <div className={"dev-display " + className} title="分音：当前最低的发声音符（没有时为 C4）的各个分音，横轴频率、纵轴电平"><canvas ref={canvas} /></div>;
}

/** Each partial's T60 against its frequency (log seconds), the release as a dashed line. */
function DecayScreen({ p, telemetry, className }: { p: Lookup; telemetry: BuiltinTelemetry | null; className: string }) {
  const s = settingsOf(p), note = noteOf(telemetry);
  const canvas = useCanvas((g, w, h) => {
    const strip = 12, plot = h - strip, gutter = w >= 200 ? 34 : 0, list = partials(s, note);
    const lo = Math.log10(Math.min(...list.map((q) => q.hz)) / 1.4), hi = Math.log10(Math.max(...list.map((q) => q.hz)) * 1.4);
    const x = (f: number) => 4 + (Math.log10(f) - lo) / (hi - lo) * (w - 8 - gutter);
    const tlo = Math.log10(.02), thi = Math.log10(60);
    const y = (t: number) => 4 + (1 - (Math.log10(Math.max(.02, Math.min(60, t))) - tlo) / (thi - tlo)) * (plot - 8);
    g.strokeStyle = paint(g, "--dev-grid"); g.lineWidth = 1;
    for (const t of [.1, 1, 10]) { const yy = Math.round(y(t)) + .5; g.beginPath(); g.moveTo(0, yy); g.lineTo(w - gutter, yy); g.stroke(); }
    g.strokeStyle = paint(g, "--ms-release"); g.setLineDash([4, 3]); g.lineWidth = 1.2;
    const ry = y(s.release / 1000);
    g.beginPath(); g.moveTo(0, ry); g.lineTo(w - gutter, ry); g.stroke(); g.setLineDash([]);
    const points = list.map((q) => [x(q.hz), y(q.t60)] as [number, number]);
    g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 1.4;
    if (tracePath(g, points)) g.stroke();
    g.fillStyle = paint(g, "--dev-display"); g.strokeStyle = paint(g, "--ms-curve"); g.lineWidth = 1.3;
    for (const [px, py] of points) { g.beginPath(); g.arc(px, py, 2.6, 0, 2 * Math.PI); g.fill(); g.stroke(); }
    g.strokeStyle = paint(g, "--dev-grid-strong"); g.lineWidth = 1;
    g.beginPath(); g.moveTo(0, plot + .5); g.lineTo(w, plot + .5); g.stroke();
    scaleText(g, noteName(note), 3, h - 2.5, "left", true);
    scaleText(g, `T60 ${t60At(s.decay, note) >= 1 ? t60At(s.decay, note).toFixed(1) + " s" : Math.round(t60At(s.decay, note) * 1000) + " ms"}`, (w - gutter) / 2, h - 2.5, "center");
    if (gutter) for (const t of [.1, 1, 10]) scaleText(g, t >= 1 ? `${t} s` : `${t * 1000} ms`, w - 3, y(t) + 3, "right");
  }, { followZoom: true, signature: () => [signatureOf(s), note] });
  return <div className={"dev-display " + className} title="衰减：每个分音的 -60 dB 时间（圆点），虚线是放键后的制音时间"><canvas ref={canvas} /></div>;
}

// ---------------- docked panel ----------------
export function PhysModPanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  const struck = choiceIndex(p("model")) >= 1;
  return <div className="ms-panel ep-panel pm-panel">
    <Card title="激励" className="pm-excite" extra={<Segmented ctx={ctx} param={p("model")} ariaLabel="模型" />}>
      <ExciteScreen p={p} className="ep-screen-docked" />
      <div className="ms-knobs">
        <DeviceKnob ctx={ctx} param={p("hardness")} label="硬度" size="s" />
        <DeviceKnob ctx={ctx} param={p("position")} label="位置" size="s" />
        <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="s" />
      </div>
    </Card>
    <Card title="衰减" className="pm-decay" extra={struck ? <Segmented ctx={ctx} param={p("material")} ariaLabel="材质" /> : undefined}>
      <DecayScreen p={p} telemetry={telemetry} className="ep-screen-docked" />
      <div className="ms-knobs">
        <DeviceKnob ctx={ctx} param={p("decay")} label="延音" size="s" scale="log" />
        <DeviceKnob ctx={ctx} param={p("damping")} label="阻尼" size="s" />
        <DeviceKnob ctx={ctx} param={p("release")} label="制音" size="s" scale="log" />
      </div>
    </Card>
    <Card title="输出" className="pm-out">
      <div className="ep-grid">
        <DeviceKnob ctx={ctx} param={p("body")} label="共鸣体" size="s" />
        <DeviceKnob ctx={ctx} param={p("tone")} label="音色" size="s" bipolar />
        <DeviceKnob ctx={ctx} param={p("spread")} label="展开" size="s" />
        <DeviceKnob ctx={ctx} param={p("gain")} label="音量" size="s" />
      </div>
    </Card>
  </div>;
}

// ---------------- window ----------------
export function PhysModWindow({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const telemetry = useMultisampleTelemetry(ctx.plugin);
  const trackId = useTrackId(ctx.plugin);
  const preview = usePreview(trackId);
  const struck = choiceIndex(p("model")) >= 1;
  const peakDb = peakDbOf(telemetry);
  return <div className="ms-window ep-window pm-window">
    <div className="ms-top">
      <div className="ms-brand" aria-hidden><b>AFM</b><span>PHYSICAL</span><i className="ms-stripes"><em /><em /><em /></i></div>
      <StyleBar ctx={ctx} fallback={PHYSMOD_PRESETS} caption="音色" initial="尼龙吉他" hint="音色：出厂与已保存的物理建模音色"
        scope={<LiveScope trace={telemetry?.scope} hz={telemetry?.scopeHz} />} />
      <div className="ep-model" role="group" aria-label="模型">
        <Segmented ctx={ctx} param={p("model")} labels={["拨弦 PLUCK", "敲击 STRIKE"]} vertical ariaLabel="模型" />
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
        <Card title="激励" className="ep-card">
          <ExciteScreen p={p} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("hardness")} label={struck ? "槌硬度" : "拨片硬度"} size="m" />
            <DeviceKnob ctx={ctx} param={p("position")} label={struck ? "敲击位置" : "拨弦位置"} size="m" />
            <DeviceKnob ctx={ctx} param={p("velocity")} label="力度" size="m" />
            <DeviceKnob ctx={ctx} param={p("tune")} label="微调" size="m" bipolar />
          </div>
        </Card>
        <Card title="分音" className="ep-card" extra={struck
          ? <Segmented ctx={ctx} param={p("material")} labels={PHYSMOD_MATERIALS.map((m) => m.name)} ariaLabel="材质" />
          : <span className="ms-meta">弦 STRING</span>}>
          <PartialScreen p={p} telemetry={telemetry} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("body")} label="共鸣体" size="m" />
            <DeviceKnob ctx={ctx} param={p("tone")} label="音色" size="m" bipolar />
            <DeviceKnob ctx={ctx} param={p("spread")} label="声像展开" size="m" />
            <DeviceKnob ctx={ctx} param={p("gain")} label="总音量" size="m" />
          </div>
        </Card>
        <Card title="衰减" className="ep-card">
          <DecayScreen p={p} telemetry={telemetry} className="ep-screen" />
          <div className="ms-knobs ep-knobs">
            <DeviceKnob ctx={ctx} param={p("decay")} label="延音" size="m" scale="log" />
            <DeviceKnob ctx={ctx} param={p("damping")} label="高频阻尼" size="m" />
            <DeviceKnob ctx={ctx} param={p("release")} label="制音" size="m" scale="log" />
          </div>
        </Card>
      </div>
    </div>
    <div className="ms-keyboard ep-keyboard" aria-label="试音键盘">
      <div className="ep-rail">
        <span className="ep-rail-plate">AFM</span>
        <span className={"ep-lamp" + (telemetry?.pedal ? " on" : "")} title="延音踏板（CC 64）" />
        <small>SUSTAIN</small>
        <small className="ep-range">{struck ? `MODAL · ${PHYSMOD_MATERIALS[choiceIndex(p("material"))]?.latin ?? ""}` : "KARPLUS-STRONG STRING"} · {noteName(PHYSMOD_LOW)}–{noteName(PHYSMOD_HIGH)} · 61 KEYS</small>
      </div>
      <Keyboard telemetry={telemetry} low={PHYSMOD_LOW} high={PHYSMOD_HIGH} preview={preview} trackId={trackId} />
    </div>
  </div>;
}
