// Follow action editor for one scene cell or one scene row (Ableton 11 model):
// "after this long → A or B, with this chance". Opens beside the cell; every
// change is applied immediately, including while the scene is playing.
import { useEffect, useLayoutEffect, useRef, useState, type CSSProperties, type KeyboardEvent, type PointerEvent } from "react";
import { createPortal } from "react-dom";
import type { CellFollowAction, FollowActionType, FollowQuantize, Scene, SceneFollowAction } from "../bridge/types";
import { DEFAULT_CELL_FOLLOW, DEFAULT_SCENE_FOLLOW, FOLLOW_ACTIONS, FOLLOW_QUANTIZE, SCENE_ACTIONS, actionInfo, cellFollowBeats, followSummary } from "../lib/follow";
import { cmd, useStore } from "../store";
import "./follow.css";
import { Select } from "./Select";

export type FollowTarget = { sceneId: string; trackId?: string; anchor: DOMRect };

export function FollowEditor({ target, onClose }: { target: FollowTarget; onClose: () => void }) {
  const scenes = useStore((s) => s.session?.scenes ?? []);
  const seed = useStore((s) => s.session?.sceneFollowSeed ?? 0);
  const recording = useStore((s) => s.transport.recording);
  const trackName = useStore((s) => s.session?.tracks.find((t) => t.id === target.trackId)?.name);
  const ref = useRef<HTMLDivElement>(null);
  const [pos, setPos] = useState({ left: target.anchor.right + 6, top: target.anchor.top });
  const scene = scenes.find((row) => row.id === target.sceneId);
  const cell = target.trackId ? scene?.cells.find((c) => c.trackId === target.trackId) : undefined;
  const gone = !scene || (!!target.trackId && !cell);

  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    const w = el.offsetWidth, h = el.offsetHeight, a = target.anchor;
    const left = a.right + 6 + w <= innerWidth - 8 ? a.right + 6 : Math.max(8, a.left - 6 - w);
    setPos({ left, top: Math.max(8, Math.min(a.top - 8, innerHeight - h - 8)) });
  }, [target.anchor, gone]);
  useEffect(() => {
    const down = (e: globalThis.PointerEvent) => {
      const t = e.target as Element;
      // Badges toggle the editor themselves (and switch it to another cell).
      if (!ref.current?.contains(t) && !t.closest?.(".menu, .fa-badge")) onClose();
    };
    const key = (e: globalThis.KeyboardEvent) => { if (e.key === "Escape") { e.stopPropagation(); onClose(); } };
    addEventListener("pointerdown", down, true);
    addEventListener("keydown", key, true);
    return () => { removeEventListener("pointerdown", down, true); removeEventListener("keydown", key, true); };
  }, [onClose]);
  useEffect(() => { if (gone) onClose(); }, [gone, onClose]);
  if (gone) return null;

  const isCell = !!cell;
  const follow: CellFollowAction | SceneFollowAction = isCell ? cell.follow ?? DEFAULT_CELL_FOLLOW : scene.follow ?? DEFAULT_SCENE_FOLLOW;
  const clipBeats = cell?.clip.lengthBeats ?? 4;
  const names = scenes.map((row) => row.name);
  const set = (p: Record<string, unknown>) => cmd("scene.follow_set", { sceneId: scene.id, ...(isCell ? { trackId: target.trackId } : {}), ...p });
  const enabled = follow.actionA !== "none" || follow.actionB !== "none";
  const actions = isCell ? FOLLOW_ACTIONS : SCENE_ACTIONS;
  const title = isCell ? (cell.clip.name + (trackName ? " · " + trackName : "")) : scene.name;

  return createPortal(
    <div className="fa-pop" ref={ref} role="dialog" aria-label={"后续动作 · " + title} style={{ left: pos.left, top: pos.top }}
      onContextMenu={(e) => e.preventDefault()}>
      <header className="fa-head">
        <div className="fa-title">
          <strong>{isCell ? "片段后续动作" : "场景后续动作"}</strong>
          <span title={title}>{title}</span>
        </div>
        <button type="button" role="switch" aria-checked={enabled} className={"fa-switch" + (enabled ? " on" : "")}
          disabled={recording} title={enabled ? "关闭后续动作" : "开启：播放完后自动切到下一个"}
          onClick={() => set(enabled ? { actionA: "none", actionB: "none" } : { actionA: "next", chanceA: 1 })}><i /></button>
      </header>

      <section className={"fa-body" + (enabled ? "" : " idle")}>
        <div className="fa-label">何时</div>
        {isCell ? <CellTime follow={follow as CellFollowAction} clipBeats={clipBeats} set={set} disabled={recording} />
          : <div className="fa-row">
            <Stepper value={(follow as SceneFollowAction).bars} min={1} max={1024} unit="小节" label="小节数" disabled={recording}
              onCommit={(bars) => set({ bars })} />
            <span className="fa-hint">从场景启动算起</span>
          </div>}
        <div className="fa-row">
          <span className="fa-sub">切换对齐</span>
          <div className="fa-seg" role="radiogroup" aria-label="切换对齐">
            {FOLLOW_QUANTIZE.map((q) => <button type="button" key={q.value} role="radio" aria-checked={follow.quantize === q.value}
              disabled={recording} onClick={() => set({ quantize: q.value satisfies FollowQuantize })}>{q.label}</button>)}
          </div>
        </div>

        <div className="fa-label">然后</div>
        <Branch name="A" value={follow.actionA} jump={follow.jumpIndexA} actions={actions} scenes={scenes} disabled={recording}
          onAction={(actionA) => set({ actionA })} onJump={(jumpIndexA) => set({ jumpIndexA })} />
        <ChanceSplit chanceA={follow.chanceA} disabled={recording || follow.actionB === "none" && follow.actionA === "none"}
          onCommit={(chanceA) => set({ chanceA })} />
        <Branch name="B" value={follow.actionB} jump={follow.jumpIndexB} actions={actions} scenes={scenes} disabled={recording}
          onAction={(actionB) => set({ actionB, ...(follow.actionB === "none" && follow.chanceA >= 0.995 ? { chanceA: 0.5 } : {}) })}
          onJump={(jumpIndexB) => set({ jumpIndexB })} />
      </section>

      <p className="fa-summary" aria-live="polite">{followSummary(follow, isCell ? "cell" : "scene", clipBeats, names)}</p>

      <footer className="fa-foot">
        <span title="同一种子、同一起点，每次播放和导出都走同样的随机路线">随机种子 <code>{seed}</code></span>
        <button type="button" className="btn flat small" disabled={recording} onClick={() => cmd("scene.follow_seed", { reroll: true })}
          title="换一条随机路线（影响整个工程的后续动作）">换一个</button>
        <span className="fa-fill" />
        <button type="button" className="btn flat small" disabled={recording || !enabled}
          onClick={() => set({ actionA: "none", actionB: "none", chanceA: 1, ...(isCell ? { linked: true, loops: 1 } : { bars: 1 }), quantize: "none" })}>重置</button>
      </footer>
    </div>,
    document.body,
  );
}

function CellTime({ follow, clipBeats, set, disabled }: {
  follow: CellFollowAction; clipBeats: number; set: (p: Record<string, unknown>) => void; disabled: boolean;
}) {
  const total = cellFollowBeats(follow, clipBeats);
  return <>
    <div className="fa-row">
      <div className="fa-seg" role="radiogroup" aria-label="每次时长">
        <button type="button" role="radio" aria-checked={follow.linked} disabled={disabled}
          title="跟随片段长度（片段改长短时自动跟着变）" onClick={() => set({ linked: true })}>片段长度</button>
        <button type="button" role="radio" aria-checked={!follow.linked} disabled={disabled}
          title="自定拍数，可以比片段短（提前切走）或长" onClick={() => set({ linked: false, followBeats: follow.linked ? clipBeats : follow.followBeats })}>自定</button>
      </div>
      {follow.linked ? <span className="fa-chip-value" title="片段长度">{fmt(clipBeats)} 拍</span>
        : <Stepper value={follow.followBeats} min={0.25} max={4096} step={1} fine={0.25} unit="拍" label="每次拍数" disabled={disabled}
          onCommit={(followBeats) => set({ followBeats })} />}
    </div>
    <div className="fa-row">
      <span className="fa-sub">播放</span>
      <Stepper value={follow.loops} min={1} max={1024} unit="次" label="播放次数" disabled={disabled} onCommit={(loops) => set({ loops })} />
      <span className="fa-hint">共 {fmt(total)} 拍</span>
    </div>
  </>;
}

const fmt = (v: number) => Number.isInteger(v) ? String(v) : v.toFixed(2).replace(/0+$/, "").replace(/\.$/, "");

function Branch({ name, value, jump, actions, scenes, disabled, onAction, onJump }: {
  name: "A" | "B"; value: FollowActionType; jump: number; actions: typeof FOLLOW_ACTIONS; scenes: Scene[]; disabled: boolean;
  onAction: (v: FollowActionType) => void; onJump: (v: number) => void;
}) {
  const info = actionInfo(value);
  return <div className={"fa-branch fa-" + name.toLowerCase() + (value === "none" ? " none" : "")}>
    <span className="fa-tag">{name}</span>
    <span className="fa-glyph" aria-hidden>{info.glyph || "·"}</span>
    <Select className="input" aria-label={"动作 " + name} value={value} disabled={disabled}
      title={actions.find((a) => a.value === value)?.note} onChange={(e) => onAction(e.target.value as FollowActionType)}>
      {actions.map((a) => <option key={a.value} value={a.value} title={a.note}>{a.label}</option>)}
    </Select>
    {value === "jump" && <Select className="input fa-jump" aria-label={"跳转目标 " + name} value={Math.min(jump, Math.max(0, scenes.length - 1))}
      disabled={disabled} onChange={(e) => onJump(Number(e.target.value))}>
      {scenes.map((row, i) => <option key={row.id} value={i}>{i + 1} · {row.name}</option>)}
    </Select>}
  </div>;
}

/** One bar split between A (left) and B (right), like a crossfader. Drag, click or use the arrow keys. */
function ChanceSplit({ chanceA, disabled, onCommit }: { chanceA: number; disabled: boolean; onCommit: (v: number) => void }) {
  const [draft, setDraft] = useState<number | null>(null);
  const value = draft ?? chanceA;
  const a = Math.round(value * 100);
  const at = (e: PointerEvent<HTMLDivElement>) => {
    const r = e.currentTarget.getBoundingClientRect();
    return Math.round(Math.max(0, Math.min(1, (e.clientX - r.left) / r.width)) * 100) / 100;
  };
  const down = (e: PointerEvent<HTMLDivElement>) => {
    if (disabled || e.button !== 0) return;
    e.currentTarget.setPointerCapture(e.pointerId);
    setDraft(at(e));
  };
  const up = (e: PointerEvent<HTMLDivElement>) => {
    if (draft === null) return;
    const next = at(e);
    setDraft(null);
    if (Math.abs(next - chanceA) > 0.004) onCommit(next);
  };
  const key = (e: KeyboardEvent<HTMLDivElement>) => {
    const step = e.shiftKey ? 0.1 : 0.01;
    const next = e.key === "ArrowRight" || e.key === "ArrowUp" ? value + step : e.key === "ArrowLeft" || e.key === "ArrowDown" ? value - step
      : e.key === "Home" ? 0 : e.key === "End" ? 1 : null;
    if (next === null || disabled) return;
    e.preventDefault();
    onCommit(Math.round(Math.max(0, Math.min(1, next)) * 100) / 100);
  };
  return <div className={"fa-split" + (disabled ? " disabled" : "")} role="slider" tabIndex={disabled ? -1 : 0}
    aria-label="A 的几率" aria-valuemin={0} aria-valuemax={100} aria-valuenow={a} aria-valuetext={`A ${a}%，B ${100 - a}%`}
    title="拖动分配 A 与 B 的几率 · 双击各一半 · 方向键微调（Shift 10%）"
    style={{ "--a": a + "%" } as CSSProperties}
    onPointerDown={down} onPointerMove={(e) => { if (draft !== null) setDraft(at(e)); }} onPointerUp={up}
    onPointerCancel={() => setDraft(null)} onDoubleClick={() => !disabled && onCommit(0.5)} onKeyDown={key}>
    <span className="fa-split-a">{a > 12 && `A ${a}%`}</span>
    <span className="fa-split-b">{100 - a > 12 && `B ${100 - a}%`}</span>
    <i className="fa-split-thumb" />
  </div>;
}

function Stepper({ value, min, max, step = 1, fine, unit, label, disabled, onCommit }: {
  value: number; min: number; max: number; step?: number; fine?: number; unit: string; label: string; disabled: boolean;
  onCommit: (v: number) => void;
}) {
  const [text, setText] = useState<string | null>(null);
  const clamp = (v: number) => Math.max(min, Math.min(max, v));
  const commit = (v: number) => { const next = clamp(fine ? Math.round(v / fine) * fine : Math.round(v)); if (next !== value) onCommit(next); };
  const nudge = (dir: number, small: boolean) => commit(value + dir * (small && fine ? fine : step));
  return <div className="fa-stepper">
    <button type="button" aria-label={label + " 减少"} disabled={disabled || value <= min} onClick={(e) => nudge(-1, e.shiftKey)}>−</button>
    <input className="input" aria-label={label} inputMode="decimal" disabled={disabled}
      value={text ?? fmt(value)} onFocus={(e) => e.currentTarget.select()}
      onChange={(e) => setText(e.target.value)}
      onBlur={() => { if (text !== null) { const v = Number(text); setText(null); if (Number.isFinite(v)) commit(v); } }}
      onKeyDown={(e) => {
        e.stopPropagation();
        if (e.key === "Enter") e.currentTarget.blur();
        if (e.key === "Escape") { setText(null); e.currentTarget.blur(); }
        if (e.key === "ArrowUp" || e.key === "ArrowDown") { e.preventDefault(); nudge(e.key === "ArrowUp" ? 1 : -1, e.shiftKey); }
      }}
      onWheel={(e) => { if (!disabled && document.activeElement === e.currentTarget) nudge(e.deltaY < 0 ? 1 : -1, e.shiftKey); }} />
    <button type="button" aria-label={label + " 增加"} disabled={disabled || value >= max} onClick={(e) => nudge(1, e.shiftKey)}>+</button>
    <span className="fa-unit">{unit}</span>
  </div>;
}
