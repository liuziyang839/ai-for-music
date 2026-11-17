import { midiProps } from "../lib/midiMapping";
import { useEffect, useRef, useState } from "react";
import type { CSSProperties, FormEvent, MouseEvent, PointerEvent } from "react";
import type { Session, SongMarker, TempoPoint, TimeSignatureChange } from "../bridge/types";
import { dragPointer } from "../lib/canvas";
import { barAt, formatBBT, formatTime, snapBeat } from "../lib/music";
import { arrangerApi, backend, cmd, translateError, transportRef, useStore, type MarkerDraft, type SectionOperation, type SongMapView } from "../store";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import { openStemExport } from "./StemExport";
import { openMixExport } from "./FileExchange";
import { PlaybackOrders } from "./PlaybackOrders";
import { BeatField } from "./Controls";
import { HarmonyBands, HarmonyEditor, openHarmony } from "./Harmony";
import { Select } from "./Select";

export const MARKER_BAND = 20;
export const SIGNATURE_BAND = 18;
export const TEMPO_BAND = 18;

export function openSongMap(view: SongMapView = { page: "markers" }) {
  useStore.getState().set({ songMapView: view });
}

const close = () => useStore.getState().set({ songMapView: null });

export function addMarkerAtPlayhead() {
  const { session, snap } = useStore.getState();
  if (!session || session.recording) return;
  const startBeat = snapBeat(transportRef.current.positionBeats, snap, session);
  openSongMap({ page: "markers", draft: { startBeat, endBeat: null } });
}

export async function jumpMarker(target: { markerId: string; edge?: "start" | "end" } | { direction: "previous" | "next" }) {
  const state = useStore.getState();
  if (state.session?.recording) return;
  const result = await cmd<SongMarker>("marker.jump", target);
  if (result) arrangerApi.revealBeat?.("edge" in target && target.edge === "end" ? result.endBeat! : result.startBeat);
  return result;
}

async function loopMarker(marker: SongMarker) {
  const result = await cmd<SongMarker>("marker.loop", { markerId: marker.id });
  if (result) {
    arrangerApi.revealBeat?.(result.startBeat);
    close();
  }
}

function markerMenu(event: MouseEvent, marker: SongMarker) {
  const locked = !!useStore.getState().session?.recording;
  const items: MenuItem[] = [
    { header: marker.name },
    { label: "跳到起点", disabled: locked, action: () => void jumpMarker({ markerId: marker.id }).then((r) => r && close()) },
  ];
  if (marker.endBeat !== null) items.push(
    { label: "跳到终点", disabled: locked, action: () => void jumpMarker({ markerId: marker.id, edge: "end" }).then((r) => r && close()) },
    { label: "循环此段", icon: <I.Loop />, disabled: locked, action: () => void loopMarker(marker) },
    { label: "导出此段主混音", icon: <I.Export />, disabled: locked, action: async () => {
        close();
        openMixExport({ markerId: marker.id });
    } },
    { label: "分轨导出此段…", disabled: locked, action: () => { close(); openStemExport(marker.id); } },
    { sep: true },
    { label: "移动段落和内容…", disabled: locked,
      action: () => openSongMap({ page: "section", markerId: marker.id, operation: "move" }) },
    { label: "插入段落副本…", disabled: locked,
      action: () => openSongMap({ page: "section", markerId: marker.id, operation: "copy" }) },
    { label: "以此段新建播放顺序…", action: () => openSongMap({ page: "chains", markerId: marker.id }) },
  );
  items.push({ sep: true }, { label: "编辑标记…", disabled: locked,
    action: () => openSongMap({ page: "markers", draft: { markerId: marker.id } }) },
  { label: "删除标记", disabled: locked, action: () => void cmd("marker.remove", { markerId: marker.id }) });
  openMenu(event, items);
}

export function rulerSongMapItems(beat: number, session: Session): MenuItem[] {
  const locked = !!session.recording;
  const bar = barAt(beat, session);
  const loop = session.loop;
  return [
    { label: "在这里编辑和弦…", icon: <I.Note />, action: () => openHarmony({
      beat, chordId: session.harmony?.chords.find((chord) => chord.startBeat <= beat && chord.endBeat > beat)?.id,
    }) },
    { label: "在这里添加定位点…", icon: <I.Flag />, disabled: locked,
      action: () => openSongMap({ page: "markers", draft: { startBeat: beat, endBeat: null } }) },
    { label: "把循环范围存为段落…", icon: <I.Loop />, disabled: locked || loop.endBeat <= loop.startBeat,
      action: () => openSongMap({ page: "markers", draft: { startBeat: loop.startBeat, endBeat: loop.endBeat } }) },
    { label: `从第 ${bar.number} 小节更改拍号…`, disabled: locked,
      action: () => openSongMap({ page: "meter", beat: bar.start }) },
    { label: "在这里设置速度点…", disabled: locked,
      action: () => openSongMap({ page: "tempo", beat }) },
    { label: "打开歌曲结构…", action: () => openSongMap() },
  ];
}

function MarkerChip({ marker, scroll, ppb, nextBeat }: { marker: SongMarker; scroll: number; ppb: number; nextBeat: number }) {
  const [preview, setPreview] = useState<number | null>(null);
  const moved = useRef(false);
  const start = preview ?? marker.startBeat;
  const duration = marker.endBeat === null ? null : marker.endBeat - marker.startBeat;
  const end = duration === null ? start : start + duration;
  const x = (start - scroll) * ppb;
  const right = (end - scroll) * ppb;
  const width = Math.min(150, Math.max(20, (nextBeat - Math.max(start, scroll)) * ppb - 2));
  const locked = useStore((s) => !!s.session?.recording);
  const down = (event: PointerEvent<HTMLButtonElement>) => {
    if (event.button !== 0) return;
    event.stopPropagation();
    moved.current = false;
    if (locked) return;
    let next = marker.startBeat;
    dragPointer(event, (dx, _dy, e) => {
      if (Math.abs(dx) >= 3) moved.current = true;
      if (!moved.current) return;
      const { snap, session } = useStore.getState();
      next = Math.max(0, snapBeat(marker.startBeat + dx / ppb, e.shiftKey ? 0 : snap, session));
      setPreview(next);
    }, () => {
      setPreview(null);
      if (!moved.current || next === marker.startBeat) return;
      void cmd("marker.set", { markerId: marker.id, startBeat: next, endBeat: duration === null ? null : next + duration });
    });
  };
  if (right < -1 && x < -150) return null;
  return <>
    {duration !== null && <span aria-hidden="true" className="map-range" style={{ left: x, width: duration * ppb, backgroundColor: marker.color }} />}
    <button className="map-chip" style={{ left: duration === null ? x : Math.max(0, x), maxWidth: width, "--marker-color": marker.color } as CSSProperties}
      title={`${marker.name} · 单击跳转 · 拖动移动 · 右键操作`}
      aria-label={`${duration === null ? "定位点" : "段落"} ${marker.name}`}
      onPointerDown={down} onDoubleClick={(event) => event.stopPropagation()}
      onContextMenu={(event) => { event.stopPropagation(); markerMenu(event, marker); }}
      onClick={(event) => { event.stopPropagation(); if (!locked && (!moved.current || event.detail === 0)) void jumpMarker({ markerId: marker.id }); }}>
      {marker.name}
    </button>
  </>;
}

export function SongMapBands({ session, scroll, ppb, top }: { session: Session; scroll: number; ppb: number; top: number }) {
  const markers = session.markers ?? [];
  const signatures = session.timeSignatureMap ?? [];
  const tempos = session.tempoMap ?? [];
  const meterTop = top + (markers.length ? MARKER_BAND : 0);
  const tempoTop = meterTop + (signatures.length > 1 ? SIGNATURE_BAND : 0);
  return <>
    {markers.length > 0 && <div className="map-band" style={{ top, height: MARKER_BAND }}>
      {markers.map((marker, i) => <MarkerChip key={marker.id} marker={marker} scroll={scroll} ppb={ppb}
        nextBeat={markers[i + 1]?.startBeat ?? Infinity} />)}
    </div>}
    {signatures.length > 1 && <div className="map-band meter-band" style={{ top: meterTop, height: SIGNATURE_BAND }}>
      {signatures.map((signature) => <button key={signature.beat} className="map-meter" style={{ left: (signature.beat - scroll) * ppb }}
        title={`第 ${signature.bar} 小节 · 编辑拍号`} aria-label={`第 ${signature.bar} 小节拍号 ${signature.numerator}/${signature.denominator}`}
        onPointerDown={(event) => event.stopPropagation()} onDoubleClick={(event) => event.stopPropagation()}
        onClick={() => openSongMap({ page: "meter", beat: signature.beat })}>{signature.numerator}/{signature.denominator}</button>)}
    </div>}
    {tempos.length > 1 && <div className="map-band tempo-band" style={{ top: tempoTop, height: TEMPO_BAND }}>
      {tempos.map((point, index) => {
        const next = tempos[index + 1];
        const ramp = next && point.transition === "linear";
        const rising = (point.endBpm ?? next?.bpm ?? point.bpm) >= point.bpm;
        const width = ((next?.beat ?? Infinity) - point.beat) * ppb;
        return <button key={point.beat} className="map-meter" style={{ left: (point.beat - scroll) * ppb, maxWidth: Math.max(10, width - 2) }}
          title={`${formatBBT(point.beat, session)} · ${point.bpm} BPM · ${ramp ? "渐变至下一点" : "编辑速度点"}`}
          aria-label={`${formatBBT(point.beat, session)} 速度 ${point.bpm} BPM`}
          onPointerDown={(event) => event.stopPropagation()} onDoubleClick={(event) => event.stopPropagation()}
          onClick={() => openSongMap({ page: "tempo", beat: point.beat })}>{Number(point.bpm.toFixed(3))}{ramp && (rising ? " ↗" : " ↘")}</button>;
      })}
    </div>}
    <HarmonyBands session={session} top={tempoTop + (tempos.length > 1 ? TEMPO_BAND : 0)} scroll={scroll} ppb={ppb} />
  </>;
}

function MarkerForm({ draft, marker, session, done }: { draft: MarkerDraft; marker?: SongMarker; session: Session; done: () => void }) {
  const originalStart = marker?.startBeat ?? ("startBeat" in draft ? draft.startBeat : 0);
  const originalEnd = marker?.endBeat ?? ("endBeat" in draft ? draft.endBeat : null);
  const [name, setName] = useState(marker?.name ?? (originalEnd === null ? "定位点" : "段落"));
  const [start, setStart] = useState(String(originalStart));
  const [end, setEnd] = useState(String(originalEnd ?? barAt(originalStart, session).end));
  const [range, setRange] = useState(originalEnd !== null);
  const [color, setColor] = useState(marker?.color ?? "#5a7fe0");
  const [busy, setBusy] = useState(false);
  const locked = !!session.recording || busy;
  const valid = !!name.trim() && !!start && Number(start) >= 0 && (!range || (!!end && Number(end) > Number(start)));
  async function submit(event: FormEvent) {
    event.preventDefault();
    if (locked || !valid) return;
    setBusy(true);
    const result = await cmd<SongMarker>("marker.set", {
      ...(marker ? { markerId: marker.id } : {}), name: name.trim(), startBeat: Number(start), endBeat: range ? Number(end) : null, color,
    });
    setBusy(false);
    if (result) done();
  }
  return <form className="map-form" onSubmit={submit}>
    <div className="map-fields">
      <label className="stem-field">名称
        <input className="input" autoFocus onFocus={(e) => e.currentTarget.select()} maxLength={100}
          value={name} disabled={locked} onChange={(e) => setName(e.target.value)} />
      </label>
      <label className="stem-field">类型<Select className="input" value={range ? "range" : "point"} disabled={locked}
        onChange={(e) => setRange(e.target.value === "range")}><option value="point">定位点</option><option value="range">范围段落</option></Select></label>
      <label className="stem-field">颜色<input className="input map-color" type="color" value={color} disabled={locked}
        onChange={(e) => setColor(e.target.value)} /></label>
    </div>
    <div className="map-fields">
      <BeatField label="起点（四分音符拍）" value={start} setValue={setStart} session={session} locked={locked} />
      {range && <BeatField label="终点（四分音符拍）" value={end} setValue={setEnd} session={session} locked={locked} />}
    </div>
    <div className="map-actions">
      <button className="btn small" type="button" onClick={done}>返回列表</button>
      <button className="btn primary" type="submit" disabled={locked || !valid}>保存标记</button>
    </div>
  </form>;
}

function MarkersPage({ session, initial }: { session: Session; initial?: MarkerDraft }) {
  const [draft, setDraft] = useState(initial);
  const [query, setQuery] = useState("");
  const markers = session.markers ?? [];
  const locked = !!session.recording;
  const editing = draft && "markerId" in draft ? markers.find((marker) => marker.id === draft.markerId) : undefined;
  const make = (range: boolean) => {
    const { snap } = useStore.getState();
    const beat = snapBeat(transportRef.current.positionBeats, snap, session);
    setDraft({ startBeat: beat, endBeat: range ? barAt(beat, session).end : null });
  };
  if (draft && (!("markerId" in draft) || editing)) return <MarkerForm key={JSON.stringify(draft)} draft={draft} marker={editing}
    session={session} done={() => setDraft(undefined)} />;
  const shown = markers.filter((marker) => marker.name.toLocaleLowerCase().includes(query.trim().toLocaleLowerCase()));
  return <>
    <div className="map-list-tools">
      <input className="input" aria-label="搜索标记" placeholder="搜索标记" value={query} onChange={(e) => setQuery(e.target.value)} />
      <button className="btn small" disabled={locked} onClick={() => make(false)}><I.Plus size={12} />定位点</button>
      <button className="btn small" disabled={locked} onClick={() => make(true)}><I.Plus size={12} />范围段落</button>
    </div>
    <div className="map-list">
      {shown.map((marker) => <div className="map-row" key={marker.id} onContextMenu={(event) => markerMenu(event, marker)}>
        <i style={{ background: marker.color }} />
        <button {...midiProps({ method: "marker.jump", params: { markerId: marker.id } })} className="map-row-title" title="跳到起点" disabled={locked}
          onClick={() => void jumpMarker({ markerId: marker.id }).then((result) => result && close())}>
          <strong>{marker.name}</strong>
          <small>{formatBBT(marker.startBeat, session)}{marker.endBeat !== null && ` – ${formatBBT(marker.endBeat, session)}`}</small>
        </button>
        {marker.endBeat !== null && <button className="btn flat small" disabled={locked} onClick={() => void loopMarker(marker)}>循环</button>}
        <button className="btn flat icon small" title={`编辑 ${marker.name}`} disabled={locked} onClick={() => setDraft({ markerId: marker.id })}><I.Pencil size={12} /></button>
        <button className="btn flat icon small" aria-label={`${marker.name} 更多操作`} onClick={(event) => markerMenu(event, marker)}><I.Chevron size={13} /></button>
      </div>)}
      {!shown.length && <p className="empty">{markers.length ? "没有匹配的标记" : "给主歌、副歌或想反复试听的区间加一个标记。"}</p>}
    </div>
  </>;
}

interface SectionPreview {
  startBeat: number;
  endBeat: number;
  bar: number;
  affectedClips: number;
  newClips: number;
  splitClips: number;
  automationLanes: number;
  addedMarkers: number;
}

function SectionForm({ session, marker, operation }: { session: Session; marker: SongMarker; operation: SectionOperation }) {
  const copying = operation === "copy";
  const end = marker.endBeat!;
  const markers = session.markers ?? [];
  const songEnd = Math.max(session.lengthBeats, ...markers.map((m) => m.endBeat ?? m.startBeat),
    session.tempoMap?.at(-1)?.beat ?? 0, session.timeSignatureMap?.at(-1)?.beat ?? 0);
  const canInsert = (beat: number) => beat >= 0 && beat <= 1000000 && (copying || beat < marker.startBeat - 1e-8 || beat > end + 1e-8);
  const [position, setPosition] = useState(() => String(canInsert(songEnd) ? songEnd : canInsert(0) ? 0 : end));
  const [busy, setBusy] = useState(false);
  const [preview, setPreview] = useState<{ key: string; revision: number; result?: SectionPreview; error?: string }>();
  const beat = position === "" ? NaN : Number(position);
  const blocked = session.playing || session.recording ? "先停止播放和录音，再重排段落"
    : session.tracks.some((track) => track.frozen) ? "先解冻轨道，再重排段落"
    : !canInsert(beat) ? "选择段落范围之外的有效位置" : null;
  const key = `${session.revision}:${marker.id}:${operation}:${position}`;
  const current = preview?.key === key ? preview : undefined;
  useEffect(() => {
    if (blocked) return;
    let live = true;
    const timeout = setTimeout(async () => {
      try {
        const response = await backend.request<SectionPreview>("section.preview", { markerId: marker.id, operation, beforeBeat: beat });
        if (live) setPreview({ key, revision: response.revision, result: response.ok ? response.result : undefined, error: response.error });
      } catch {
        if (live) setPreview({ key, revision: -1, error: "无法读取重排预览" });
      }
    }, 140);
    return () => { live = false; clearTimeout(timeout); };
  }, [blocked, key, marker.id, operation, beat]);

  async function submit(event: FormEvent) {
    event.preventDefault();
    if (blocked || busy || !current?.result || current.revision !== session.revision) return;
    setBusy(true);
    const result = await cmd<SectionPreview & { marker: SongMarker }>("section.apply",
      { markerId: marker.id, operation, beforeBeat: beat }, current.revision);
    setBusy(false);
    if (result) {
      arrangerApi.revealBeat?.(result.startBeat);
      useStore.getState().toast(copying ? `已插入「${result.marker.name}」` : `已移动「${result.marker.name}」`);
      close();
    }
  }
  const plan = current?.result;
  return <form className="map-form" onSubmit={submit}>
    <h3 className="section-heading">{copying ? "插入段落副本" : "移动段落和内容"} · {marker.name}</h3>
    <div className="map-fields section-fields">
      <BeatField label="插在原时间轴的这一拍之前" value={position} setValue={setPosition} session={session} locked={busy} />
      <label className="stem-field">选用已有位置
        <Select className="input" value="" disabled={busy} onChange={(e) => setPosition(e.target.value)}>
          <option value="" disabled>歌曲位置或标记…</option>
          <option value="0" disabled={!canInsert(0)}>歌曲开头</option>
          <option value={songEnd} disabled={!canInsert(songEnd)}>歌曲末尾</option>
          {markers.filter((m) => m.id !== marker.id).map((m) => <option key={m.id} value={m.startBeat} disabled={!canInsert(m.startBeat)}>
            在「{m.name}」之前
          </option>)}
        </Select>
      </label>
    </div>
    <p className="stem-explainer">{copying
      ? "在目标位置插入一份完整副本，后面的内容整体后移。"
      : "移动后合上原位置的空缺，在目标位置腾出同等长度。"}音频、MIDI、自动化、速度和拍号一起重排。</p>
    <div className="section-preview" role="status">
      {blocked ?? (current?.error ? translateError(current.error) : plan
        ? `落在第 ${plan.bar} 小节 · 涉及 ${plan.affectedClips} 个片段 · 切分 ${plan.splitClips} 个 · 新增 ${plan.newClips} 个片段 · ${plan.automationLanes} 条自动化${plan.addedMarkers ? ` · 新增 ${plan.addedMarkers} 个标记` : ""}`
        : "正在计算切口和落点…")}
    </div>
    <div className="map-actions">
      <button className="btn small" type="button" onClick={() => openSongMap({ page: "markers" })}>返回标记</button>
      <button className="btn primary" type="submit" disabled={!!blocked || busy || !plan || current?.revision !== session.revision}>
        {copying ? "插入副本" : "移动整段"}
      </button>
    </div>
  </form>;
}

function MeterForm({ session, beat, existing, done }: { session: Session; beat: number; existing?: TimeSignatureChange; done: () => void }) {
  const meter = existing ?? barAt(beat, session);
  const [start, setStart] = useState(String(beat));
  const [numerator, setNumerator] = useState(String(meter.numerator));
  const [denominator, setDenominator] = useState(meter.denominator);
  const [busy, setBusy] = useState(false);
  const locked = !!session.recording || busy;
  async function submit(event: FormEvent) {
    event.preventDefault();
    if (locked) return;
    setBusy(true);
    const result = await cmd("timesig.set", { beat: Number(start), numerator: Number(numerator), denominator,
      ...(existing ? { fromBeat: existing.beat } : {}) });
    setBusy(false);
    if (result) done();
  }
  return <form className="map-form" onSubmit={submit}>
    <div className="map-fields">
      <BeatField label="生效位置（四分音符拍）" value={start} setValue={setStart} session={session} locked={locked || existing?.beat === 0} />
      <label className="stem-field">每小节拍数<input className="input" type="number" min={1} max={32} step={1} required
        value={numerator} onChange={(e) => setNumerator(e.target.value)} disabled={locked} /></label>
      <label className="stem-field">以几分音符为一拍<Select className="input" value={denominator} onChange={(e) => setDenominator(Number(e.target.value))} disabled={locked}>
        {[1, 2, 4, 8, 16].map((den) => <option key={den} value={den}>{den}</option>)}
      </Select></label>
    </div>
    <p className="stem-explainer">新拍号从这个位置开始一个小节。它会改变小节线和节拍器重音。</p>
    <div className="map-actions">
      <button className="btn small" type="button" onClick={done}>返回列表</button>
      <button className="btn primary" type="submit" disabled={locked}>保存拍号</button>
    </div>
  </form>;
}

function MeterPage({ session, initial }: { session: Session; initial?: number }) {
  const [draft, setDraft] = useState(initial);
  const signatures = session.timeSignatureMap ?? [{ beat: 0, bar: 1, ...session.timeSig }];
  const existing = signatures.find((sig) => sig.beat === draft);
  const locked = !!session.recording;
  if (draft !== undefined) return <MeterForm key={draft} session={session} beat={draft} existing={existing} done={() => setDraft(undefined)} />;
  return <>
    <div className="map-list-tools">
      <span className="label">拍号随播放位置切换</span>
      <button className="btn small" disabled={locked} onClick={() => setDraft(barAt(transportRef.current.positionBeats, session).start)}><I.Plus size={12} />添加拍号</button>
    </div>
    <div className="map-list">
      {signatures.map((signature) => <div className="map-row" key={signature.beat}>
        <button className="map-row-title" title="编辑拍号" disabled={locked} onClick={() => setDraft(signature.beat)}>
          <strong>{signature.numerator}/{signature.denominator}</strong>
          <small>第 {signature.bar} 小节 · {Number(signature.beat.toFixed(6))} 拍</small>
        </button>
        <button className="btn flat small" disabled={locked} onClick={() => {
          void cmd("transport.seek", { beat: signature.beat }).then((result) => {
            if (result) { arrangerApi.revealBeat?.(signature.beat); close(); }
          });
        }}>跳转</button>
        {signature.beat > 0 && <button className="btn flat icon small" aria-label={`删除第 ${signature.bar} 小节的拍号`}
          disabled={locked} onClick={() => void cmd("timesig.remove", { beat: signature.beat })}><I.Trash size={12} /></button>}
      </div>)}
    </div>
  </>;
}

const tempoPoints = (session: Session): TempoPoint[] =>
  session.tempoMap ?? [{ beat: 0, seconds: 0, bpm: session.bpm, transition: "step" }];

export function tempoAtPlayhead() {
  const { session, snap } = useStore.getState();
  if (!session || session.recording) return;
  const beat = snapBeat(transportRef.current.positionBeats, snap, session);
  openSongMap({ page: "tempo", beat: Math.max(0, beat) });
}

function TempoForm({ session, beat, point, done }: { session: Session; beat: number; point?: TempoPoint; done: () => void }) {
  const [start, setStart] = useState(String(beat));
  const [bpm, setBpm] = useState(String(point?.bpm ?? Number(transportRef.current.bpm.toFixed(2))));
  const [transition, setTransition] = useState<TempoPoint["transition"]>(point?.transition ?? "step");
  const [endBpm, setEndBpm] = useState(point?.endBpm === undefined ? "" : String(point.endBpm));
  const [busy, setBusy] = useState(false);
  const locked = busy || !!session.recording;
  async function submit(event: FormEvent) {
    event.preventDefault();
    if (locked) return;
    setBusy(true);
    const result = await cmd("tempo.set", {
      beat: Number(start), bpm: Number(bpm), ...(point ? { fromBeat: point.beat } : {}),
      ...(transition !== "custom" ? { transition } : {}),
      ...(transition === "linear" ? { endBpm: endBpm === "" ? null : Number(endBpm) } : {}),
    });
    setBusy(false);
    if (result) done();
  }
  return <form className="map-form" onSubmit={submit}>
    <div className="map-fields">
      <BeatField label="生效位置（四分音符拍）" value={start} setValue={setStart} session={session} locked={locked || point?.beat === 0} />
      <label className="stem-field">速度（BPM）
        <input className="input" autoFocus type="number" min={20} max={300} step="any" required value={bpm}
          onFocus={(e) => e.currentTarget.select()} onChange={(e) => setBpm(e.target.value)} disabled={locked} />
      </label>
      <label className="stem-field">至下一点
        <Select className="input" value={transition} onChange={(e) => setTransition(e.target.value as TempoPoint["transition"])} disabled={locked}>
          {point?.transition === "custom" && <option value="custom">保留原曲线</option>}
          <option value="step">保持速度</option>
          <option value="linear">线性渐变</option>
        </Select>
      </label>
      {transition === "linear" && <label className="stem-field">渐变终速（可留空）
        <input className="input" type="number" min={20} max={300} step="any" value={endBpm} placeholder="采用下一点 BPM"
          onChange={(e) => setEndBpm(e.target.value)} disabled={locked} />
      </label>}
    </div>
    <p className="stem-explainer">线性渐变会从当前点的速度逐步变到下一点。最后一个点的速度会保持到曲终。</p>
    <div className="map-actions">
      <button className="btn small" type="button" onClick={done}>返回列表</button>
      <button className="btn primary" type="submit" disabled={locked}>保存速度点</button>
    </div>
  </form>;
}

function TempoPreview({ points, session }: { points: TempoPoint[]; session: Session }) {
  const extent = Math.max(4, session.lengthBeats, points[points.length - 1].beat);
  const speeds = points.flatMap((point) => [point.bpm, point.endBpm ?? point.bpm]);
  const low = Math.min(...speeds);
  const high = Math.max(...speeds);
  const x = (beat: number) => 44 + 486 * beat / extent;
  const y = (bpm: number) => 54 - 38 * (bpm - low + 2) / (high - low + 4);
  const path = points.map((point, i) => {
    const prev = points[i - 1];
    return !prev || prev.transition === "custom" ? `M${x(point.beat)} ${y(point.bpm)}`
      : prev.transition === "linear" ? `L${x(point.beat)} ${y(prev.endBpm ?? point.bpm)}V${y(point.bpm)}`
      : `H${x(point.beat)}V${y(point.bpm)}`;
  }).join(" ") + ` H${x(extent)}`;
  return <svg className="tempo-preview" viewBox="0 0 546 68" role="img" aria-label="速度随拍点变化的预览">
    <path className="tempo-axis" d="M44 9V58H530" />
    <text x={5} y={18}>BPM</text>
    <text x={44} y={67}>1.1.1</text>
    <text x={530} y={67} textAnchor="end">{formatBBT(extent, session)}</text>
    <path className="tempo-curve" d={path} />
    {points.map((point) => <circle key={point.beat} cx={x(point.beat)} cy={y(point.bpm)} r={3} />)}
  </svg>;
}

function TempoPage({ session, initial }: { session: Session; initial?: number }) {
  const [draft, setDraft] = useState(initial);
  const points = tempoPoints(session);
  const point = points.find((entry) => Math.abs(entry.beat - (draft ?? -1)) < 1e-8);
  const locked = !!session.recording;
  if (draft !== undefined) return <TempoForm key={draft} session={session} beat={point?.beat ?? draft} point={point} done={() => setDraft(undefined)} />;
  return <>
    <div className="map-list-tools">
      <span className="label">{points.length} 个速度点 · 20–300 BPM</span>
      <button className="btn small" disabled={locked} onClick={() => {
        const { snap } = useStore.getState();
        setDraft(Math.max(0, snapBeat(transportRef.current.positionBeats, snap, session)));
      }}><I.Plus size={12} />在播放头添加</button>
    </div>
    <TempoPreview points={points} session={session} />
    <div className="map-list tempo-list">
      {points.map((entry, index) => <div className="map-row" key={entry.beat}>
        <button className="map-row-title" title="编辑速度点" disabled={locked} onClick={() => setDraft(entry.beat)}>
          <strong>{Number(entry.bpm.toFixed(3))} BPM</strong>
          <small>{formatBBT(entry.beat, session)} · {formatTime(entry.seconds)} · {
            index === points.length - 1 ? "保持至曲终" : entry.transition === "linear"
              ? entry.endBpm === undefined ? "渐变至下一点" : `渐变至 ${Number(entry.endBpm.toFixed(3))} BPM 后换速`
              : entry.transition === "step" ? "保持至下一点" : "原有曲线"
          }</small>
        </button>
        <button className="btn flat small" disabled={locked} onClick={async () => {
          if (await cmd("transport.seek", { beat: entry.beat })) {
            arrangerApi.revealBeat?.(entry.beat);
            close();
          }
        }}>跳转</button>
        {entry.beat > 0 && <button className="btn flat icon small" title="删除速度点" aria-label={`删除 ${entry.bpm} BPM 速度点`}
          disabled={locked} onClick={() => void cmd("tempo.remove", { beat: entry.beat })}><I.Trash size={12} /></button>}
      </div>)}
    </div>
  </>;
}

export function SongMapDialog() {
  const view = useStore((s) => s.songMapView);
  const session = useStore((s) => s.session);
  if (!view || !session) return null;
  const section = view.page === "section" ? session.markers?.find((marker) => marker.id === view.markerId) : undefined;
  return <div className="modal-back" onPointerDown={close}>
    <div className={`modal map-dialog${view.page === "chains" ? " order-dialog" : view.page === "harmony" ? " harmony-dialog" : ""}`} role="dialog" aria-modal="true" aria-labelledby="song-map-title" onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead"><I.Flag size={15} /><span className="title" id="song-map-title">歌曲结构</span>
        <button className="btn flat icon small" title="关闭歌曲结构" onClick={close}><I.X size={13} /></button>
      </div>
      <div className="map-tabs">
        <button className={`btn small ${view.page === "markers" || view.page === "section" ? "on" : ""}`} onClick={() => openSongMap({ page: "markers" })}>段落标记</button>
        <button className={`btn small ${view.page === "meter" ? "on" : ""}`} onClick={() => openSongMap({ page: "meter" })}>拍号图</button>
        <button className={`btn small ${view.page === "tempo" ? "on" : ""}`} onClick={() => openSongMap({ page: "tempo" })}>速度图</button>
        <button className={`btn small ${view.page === "chains" ? "on" : ""}`} onClick={() => openSongMap({ page: "chains" })}>播放顺序</button>
        <button className={`btn small ${view.page === "harmony" ? "on" : ""}`} onClick={() => openHarmony()}>和弦轨</button>
      </div>
      {view.page === "markers" ? <MarkersPage key={JSON.stringify(view)} session={session} initial={view.draft} />
        : view.page === "meter" ? <MeterPage key={JSON.stringify(view)} session={session} initial={view.beat} />
        : view.page === "tempo" ? <TempoPage key={JSON.stringify(view)} session={session} initial={view.beat} />
        : view.page === "chains" ? <PlaybackOrders key={`${session.projectPath}:${view.chainId ?? ""}:${view.markerId ?? ""}`}
          session={session} initialChainId={view.chainId} initialMarkerId={view.markerId} />
        : view.page === "harmony" ? <HarmonyEditor key={session.projectPath} session={session} view={view} />
        : view.page === "section" && section && section.endBeat !== null
          ? <SectionForm key={JSON.stringify(view)} session={session} marker={section} operation={view.operation} />
          : <p className="empty">该范围段落已被移除。</p>}
    </div>
  </div>;
}
