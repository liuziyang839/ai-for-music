import { useEffect, useState } from "react";
import type { GrooveClipPreview, GroovePhase, GroovePreview, GrooveSummary, GrooveTemplate, Session } from "../bridge/types";
import { noteName } from "../lib/music";
import { backend, cmd, findSceneCell, translateError, useStore, type GrooveView } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";

const divisions = [["1/4", 1], ["1/8", .5], ["1/16", .25], ["1/32", .125], ["1/64", .0625],
  ["1/8 三连音", 1 / 3], ["1/16 三连音", 1 / 6]] as const;
const beats = (value: number) => Number(value.toFixed(3));
const close = () => useStore.setState({ grooveView: null });
const clipIn = (session: Session, id: string) => session.tracks.flatMap((track) => track.clips).find((clip) => clip.id === id)
  ?? findSceneCell(session, id)?.clip;

export function openGroove(view: GrooveView = { mode: "library" }) {
  const state = useStore.getState();
  if (!backend.native || !state.session) return;
  if (view.mode === "library") return state.set({ grooveView: view });
  const selected = view.mode === "capture" ? view.audio || view.source.noteIndices
    : view.targets.some((target) => target.noteIndices);
  state.set({ grooveView: selected ? { ...view, selectionRevision: state.session.revision } : view });
}

function useGrooveRead<T>(method: string, payload: object | undefined, revision: number) {
  const encoded = payload && JSON.stringify(payload);
  const key = `${method}:${revision}:${encoded}`;
  const [value, setValue] = useState<{ key: string; revision: number; data?: T; error?: string }>();
  useEffect(() => {
    if (!encoded) return;
    let active = true;
    const timer = window.setTimeout(async () => {
      try {
        const result = await backend.request<T>(method, JSON.parse(encoded));
        if (active) setValue({ key, revision: result.revision, data: result.result,
          error: result.ok ? undefined : translateError(result.error ?? "无法预览律动") });
      } catch {
        if (active) setValue({ key, revision, error: "无法连接音频引擎" });
      }
    }, 100);
    return () => { active = false; window.clearTimeout(timer); };
  }, [encoded, method, key, revision]);
  const current = encoded && value?.key === key && value.revision === revision ? value : undefined;
  return { current, displayed: encoded ? value?.data : undefined };
}

function TemplateGraph({ groove }: { groove: GrooveTemplate }) {
  const width = 600 / groove.stepCount;
  return <>
    <svg className="groove-graph" viewBox="0 0 600 74" preserveAspectRatio="none" role="img" aria-label="律动网格、偏移和参考力度">
      <path className="groove-guide" d="M0 59H600" />
      {Array.from({ length: groove.stepCount }, (_, index) => {
        const x = (index + .5) * width;
        return <line key={index} className="groove-guide" x1={x} x2={x} y1={8} y2={65} />;
      })}
      {groove.cells.map(({ index, offset, velocity }) => {
        const at = (index + .5 + offset / groove.grid) * width;
        return <path key={index} className="groove-hit" d={`M${at} 62V${velocity === null ? 45 : 56 - 45 * velocity / 127}`}>
          <title>{`第 ${index + 1} 格 · 偏移 ${beats(offset)} 拍${velocity === null ? "" : ` · 参考力度 ${velocity}`}`}</title>
        </path>;
      })}
    </svg>
    <div className="label">{groove.filled}/{groove.stepCount} 格有参考点 · 循环 {beats(groove.stepCount * groove.grid)} 拍</div>
  </>;
}

function Capture({ session, view }: { session: Session; view: Extract<GrooveView, { mode: "capture" }> }) {
  const clip = clipIn(session, view.source.clipId);
  const [name, setName] = useState(() => (clip?.name ?? "").slice(0, 100));
  const [grid, setGrid] = useState(.25);
  const [steps, setSteps] = useState("");
  const [busy, setBusy] = useState(false);
  const count = steps ? Number(steps) : Math.max(1, Math.min(256, Math.round((clip?.lengthBeats ?? grid) / grid)));
  const stale = view.selectionRevision !== undefined && view.selectionRevision !== session.revision;
  const valid = !!clip && !stale && !!name.trim() && Number.isInteger(count) && count >= 1 && count <= 256;
  const payload = { ...view.source, name: name.trim(), grid, stepCount: count, ...(view.audio ? { audio: view.audio } : {}) };
  const { current: preview, displayed } = useGrooveRead<GrooveTemplate>("groove.capture_preview", valid ? payload : undefined, session.revision);
  return <>
    <div className="groove-body">
      <p className="label">{clip?.name ?? "片段已移除"} · {view.audio ? `${view.audio.hits.length} 个起音`
        : view.source.noteIndices ? `${view.source.noteIndices.length} 个所选音符` : "可见 MIDI 音符"}</p>
      <div className="groove-fields">
        <label>名称<input className="input" value={name} maxLength={100} autoFocus disabled={busy}
          onChange={(e) => setName(e.target.value)} /></label>
        <label>参考网格<Select className="input" value={grid} disabled={busy} onChange={(e) => setGrid(Number(e.target.value))}>
          {divisions.map(([label, value]) => <option key={value} value={value}>{label}</option>)}
        </Select></label>
        <label>周期格数<input type="number" min={1} max={256} className="input" placeholder={String(count)}
          value={steps} disabled={busy} onChange={(e) => setSteps(e.target.value)} /></label>
      </div>
      {displayed && <TemplateGraph groove={displayed} />}
      <div className="groove-status" aria-live="polite">{stale ? "源选择已变化，请重新打开提取窗口"
        : !clip ? "请选择一个片段" : !valid ? "请输入名称和 1 至 256 个周期格"
        : preview?.error ?? (!preview?.data ? "正在计算律动…" : "彩线表示参考点相对网格的位置，线长表示参考力度。")}</div>
    </div>
    <div className="groove-actions">
      <button className="btn" type="button" onClick={close} disabled={busy}>取消</button>
      <button className="btn primary" disabled={!preview?.data || busy || session.recording} onClick={async () => {
        setBusy(true);
        const result = await cmd<GrooveTemplate>("groove.capture", payload, preview?.revision);
        setBusy(false);
        if (result) {
          useStore.getState().toast(`已保存律动 ${result.name}`);
          openGroove({ mode: "library", grooveId: result.id });
        }
      }}>保存律动</button>
    </div>
  </>;
}

function NoteGraph({ clip }: { clip: GrooveClipPreview }) {
  const x = (beat: number) => 8 + 584 * beat / clip.lengthBeats;
  const shown = clip.positions.filter((_, i) => i % Math.max(1, Math.ceil(clip.positions.length / 160)) === 0);
  return <svg className="groove-graph" viewBox="0 0 600 74" preserveAspectRatio="none" role="img" aria-label="MIDI 音符调整前后的拍点">
    <path className="groove-guide" d="M8 16H592M8 57H592" />
    {shown.map((note) => <path key={note.index} className={note.status === "moved" ? "groove-hit" : "groove-guide"}
      d={`M${x(note.beforeBeat)} 11V16L${x(note.targetBeat)} 57V${58 + 14 * note.velocity / 127}`}>
      <title>{`${noteName(note.pitch)} · ${beats(note.beforeBeat)} → ${beats(note.targetBeat)} 拍 · 力度 ${note.beforeVelocity} → ${note.velocity}`}</title>
    </path>)}
  </svg>;
}

function Apply({ session, view }: { session: Session; view: Extract<GrooveView, { mode: "apply" }> }) {
  const grooves = session.grooves ?? [];
  const [chosen, setChosen] = useState(grooves[0]?.id ?? "");
  const [timing, setTiming] = useState(100);
  const [velocity, setVelocity] = useState(0);
  const [capture, setCapture] = useState(100);
  const [phase, setPhase] = useState<GroovePhase>("clip");
  const [clipIndex, setClipIndex] = useState(0);
  const [busy, setBusy] = useState(false);
  const groove = grooves.find((item) => item.id === chosen);
  const stale = view.selectionRevision !== undefined && view.selectionRevision !== session.revision;
  const payload = { grooveId: chosen, targets: view.targets, timing: timing / 100, velocity: velocity / 100, capture: capture / 100, phase };
  const { current: preview, displayed } = useGrooveRead<GroovePreview>("groove.midi_preview", groove && !stale ? payload : undefined, session.revision);
  const clip = displayed?.clips[clipIndex];
  const changed = clip?.positions.filter((note) => note.status === "moved" || note.velocity !== note.beforeVelocity || note.status === "edge" || note.status === "collision") ?? [];
  return <>
    <div className="groove-body">
      <div className="groove-fields">
        <label>律动<Select className="input" value={chosen} disabled={busy || !grooves.length} onChange={(e) => setChosen(e.target.value)}>
          <option value="" disabled>选择模板</option>
          {grooves.map((item) => <option key={item.id} value={item.id}>{item.name}</option>)}
        </Select></label>
        <label>起算点<Select className="input" value={phase} disabled={busy} onChange={(e) => setPhase(e.target.value as GroovePhase)}>
          <option value="clip">片段起点</option><option value="bar">所在小节起点</option>
        </Select></label>
      </div>
      <div className="groove-fields groove-sliders">
        <label>时序 <input type="range" min={0} max={100} value={timing} disabled={busy} onChange={(e) => setTiming(Number(e.target.value))} /><output>{timing}%</output></label>
        <label>力度 <input type="range" min={0} max={100} value={velocity} disabled={busy} onChange={(e) => setVelocity(Number(e.target.value))} /><output>{velocity}%</output></label>
        <label>吸附范围 <input type="range" min={0} max={100} value={capture} disabled={busy} onChange={(e) => setCapture(Number(e.target.value))} /><output>{capture}%</output></label>
      </div>
      {clip && <>
        <div className="groove-fields">
          {view.targets.length > 1 && <label>预览片段<Select className="input" value={clipIndex} onChange={(e) => setClipIndex(Number(e.target.value))}>
            {displayed!.clips.map((item, index) => <option key={item.clipId} value={index}>{item.name}</option>)}
          </Select></label>}
          <span className="label">{clip.moved} 个移位 · {clip.accented} 个力度变化 · {clip.blocked} 个保留时序</span>
        </div>
        <NoteGraph clip={clip} />
        <div className="label">上方是原位置，下方是预览位置。末端线长表示调整后的力度。</div>
        {changed.length > 0 && <ul className="groove-note-list" aria-label="调整详情">
          {changed.slice(0, 12).map((note) => <li key={note.index}>
            <strong>{noteName(note.pitch)}</strong><span>{beats(note.beforeBeat)} → {beats(note.targetBeat)} 拍</span>
            <span>力度 {note.beforeVelocity} → {note.velocity}</span>
            {note.status === "edge" || note.status === "collision" ? <small>{note.status === "edge" ? "片段边界" : "同音相撞"}</small> : null}
          </li>)}
        </ul>}
      </>}
      <div className="groove-status" aria-live="polite">{stale ? "音符选择已变化，请重新选择"
        : !grooves.length ? "先从 MIDI 或检测到的起音保存一个律动"
        : preview?.error ?? (preview?.data ? `${preview.data.clips.length} 段 · ${preview.data.changed} 个音符将改变` : "正在预览律动…")}</div>
    </div>
    <div className="groove-actions">
      <button className="btn" type="button" onClick={close} disabled={busy}>取消</button>
      <button className="btn primary" disabled={!preview?.data?.canApply || busy || session.recording} onClick={async () => {
        setBusy(true);
        const result = await cmd<GroovePreview>("groove.midi_apply", payload, preview?.revision);
        setBusy(false);
        if (result) { useStore.getState().toast(`已调整 ${result.changed} 个音符`); close(); }
      }}>应用律动</button>
    </div>
  </>;
}

function Library({ session, initial }: { session: Session; initial?: string }) {
  const grooves = session.grooves ?? [];
  const [chosen, setChosen] = useState(initial ?? grooves[0]?.id ?? "");
  const groove = grooves.find((item) => item.id === chosen) ?? grooves[0];
  const { current: detail } = useGrooveRead<GrooveTemplate>("groove.get", groove ? { grooveId: groove.id } : undefined, session.revision);
  return <div className="groove-body">
    {!groove ? <p className="label">右键一个 MIDI 片段，或者在音频起音面板保存律动。</p> : <>
      <div className="groove-fields">
        <label>工程模板<Select className="input" value={groove.id} onChange={(e) => setChosen(e.target.value)}>
          {grooves.map((item) => <option key={item.id} value={item.id}>{item.name}</option>)}
        </Select></label>
        <span className="label">来自{groove.sourceType === "audio" ? "音频起音" : " MIDI 音符"}</span>
      </div>
      {detail?.data && <TemplateGraph groove={detail.data} />}
      {detail?.error && <p className="groove-status">{detail.error}</p>}
      <LibraryEdit key={`${groove.id}:${groove.name}`} groove={groove} session={session} />
    </>}
  </div>;
}

function LibraryEdit({ groove, session }: { groove: GrooveSummary; session: Session }) {
  const [name, setName] = useState(groove.name);
  const [busy, setBusy] = useState(false);
  const update = async (remove: boolean) => {
    setBusy(true);
    await cmd(remove ? "groove.remove" : "groove.rename", { grooveId: groove.id, ...(remove ? {} : { name: name.trim() }) }, session.revision);
    setBusy(false);
  };
  return <div className="groove-fields">
    <label>名称<input className="input" maxLength={100} value={name} disabled={busy} onChange={(e) => setName(e.target.value)} /></label>
    <button className="btn" disabled={busy || session.recording || !name.trim() || name.trim() === groove.name} onClick={() => void update(false)}>重命名</button>
    <button className="btn flat" disabled={busy || session.recording} title="可用撤销恢复模板" onClick={() => void update(true)}>移除模板</button>
  </div>;
}

export function GrooveDialog() {
  const session = useStore((s) => s.session);
  const view = useStore((s) => s.grooveView);
  if (!session || !view) return null;
  const title = view.mode === "capture" ? "提取律动" : view.mode === "apply" ? "应用律动到 MIDI" : "工程律动库";
  return <div className="modal-back" onPointerDown={close}>
    <section className={"modal groove-modal" + (view.mode === "apply" ? " groove-apply-modal" : "")}
      role="dialog" aria-modal="true" aria-label={title} onPointerDown={(e) => e.stopPropagation()}>
      <div className="phead"><I.Note size={14} /><span className="title">{title}</span>
        <button className="btn icon flat" onClick={close} title="关闭"><I.X size={14} /></button></div>
      {view.mode === "capture" ? <Capture key={view.source.clipId} session={session} view={view} />
        : view.mode === "apply" ? <Apply key={view.targets.map((target) => target.clipId).join(",")} session={session} view={view} />
        : <Library key={view.grooveId} session={session} initial={view.grooveId} />}
    </section>
  </div>;
}
