import { useEffect, useState } from "react";
import { create } from "zustand";
import type { Clip, Session, TempoCurve } from "../bridge/types";
import { formatTime, snapBeat } from "../lib/music";
import { backend, cmd, useStore } from "../store";
import { Group, Readout } from "./device/kit";
import "./smart-tempo.css";
import { Select } from "./Select";

type Preview = { clipId: string; curve?: TempoCurve; duration: number; expectedRevision: number;
  affectedClips: { clipId: string; name: string; trackName: string }[] };
type Status = { running: boolean; progress: number; message?: string;
  result?: { ok: boolean; error?: string; cancelled?: boolean } };
const panel = create<{ clipId?: string; open: boolean; jobId?: string; preview?: Preview }>(() => ({ open: false }));
export function openSmartTempo(clipId: string) {
  const previous = panel.getState();
  panel.setState({ clipId, open: true, ...(previous.clipId === clipId ? {} : { jobId: undefined, preview: undefined }) });
}

async function loadPreview(clipId: string, jobId?: string) {
  const response = await backend.request<Preview>("tempo.get_curve", { clipId, ...(jobId ? { jobId } : {}) });
  if (!response.ok || !response.result) {
    if (panel.getState().clipId === clipId && panel.getState().jobId === jobId) panel.setState({ preview: undefined });
    throw new Error(response.error || "无法读取智能速度");
  }
  const current = panel.getState();
  if (current.clipId === clipId && current.jobId === jobId
      && response.result.expectedRevision >= (current.preview?.expectedRevision ?? -1))
    panel.setState({ preview: response.result });
}

async function correctCurve(clipId: string, curve: TempoCurve, revision: number) {
  const result = await cmd("tempo.set_curve", { clipId, jobId: panel.getState().jobId,
    beats: curve.beats, downbeatIndex: curve.downbeatIndex }, revision);
  if (result) {
    panel.setState({ jobId: undefined });
    await loadPreview(clipId);
  }
}

export function SmartTempoDialog() {
  const { clipId, open } = panel();
  const project = useStore((s) => s.session?.projectPath);
  return open && clipId ? <TempoPanel key={project + clipId} clipId={clipId} /> : null;
}

function TempoPanel({ clipId }: { clipId: string }) {
  const session = useStore((s) => s.session);
  const clip = session?.tracks.flatMap((t) => t.clips).find((c) => c.id === clipId);
  const { jobId, preview } = panel();
  const [mode, setMode] = useState<"adapt" | "conform">("adapt");
  const [policy, setPolicy] = useState<"time" | "bars">("time");
  const [status, setStatus] = useState<Status>();
  const [pending, setPending] = useState(false);
  const [error, setError] = useState("");
  const [applied, setApplied] = useState(false);
  const [selected, setSelected] = useState(0);
  const [drag, setDrag] = useState<{ index: number; x: number; seconds: number; revision: number }>();
  const curve = preview?.clipId === clipId ? preview.curve : undefined;
  const busy = pending || !!jobId && (!status || status.running);
  const editable = !busy && !session?.recording && !applied
    && (!preview || preview.expectedRevision === session?.revision);

  useEffect(() => {
    let live = true;
    const related = session?.jobs.slice().reverse().find((job) => job.method === "tempo.detect_curve"
      && job.clipId === clipId && (job.running || job.result?.ok));
    const id = jobId || (!clip?.smartTempo ? related?.jobId : undefined);
    if (id && id !== jobId) panel.setState({ jobId: id });
    if (related?.jobId !== id || !related?.running)
      void loadPreview(clipId, id).then(() => { if (live) setError(""); })
        .catch((reason) => { if (live) setError(String(reason.message)); });
    return () => { live = false; };
  }, [clipId, session?.revision, session?.jobs]);

  useEffect(() => {
    if (!jobId) return;
    let alive = true, timer: ReturnType<typeof setTimeout>;
    const poll = async () => {
      try {
        const response = await backend.request<Status>("jobs.get", { jobId });
        if (!alive) return;
        if (!response.ok || !response.result) throw new Error(response.error || "无法读取分析任务");
        setStatus(response.result);
        if (response.result.running) timer = setTimeout(poll, 100);
        else if (response.result.result?.ok) { await loadPreview(clipId, jobId); if (alive) setError(""); }
        else if (!response.result.result?.cancelled) setError(response.result.result?.error || "智能速度分析失败");
      } catch (reason) { if (alive) setError(reason instanceof Error ? reason.message : String(reason)); }
    };
    void poll();
    return () => { alive = false; clearTimeout(timer); };
  }, [clipId, jobId]);

  async function analyze() {
    setPending(true); setError(""); setApplied(false);
    try {
      const response = await backend.request<{ jobId: string }>("tempo.detect_curve", { clipId });
      if (!response.ok || !response.result) throw new Error(response.error || "无法开始分析");
      setStatus({ running: true, progress: 0 });
      panel.setState({ jobId: response.result.jobId, preview: undefined });
    } catch (reason) { setError(reason instanceof Error ? reason.message : String(reason)); }
    finally { setPending(false); }
  }

  async function apply() {
    if (!preview || !curve) return;
    setPending(true); setError("");
    try {
      const result = await cmd(mode === "adapt" ? "tempo.adapt_to_clip" : "tempo.conform_clip",
        { clipId, jobId, beats: curve.beats, downbeatIndex: curve.downbeatIndex, otherContent: policy }, preview.expectedRevision);
      if (result) { setApplied(true); panel.setState({ jobId: undefined }); }
      else setError("应用失败，请刷新分析结果后重试");
    } finally { setPending(false); }
  }

  async function moveBeat(index: number, seconds: number, revision: number) {
    if (!curve || !preview) return;
    const updated = { ...curve, beats: curve.beats.map((beat, i) => i === index ? { ...beat, seconds } : beat) };
    await correctCurve(clipId, updated, revision);
  }

  if (!clip || !session) return null;
  const duration = preview?.duration || clip.lengthSeconds || clip.lengthBeats * 60 / session.bpm;
  const curveRevision = preview?.expectedRevision ?? session.revision;
  return <div className="modal-back"><section className="modal smart-tempo" role="dialog" aria-modal="true" aria-label="智能速度">
    <div className="phead"><span className="title">智能速度 · {clip.name}</span>
      <button className="btn small" onClick={() => panel.setState({ open: false })}>关闭</button></div>
    <div className="smart-tempo-body">
      <Group title="处理方式"><div className="dev-seg" role="group" aria-label="智能速度模式">
        <button aria-pressed={mode === "adapt"} disabled={busy} onClick={() => setMode("adapt")}>跟随演奏</button>
        <button aria-pressed={mode === "conform"} disabled={busy} onClick={() => setMode("conform")}>对齐到工程速度</button>
      </div><small>{mode === "adapt" ? "用演奏拍点生成工程速度曲线。" : "将演奏拍点对齐到工程网格，音频使用保持音高的 Warp。"}</small></Group>
      <div className="smart-tempo-actions"><button className="btn" disabled={!backend.native || busy || session.recording} onClick={() => void analyze()}>分析速度</button>
        {busy && jobId && <button className="btn" onClick={() => void backend.request("analysis.cancel", { jobId })}>取消分析</button>}
        {status?.running && <progress aria-label="智能速度分析进度" max={1} value={status.progress} />}</div>
      {curve && <>
        <div className="dev-row"><Readout label="拍点" value={String(curve.beats.length)} />
          {curve.bpm !== undefined && <Readout label="中位速度" value={curve.bpm.toFixed(1)} unit="BPM" />}
          <Readout label="拍点置信度" value={`${Math.round(curve.confidence * 100)}%`} />
          <Readout label="第一拍置信度" value={`${Math.round(curve.downbeatConfidence * 100)}%`} /></div>
        <div className="smart-tempo-timeline"><div className="smart-tempo-wave" aria-label="片段拍点，拖动修正" style={{ width: Math.max(620, curve.beats.length * 22) }}>
          <svg viewBox={`0 0 ${duration} 1`} preserveAspectRatio="none" aria-hidden="true"><polyline
            points={curve.beats.map((beat, i) => `${beat.seconds},${i + 1 < curve.beats.length ? .9 - .7 * Math.min(1, .3 / (curve.beats[i + 1].seconds - beat.seconds)) : .5}`).join(" ")} /></svg>
          {curve.beats.map((beat, index) => <button key={index} className={"smart-tempo-beat" + (beat.downbeat ? " downbeat" : "") + (selected === index ? " selected" : "")}
            aria-label={`拍点 ${index + 1}`} title={`${formatTime(beat.seconds)}${beat.downbeat ? " · 小节第一拍" : ""}`}
            style={{ left: `${100 * (drag?.index === index ? drag.seconds : beat.seconds) / duration}%` }}
            disabled={!editable} onClick={() => setSelected(index)}
            onPointerDown={(event) => {
              if (event.button !== 0) return;
              event.currentTarget.setPointerCapture(event.pointerId); setSelected(index);
              setDrag({ index, x: event.clientX, seconds: beat.seconds, revision: curveRevision });
            }}
            onPointerMove={(event) => {
              if (drag?.index !== index) return;
              const seconds = beat.seconds + (event.clientX - drag.x) * duration / event.currentTarget.parentElement!.clientWidth;
              const min = index ? curve.beats[index - 1].seconds + curve.beatUnit * .2 : 0;
              const max = index + 1 < curve.beats.length ? curve.beats[index + 1].seconds - curve.beatUnit * .2 : duration;
              setDrag({ ...drag, seconds: Math.max(min, Math.min(max, seconds)) });
            }} onPointerUp={() => { if (drag?.index === index) { void moveBeat(index, drag.seconds, drag.revision); setDrag(undefined); } }}
            onPointerCancel={() => setDrag(undefined)}
            onKeyDown={(event) => {
              if (event.key === "ArrowLeft" || event.key === "ArrowRight") {
                event.preventDefault(); void moveBeat(index, beat.seconds + (event.key === "ArrowLeft" ? -1 : 1) * (event.shiftKey ? .01 : .001), curveRevision);
              }
            }}>{index + 1}</button>)}
        </div></div>
        <div className="smart-tempo-actions"><label>第一拍位置 <Select aria-label="第一拍位置" className="input" value={curve.downbeatIndex} disabled={!editable}
          onChange={(event) => void correctCurve(clipId, { ...curve, downbeatIndex: Number(event.target.value) }, curveRevision)}>
          {Array.from({ length: curve.beatsPerBar }, (_, index) => <option key={index} value={index}>拍点 {index + 1}</option>)}
        </Select></label><small>拖动拍点或用方向键微调，Shift 加大步长。</small></div>
      </>}
      {mode === "adapt" && <Group title="其他内容"><div className="dev-seg vertical" role="group" aria-label="其他内容位置">
        <button aria-pressed={policy === "time"} disabled={busy} onClick={() => setPolicy("time")}>保持时间位置（不变声）</button>
        <button aria-pressed={policy === "bars"} disabled={busy} onClick={() => setPolicy("bars")}>跟随小节</button>
      </div><ul className="smart-tempo-affected" aria-label="受影响的片段">
        {preview?.affectedClips.map((item) => <li key={item.clipId}>{item.trackName} · {item.name}</li>)}
      </ul>{preview && !preview.affectedClips.length && <small>工程中没有其他片段。</small>}</Group>}
      {error && <p role="alert">{error}</p>}
      {applied && <p role="status">已应用智能速度，可一步撤销。</p>}
      <div className="smart-tempo-actions"><button className="btn on" disabled={!curve || !editable} onClick={() => void apply()}>应用智能速度</button></div>
    </div>
  </section></div>;
}

export function SmartTempoSettings() {
  const [enabled, setEnabled] = useState(false);
  const [pending, setPending] = useState(false);
  useEffect(() => { void backend.request<{ autoAnalyzeRecording: boolean }>("tempo.settings").then((response) => {
    if (response.ok) setEnabled(!!response.result?.autoAnalyzeRecording);
  }); }, []);
  return <Group title="智能速度"><button className="dev-toggle" aria-pressed={enabled} disabled={pending || !backend.native}
    onClick={async () => {
      setPending(true);
      try { const response = await backend.request("tempo.settings_set", { autoAnalyzeRecording: !enabled });
        if (response.ok) setEnabled(!enabled); else useStore.getState().toast(response.error || "无法保存设置", "error");
      } finally { setPending(false); }
    }}>自由录音后自动分析速度</button></Group>;
}

export function SmartTempoClipBeats({ clip, session, top, ppb, scroll }: {
  clip: Clip; session: Session; top: number; ppb: number; scroll: number;
}) {
  const active = panel((state) => state.clipId === clip.id ? state : undefined);
  const curve = (active?.preview?.expectedRevision === session.revision ? active.preview.curve : undefined) || clip.smartTempo;
  const [positions, setPositions] = useState<number[]>([]);
  const [drag, setDrag] = useState<{ index: number; x: number; dx: number; revision: number }>();
  useEffect(() => {
    let live = true;
    if (!curve) { setPositions([]); return; }
    const seconds = curve.beats.map((beat) => (clip.startSeconds || 0) + beat.seconds);
    void Promise.all(Array.from({ length: Math.ceil(seconds.length / 64) }, (_, i) =>
      backend.request<{ beat: number }[]>("tempo.convert", { seconds: seconds.slice(i * 64, (i + 1) * 64) })))
      .then((responses) => { if (live) setPositions(responses.flatMap((response) => response.result?.map((point) => point.beat) || [])); })
      .catch(() => { if (live) setPositions([]); });
    return () => { live = false; };
  }, [curve, session.revision, clip.startSeconds]);
  if (!curve || positions.length !== curve.beats.length) return null;
  return <div className="smart-tempo-clip-beats" style={{ top }} aria-label="片段智能速度拍点">
    {positions.map((beat, index) => <button key={index} aria-label={`片段拍点 ${index + 1}`}
      className={"smart-tempo-clip-beat" + (index % curve.beatsPerBar === curve.downbeatIndex ? " downbeat" : "")}
      style={{ left: (beat - scroll) * ppb + (drag?.index === index ? drag.dx : 0) }} disabled={session.recording}
      title={`${formatTime(curve.beats[index].seconds)} · 拖动修正，Shift 取消吸附`}
      onDoubleClick={(event) => { event.stopPropagation(); openSmartTempo(clip.id); }}
      onPointerDown={(event) => {
        event.stopPropagation(); event.currentTarget.setPointerCapture(event.pointerId);
        setDrag({ index, x: event.clientX, dx: 0, revision: session.revision });
      }} onPointerMove={(event) => { if (drag?.index === index) { event.stopPropagation(); setDrag({ ...drag, dx: event.clientX - drag.x }); } }}
      onPointerUp={async (event) => {
        event.stopPropagation();
        if (drag?.index !== index) return;
        const captured = drag; setDrag(undefined);
        if (Math.abs(captured.dx) < 2) return;
        const target = snapBeat(beat + captured.dx / ppb, event.shiftKey ? 0 : useStore.getState().snap, session);
        const response = await backend.request<{ seconds: number }[]>("tempo.convert", { beats: [target] });
        if (!response.ok || !response.result) return;
        const updated = { ...curve, beats: curve.beats.map((point, i) => i === index
          ? { ...point, seconds: response.result![0].seconds - (clip.startSeconds || 0) } : point) };
        if (active) await correctCurve(clip.id, updated, captured.revision);
        else await cmd("tempo.set_curve", { clipId: clip.id, beats: updated.beats, downbeatIndex: updated.downbeatIndex }, captured.revision);
      }} onPointerCancel={() => setDrag(undefined)} />)}
  </div>;
}
