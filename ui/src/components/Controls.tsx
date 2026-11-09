import { useEffect, useRef, useState } from "react";
import { dragPointer, useCanvas } from "../lib/canvas";
import type { Session } from "../bridge/types";
import { dbToFaderPos, faderPosToDb, formatBBT } from "../lib/music";
import { getMeters, transportRef, useStore } from "../store";

/** Previews locally while dragging and commits once on release. */
function useLocalValue(value: number) {
  const [local, setLocal] = useState<number | null>(null);
  return [local ?? value, setLocal] as const;
}

type CommitValue = (value: number) => void | Promise<unknown>;
type WheelOptions = {
  onCommit: CommitValue;
  onChange?: (value: number) => void;
  adjust: (value: number, steps: number, fine: boolean) => number;
  disabled?: boolean;
};

function useWheelValue(value: number, options: WheelOptions) {
  const [v, setLocal] = useLocalValue(value);
  const ref = useRef<HTMLDivElement>(null);
  const latest = useRef({ value, ...options });
  latest.current = { value, ...options };
  const dragging = useRef(false);
  const wheel = useRef<{
    timer?: number;
    queued?: { value: number; projectPath: string | undefined; commit: CommitValue };
    committing?: { value: number; projectPath: string | undefined };
  }>({});

  const clearWheel = () => {
    clearTimeout(wheel.current.timer);
    wheel.current.timer = undefined;
    wheel.current.queued = undefined;
  };

  useEffect(() => {
    const el = ref.current!;
    const state = wheel.current;
    let mounted = true;
    const flush = async () => {
      if (state.committing !== undefined || !state.queued) return;
      const { value, projectPath, commit } = state.queued;
      state.queued = undefined;
      if (!latest.current.disabled && useStore.getState().session?.projectPath === projectPath) {
        state.committing = { value, projectPath };
        try { await commit(value); }
        finally { state.committing = undefined; }
      }
      if (!mounted || dragging.current) return;
      if (!state.queued) setLocal(null);
      else if (state.timer === undefined) void flush();
    };
    const onWheel = (event: WheelEvent) => {
      const control = latest.current;
      const unit = event.deltaMode === 1 ? 3 : event.deltaMode === 2 ? 1 : 100;
      const delta = event.shiftKey && !event.deltaY ? event.deltaX : event.deltaY;
      const steps = Math.max(-4, Math.min(4, -delta / unit));
      if (control.disabled || dragging.current || event.ctrlKey || !Number.isFinite(steps) || !steps
        || Math.abs(event.deltaX) > Math.abs(delta)) return;
      event.preventDefault();
      event.stopPropagation();
      const projectPath = useStore.getState().session?.projectPath;
      const queued = state.queued?.projectPath === projectPath ? state.queued?.value : undefined;
      const committing = state.committing?.projectPath === projectPath ? state.committing?.value : undefined;
      const before = queued ?? committing ?? control.value;
      const next = control.adjust(before, steps, event.shiftKey);
      if (next === before) return;
      state.queued = { value: next, projectPath, commit: control.onCommit };
      setLocal(next);
      control.onChange?.(next);
      clearTimeout(state.timer);
      state.timer = window.setTimeout(() => { state.timer = undefined; void flush(); }, 120);
    };
    el.addEventListener("wheel", onWheel, { passive: false });
    return () => {
      mounted = false;
      clearWheel();
      el.removeEventListener("wheel", onWheel);
    };
  }, [setLocal]);

  const beginDrag = () => { clearWheel(); dragging.current = true; };
  const endDrag = () => { dragging.current = false; setLocal(null); };
  const reset = (value: number) => {
    clearWheel();
    setLocal(null);
    void options.onCommit(value);
  };
  return { v, setLocal, ref, beginDrag, endDrag, reset };
}

export function Fader({ db, onCommit, scale = true }: { db: number; onCommit: CommitValue; scale?: boolean }) {
  const { v, setLocal, ref, beginDrag, endDrag, reset } = useWheelValue(db, {
    onCommit,
    adjust: (value, steps, fine) => {
      // The fader's bottom represents silence. The first step up enters its usable range.
      const next = Math.max(-60, value) + steps * (fine ? 0.1 : 1);
      return next <= -60 ? -100 : Math.min(Math.max(6, value), Number(next.toFixed(3)));
    },
  });
  const pos = dbToFaderPos(v);
  const down = (e: React.PointerEvent) => {
    if (e.button !== 0) return;
    const h = Math.max(1, ref.current!.clientHeight - 14);
    const p0 = pos;
    let last = v;
    beginDrag();
    dragPointer(e, (_dx, dy, ev) => {
      const p = Math.max(0, Math.min(1, p0 - (dy * (ev.shiftKey ? 0.15 : 1)) / h));
      last = Math.round(faderPosToDb(p) * 10) / 10;
      setLocal(last);
    }, () => { void onCommit(last); endDrag(); }, endDrag);
  };
  const ticks: [number, string][] = [[6, "+6"], [0, "0"], [-6, "6"], [-12, "12"], [-24, "24"], [-48, "48"]];
  const at = (p: number) => `calc(7px + ${p} * (100% - 14px))`;
  return (
    <div className="fader" ref={ref} onPointerDown={down} onDoubleClick={() => reset(0)} title="音量推子 · 拖动或滚轮调节 · Shift 微调 · 双击回到 0 dB">
      {scale && ticks.map(([t, l]) => <div key={t} className="tick" style={{ bottom: at(dbToFaderPos(t)) }}><b>{l}</b></div>)}
      <div className="track" />
      <div className="cap" style={{ bottom: at(pos) }} />
    </div>
  );
}

export function Knob({ value, min, max, onCommit, onChange, size = 30, bipolar, title, color, disabled }: {
  value: number; min: number; max: number; onCommit: CommitValue; onChange?: (v: number) => void; size?: number; bipolar?: boolean; title?: string; color?: string; disabled?: boolean;
}) {
  const { v, setLocal, ref, beginDrag, endDrag, reset } = useWheelValue(value, {
    onCommit, onChange, disabled,
    adjust: (current, steps, fine) => Math.max(min, Math.min(max, current + steps * (max - min) * (fine ? 0.01 : 0.02))),
  });
  const norm = (v - min) / (max - min);
  const a0 = -140, a1 = 140;
  const ang = a0 + norm * (a1 - a0);
  const c = size / 2;
  const r = c - 2;
  const pt = (deg: number, rr = r) => {
    const rad = ((deg - 90) * Math.PI) / 180;
    return [c + rr * Math.cos(rad), c + rr * Math.sin(rad)];
  };
  const arc = (from: number, to: number) => {
    const [x0, y0] = pt(from), [x1, y1] = pt(to);
    return `M ${x0} ${y0} A ${r} ${r} 0 ${Math.abs(to - from) > 180 ? 1 : 0} 1 ${x1} ${y1}`;
  };
  const start = bipolar ? 0 : a0;
  const down = (e: React.PointerEvent) => {
    if (disabled || e.button !== 0) return;
    const n0 = norm;
    let last = v;
    beginDrag();
    dragPointer(e, (_dx, dy, ev) => {
      const n = Math.max(0, Math.min(1, n0 - dy / (ev.shiftKey ? 600 : 150)));
      last = min + n * (max - min);
      setLocal(last);
      onChange?.(last);
    }, () => { void onCommit(last); endDrag(); }, endDrag);
  };
  const [hx, hy] = pt(ang, r - 6);
  const [ix, iy] = pt(ang, r - 12);
  return (
    <div className="knob" ref={ref} style={{ width: size, height: size }} aria-disabled={disabled} onPointerDown={down}
      title={disabled ? title : (title ? title + " · " : "") + "滚轮调节 · Shift 微调"}
      onDoubleClick={() => { if (!disabled) reset(bipolar ? 0 : min); }}>
      <svg width={size} height={size}>
        <path d={arc(a0, a1)} stroke="var(--inset)" strokeWidth={3} fill="none" strokeLinecap="round" />
        {Math.abs(ang - start) > 0.5 && <path d={arc(Math.min(start, ang), Math.max(start, ang))} stroke={color ?? "var(--accent)"} strokeWidth={3} fill="none" strokeLinecap="round" />}
        <circle cx={c} cy={c} r={r - 5} fill="var(--raised)" />
        <line x1={ix} y1={iy} x2={hx} y2={hy} stroke="var(--text)" strokeWidth={2} strokeLinecap="round" />
      </svg>
    </div>
  );
}

export function HSlider({ value, min, max, onCommit, bipolar }: { value: number; min: number; max: number; onCommit: (v: number) => void; bipolar?: boolean }) {
  const [v, setLocal] = useLocalValue(value);
  const ref = useRef<HTMLDivElement>(null);
  const n = (v - min) / (max - min);
  const z = bipolar ? (0 - min) / (max - min) : 0;
  const down = (e: React.PointerEvent) => {
    const rect = ref.current!.getBoundingClientRect();
    const at = (x: number) => min + Math.max(0, Math.min(1, (x - rect.left) / rect.width)) * (max - min);
    let last = at(e.clientX);
    setLocal(last);
    dragPointer(e, (_dx, _dy, ev) => { last = at(ev.clientX); setLocal(last); }, () => { onCommit(last); setLocal(null); });
  };
  return (
    <div className="hslider" ref={ref} onPointerDown={down} onDoubleClick={() => onCommit(bipolar ? 0 : 0)}>
      <div className="rail" />
      <div className="fill" style={{ left: `${Math.min(n, z) * 100}%`, width: `${Math.abs(n - z) * 100}%` }} />
      <div className="thumb" style={{ left: `${n * 100}%` }} />
    </div>
  );
}

const meterDb = (g: number) => (g > 0 ? 20 * Math.log10(g) : -100);
const meterPos = (db: number) => Math.max(0, Math.min(1, (db + 60) / 66));

/** Hold state shared so the numeric peak readout and the meter agree. */
const peakHolds = new Map<string, { v: number; at: number; max: number }>();
export function resetPeak(id: string) { peakHolds.delete(id); }
export function usePeak(id: string) {
  const [db, setDb] = useState(-100);
  useEffect(() => {
    const t = setInterval(() => setDb(meterDb(peakHolds.get(id)?.max ?? 0)), 250);
    return () => clearInterval(t);
  }, [id]);
  return db;
}

/** Segmented stereo LED meter fed by the 30 Hz meter stream, with peak hold. */
export function Meter({ trackId, width = 10 }: { trackId: string | "master"; width?: number }) {
  const hold = useRef<[number, number, number]>([0, 0, 0]);
  const ref = useCanvas((ctx, w, h) => {
    const m = getMeters();
    const v = trackId === "master" ? m.master : m.tracks[trackId] ?? [0, 0];
    const now = performance.now();
    const H = hold.current;
    for (let c = 0; c < 2; c++) if (v[c] >= H[c]) { H[c] = v[c]; H[2] = now; }
    if (now - H[2] > 1400) { H[0] *= 0.94; H[1] *= 0.94; }
    const ph = peakHolds.get(trackId) ?? { v: 0, at: 0, max: 0 };
    ph.max = Math.max(ph.max, v[0], v[1]);
    peakHolds.set(trackId, ph);
    const cw = Math.floor((w - 1) / 2);
    const seg = 3, gap = 1;
    for (let c = 0; c < 2; c++) {
      const x = c * (cw + 1);
      const lit = meterPos(meterDb(v[c])) * h;
      for (let y = h; y > 0; y -= seg + gap) {
        const p = 1 - y / h;
        const on = h - y < lit;
        const col = p > 0.91 ? [255, 74, 74] : p > 0.78 ? [242, 201, 76] : [79, 212, 94];
        ctx.fillStyle = on ? `rgb(${col.join(",")})` : `rgba(${col.join(",")},0.09)`;
        ctx.fillRect(x, y - seg, cw, seg);
      }
      const hy = h - meterPos(meterDb(H[c])) * h;
      if (H[c] > 0.001) { ctx.fillStyle = H[c] > 1 ? "#ff4a4a" : "#e8ebee"; ctx.fillRect(x, hy, cw, 2); }
    }
  }, { pauseOffscreen: true });
  return <div className="meter" style={{ width }}><canvas ref={ref} /></div>;
}

/** Inline-editable text. Double-click to edit. */
export function EditableText({ value, onCommit, className }: { value: string; onCommit: (v: string) => void; className?: string }) {
  const [editing, setEditing] = useState(false);
  const [text, setText] = useState(value);
  const input = useRef<HTMLInputElement>(null);
  useEffect(() => { if (editing) { setText(value); setTimeout(() => input.current?.select(), 0); } }, [editing, value]);
  if (!editing) return <span className={className} onDoubleClick={() => setEditing(true)} title="双击重命名">{value}</span>;
  const done = (save: boolean) => { setEditing(false); if (save && text.trim() && text !== value) onCommit(text.trim()); };
  return (
    <input ref={input} className="input" style={{ height: 20, padding: "0 5px", width: "100%" }} value={text}
      onChange={(e) => setText(e.target.value)} onBlur={() => done(true)}
      onKeyDown={(e) => { e.stopPropagation(); if (e.key === "Enter") done(true); if (e.key === "Escape") done(false); }} />
  );
}

export function BeatField({ label, value, setValue, session, locked }: {
  label: string; value: string; setValue: (value: string) => void; session: Session; locked: boolean;
}) {
  return <label className="stem-field">
    {label}
    <div className="map-beat-input">
      <input className="input" type="number" min={0} max={1000000} step="any" required value={value}
        onChange={(e) => setValue(e.target.value)} disabled={locked} />
      <button className="btn small" type="button" title="使用当前播放头位置" disabled={locked}
        onClick={() => setValue(String(Number(transportRef.current.positionBeats.toFixed(9))))}>播放头</button>
    </div>
    <span className="label">{value && Number(value) >= 0 ? formatBBT(Number(value), session) : "小节 · 拍 · 十六分"}</span>
  </label>;
}
