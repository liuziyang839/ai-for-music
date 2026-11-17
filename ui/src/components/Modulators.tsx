// Track modulators: LFO / envelope follower / step sources that move device parameters or macros.
// A floating (non-modal) panel so the device chain stays visible and its knobs show the live
// modulation ring while you edit.
import { useEffect, useMemo, useRef, useState } from "react";
import type { Track } from "../bridge/types";
import {
  BEAT_RATES, MAX_MODULATORS, MAX_STEPS, MAX_TARGETS, RANGES, SHAPES, STEP_LENGTHS, TYPE_HINT, TYPE_LABEL,
  clamp, depthLabel, describe, hzLabel, msLabel, previewBeats, previewPoints, targetKey, withDefaults,
  type LfoShape, type Modulator, type ModulatorBank, type ModulatorSettings, type ModulatorTarget, type ModulatorType, type ModulatorValues,
} from "../lib/modulators";
import { LiveParameterGesture } from "../lib/liveParameter";
import { leafPlugins } from "../plugins";
import { backend, cmd, refreshSession, useStore } from "../store";
import { ValueKnob } from "./device/kit";
import * as I from "./Icons";
import { openMenu } from "./Menu";
import "./modulators.css";
import { Select } from "./Select";

type Parameter = { id: string; name: string; normalized: number; text: string; macroId?: string };
type Seed = { instanceId: string; parameterId: string };

export function openModulators(trackId: string, modulatorId?: string, seed?: Seed) {
  const s = useStore.getState();
  if (!s.session?.tracks.some((t) => t.id === trackId)) return;
  s.selectTrack(trackId);
  s.set({ modulatorView: { trackId, modulatorId, ...(seed ? { seed } : {}) } });
}
const close = () => useStore.setState({ modulatorView: null, modulation: {} });

// ---------- data ----------

function useBank(trackId: string) {
  const revision = useStore((s) => s.session?.revision);
  const [bank, setBank] = useState<ModulatorBank>();
  useEffect(() => {
    let cancelled = false;
    void backend.request<ModulatorBank>("modulator.get", { trackId }).then((r) => {
      if (!cancelled && r.ok && r.result) setBank(r.result);
    }).catch(() => {});
    return () => { cancelled = true; };
  }, [trackId, revision]);
  return bank;
}

/** Poll live outputs (~20 Hz while playing, slower when stopped) and publish modulated values for knob rings. */
function useLiveValues(trackId: string, active: boolean) {
  const playing = useStore((s) => !!s.session?.playing);
  const [values, setValues] = useState<ModulatorValues>({ values: {}, targets: [] });
  useEffect(() => {
    if (!active) return;
    let cancelled = false, busy = false;
    const tick = async () => {
      if (busy) return;
      busy = true;
      try {
        const r = await backend.request<ModulatorValues>("modulator.values", { trackId });
        if (cancelled || !r.ok || !r.result) return;
        setValues(r.result);
        const modulation: Record<string, number> = {};
        for (const t of r.result.targets) if (Math.abs(t.modulated - t.base) > 1e-4 || playing) modulation[targetKey(t)] = t.modulated;
        useStore.setState({ modulation });
      } catch { /* keep the last frame */ } finally { busy = false; }
    };
    void tick();
    const timer = setInterval(tick, playing ? 50 : 300);
    return () => { cancelled = true; clearInterval(timer); };
  }, [trackId, active, playing]);
  useEffect(() => () => useStore.setState({ modulation: {} }), []);
  return values;
}

// ---------- strip in the device chain ----------

export function ModulatorStrip({ track }: { track: Track }) {
  const bank = useBank(track.id);
  const open = useStore((s) => s.modulatorView?.trackId === track.id);
  if (!bank?.modulators.length) return null;
  return <div className="device mod-strip">
    <div className="dhead"><I.Wave size={13} /><span className="t">调制器</span>
      <button className="btn small flat" onClick={() => openModulators(track.id)}>{open ? "编辑中" : "编辑…"}</button></div>
    <div className="mod-strip-list">
      {bank.modulators.map((m) => <button key={m.id} className={"mod-tile" + (m.enabled ? "" : " off")}
        onClick={() => openModulators(track.id, m.id)} title={`${m.name} · ${describe(m)} · ${m.targets.length} 个目标`}>
        <MiniShape m={m} />
        <span className="mod-tile-name">{m.name}</span>
        <span className="mod-tile-meta">{m.targets.length ? `${m.targets.length} 个目标` : "未连接"}</span>
      </button>)}
    </div>
  </div>;
}

function MiniShape({ m }: { m: Modulator }) {
  const pts = useMemo(() => m.type === "envelope" ? [] : previewPoints(m, m.type === "step" ? previewBeats(m) : previewBeats(m) / 2, 24), [m]);
  const bip = withDefaults(m).bipolar;
  const y = (v: number) => 15 - (bip ? (v + 1) / 2 : v) * 12;
  const d = m.type === "envelope" ? "M 1 15 L 6 4 C 10 4 14 12 22 14 L 37 15"
    : pts.map((v, i) => `${i ? "L" : "M"} ${(1 + i * 36 / (pts.length - 1)).toFixed(1)} ${y(v).toFixed(1)}`).join(" ");
  return <svg className="mod-mini" width={38} height={18} aria-hidden><path d={d} /></svg>;
}

// ---------- dialog ----------

export function ModulatorsDialog() {
  const view = useStore((s) => s.modulatorView);
  const track = useStore((s) => s.session?.tracks.find((t) => t.id === view?.trackId));
  if (!view || !track) return null;
  return <ModulatorPanel key={track.id} track={track} />;
}

function ModulatorPanel({ track }: { track: Track }) {
  const view = useStore((s) => s.modulatorView)!;
  const bank = useBank(track.id);
  const live = useLiveValues(track.id, true);
  const playing = useStore((s) => !!s.session?.playing);
  const recording = useStore((s) => !!s.session?.recording);
  const [busy, setBusy] = useState(false);
  const selected = bank?.modulators.find((m) => m.id === view.modulatorId) ?? bank?.modulators[0];
  const editable = !track.frozen && !recording && !busy;

  useEffect(() => {
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape" && !(e.target as HTMLElement)?.closest?.("input,select,textarea")) close(); };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, []);

  async function run<T>(method: string, params: Record<string, unknown>) {
    setBusy(true);
    try { return await cmd<T>(method, { trackId: track.id, ...params }); } finally { setBusy(false); }
  }
  async function add(type: ModulatorType, extra: Record<string, unknown> = {}) {
    const r = await run<{ modulatorId: string }>("modulator.configure", { type, ...extra });
    if (r?.modulatorId) useStore.setState({ modulatorView: { trackId: track.id, modulatorId: r.modulatorId } });
    return r?.modulatorId;
  }
  // A parameter's right-click "用调制器控制…" seeds a new LFO with that target.
  useEffect(() => {
    const seed = view.seed;
    if (!bank || !seed) return;
    useStore.setState({ modulatorView: { trackId: track.id, modulatorId: view.modulatorId } });
    void (async () => {
      const target = bank.modulators.find((m) => m.id === view.modulatorId);
      if (target) {
        if (!target.targets.some((t) => t.instanceId === seed.instanceId && t.parameterId === seed.parameterId))
          await run("modulator.configure", { modulatorId: target.id, targets: [...target.targets, { ...seed, depth: .25 }] });
        return;
      }
      if (bank.modulators.length >= MAX_MODULATORS) return;
      await add("lfo", { targets: [{ ...seed, depth: .25 }] });
    })();
  }, [bank, view.seed]);

  const addMenu = (e: React.MouseEvent) => openMenu(e, (["lfo", "envelope", "step"] as ModulatorType[]).map((type) => ({
    label: `${TYPE_LABEL[type]} — ${TYPE_HINT[type]}`, disabled: !editable || (bank?.modulators.length ?? 0) >= MAX_MODULATORS,
    action: () => void add(type),
  })));

  return <section className="mod" role="dialog" aria-label="调制器">
    <header className="mod-head">
      <I.Wave size={14} /><span className="mod-title">调制器</span>
      <span className="mod-track"><i style={{ background: track.color }} />{track.name}</span>
      {track.frozen && <span className="mod-warn">轨道已冻结，解冻后才能编辑</span>}
      <span className="mod-fill" />
      <button className="btn small" onClick={() => void cmd("transport.toggle")} disabled={recording}>
        {playing ? <I.Stop size={12} /> : <I.Play size={12} />}{playing ? "停止" : "播放试听"}</button>
      <button className="btn icon flat" onClick={close} title="关闭（Esc）"><I.X size={14} /></button>
    </header>
    <div className="mod-main">
      <nav className="mod-rail" aria-label="调制器列表">
        {bank?.modulators.map((m) => <ModItem key={m.id} m={m} on={m.id === selected?.id} value={live.values[m.id]}
          select={() => useStore.setState({ modulatorView: { trackId: track.id, modulatorId: m.id } })}
          toggle={() => void run("modulator.configure", { modulatorId: m.id, enabled: !m.enabled })} disabled={!editable} />)}
        {bank && !bank.modulators.length && <div className="mod-none">还没有调制器。<br />先加一个，再把它连到设备参数或宏控上。</div>}
        <button className="btn small mod-add" onClick={addMenu} disabled={!editable || (bank?.modulators.length ?? 0) >= MAX_MODULATORS}>
          <I.Plus size={12} />添加调制器</button>
        <span className="mod-count">{bank?.modulators.length ?? 0} / {MAX_MODULATORS}</span>
      </nav>
      {!bank ? <div className="mod-empty">正在读取调制器…</div>
        : !selected ? <Welcome add={(t) => void add(t)} disabled={!editable} />
        : <Editor key={selected.id} m={selected} track={track} live={live} editable={editable}
            configure={(params) => run("modulator.configure", { modulatorId: selected.id, ...params })}
            remove={() => void run("modulator.remove", { modulatorId: selected.id })} />}
    </div>
  </section>;
}

function ModItem({ m, on, value, select, toggle, disabled }: { m: Modulator; on: boolean; value?: number;
  select: () => void; toggle: () => void; disabled: boolean }) {
  const bip = withDefaults(m).bipolar;
  const level = value === undefined ? 0 : bip ? (value + 1) / 2 : value;
  return <div className={"mod-item" + (on ? " on" : "") + (m.enabled ? "" : " off")}>
    <button className="mod-item-main" onClick={select}>
      <span className="mod-item-top"><span className="mod-badge">{TYPE_LABEL[m.type]}</span><span className="mod-item-name">{m.name}</span></span>
      <span className="mod-item-desc">{describe(m)}</span>
      <span className="mod-item-level" aria-hidden><i style={{ width: `${clamp(level, 0, 1) * 100}%` }} /></span>
    </button>
    <button className={"mod-power" + (m.enabled ? " lit" : "")} onClick={toggle} disabled={disabled}
      title={m.enabled ? "关闭这个调制器（参数回到原值）" : "打开这个调制器"} aria-pressed={m.enabled}><I.Power size={11} /></button>
  </div>;
}

function Welcome({ add, disabled }: { add: (t: ModulatorType) => void; disabled: boolean }) {
  return <div className="mod-welcome">
    {(["lfo", "envelope", "step"] as ModulatorType[]).map((type) => <button key={type} className="mod-card" disabled={disabled} onClick={() => add(type)}>
      <MiniShape m={{ id: type, type, name: "", enabled: true, targets: [] }} />
      <strong>{TYPE_LABEL[type]}</strong><span>{TYPE_HINT[type]}</span>
    </button>)}
  </div>;
}

// ---------- editor ----------

function Editor({ m, track, live, editable, configure, remove }: {
  m: Modulator; track: Track; live: ModulatorValues; editable: boolean;
  configure: (params: Record<string, unknown>) => Promise<unknown>; remove: () => void;
}) {
  const s = withDefaults(m);
  const [name, setName] = useState(m.name);
  const [confirm, setConfirm] = useState(false);
  useEffect(() => setName(m.name), [m.name]);
  const set = (settings: Partial<ModulatorSettings>) => void configure({ settings });
  const value = live.values[m.id];
  return <div className="mod-editor">
    <div className="mod-row mod-top">
      <span className="mod-badge big">{TYPE_LABEL[m.type]}</span>
      <input className="input mod-name" aria-label="调制器名称" value={name} maxLength={80} disabled={!editable}
        onChange={(e) => setName(e.target.value)} onBlur={() => { const n = name.trim(); if (n && n !== m.name) void configure({ name: n }); else setName(m.name); }}
        onKeyDown={(e) => { e.stopPropagation(); if (e.key === "Enter") (e.target as HTMLInputElement).blur(); }} />
      <Seg label="输出极性" value={s.bipolar ? "bi" : "uni"} disabled={!editable}
        options={[["uni", "单极 0→1"], ["bi", "双极 ±"]]} onChange={(v) => set({ bipolar: v === "bi" })}
        title="单极只往一个方向推参数；双极围绕参数当前值上下摆动" />
      <span className="mod-fill" />
      <button className={"btn small" + (confirm ? " danger" : "")} disabled={!editable}
        onClick={() => { if (confirm) remove(); else { setConfirm(true); setTimeout(() => setConfirm(false), 2500); } }}
        onBlur={() => setConfirm(false)}><I.Trash size={12} />{confirm ? "再点一次删除" : "删除"}</button>
    </div>
    <Display m={m} value={value} editable={editable} setSteps={(steps) => set({ steps })} />
    {m.type === "lfo" && <LfoControls s={s} set={set} editable={editable} />}
    {m.type === "envelope" && <EnvelopeControls s={s} set={set} editable={editable} track={track} />}
    {m.type === "step" && <StepControls s={s} set={set} editable={editable} />}
    <Targets m={m} track={track} live={live} editable={editable} save={(targets) => configure({ targets })} />
  </div>;
}

function Seg<T extends string>({ label, value, options, onChange, disabled, title }: {
  label: string; value: T; options: [T, string][]; onChange: (v: T) => void; disabled?: boolean; title?: string;
}) {
  return <div className="dev-seg mod-seg" role="group" aria-label={label} title={title}>
    {options.map(([v, text]) => <button key={v} type="button" aria-pressed={v === value} disabled={disabled}
      onClick={() => v !== value && onChange(v)}>{text}</button>)}
  </div>;
}

// ---------- shape display ----------

const W = 560, H = 112, PAD = 6;
function Display({ m, value, editable, setSteps }: { m: Modulator; value?: number; editable: boolean; setSteps: (v: number[]) => void }) {
  const s = withDefaults(m);
  const bpm = useStore((st) => st.transport.bpm ?? st.session?.bpm ?? 120);
  const pos = useStore((st) => st.transport.positionBeats ?? 0);
  const playing = useStore((st) => !!st.session?.playing);
  const history = useRef<number[]>([]);
  const toY = (v: number) => {
    const u = s.bipolar ? (v + 1) / 2 : v;
    return PAD + (1 - clamp(u, 0, 1)) * (H - PAD * 2);
  };
  if (m.type === "envelope") {
    if (value !== undefined) { history.current.push(value); if (history.current.length > 140) history.current.shift(); }
    const h = history.current;
    const d = h.map((v, i) => `${i ? "L" : "M"} ${(W - (h.length - 1 - i) * (W / 139)).toFixed(1)} ${toY(v).toFixed(1)}`).join(" ");
    return <div className="mod-display" aria-label="包络输出">
      <svg viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none">
        <Grid bipolar={s.bipolar} />
        {h.length > 1 && <path className="mod-env" d={`${d} L ${W} ${H - PAD} L ${W - (h.length - 1) * (W / 139)} ${H - PAD} Z`} />}
        {h.length > 1 && <path className="mod-curve" d={d} />}
      </svg>
      <span className="mod-display-note">{playing ? "实时输出" : "播放后显示跟随到的音量"}</span>
    </div>;
  }
  if (m.type === "step") return <StepDisplay s={s} editable={editable} setSteps={setSteps} pos={pos} playing={playing} />;
  const beats = previewBeats(m, bpm);
  const pts = previewPoints(m, beats, 241, 0, bpm);
  const d = pts.map((v, i) => `${i ? "L" : "M"} ${(i * W / 240).toFixed(1)} ${toY(v).toFixed(1)}`).join(" ");
  const cursorX = ((pos % beats) + beats) % beats / beats * W;
  return <div className="mod-display" aria-label="LFO 波形">
    <svg viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none">
      <Grid bipolar={s.bipolar} />
      <path className="mod-curve" d={d} />
      {s.sync === "tempo" && <line className="mod-cursor" x1={cursorX} x2={cursorX} y1={0} y2={H} />}
      {value !== undefined && s.sync === "tempo" && <circle className="mod-dot" cx={cursorX} cy={toY(value)} r={3.5} />}
    </svg>
    <span className="mod-display-note">{s.sync === "tempo" ? `显示 ${+beats.toFixed(2)} 拍` : `显示 ${+(beats * 60 / bpm).toFixed(2)} 秒`}
      {value !== undefined && ` · 当前 ${s.bipolar ? depthLabel(value) : `${Math.round(value * 100)}%`}`}</span>
  </div>;
}

function Grid({ bipolar }: { bipolar: boolean }) {
  return <g className="mod-grid">
    {[0.25, 0.5, 0.75].map((f) => <line key={f} x1={f * W} x2={f * W} y1={0} y2={H} />)}
    <line className={bipolar ? "mid" : ""} x1={0} x2={W} y1={H / 2} y2={H / 2} />
  </g>;
}

function StepDisplay({ s, editable, setSteps, pos, playing }: { s: ModulatorSettings; editable: boolean;
  setSteps: (v: number[]) => void; pos: number; playing: boolean }) {
  const [draft, setDraft] = useState<number[] | null>(null);
  const steps = draft ?? s.steps;
  const ref = useRef<SVGSVGElement>(null);
  const n = steps.length, cw = W / n;
  const current = playing ? Math.floor(pos / s.stepBeats) % n : -1;
  const valueAt = (e: React.PointerEvent | PointerEvent) => {
    const r = ref.current!.getBoundingClientRect();
    const i = clamp(Math.floor((e.clientX - r.left) / r.width * n), 0, n - 1);
    const v = clamp(1 - (e.clientY - r.top - PAD * r.height / H) / (r.height * (1 - 2 * PAD / H)), 0, 1);
    return [i, e.shiftKey ? v : Math.round(v * 20) / 20] as const;
  };
  const down = (e: React.PointerEvent) => {
    if (!editable || e.button !== 0) return;
    e.preventDefault();
    const work = [...steps];
    const paint = (ev: PointerEvent | React.PointerEvent) => { const [i, v] = valueAt(ev); work[i] = v; setDraft([...work]); };
    paint(e);
    const move = (ev: PointerEvent) => paint(ev);
    const up = () => {
      window.removeEventListener("pointermove", move); window.removeEventListener("pointerup", up);
      setSteps(work); setTimeout(() => setDraft(null), 400);
    };
    window.addEventListener("pointermove", move); window.addEventListener("pointerup", up);
  };
  return <div className="mod-display mod-steps" aria-label="步进数值">
    <svg ref={ref} viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none" onPointerDown={down}
      style={{ cursor: editable ? "crosshair" : "default" }}>
      {steps.map((v, i) => {
        const top = PAD + (1 - v) * (H - PAD * 2);
        return <g key={i}>
          <rect className={"mod-step-bg" + (i % 4 === 0 ? " beat" : "")} x={i * cw + 1} y={PAD} width={cw - 2} height={H - PAD * 2} />
          <rect className={"mod-step" + (i === current ? " now" : "")} x={i * cw + 1} y={top} width={cw - 2} height={H - PAD - top} />
        </g>;
      })}
      {s.bipolar && <line className="mod-grid-mid" x1={0} x2={W} y1={H / 2} y2={H / 2} />}
    </svg>
    <span className="mod-display-note">拖动画出每一步 · 按住 Shift 不吸附</span>
  </div>;
}

// ---------- per-type controls ----------

function ShapeGlyph({ shape }: { shape: LfoShape }) {
  const d: Record<LfoShape, string> = {
    sine: "M1 7 C 4 -1, 7 -1, 9 7 S 14 15, 17 7", triangle: "M1 11 L5 3 L9 11 L13 3 L17 11",
    saw_up: "M1 11 L8 3 L8 11 L15 3 L15 11", saw_down: "M1 3 L8 11 L8 3 L15 11 L15 3",
    square: "M1 11 L1 3 L6 3 L6 11 L11 11 L11 3 L16 3 L16 11", sample_hold: "M1 8 L5 8 L5 3 L9 3 L9 11 L13 11 L13 6 L17 6",
    smooth_random: "M1 8 C 4 2, 6 2, 8 6 S 12 12, 14 8 S 16 4, 17 5",
  };
  return <svg width={18} height={14} viewBox="0 0 18 14" aria-hidden><path d={d[shape]} /></svg>;
}

function LfoControls({ s, set, editable }: { s: ModulatorSettings; set: (v: Partial<ModulatorSettings>) => void; editable: boolean }) {
  const random = s.shape === "sample_hold" || s.shape === "smooth_random";
  const closest = BEAT_RATES.reduce((a, b) => Math.abs(b.beats - s.rate) < Math.abs(a.beats - s.rate) ? b : a);
  return <div className="mod-controls">
    <div className="mod-field"><span className="mod-label">波形</span>
      <div className="dev-seg mod-shapes" role="group" aria-label="波形">
        {SHAPES.map((x) => <button key={x.id} type="button" aria-pressed={s.shape === x.id} disabled={!editable}
          title={x.label} aria-label={x.label} onClick={() => s.shape !== x.id && set({ shape: x.id })}><ShapeGlyph shape={x.id} /></button>)}
      </div>
    </div>
    <div className="mod-field"><span className="mod-label">速度</span>
      <Seg label="速度模式" value={s.sync} disabled={!editable} options={[["tempo", "跟随节拍"], ["free", "Hz"]]}
        onChange={(v) => set({ sync: v })}
        title="跟随节拍时导出与播放完全一致，改速度也保持同步" />
      {s.sync === "tempo"
        ? <Select className="input mod-rate" aria-label="一圈的长度" value={closest.beats} disabled={!editable}
            onChange={(e) => set({ rate: Number(e.target.value) })}>
            {BEAT_RATES.map((r) => <option key={r.label} value={r.beats}>{r.label}</option>)}
          </Select>
        : <ValueKnob label="频率" size="s" value={Math.log(s.rate / RANGES.rateHz[0]) / Math.log(RANGES.rateHz[1] / RANGES.rateHz[0])}
            format={(p) => hzLabel(RANGES.rateHz[0] * (RANGES.rateHz[1] / RANGES.rateHz[0]) ** p)} disabled={!editable}
            defaultValue={Math.log(1 / RANGES.rateHz[0]) / Math.log(RANGES.rateHz[1] / RANGES.rateHz[0])}
            onCommit={(p) => set({ rate: +(RANGES.rateHz[0] * (RANGES.rateHz[1] / RANGES.rateHz[0]) ** p).toPrecision(3) })} />}
    </div>
    <ValueKnob label="相位" size="s" value={s.phase} defaultValue={0} disabled={!editable}
      format={(v) => `${Math.round(v * 360)}°`} onCommit={(v) => set({ phase: +v.toFixed(3) })} />
    {random && <ValueKnob label="平滑" size="s" value={s.smooth} defaultValue={0} disabled={!editable || s.shape !== "sample_hold"}
      title={s.shape === "sample_hold" ? "阶梯之间的过渡时间" : "平滑随机本身已经连续"} onCommit={(v) => set({ smooth: +v.toFixed(3) })} />}
    <div className="mod-field"><span className="mod-label">重新开始</span>
      <Seg label="重新开始" value={s.retrigger} disabled={!editable} options={[["transport", "跟随走带"], ["note", "每个音符"]]}
        onChange={(v) => set({ retrigger: v })} title="每个音符：本轨道每个 MIDI 音符起音时从设定相位重新开始" />
    </div>
  </div>;
}

function EnvelopeControls({ s, set, editable, track }: { s: ModulatorSettings; set: (v: Partial<ModulatorSettings>) => void;
  editable: boolean; track: Track }) {
  const tracks = useStore((st) => st.session?.tracks ?? []);
  const logMs = (lo: number, hi: number) => ({
    to: (ms: number) => Math.log(ms / lo) / Math.log(hi / lo), from: (p: number) => +(lo * (hi / lo) ** p).toPrecision(3),
  });
  const atk = logMs(...RANGES.attackMs), rel = logMs(...RANGES.releaseMs);
  return <div className="mod-controls">
    <div className="mod-field"><span className="mod-label">跟随</span>
      <Select className="input mod-source" aria-label="跟随的音频" value={s.source} disabled={!editable}
        onChange={(e) => set({ source: e.target.value })}>
        <option value="">本轨道（效果之后）</option>
        <optgroup label="侧链：其他轨道">
          {tracks.filter((t) => t.id !== track.id).map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
        </optgroup>
      </Select>
    </div>
    <ValueKnob label="起音" size="s" value={atk.to(s.attackMs)} defaultValue={atk.to(10)} disabled={!editable}
      format={(p) => msLabel(atk.from(p))} onCommit={(p) => set({ attackMs: atk.from(p) })} />
    <ValueKnob label="释放" size="s" value={rel.to(s.releaseMs)} defaultValue={rel.to(150)} disabled={!editable}
      format={(p) => msLabel(rel.from(p))} onCommit={(p) => set({ releaseMs: rel.from(p) })} />
    <ValueKnob label="输入增益" size="s" value={s.gainDb} min={RANGES.gainDb[0]} max={RANGES.gainDb[1]} defaultValue={0} bipolar disabled={!editable}
      format={(v) => `${v > 0 ? "+" : ""}${v.toFixed(1)} dB`} onCommit={(v) => set({ gainDb: Math.round(v * 2) / 2 })} />
    <span className="mod-hint">{s.source ? "例：跟随底鼓，把深度设成负值，就是侧链“闪避”。" : "音量越大，输出越高。"}</span>
  </div>;
}

function StepControls({ s, set, editable }: { s: ModulatorSettings; set: (v: Partial<ModulatorSettings>) => void; editable: boolean }) {
  const resize = (n: number) => {
    const count = clamp(n, 1, MAX_STEPS);
    set({ steps: Array.from({ length: count }, (_, i) => s.steps[i] ?? s.steps[i % s.steps.length] ?? 0) });
  };
  return <div className="mod-controls">
    <div className="mod-field"><span className="mod-label">步数</span>
      <div className="mod-stepper">
        <button className="btn small flat" disabled={!editable || s.steps.length <= 1} onClick={() => resize(s.steps.length - 1)} aria-label="减少一步">−</button>
        <span>{s.steps.length}</span>
        <button className="btn small flat" disabled={!editable || s.steps.length >= MAX_STEPS} onClick={() => resize(s.steps.length + 1)} aria-label="增加一步">+</button>
      </div>
    </div>
    <div className="mod-field"><span className="mod-label">每步</span>
      <Select className="input mod-rate" aria-label="每步长度" value={STEP_LENGTHS.find((r) => Math.abs(r.beats - s.stepBeats) < 1e-6)?.beats ?? .25}
        disabled={!editable} onChange={(e) => set({ stepBeats: Number(e.target.value) })}>
        {STEP_LENGTHS.map((r) => <option key={r.label} value={r.beats}>{r.label}</option>)}
      </Select>
    </div>
    <ValueKnob label="滑音" size="s" value={s.glide} defaultValue={0} disabled={!editable} onCommit={(v) => set({ glide: +v.toFixed(3) })} />
    <div className="mod-field"><span className="mod-label">快速</span>
      <div className="mod-quick">
        <button className="btn small" disabled={!editable} onClick={() => set({ steps: s.steps.map(() => Math.round(Math.random() * 20) / 20) })}>随机</button>
        <button className="btn small" disabled={!editable} onClick={() => set({ steps: [...s.steps].reverse() })}>反转顺序</button>
        <button className="btn small" disabled={!editable} onClick={() => set({ steps: s.steps.map((v) => +(1 - v).toFixed(3)) })}>上下翻转</button>
      </div>
    </div>
  </div>;
}

// ---------- targets ----------

type Row = ModulatorTarget & { label: string; device: string; missing?: boolean };

function useTargetNames(track: Track, targets: ModulatorTarget[]) {
  const [names, setNames] = useState<Record<string, string>>({});
  const plugins = leafPlugins(track.plugins);
  const ids = [...new Set(targets.filter((t) => t.instanceId).map((t) => t.instanceId!))].join(",");
  useEffect(() => {
    let cancelled = false;
    void Promise.all(ids.split(",").filter(Boolean).map(async (instanceId) => {
      const r = await backend.request<Parameter[]>("plugin.parameters", { instanceId }).catch(() => undefined);
      return [instanceId, r?.ok ? r.result ?? [] : []] as const;
    })).then((list) => {
      if (cancelled) return;
      const out: Record<string, string> = {};
      for (const [instanceId, params] of list) for (const p of params) out[`${instanceId}:${p.id}`] = p.name;
      setNames(out);
    });
    return () => { cancelled = true; };
  }, [ids]);
  return (t: ModulatorTarget): Row => {
    if (t.macroId) return { ...t, device: "宏控", label: `宏 ${t.macroId.slice(0, 6)}` };
    const plugin = plugins.find((p) => p.id === t.instanceId);
    const label = names[`${t.instanceId}:${t.parameterId}`] ?? t.parameterId!;
    return { ...t, device: plugin?.name ?? "（已删除的设备）", label, missing: !plugin };
  };
}

function Targets({ m, track, live, editable, save }: { m: Modulator; track: Track; live: ModulatorValues; editable: boolean;
  save: (targets: ModulatorTarget[]) => Promise<unknown> }) {
  const [macros, setMacros] = useState<{ id: string; name: string }[]>([]);
  const revision = useStore((s) => s.session?.revision);
  useEffect(() => {
    if (!track.macroCount) { setMacros([]); return; }
    void backend.request<{ macros: { id: string; name: string }[] }>("macro.get", { trackId: track.id })
      .then((r) => setMacros(r.ok && r.result ? r.result.macros.map(({ id, name }) => ({ id, name })) : [])).catch(() => {});
  }, [track.id, track.macroCount, revision]);
  const resolve = useTargetNames(track, m.targets);
  const rows = m.targets.map((t) => {
    const row = resolve(t);
    if (t.macroId) row.label = macros.find((x) => x.id === t.macroId)?.name ?? row.label;
    return row;
  });
  const liveOf = (t: ModulatorTarget) => live.targets.find((x) => targetKey(x) === targetKey(t));
  const setDepth = (i: number, depth: number) => void save(m.targets.map((t, j) => j === i ? { ...t, depth } : t));
  return <div className="mod-targets">
    <div className="mod-targets-head"><strong>目标</strong><span>{m.targets.length} / {MAX_TARGETS}</span>
      <span className="mod-fill" /><span className="mod-hint">深度为负时反向推动；多个调制器打到同一参数会相加。</span></div>
    {!rows.length && <div className="mod-none inline">还没有目标。在下面选一个参数，或在设备参数上右键选“用调制器控制…”。</div>}
    <div className="mod-target-list">
      {rows.map((row, i) => {
        const v = liveOf(row);
        return <div className={"mod-target" + (row.missing ? " missing" : "")} key={targetKey(row)}>
          <span className="mod-target-name" title={`${row.device} · ${row.label}`}><small>{row.device}</small>{row.label}</span>
          <TargetMeter base={v?.base} modulated={v?.modulated} depth={row.depth} bipolar={!!withDefaults(m).bipolar} />
          <DepthSlider value={row.depth} disabled={!editable} onCommit={(d) => setDepth(i, d)} label={`${row.label} 深度`}
            live={{ trackId: track.id, modulatorId: m.id, target: row.macroId ? { macroId: row.macroId } : { instanceId: row.instanceId, parameterId: row.parameterId } }} />
          <button className="btn icon flat" title="断开这个目标" disabled={!editable}
            onClick={() => void save(m.targets.filter((_, j) => j !== i))}><I.X size={12} /></button>
        </div>;
      })}
    </div>
    <TargetPicker track={track} m={m} macros={macros} disabled={!editable || m.targets.length >= MAX_TARGETS}
      add={(t) => void save([...m.targets, t])} />
  </div>;
}

/** Base value and the live modulated value on one 0..1 bar, with the reachable range shaded. */
function TargetMeter({ base, modulated, depth, bipolar }: { base?: number; modulated?: number; depth: number; bipolar: boolean }) {
  if (base === undefined) return <span className="mod-meter" />;
  const lo = clamp(base + Math.min(0, bipolar ? -Math.abs(depth) : depth), 0, 1);
  const hi = clamp(base + Math.max(0, bipolar ? Math.abs(depth) : depth), 0, 1);
  return <span className="mod-meter" aria-label={`原值 ${Math.round(base * 100)}%，当前 ${Math.round((modulated ?? base) * 100)}%`}>
    <i className="range" style={{ left: `${lo * 100}%`, width: `${(hi - lo) * 100}%` }} />
    <i className="base" style={{ left: `${base * 100}%` }} />
    {modulated !== undefined && <i className="now" style={{ left: `${modulated * 100}%` }} />}
  </span>;
}

/** Depth drag: streamed through parameter.live in the host (hear it while dragging, one undo step); committed on release otherwise. */
function DepthSlider({ value, onCommit, disabled, label, live }: {
  value: number; onCommit: (v: number) => void; disabled: boolean; label: string; live?: Record<string, unknown>;
}) {
  const [drag, setDrag] = useState<number | null>(null);
  const v = drag ?? value;
  const ref = useRef<HTMLDivElement>(null);
  const at = (x: number, fine: boolean) => {
    const r = ref.current!.getBoundingClientRect();
    const raw = clamp(((x - r.left) / r.width) * 2 - 1, -1, 1);
    return fine ? Math.round(raw * 100) / 100 : Math.round(raw * 20) / 20;
  };
  const down = (e: React.PointerEvent) => {
    if (disabled || e.button !== 0) return;
    e.preventDefault();
    let last = at(e.clientX, e.shiftKey);
    setDrag(last);
    const gesture = backend.native && live ? new LiveParameterGesture({ method: "modulator.configure", params: live }, {
      send: async (payload) => { const r = await backend.request("parameter.live", payload); if (!r.ok) throw new Error(r.error ?? "调制深度调节失败"); },
      refresh: async () => { await refreshSession(); },
      frame: (cb) => requestAnimationFrame(cb), cancelFrame: (id) => cancelAnimationFrame(id),
    }) : undefined;
    gesture?.update(last);
    const move = (ev: PointerEvent) => { last = at(ev.clientX, ev.shiftKey); setDrag(last); gesture?.update(last); };
    const up = () => {
      window.removeEventListener("pointermove", move); window.removeEventListener("pointerup", up);
      if (gesture) void gesture.finish(last).catch((err) => useStore.getState().toast(err instanceof Error ? err.message : String(err), "error"));
      else if (last !== value) onCommit(last);
      setTimeout(() => setDrag(null), 300);
    };
    window.addEventListener("pointermove", move); window.addEventListener("pointerup", up);
  };
  const left = v < 0 ? (1 + v) / 2 : .5, width = Math.abs(v) / 2;
  return <div className="mod-depth" aria-disabled={disabled || undefined}>
    <div ref={ref} className="mod-depth-track" role="slider" aria-label={label} aria-valuemin={-100} aria-valuemax={100}
      aria-valuenow={Math.round(v * 100)} tabIndex={disabled ? -1 : 0} onPointerDown={down}
      onDoubleClick={() => !disabled && onCommit(0)}
      onKeyDown={(e) => {
        if (disabled) return;
        const step = e.shiftKey ? .01 : .05;
        if (e.key === "ArrowLeft" || e.key === "ArrowDown") { e.preventDefault(); e.stopPropagation(); onCommit(clamp(+(value - step).toFixed(2), -1, 1)); }
        if (e.key === "ArrowRight" || e.key === "ArrowUp") { e.preventDefault(); e.stopPropagation(); onCommit(clamp(+(value + step).toFixed(2), -1, 1)); }
      }}
      title="拖动设置深度 · 双击归零 · Shift 微调">
      <i className="fill" style={{ left: `${left * 100}%`, width: `${width * 100}%` }} />
      <i className="zero" />
    </div>
    <span className={"mod-depth-text" + (v < 0 ? " neg" : "")}>{depthLabel(v)}</span>
  </div>;
}

function TargetPicker({ track, m, macros, add, disabled }: { track: Track; m: Modulator; macros: { id: string; name: string }[];
  add: (t: ModulatorTarget) => void; disabled: boolean }) {
  const ready = leafPlugins(track.plugins).filter((p) => p.ready && !p.error);
  const [device, setDevice] = useState("");
  const [query, setQuery] = useState("");
  const [params, setParams] = useState<Parameter[]>([]);
  const [id, setId] = useState("");
  const macroMode = device === "macro";
  const selected = macroMode ? undefined : ready.find((p) => p.id === device) ?? ready[0];
  useEffect(() => {
    let cancelled = false;
    setParams([]); setId("");
    if (selected) void backend.request<Parameter[]>("plugin.parameters", { instanceId: selected.id }).then((r) => {
      if (!cancelled && r.ok && r.result) setParams(r.result);
    }).catch(() => {});
    return () => { cancelled = true; };
  }, [selected?.id]);
  const used = new Set(m.targets.map(targetKey));
  const q = query.trim().toLowerCase();
  const options = macroMode
    ? macros.filter((x) => !used.has(`macro:${x.id}`) && x.name.toLowerCase().includes(q)).map((x) => ({ id: x.id, name: x.name, note: "", locked: false }))
    : params.filter((p) => p.name.toLowerCase().includes(q) && !used.has(`${selected?.id}:${p.id}`))
        .map((p) => ({ id: p.id, name: p.name, note: p.macroId ? "（由宏控制）" : "", locked: !!p.macroId }));
  const choosable = options.filter((o) => !o.locked);
  const chosen = choosable.find((o) => o.id === id) ?? choosable[0];
  return <div className="mod-picker">
    <I.Plus size={12} />
    <Select className="input" aria-label="目标设备" value={macroMode ? "macro" : selected?.id ?? ""} disabled={disabled || (!ready.length && !macros.length)}
      onChange={(e) => { setDevice(e.target.value); setQuery(""); }}>
      {!ready.length && !macros.length && <option value="">这条轨道没有设备</option>}
      {ready.map((p) => <option key={p.id} value={p.id}>{p.name}</option>)}
      {!!macros.length && <option value="macro">宏控（{macros.length}）</option>}
    </Select>
    <input className="input" aria-label="搜索参数" placeholder="搜索参数" value={query} disabled={disabled}
      onChange={(e) => setQuery(e.target.value)} onKeyDown={(e) => e.stopPropagation()} />
    <Select className="input mod-picker-param" aria-label="目标参数" value={chosen?.id ?? ""} disabled={disabled || !choosable.length}
      onChange={(e) => setId(e.target.value)}>
      {!options.length && <option value="">无匹配参数</option>}
      {options.map((o) => <option key={o.id} value={o.id} disabled={o.locked}>{o.name}{o.note}</option>)}
    </Select>
    <button className="btn small primary" disabled={disabled || !chosen}
      onClick={() => { if (!chosen) return; add(macroMode ? { macroId: chosen.id, depth: .25 } : { instanceId: selected!.id, parameterId: chosen.id, depth: .25 }); setQuery(""); }}>
      连接</button>
    {options.some((o) => o.locked) && <span className="mod-hint">被宏控制的参数请调制对应的宏。</span>}
  </div>;
}
