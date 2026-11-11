import { useState } from "react";
import type { Clip, MidiScale } from "../bridge/types";
import { effectiveScale, ROOTS, SCALES } from "../lib/midiTools";
import { cmd, findSceneCell, transportRef, useStore } from "../store";
import { openGroove } from "./Groove";
import { openMenu, type MenuItem } from "./Menu";

export function openMidiTools(clipId: string, page = "quantize", noteIndices?: number[]) {
  const state = useStore.getState();
  state.set({ midiToolsView: { clipId, page, ...(noteIndices?.length ? { noteIndices, revision: state.session?.revision } : {}) } });
}
export async function applyMidiTool(method: string, params: Record<string, unknown>) {
  const result = await cmd(method, params);
  if (result?.noteIds) useStore.setState({ midiNoteSelection: { clipId: result.clipId, noteIds: result.noteIds } });
  return result;
}
export function midiToolItems(clip: Clip, selectedIds = [clip.id], noteIndices?: number[]): MenuItem[] {
  const target = { clipId: clip.id, ...(noteIndices?.length ? { noteIndices } : {}) };
  const linked = !!clip.harmonyPart || !!clip.drumPatternId;
  return [
    { header: "MIDI 工具" },
    { label: "量化设置…", kbd: "Ctrl+Alt+Q", disabled: linked, action: () => openMidiTools(clip.id, "quantize", noteIndices) },
    { label: "恢复原始时值", kbd: "Ctrl+Alt+R", disabled: linked, action: () => applyMidiTool("midi.restore_timing", target) },
    { label: "提取律动…", action: () => openGroove({ mode: "capture", source: target }) },
    { label: "调式、音阶与参考轨道…", kbd: "Ctrl+Alt+K", action: () => openMidiTools(clip.id, "scale", noteIndices) },
    { label: "音阶量化", disabled: linked, action: () => applyMidiTool("midi.scale_quantize", target) },
    { sep: true },
    { label: "合并所选 MIDI 片段", kbd: "Ctrl+Alt+J", disabled: selectedIds.length < 2, action: async () => {
      const result = await cmd<{ clipId: string }>("clip.merge", { clipIds: selectedIds });
      if (result) useStore.getState().selectClips([result.clipId], result.clipId);
    } },
    { label: "在播放头处切分", kbd: "S", action: () => cmd("clip.split", { clipIds: selectedIds }) },
    { label: "按范围切分…", kbd: "Ctrl+Alt+X", action: () => openMidiTools(clip.id, "split") },
  ];
}

export function MidiScaleControls({ clip }: { clip: Clip }) {
  const session = useStore(s => s.session);
  const scale = effectiveScale(session, clip);
  const update = (value: Partial<MidiScale>) => {
    useStore.setState({ harmonyGuide: false });
    return cmd("project.key", { ...(clip.scale && !clip.scale.inherited ? { clipId: clip.id } : {}), ...value });
  };
  return <>
    <select className="input" style={{ height: 22, width: 48 }} aria-label="音阶主音" value={scale.root} onChange={e => update({ root: Number(e.target.value) })}>
      {ROOTS.map((root, i) => <option key={root} value={i}>{root}</option>)}
    </select>
    <select className="input" style={{ height: 22, width: 100 }} aria-label="音阶调式" value={scale.mode} onChange={e => update({ mode: e.target.value })}>
      {Object.entries(SCALES).map(([id, [name]]) => <option key={id} value={id}>{name}</option>)}
    </select>
    <button className={"btn small" + (scale.fold ? " on" : "")} aria-pressed={scale.fold} onClick={() => update({ fold: !scale.fold })} title="折叠到音阶 (Ctrl+Alt+F)">折叠</button>
    <button className={"btn small" + (scale.snap ? " on" : "")} aria-pressed={scale.snap} onClick={() => update({ snap: !scale.snap })} title="吸附到音阶 (Ctrl+Alt+N)">音阶吸附</button>
  </>;
}

export function MidiToolsButton({ clip, noteIndices }: { clip: Clip; noteIndices?: number[] }) {
  return <button className="btn small" onClick={e => {
    const rect = e.currentTarget.getBoundingClientRect();
    openMenu({ clientX: rect.left, clientY: rect.bottom }, midiToolItems(clip, useStore.getState().selectedClipIds.length ? useStore.getState().selectedClipIds : [clip.id], noteIndices));
  }} title="MIDI 工具 (Ctrl+Alt+Q)">MIDI 工具</button>;
}

export function MidiToolsDialog() {
  const view = useStore(s => s.midiToolsView);
  const session = useStore(s => s.session);
  if (!view || !session) return null;
  const track = session.tracks.find(t => t.clips.some(c => c.id === view.clipId))
    ?? session.tracks.find(t => t.id === findSceneCell(session, view.clipId)?.trackId);
  const clip = track?.clips.find(c => c.id === view.clipId) ?? findSceneCell(session, view.clipId)?.clip;
  if (!clip || !track) return null;
  return <ToolDialog key={`${clip.id}:${view.page}`} clip={clip} />;
}

function ToolDialog({ clip }: { clip: Clip }) {
  const session = useStore(s => s.session)!;
  const view = useStore(s => s.midiToolsView)!;
  const [page, setPage] = useState(view.page ?? "quantize");
  const [grid, setGrid] = useState<number>(useStore.getState().snap || .25);
  const [gridType, setGridType] = useState("straight");
  const [strength, setStrength] = useState(100);
  const [swing, setSwing] = useState(50);
  const [capture, setCapture] = useState(4096);
  const [captureMode, setCaptureMode] = useState("inside");
  const [ends, setEnds] = useState("off");
  const [random, setRandom] = useState(0);
  const [seed, setSeed] = useState(0);
  const [groove, setGroove] = useState("");
  const [original, setOriginal] = useState(true);
  const [from, setFrom] = useState(session.loop.enabled ? session.loop.startBeat : transportRef.current.positionBeats);
  const [to, setTo] = useState(session.loop.enabled ? session.loop.endBeat : clip.startBeat + clip.lengthBeats);
  const [busy, setBusy] = useState(false);
  const close = () => useStore.setState({ midiToolsView: null });
  const target = { clipId: clip.id, ...(view.noteIndices?.length ? { noteIndices: view.noteIndices } : {}) };
  const noteSelectionPage = page !== "split";
  const stale = noteSelectionPage && view.revision !== undefined && view.revision !== session.revision;
  const run = async (method: string, params: Record<string, unknown>) => {
    setBusy(true);
    try { if (await applyMidiTool(method, params)) close(); } finally { setBusy(false); }
  };
  const num = (label: string, val: number, change: (v: number) => void, min: number, max: number, step = 1) =>
    <label>{label}<input className="input" aria-label={label} type="number" min={min} max={max} step={step} value={val} onChange={e => change(Number(e.target.value))} /></label>;
  const select = (label: string, val: string, change: (v: string) => void, options: [string, string][]) =>
    <label>{label}<select className="input" aria-label={label} value={val} onChange={e => change(e.target.value)}>{options.map(([id, text]) => <option key={id} value={id}>{text}</option>)}</select></label>;
  const scale = effectiveScale(session, clip);
  const keyTarget = clip.scale && !clip.scale.inherited ? { clipId: clip.id } : {};
  const apply = () => {
    if (page === "quantize") return run("midi.quantize", { ...target, grid, gridType, strength: strength / 100, swing: swing / 100,
      captureRange: capture, captureMode, ends, randomTicks: random, seed, fromOriginal: original, ...(groove ? { grooveId: groove } : {}) });
    if (page === "scale") return run("midi.scale_quantize", target);
    if (page === "split") return run("clip.split", { clipId: clip.id, startBeat: from, endBeat: to });
  };
  return <div className="modal-back" onPointerDown={close}>
    <div className="modal midi-tools-dialog" role="dialog" aria-label="MIDI 工具" onPointerDown={e => e.stopPropagation()}>
      <div className="phead"><span className="title">MIDI 工具 · {clip.name}</span><button className="btn small" onClick={close}>关闭</button></div>
      <div className="midi-tools-tabs">{[["quantize", "量化"], ["scale", "音阶与参考"], ["split", "切分"]].map(([id, label]) =>
        <button key={id} className={"btn small" + (page === id ? " on" : "")} onClick={() => setPage(id)}>{label}</button>)}</div>
      <div className="body">
        <p className="label">{view.noteIndices?.length ? `所选 ${view.noteIndices.length} 个音符` : "片段内全部音符"}</p>
        {stale && <p role="alert">音符选择后工程已变化，请关闭后重新选择。</p>}
        <div className="midi-tools-fields">
          {page === "quantize" && <>
            {num("网格（拍）", grid, setGrid, .001, 4096, .001)}
            {select("网格类型", gridType, setGridType, [["straight", "等分"], ["triplet", "三连音"], ["dotted", "附点"]])}
            {num("强度（%）", strength, setStrength, 0, 100)}{num("摇摆（%）", swing, setSwing, 50, 75)}
            {num("捕获范围（拍）", capture, setCapture, 0, 4096, .001)}
            {select("捕获区域", captureMode, setCaptureMode, [["inside", "范围内"], ["outside", "范围外"]])}
            {select("结尾", ends, setEnds, [["off", "保留长度"], ["end", "量化结尾"], ["length", "量化长度"]])}
            {num("随机偏移（tick）", random, setRandom, 0, 960)}{num("随机种子", seed, setSeed, 0, 4294967295)}
            {select("律动网格", groove, setGroove, [["", "等分 / 摇摆"], ...(session.grooves ?? []).map(g => [g.id, g.name] as [string, string])])}
            <label><input type="checkbox" checked={original} onChange={e => setOriginal(e.target.checked)} />以原始时值重新量化</label>
          </>}
          {page === "scale" && <>
            <MidiScaleControls clip={clip} />
            <label><input type="checkbox" checked={!!clip.scale && !clip.scale.inherited} onChange={e => cmd("project.key", e.target.checked
              ? { clipId: clip.id, root: scale.root, mode: scale.mode, fold: scale.fold, snap: scale.snap } : { clipId: clip.id, inherit: true })} />此片段单独设置调式</label>
            {select("参考轨道", session.midiEditor?.referenceMode ?? "auto", mode => { void cmd("project.key", { referenceMode: mode }); }, [["auto", "其他轨道"], ["selected", "指定轨道"], ["off", "关闭"]])}
            {session.midiEditor?.referenceMode === "selected" && session.tracks.map(t => <label key={t.id}>
              <input type="checkbox" checked={session.midiEditor?.referenceTrackIds.includes(t.id) ?? false} onChange={e => {
                const ids = (session.midiEditor?.referenceTrackIds ?? []).filter(id => session.tracks.some(track => track.id === id));
                void cmd("project.key", { referenceTrackIds: e.target.checked ? [...ids, t.id] : ids.filter(id => id !== t.id) });
              }} />{t.name}</label>)}
            <button className="btn small" onClick={() => cmd("project.key", { ...keyTarget, fold: !scale.fold })}>切换音阶折叠</button>
          </>}
          {page === "split" && <>{num("范围起点（拍）", from, setFrom, 0, 1000000, .001)}{num("范围终点（拍）", to, setTo, 0, 1000000, .001)}</>}
        </div>
        <div className="midi-tools-actions">
          {page === "quantize" && <button className="btn" disabled={busy || stale} onClick={() => run("midi.restore_timing", target)}>恢复原始时值</button>}
          <button className="btn primary" disabled={busy || stale || (page === "scale" && scale.mode === "off")} onClick={apply}>应用</button>
        </div>
      </div>
    </div>
  </div>;
}
