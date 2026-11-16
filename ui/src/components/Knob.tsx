// Knob and the shared wheel/drag gesture logic used by every continuous control.
// Kept in its own module with light dependencies so device panels can import it.
import { useEffect, useRef, useState } from "react";
import { midiProps } from "../lib/midiMapping";
import { dragPointer } from "../lib/canvas";
import { backend, refreshSession, useStore } from "../store";
import { LiveParameterGesture, type LiveTarget } from "../lib/liveParameter";

/** Keep a touched control independent of incoming state until its gesture settles. */
export function useLocalValue(value: number) {
  const [local, setLocal] = useState<number | null>(null);
  return [local ?? value, setLocal] as const;
}

export type CommitValue = (value: number) => void | Promise<unknown>;
type WheelOptions = {
  onCommit: CommitValue;
  onChange?: (value: number) => void;
  live?: LiveTarget;
  adjust: (value: number, steps: number, fine: boolean) => number;
  disabled?: boolean;
};

export function useWheelValue(value: number, options: WheelOptions) {
  const [v, setLocal] = useLocalValue(value);
  const ref = useRef<HTMLDivElement>(null);
  const latest = useRef({ value, ...options });
  latest.current = { value, ...options };
  const state = useRef<{
    timer?: number; dragging?: boolean; last: number; generation: number;
    gesture?: LiveParameterGesture; commit?: CommitValue; projectPath?: string; boundary?: Promise<void>;
  }>({ last: value, generation: 0 });
  const mounted = useRef(true);
  const finishRef = useRef<(cancel?: boolean) => Promise<void>>();
  const projectPath = useStore((store) => store.session?.projectPath);

  const begin = () => {
    const current = state.current;
    clearTimeout(current.timer);
    if (current.commit) return;
    const control = latest.current;
    current.generation++;
    if (!current.boundary) current.last = control.value;
    current.commit = control.onCommit;
    current.projectPath = useStore.getState().session?.projectPath;
    const boundary = current.boundary;
    if (control.live && backend.native) current.gesture = new LiveParameterGesture(control.live, {
      send: async (params) => {
        await boundary?.catch(() => {});
        const response = await backend.request("parameter.live", params);
        if (!response.ok) throw new Error(response.error ?? "参数调节失败");
      },
      refresh: async () => { await refreshSession(); await control.live?.onSettled?.(); },
      frame: (callback) => requestAnimationFrame(callback),
      cancelFrame: (id) => cancelAnimationFrame(id),
    });
  };
  const change = (next: number) => {
    begin();
    state.current.last = next;
    setLocal(next);
    latest.current.onChange?.(next);
    state.current.gesture?.update(next);
  };
  const finish = async (cancel = false) => {
    const current = state.current;
    if (!current.commit) return;
    clearTimeout(current.timer);
    current.timer = undefined;
    current.dragging = false;
    const { gesture, commit, last, generation, projectPath } = current;
    current.gesture = undefined;
    current.commit = undefined;
    const boundary = (async () => {
      if (gesture) await gesture.finish(last, cancel);
      else if (!cancel && useStore.getState().session?.projectPath === projectPath) await commit(last);
    })();
    current.boundary = boundary;
    try {
      await boundary;
    } catch (error) {
      useStore.getState().toast(String(error), "error");
    } finally {
      if (current.boundary === boundary) current.boundary = undefined;
      if (mounted.current && current.generation === generation && !current.commit) setLocal(null);
    }
  };
  finishRef.current = finish;

  useEffect(() => {
    mounted.current = true;
    const el = ref.current!;
    const onWheel = (event: WheelEvent) => {
      const control = latest.current;
      const current = state.current;
      const unit = event.deltaMode === 1 ? 3 : event.deltaMode === 2 ? 1 : 100;
      const delta = event.shiftKey && !event.deltaY ? event.deltaX : event.deltaY;
      const steps = Math.max(-4, Math.min(4, -delta / unit));
      if (control.disabled || current.dragging || event.ctrlKey || !Number.isFinite(steps) || !steps
        || Math.abs(event.deltaX) > Math.abs(delta)) return;
      event.preventDefault();
      event.stopPropagation();
      const before = current.commit || current.boundary ? current.last : control.value;
      const next = control.adjust(before, steps, event.shiftKey);
      if (next === before) return;
      change(next);
      clearTimeout(current.timer);
      current.timer = window.setTimeout(() => { void finishRef.current?.(); }, 120);
    };
    const onBlur = () => { if (state.current.commit) void finishRef.current?.(true); };
    el.addEventListener("wheel", onWheel, { passive: false });
    window.addEventListener("blur", onBlur);
    return () => {
      mounted.current = false;
      if (state.current.commit) void finishRef.current?.(true);
      el.removeEventListener("wheel", onWheel);
      window.removeEventListener("blur", onBlur);
    };
  }, [projectPath]);

  const beginDrag = () => { begin(); state.current.dragging = true; };
  const endDrag = (last: number) => { state.current.last = last; void finish(); };
  const cancelDrag = () => { void finish(true); };
  const reset = (next: number) => { change(next); void finish(); };
  const dragChange = (next: number) => { if (state.current.dragging) change(next); };
  return { v, dragChange, ref, beginDrag, endDrag, cancelDrag, reset };
}

export function Knob({ value, min, max, onCommit, onChange, live, automated, size = 30, bipolar, title, color, disabled, defaultValue, center, modulated }: {
  value: number; min: number; max: number; onCommit: CommitValue; onChange?: (v: number) => void; live?: LiveTarget; automated?: boolean; size?: number; bipolar?: boolean; title?: string; color?: string; disabled?: boolean;
  /** Value restored on double-click; defaults to 0 for bipolar knobs and the minimum otherwise. */
  defaultValue?: number;
  /** Where a bipolar arc starts, in the knob's own value range; defaults to 0. */
  center?: number;
  /** Live modulated value (same range as value): drawn as a modulation arc + dot from the knob's own value. */
  modulated?: number;
}) {
  const { v, dragChange, ref, beginDrag, endDrag, cancelDrag, reset } = useWheelValue(value, {
    onCommit, onChange, live, disabled,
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
  const start = bipolar ? (center === undefined ? 0 : a0 + (center - min) / (max - min) * (a1 - a0)) : a0;
  const down = (e: React.PointerEvent) => {
    if (disabled || e.button !== 0) return;
    const n0 = norm;
    let last = v;
    beginDrag();
    dragPointer(e, (_dx, dy, ev) => {
      const n = Math.max(0, Math.min(1, n0 - dy / (ev.shiftKey ? 600 : 150)));
      last = min + n * (max - min);
      dragChange(last);
    }, () => endDrag(last), cancelDrag);
  };
  const [hx, hy] = pt(ang, r - 6);
  const [ix, iy] = pt(ang, r - 12);
  return (
    <div {...midiProps(disabled ? undefined : live)} className={"knob" + (automated ? " automated" : "")} data-automated={automated || undefined} ref={ref} style={{ width: size, height: size }} aria-disabled={disabled} onPointerDown={down}
      title={(automated ? "该参数有自动化 · 松手后跟随曲线 · " : "") + (disabled ? title ?? "" : (title ? title + " · " : "") + "滚轮调节 · Shift 微调")}
      onDoubleClick={() => { if (!disabled) reset(defaultValue ?? (bipolar ? 0 : min)); }}>
      {automated && <span className="automation-indicator" aria-label="该参数有自动化">A</span>}
      <svg width={size} height={size}>
        <path d={arc(a0, a1)} stroke="var(--inset)" strokeWidth={3} fill="none" strokeLinecap="round" />
        {Math.abs(ang - start) > 0.5 && <path d={arc(Math.min(start, ang), Math.max(start, ang))} stroke={color ?? "var(--accent)"} strokeWidth={3} fill="none" strokeLinecap="round" />}
        {modulated !== undefined && (() => {
          const mod = a0 + Math.max(0, Math.min(1, (modulated - min) / (max - min))) * (a1 - a0);
          const [mx, my] = pt(mod);
          return <g className="knob-mod">
            {Math.abs(mod - ang) > 0.5 && <path d={arc(Math.min(mod, ang), Math.max(mod, ang))} stroke="var(--mod)" strokeWidth={3} fill="none" strokeLinecap="round" opacity={0.85} />}
            <circle cx={mx} cy={my} r={2.2} fill="var(--mod)" stroke="var(--panel)" strokeWidth={1} />
          </g>;
        })()}
        <circle cx={c} cy={c} r={r - 5} fill="var(--raised)" />
        <line x1={ix} y1={iy} x2={hx} y2={hy} stroke="var(--text)" strokeWidth={2} strokeLinecap="round" />
      </svg>
    </div>
  );
}
