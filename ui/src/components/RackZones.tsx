import { useState } from "react";
import { createPortal } from "react-dom";
import type { Plugin, RackRange, RackZone, Track } from "../bridge/types";
import { noteName } from "../lib/music";
import { cmd, useStore } from "../store";
import { toggleLane } from "./Arranger";
import { Knob } from "./Controls";
import * as I from "./Icons";

type Axis = "keys" | "velocity" | "selector";
const labels: Record<Axis, string> = { keys: "键区", velocity: "力度区", selector: "选择区" };
const whole = (low = 0): RackRange => ({ low, high: 127, fadeIn: 0, fadeOut: 0 });
const defaults = (): RackZone => ({ keys: whole(), velocity: whole(1), selector: whole(), transpose: 0 });
const integer = (v: number, min: number, max: number) => Number.isInteger(v) && v >= min && v <= max;
const valid = (r: RackRange, min: number) => integer(r.low, min, 127) && integer(r.high, r.low, 127)
  && integer(r.fadeIn, 0, r.high - r.low) && integer(r.fadeOut, 0, r.high - r.low - r.fadeIn);
const safeRange = (r: RackRange, axis: Axis) => valid(r, axis === "velocity" ? 1 : 0) ? r : whole(axis === "velocity" ? 1 : 0);
const description = (axis: Axis, r: RackRange) => axis === "keys"
  ? `${noteName(r.low)}–${noteName(r.high)}` : `${r.low}–${r.high}`;

function ZoneBar({ axis, range, position }: { axis: Axis; range: RackRange; position?: number }) {
  const r = safeRange(range, axis);
  const high = r.high + 1;
  const ticks = axis === "keys" ? [0, 12, 24, 36, 48, 60, 72, 84, 96, 108, 120] : [0, 16, 32, 48, 64, 80, 96, 112, 127];
  return <svg viewBox="0 0 128 22" preserveAspectRatio="none" className="zone-bar" aria-hidden="true">
    {ticks.map((tick) => <line key={tick} x1={tick} x2={tick} y1={0} y2={22} className="zone-tick" />)}
    <polygon points={`${r.low},20 ${r.low + r.fadeIn},3 ${high - r.fadeOut},3 ${high},20`} />
    {axis === "selector" && position !== undefined && <line x1={position + .5} x2={position + .5} y1={0} y2={22} className="zone-playline" />}
  </svg>;
}

function NumberField({ label, value, min, max, update, disabled }: {
  label: string; value: number; min: number; max: number; update: (value: number) => void; disabled?: boolean;
}) {
  return <label>{label}<input aria-label={label} type="number" min={min} max={max} step={1} disabled={disabled}
    value={Number.isFinite(value) ? value : ""} onChange={(e) => update(e.target.valueAsNumber)} /></label>;
}

function RackZoneEditor({ track, rack, initialBranch, close }: {
  track: Track; rack: Plugin; initialBranch?: string; close: () => void;
}) {
  const playing = useStore((s) => !!s.session?.playing);
  const recording = useStore((s) => !!s.session?.recording);
  const revision = useStore((s) => s.session?.revision);
  const [baseRevision, setBaseRevision] = useState(revision);
  const [axis, setAxis] = useState<Axis>("keys");
  const [selected, select] = useState(initialBranch ?? rack.branches?.[0]?.id ?? "");
  const [draft, setDraft] = useState(() => Object.fromEntries((rack.branches ?? []).map((b) => [b.id, b.zone ?? defaults()])));
  const [positionInput, setPositionInput] = useState<number>();
  const [busy, setBusy] = useState(false);
  const branches = rack.branches ?? [];
  const current = branches.find((b) => b.id === selected);
  const zone = current && draft[current.id];
  const position = rack.selector?.position ?? 0;
  const synchronized = baseRevision === revision;
  const canEdit = synchronized && !busy && !track.frozen && !recording && (!playing || !!rack.selector?.param);
  const allValid = Object.values(draft).every((z) => valid(z.keys, 0) && valid(z.velocity, 1)
    && valid(z.selector, 0) && integer(z.transpose, -48, 48));
  const updateRange = (key: keyof RackRange, value: number) => {
    if (zone) setDraft({ ...draft, [selected]: { ...zone, [axis]: { ...zone[axis], [key]: value } } });
  };
  const setPosition = async (value: number) => {
    if (!canEdit || rack.selector?.automated || !integer(value, 0, 127)) return;
    setBusy(true);
    const applied = await cmd("rack.selector_set", { rackId: rack.id, position: value }, baseRevision);
    setBusy(false);
    if (!applied) return;
    setPositionInput(undefined);
    setBaseRevision(useStore.getState().session?.revision);
  };
  const showAutomation = async () => {
    if (!rack.selector?.param && !canEdit) return;
    if (!rack.selector?.param) await setPosition(position);
    const updatedTrack = useStore.getState().session?.tracks.find((t) => t.id === track.id);
    const param = updatedTrack?.plugins.find((p) => p.id === rack.id)?.selector?.param;
    if (updatedTrack && param) { close(); toggleLane(updatedTrack, param); }
  };
  const save = async () => {
    if (!canEdit || !allValid) return;
    setBusy(true);
    const result = await cmd("rack.zones_set", {
      rackId: rack.id, zones: Object.entries(draft).map(([branchId, zone]) => ({ branchId, zone })),
    }, baseRevision);
    setBusy(false);
    if (result) close();
  };
  return <div className="modal-back" onPointerDown={close}>
    <section className="modal rack-zone-dialog" role="dialog" aria-modal="true" aria-label="音源分层分区"
      onPointerDown={(e) => e.stopPropagation()} onKeyDown={(e) => { if (e.key === "Escape") { e.stopPropagation(); close(); } }}>
      <div className="phead"><I.Layers size={14} /><span className="title">{rack.name} · 音源分区</span>
        <button className="btn icon flat" autoFocus title="关闭" onClick={close}><I.X size={14} /></button>
      </div>
      <div className="rack-zone-content">
        <div className="zone-toolbar">
          <div className="zone-tabs" aria-label="分区类型">
            {(Object.keys(labels) as Axis[]).map((key) => <button key={key} className={"btn small" + (axis === key ? " primary" : "")}
              aria-pressed={axis === key} onClick={() => setAxis(key)}>{labels[key]}</button>)}
          </div>
          <div className="zone-position">
            <Knob value={position} min={0} max={127} size={23} disabled={!canEdit || rack.selector?.automated}
              title="链选择位置 · 改变之后弹奏的音符" onCommit={(value) => void setPosition(Math.round(value))} />
            <NumberField label={rack.selector?.automated ? "存储位置" : "链位置"} value={positionInput ?? position} min={0} max={127}
              disabled={!canEdit || rack.selector?.automated} update={setPositionInput} />
            <button className="btn small" disabled={!canEdit || rack.selector?.automated || positionInput === undefined || !integer(positionInput, 0, 127)}
              onClick={() => void setPosition(positionInput!)}>应用</button>
            <button className="btn small" title="在编曲区打开链选择自动化" disabled={busy || (!rack.selector?.param && !canEdit)}
              onClick={() => void showAutomation()}>{rack.selector?.automated ? "查看自动化" : "自动化…"}</button>
          </div>
        </div>
        <div className="zone-scale"><span />
          <div>{(axis === "keys" ? [0, 24, 48, 60, 72, 96, 120] : [0, 32, 64, 96, 127]).map((v) =>
            <span key={v} style={{ left: `${v / 127 * 100}%` }}>{axis === "keys" ? noteName(v) : v}</span>)}</div>
          <span>响应范围</span>
        </div>
        <div className="zone-rows">
          {branches.map((b) => {
            const range = draft[b.id]?.[axis] ?? defaults()[axis];
            return <button key={b.id} className={"zone-row" + (b.id === selected ? " selected" : "")} aria-pressed={b.id === selected}
              onClick={() => select(b.id)}><span title={b.name}>{b.name}</span>
              <ZoneBar axis={axis} range={range} position={rack.selector?.automated ? undefined : position} />
              <span>{valid(range, axis === "velocity" ? 1 : 0) ? description(axis, range) : "范围无效"}</span>
            </button>;
          })}
        </div>
        {current && zone && <div className="zone-fields">
          <strong>{current.name}</strong>
          {(["low", "high", "fadeIn", "fadeOut"] as const).map((key, i) => <NumberField key={key}
            label={["起点", "终点", "左侧渐变", "右侧渐变"][i]} value={zone[axis][key]} min={axis === "velocity" && i < 2 ? 1 : 0}
            max={127} disabled={!canEdit} update={(value) => updateRange(key, value)} />)}
          <NumberField label="移调" value={zone.transpose} min={-48} max={48} disabled={!canEdit}
            update={(transpose) => setDraft({ ...draft, [selected]: { ...zone, transpose } })} />
          <button className="btn small" disabled={!canEdit} onClick={() => setDraft({ ...draft, [selected]: defaults() })}>重置支路</button>
        </div>}
        <div className="zone-footer">
          <span>{busy ? "正在应用…" : !synchronized ? "工程已更新，请重新打开分区编辑器。" : !allValid ? "终点应不小于起点，左右渐变合计须落在范围内。"
            : "渐变按距离降低音符力度。链位置只影响之后弹奏的音符。"}</span>
          <button className="btn primary" disabled={!canEdit || !allValid || !branches.length} onClick={() => void save()}>保存分区</button>
        </div>
      </div>
    </section>
  </div>;
}

export function RackZonesButton({ track, rack, branchId }: { track: Track; rack: Plugin; branchId?: string }) {
  const [open, setOpen] = useState(false);
  return <>
    <button className="btn small flat zone-open" title="编辑键区、力度与链选择" onClick={() => setOpen(true)}>分区…</button>
    {open && createPortal(<RackZoneEditor track={track} rack={rack} initialBranch={branchId} close={() => setOpen(false)} />, document.body)}
  </>;
}
