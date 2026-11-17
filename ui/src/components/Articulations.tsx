import { useRef, useState, type MouseEvent, type WheelEvent } from "react";
import { createPortal } from "react-dom";
import type { ArticulationKind, ArticulationSlot, Clip, Track } from "../bridge/types";
import { noteName } from "../lib/music";
import { cmd, useStore } from "../store";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import { Select } from "./Select";

const kindNames: Record<ArticulationKind, string> = { key: "键位切换", cc: "MIDI CC", program: "音色编号" };
const integer = (v: number, low: number, high: number) => Number.isInteger(v) && v >= low && v <= high;

type DraftSlot = Omit<ArticulationSlot, "id"> & { id?: number; row: number };

function MapEditor({ track, close }: { track: Track; close: () => void }) {
  const session = useStore((s) => s.session);
  const [baseRevision] = useState(session?.revision);
  const [rows, setRows] = useState<DraftSlot[]>(() => (track.articulationMap ?? []).map((slot, row) => ({ ...slot, row })));
  const counter = useRef(rows.length);
  const [busy, setBusy] = useState(false);
  const stale = baseRevision !== session?.revision;
  const editable = !stale && !busy && !track.frozen && !session?.playing && !session?.recording;
  const names = rows.map((slot) => slot.name.trim().toLowerCase());
  const valid = new Set(names).size === names.length && names.every((name) => name.length > 0) &&
    rows.every((slot) => integer(slot.number, 0, slot.kind === "cc" ? 119 : 127) &&
      (slot.kind === "program" || integer(slot.value, slot.kind === "key" ? 1 : 0, 127)));
  const update = (row: number, change: Partial<DraftSlot>) => setRows((all) =>
    all.map((slot) => slot.row === row ? { ...slot, ...change } : slot));
  const save = async () => {
    if (!editable || !valid) return;
    setBusy(true);
    const result = await cmd("articulation.map_set", {
      trackId: track.id,
      slots: rows.map(({ row: _row, ...slot }) => ({ ...slot, name: slot.name.trim() })),
    }, baseRevision);
    if (result) close();
    else setBusy(false);
  };
  const add = () => {
    let number = rows.length + 1;
    while (names.includes(`奏法 ${number}`)) number++;
    setRows([...rows, { row: counter.current++, name: `奏法 ${number}`, kind: "key", channel: 0, number: 24, value: 96 }]);
  };
  return createPortal(
    <div className="modal-back" onPointerDown={close}>
      <section className="modal articulation-dialog" role="dialog" aria-modal="true" aria-label="轨道奏法映射"
        onPointerDown={(e) => e.stopPropagation()} onKeyDown={(e) => { if (e.key === "Escape") { e.stopPropagation(); close(); } }}>
        <div className="phead"><I.Piano size={14} /><span className="title">{track.name} · 奏法映射</span>
          <button className="btn icon flat" autoFocus title="关闭" onClick={close}><I.X size={14} /></button></div>
        <div className="articulation-map-body">
          <p>按音源界面里的切换键或控制编号配置。第一行是片段的默认奏法，发送给这条轨道的音源。</p>
          {!rows.length && <div className="articulation-empty">添加长音、断奏或拨弦等奏法，然后在钢琴卷帘选它的起始位置。</div>}
          <fieldset disabled={!editable}>
            {rows.map((slot, i) => <div className="articulation-map-row" key={slot.row}>
              <label>奏法名<input className="input" aria-label={`奏法名 ${i + 1}`} maxLength={64} value={slot.name}
                onChange={(e) => update(slot.row, { name: e.target.value })} /></label>
              <label>发送方式<Select className="input" aria-label={`发送方式 ${i + 1}`} value={slot.kind} onChange={(e) => {
                const kind = e.target.value as ArticulationKind;
                update(slot.row, { kind, number: kind === "key" ? 24 : kind === "cc" ? 1 : 0, value: kind === "key" ? 96 : 0 });
              }}>{Object.entries(kindNames).map(([key, name]) => <option value={key} key={key}>{name}</option>)}</Select></label>
              <label>通道<Select className="input" aria-label={`MIDI 通道 ${i + 1}`} value={slot.channel}
                onChange={(e) => update(slot.row, { channel: Number(e.target.value) })}>
                <option value={0}>随片段</option>
                {Array.from({ length: 16 }, (_, ch) => <option value={ch + 1} key={ch}>{ch + 1}</option>)}
              </Select></label>
              <label>{slot.kind === "key" && integer(slot.number, 0, 127) ? `键位 ${noteName(slot.number)}` : "编号"}
                <input className="input" aria-label={`MIDI 编号 ${i + 1}`} type="number" min={0} max={slot.kind === "cc" ? 119 : 127}
                  value={Number.isFinite(slot.number) ? slot.number : ""} onChange={(e) => update(slot.row, { number: e.target.valueAsNumber })} /></label>
              <label>{slot.kind === "key" ? "力度" : "值"}<input className="input" aria-label={`力度或控制值 ${i + 1}`}
                type="number" min={slot.kind === "key" ? 1 : 0} max={127} disabled={slot.kind === "program"}
                value={slot.kind === "program" || !Number.isFinite(slot.value) ? "" : slot.value}
                onChange={(e) => update(slot.row, { value: e.target.valueAsNumber })} /></label>
              {i === 0 ? <span className="articulation-default">默认</span> :
                <button className="btn small" onClick={() => setRows([slot, ...rows.filter((other) => other.row !== slot.row)])}>设为默认</button>}
              <button className="btn icon flat" title={`移除 ${slot.name}`} onClick={() => setRows(rows.filter((other) => other.row !== slot.row))}><I.X size={14} /></button>
            </div>)}
            <button className="btn small" disabled={rows.length >= 64} onClick={add}>添加奏法</button>
          </fieldset>
        </div>
        <div className="articulation-actions">
          <span className="label">{stale ? "工程已更新，重新打开后继续编辑" : session?.playing || session?.recording ? "停止播放后可编辑映射"
            : track.frozen ? "解冻轨道后可编辑映射" : !valid ? "请检查名称、编号和数值" : "C4 = MIDI 60"}</span>
          <button className="btn" onClick={close}>取消</button>
          <button className="btn primary" disabled={!editable || !valid} onClick={() => void save()}>保存映射</button>
        </div>
      </section>
    </div>, document.body,
  );
}

export function ArticulationLane({ track, clip, ppb, scrollX, snap, onWheel }: {
  track: Track; clip: Clip; ppb: number; scrollX: number; snap: (beat: number) => number;
  onWheel: (event: WheelEvent) => void;
}) {
  const [mapOpen, showMap] = useState(false);
  const recording = useStore((s) => s.session?.recording);
  const revision = useStore((s) => s.session?.revision);
  const slots = track.articulationMap ?? [];
  const markers = clip.articulations?.changes ?? [];
  const initial = slots.find((slot) => slot.id === clip.articulations?.initialId);
  const editable = !recording && !track.frozen;
  const displayName = (id: number) => slots.find((slot) => slot.id === id)?.name ?? "缺少映射";
  const menu = (e: MouseEvent, beat: number, existing?: number) => {
    e.stopPropagation();
    if (!editable || beat < 0 || beat >= clip.lengthBeats - 1e-7) return;
    const apply = (id: number) => cmd("articulation.marker_set", { clipId: clip.id, beat, id }, revision);
    const items: MenuItem[] = [
      { header: `片段第 ${(beat + 1).toFixed(2).replace(/\.?0+$/, "")} 拍` },
      ...slots.map((slot) => ({ label: slot.name, disabled: existing === slot.id, action: () => { void apply(slot.id); } })),
      { sep: true },
      ...(existing !== undefined ? [{ label: "删除奏法标记", danger: true, action: () => { void apply(0); } }] : []),
      { label: "编辑轨道奏法映射…", action: () => showMap(true) },
    ];
    if (existing !== undefined && e.type === "click" && e.detail === 0) {
      const rect = e.currentTarget.getBoundingClientRect();
      openMenu({ clientX: rect.left, clientY: rect.bottom }, items);
    } else openMenu(e, items);
  };
  const blank = (e: MouseEvent<HTMLDivElement>) => {
    if (!slots.length) { showMap(true); return; }
    const local = (e.clientX - e.currentTarget.getBoundingClientRect().left) / ppb + scrollX;
    menu(e, snap(local));
  };
  return <div className="roll-articulation">
    <div className="lbl"><button className="btn flat small" onClick={() => showMap(true)} title="编辑轨道奏法映射">奏法设置</button></div>
    <div className="articulation-time" onWheel={onWheel} onClick={blank} onContextMenu={(e) => { e.preventDefault(); blank(e); }}
      title={clip.articulations?.truncated ? "奏法标记较多，已简化显示" : "点击时间位置插入，点击标记替换或删除"}>
      {!slots.length && <span className="articulation-hint">配置音源的奏法映射</span>}
      {initial && markers[0]?.beat !== 0 && scrollX < 1 / ppb && <span className="articulation-initial" style={{ left: 5 }}>
        {initial.name}</span>}
      {markers.map(({ beat, id }, i) => <button key={`${beat}-${id}`} className={"articulation-marker" + (slots.some((s) => s.id === id) ? "" : " missing")}
        style={{ left: (beat - scrollX) * ppb, maxWidth: markers[i + 1] ? Math.max(16, (markers[i + 1].beat - beat) * ppb) : undefined }}
        title={`${displayName(id)} · 点击编辑奏法`} onClick={(e) => menu(e, beat, id)}
        onContextMenu={(e) => menu(e, beat, id)}>{displayName(id)}</button>)}
    </div>
    {mapOpen && <MapEditor track={track} close={() => showMap(false)} />}
  </div>;
}
