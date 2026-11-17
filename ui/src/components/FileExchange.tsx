import { useState, type ReactNode } from "react";
import { backend, cmd, transportRef, useStore } from "../store";
import { Select } from "./Select";

export async function openMidiImport(startBeat = 0) {
  const path = await backend.dialog("import_midi", "导入 MIDI 文件");
  if (path) useStore.getState().set({ midiImport: { path, startBeat } });
}

export async function dropMidiFile(file: File, startBeat: number) {
  try {
    if (!/\.midi?$/i.test(file.name)) throw new Error("请选择 .mid 或 .midi 文件");
    if (file.size > 1024 * 1024) throw new Error("MIDI 文件不能超过 1 MiB");
    const bytes = new Uint8Array(await file.arrayBuffer());
    let binary = "";
    for (let i = 0; i < bytes.length; i += 32768) binary += String.fromCharCode(...bytes.subarray(i, i + 32768));
    useStore.getState().set({ midiImport: { name: file.name, dataBase64: btoa(binary), startBeat } });
  } catch (error) { useStore.getState().toast(String(error), "error"); }
}

export function openMidiExport() { useStore.getState().set({ showMidiExport: true }); }
export function openMixExport(bounds?: Record<string, unknown>) {
  const session = useStore.getState().session;
  if (!session) return;
  const loop = session.loop.enabled && session.loop.endBeat > session.loop.startBeat;
  useStore.getState().set({ mixExport: bounds ?? {
    startBeat: loop ? session.loop.startBeat : 0,
    endBeat: loop ? session.loop.endBeat : Math.max(4, session.lengthBeats + 4),
  } });
}
/** Export what one cue's headphones hear (render.cue), over the loop or the whole song. */
export function openCueExport(cueId: string) {
  openMixExport();
  const bounds = useStore.getState().mixExport;
  if (bounds) useStore.getState().set({ mixExport: { ...bounds, cueId } });
}

function Shell({ title, close, children }: { title: string; close: () => void; children: ReactNode }) {
  return <div className="modal-back" onPointerDown={close}><div className="modal" role="dialog" aria-modal="true" aria-label={title}
    style={{ width: 510, padding: 20 }} onPointerDown={e => e.stopPropagation()} onKeyDown={e => e.stopPropagation()}>
    <div className="phead"><span className="title">{title}</span><button className="btn small" onClick={close}>关闭</button></div>
    <div style={{ display: "grid", gap: 14, paddingTop: 16 }}>{children}</div>
  </div></div>;
}

export function AudioFormatOptions({ format, setFormat, rate, setRate, bits, setBits }: {
  format: string; setFormat: (format: string) => void; rate: number; setRate: (rate: number) => void;
  bits: number; setBits: (bits: number) => void;
}) {
  return <>
    <label>格式 <Select className="input" value={format} onChange={e => { setFormat(e.target.value); if (e.target.value === "flac") setBits(24); }}>
      <option value="wav">WAV</option><option value="flac">FLAC（无损）</option>
    </Select></label>
    <label>采样率 <Select className="input" value={rate} onChange={e => setRate(Number(e.target.value))}>
      <option value={44100}>44.1 kHz</option><option value={48000}>48 kHz</option><option value={96000}>96 kHz</option>
    </Select></label>
    <label>位深 <Select className="input" value={bits} onChange={e => setBits(Number(e.target.value))}>
      <option value={24}>24 位 PCM</option>{format === "wav" && <option value={32}>32 位浮点</option>}
    </Select></label>
  </>;
}

function MidiImportDialog() {
  const draft = useStore(s => s.midiImport)!;
  const [tempo, setTempo] = useState(false), [meter, setMeter] = useState(false);
  const [beat, setBeat] = useState(draft.startBeat);
  const [busy, setBusy] = useState(false);
  const close = () => { if (!busy) useStore.getState().set({ midiImport: null }); };
  const apply = async () => {
    setBusy(true);
    const result = await cmd<{ trackIds: string[]; clipIds: string[] }>("midi.import", {
      ...draft, startBeat: beat, adoptTempo: tempo, adoptTimeSignatures: meter,
    });
    setBusy(false);
    if (result) {
      useStore.getState().set({ midiImport: null, selectedTrackId: result.trackIds[0] ?? null, selectedClipIds: result.clipIds });
      useStore.getState().toast("MIDI 已导入 · Ctrl+Z 撤销整次导入");
    }
  };
  return <Shell title="导入 MIDI" close={close}>
    <div>{draft.name ?? draft.path?.split(/[\\/]/).pop()}</div>
    <label>插入位置（四分音符拍，从 0 起） <input className="input" type="number" min={0} max={1000000} value={beat}
      onChange={e => setBeat(Number(e.target.value))} /></label>
    <button className="btn small" onClick={() => setBeat(transportRef.current.positionBeats)}>使用播放头位置</button>
    <label><input type="checkbox" checked={tempo} onChange={e => setTempo(e.target.checked)} /> 采用文件速度图</label>
    <label><input type="checkbox" checked={meter} onChange={e => setMeter(e.target.checked)} /> 采用文件拍号图</label>
    <p>文件轨道分别创建乐器轨，同轨不同 MIDI 通道放在独立片段。勾选速度或拍号时，会替换插入位置及之后的对应工程图。</p>
    <button className="btn primary" disabled={busy || !Number.isFinite(beat) || beat < 0} onClick={apply}>导入 · 一次撤销</button>
  </Shell>;
}

function MidiExportDialog() {
  const session = useStore(s => s.session)!;
  const ids = useStore(s => s.selectedClipIds);
  const trackId = useStore(s => s.selectedTrackId);
  const midiIds = session.tracks.flatMap(t => t.clips).filter(c => c.type === "midi" && ids.includes(c.id)).map(c => c.id);
  const [scope, setScope] = useState(midiIds.length ? "clips" : trackId ? "track" : "project");
  const [busy, setBusy] = useState(false);
  const close = () => { if (!busy) useStore.getState().set({ showMidiExport: false }); };
  const apply = async () => {
    setBusy(true);
    const path = await backend.dialog("export_midi", "导出标准 MIDI（选择新文件名）");
    if (useStore.getState().session?.projectPath !== session.projectPath) {
      useStore.getState().toast("工程已切换，请重新选择导出范围", "error"); setBusy(false); return;
    }
    if (path) {
      const result = await cmd<{ path: string }>("midi.export", { path, scope,
        ...(scope === "track" ? { trackId } : scope === "clips" ? { clipIds: midiIds } : {}) });
      if (result) { useStore.getState().toast(`MIDI 已导出：${result.path}`); useStore.getState().set({ showMidiExport: false }); }
    }
    setBusy(false);
  };
  return <Shell title="导出标准 MIDI" close={close}>
    <label>范围 <Select className="input" value={scope} onChange={e => setScope(e.target.value)}>
      <option value="project">整个工程</option><option value="track" disabled={!trackId}>当前轨道</option>
      <option value="clips" disabled={!midiIds.length}>所选 MIDI 片段</option>
    </Select></label>
    <p>保留工程绝对拍位置，带完整速度图和拍号。循环与裁剪会展开为可见音符。文件不会覆盖已有 MIDI。</p>
    <button className="btn primary" disabled={busy || scope === "clips" && !midiIds.length || scope === "track" && !trackId} onClick={apply}>选择文件并导出</button>
  </Shell>;
}

function MixExportDialog() {
  const bounds = useStore(s => s.mixExport)!;
  const [format, setFormat] = useState("wav"), [rate, setRate] = useState(48000), [bits, setBits] = useState(24);
  const [busy, setBusy] = useState(false);
  const cue = useStore(s => s.session?.cues?.find((c) => c.id === bounds.cueId));
  const close = () => { if (!busy) useStore.getState().set({ mixExport: null }); };
  const apply = async () => {
    setBusy(true);
    const result = await cmd(cue ? "render.cue" : "render.start", { ...bounds, format, sampleRate: rate, bitDepth: bits });
    setBusy(false);
    if (result) { useStore.getState().set({ mixExport: null }); useStore.getState().toast(cue ? `正在导出耳返「${cue.name}」…` : "正在导出混音…"); }
  };
  return <Shell title={cue ? `导出耳返混音 · ${cue.name}` : "导出混音"} close={close}>
    <AudioFormatOptions {...{ format, setFormat, rate, setRate, bits, setBits }} />
    <p>导出到工程 Exports 文件夹。{cue ? "只含这个耳返听到的声音（发送电平、耳返总量和耳返节拍器），主混音不变。" : ""}{bounds.markerId ? "范围：所选段落。" : bounds.chainId ? "范围：所选播放顺序。" : `范围：第 ${Number(bounds.startBeat).toFixed(2)} 至 ${Number(bounds.endBeat).toFixed(2)} 拍。`}</p>
    <button className="btn primary" disabled={busy} onClick={apply}>导出</button>
  </Shell>;
}

export function FileExchange() {
  const draft = useStore(s => s.midiImport), midi = useStore(s => s.showMidiExport), mix = useStore(s => s.mixExport);
  const project = useStore(s => s.session?.projectPath);
  if (!project) return null;
  return <>{draft && <MidiImportDialog key={`${project}:${draft.path ?? draft.name}`} />}
    {midi && <MidiExportDialog key={project} />}{mix && <MixExportDialog key={project} />}</>;
}
