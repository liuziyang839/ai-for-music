import { useEffect, useState } from "react";
import { create } from "zustand";
import { backend, cmd, useStore } from "../store";
import { Select } from "./Select";

type Mode = "melody" | "harmony" | "drums";
type Result = { ok: boolean; error?: string; recommendedMode?: Mode; notes?: unknown[];
  candidates?: { bpm?: number; root?: number; mode?: string; score: number; firstBeatSeconds?: number }[];
  elapsedSeconds?: number; secondsPerMinute?: number };
type Status = { running: boolean; progress: number; message?: string; result: Result };
const panel = create<{ clipId: string | null }>(() => ({ clipId: null }));
export const openAudioAnalysis = (clipId: string) => panel.setState({ clipId });
const keyNames = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];

export function AudioAnalysisDialog() {
  const clipId = panel((s) => s.clipId);
  const project = useStore((s) => s.session?.projectPath);
  const clip = useStore((s) => s.session?.tracks.flatMap((t) => t.clips).find((c) => c.id === clipId));
  return clip && clipId ? <AnalysisPanel key={project + clipId} clipId={clipId} name={clip.name} /> : null;
}
function AnalysisPanel({ clipId, name }: { clipId: string; name: string }) {
  const [mode, setMode] = useState<Mode>("melody");
  const [recommendation, setRecommendation] = useState<Mode>();
  const [job, setJob] = useState<{ id: string; kind: string }>();
  const [status, setStatus] = useState<Status>();
  const [error, setError] = useState("");
  const [submitting, setSubmitting] = useState(false);
  const [bends, setBends] = useState(false);
  const [sensitivity, setSensitivity] = useState(.5);
  const [applied, setApplied] = useState(false);
  const busy = submitting || !!(job && (!status || status.running));
  async function start(kind: string) {
    if (busy) return;
    setSubmitting(true); setError(""); setStatus(undefined); setApplied(false);
    const response = await backend.request<{ jobId: string }>(`analysis.${kind}`, { clipId,
      ...(kind === "audio_to_midi" ? { mode, pitchBends: bends,
        ...(mode === "harmony" ? { sensitivity } : {}) } : {}) });
    setSubmitting(false);
    if (response.ok && response.result) setJob({ id: response.result.jobId, kind });
    else { setJob(undefined); setError(response.error || "无法启动分析"); }
  }
  useEffect(() => { void start("inspect"); }, []);
  useEffect(() => {
    if (!job) return;
    let alive = true, timer: ReturnType<typeof setTimeout>;
    async function poll() {
      const response = await backend.request<Status>("jobs.get", { jobId: job!.id });
      if (!alive) return;
      if (!response.ok || !response.result) { setError(response.error || "无法读取任务"); setJob(undefined); return; }
      const next = response.result; setStatus(next);
      if (next.running) timer = setTimeout(poll, 100);
      else if (job!.kind === "inspect" && next.result.ok && next.result.recommendedMode) {
        setRecommendation(next.result.recommendedMode); setMode(next.result.recommendedMode);
      }
    }
    void poll(); return () => { alive = false; clearTimeout(timer); };
  }, [job]);
  async function apply(kind: string, candidate = 0, action?: string) {
    if (!job || busy || applied) return;
    setSubmitting(true);
    const result = await cmd(`analysis.apply_${kind}`, { jobId: job.id, candidate, ...(action ? { action } : {}) });
    setSubmitting(false); if (result) setApplied(true);
  }
  async function cancel() {
    if (!job) return;
    const response = await backend.request("analysis.cancel", { jobId: job.id });
    if (!response.ok) setError(response.error || "取消失败");
  }
  const result = status?.result;
  return <div className="modal-back"><div className="modal" role="dialog" aria-modal="true" aria-label="分析音频" style={{ width: 560 }}>
    <div className="phead"><span className="title">分析音频 · {name}</span>
      <button className="btn small" disabled={busy} onClick={() => panel.setState({ clipId: null })}>关闭</button></div>
    <div className="settings">
      <p>选择转换模式，结果将放入新的 MIDI 轨道。每次应用可以一步撤销。</p>
      <label>转换模式 <Select className="input" value={mode} disabled={busy} onChange={(e) => setMode(e.target.value as Mode)}>
        <option value="melody">旋律（单音）</option><option value="harmony">和声（复音）</option><option value="drums">鼓</option>
      </Select></label>
      {mode === "harmony" && <label>灵敏度 {Math.round(sensitivity * 100)}%
        <input type="range" aria-label="灵敏度" min={0} max={1} step={.01} value={sensitivity}
          disabled={busy} onChange={(e) => setSensitivity(Number(e.target.value))} />
        <small>较低减少误报，较高保留更多弱音和短音。</small>
      </label>}
      {recommendation && <p>推荐：{recommendation === "drums" ? "鼓" : "旋律"}。可按素材选择其他模式。</p>}
      <label><input type="checkbox" disabled={busy || mode !== "melody"} checked={bends} onChange={(e) => setBends(e.target.checked)} />保留滑音和颤音（弯音范围 ±2 半音）</label>
      <div style={{ display: "flex", gap: 8 }}>
        <button className="btn" disabled={busy || !backend.native} onClick={() => start("audio_to_midi")}>转换为 MIDI</button>
        <button className="btn" disabled={busy || !backend.native} onClick={() => start("tempo")}>检测 BPM</button>
        <button className="btn" disabled={busy || !backend.native} onClick={() => start("key")}>检测调式</button>
      </div>
      {busy && <div role="status"><progress max={1} value={status?.progress || 0} /> {Math.round((status?.progress || 0) * 100)}%
        <button className="btn small" disabled={!job || submitting} onClick={cancel}>取消分析</button></div>}
      {(error || (result && !result.ok && !busy)) && <p role="alert">{error || result?.error}</p>}
      {result?.ok && !busy && job?.kind !== "inspect" && <div>
        {result.notes && <><p>识别到 {result.notes.length} 个音符。</p><button className="btn" disabled={applied || submitting || !result.notes.length} onClick={() => apply("midi")}>创建新的 MIDI 轨道</button></>}
        {result.candidates?.map((c, index) => <div key={index} style={{ margin: "12px 0" }}>
          {c.bpm !== undefined ? <><span>{index === 0 ? "首选" : "备选"}：{c.bpm.toFixed(2)} BPM · 第一拍 {c.firstBeatSeconds?.toFixed(3)} 秒 </span>
            <button className="btn small" disabled={applied || submitting} onClick={() => apply("tempo", index, "project")}>设为工程速度</button>{" "}
            <button className="btn small" disabled={applied || submitting} onClick={() => apply("tempo", index, "stretch")}>伸缩到工程网格</button></>
            : <><span>{index + 1}. {keyNames[c.root || 0]} {c.mode === "minor" ? "小调" : "大调"} </span>
              <button className="btn small" disabled={applied || submitting} onClick={() => apply("key", index)}>设为工程调式</button></>}
        </div>)}
        <p>耗时 {result.elapsedSeconds?.toFixed(2)} 秒 · 每分钟音频 {result.secondsPerMinute?.toFixed(2)} 秒</p>
        {applied && <p role="status">已应用，可使用撤销恢复。</p>}
      </div>}
    </div></div></div>;
}

export function AnalysisNotices() {
  const [notices, setNotices] = useState<{ name: string; text: string }[]>();
  const [error, setError] = useState("");
  async function load() {
    const response = await backend.request<{ notices: { name: string; text: string }[] }>("analysis.models", { licenses: true });
    if (response.ok && response.result) setNotices(response.result.notices); else setError(response.error || "无法读取许可证");
  }
  return <details onToggle={(e) => { if (e.currentTarget.open && !notices) void load(); }}><summary>关于 · 本地音频处理与第三方声明</summary>
    <p>ONNX Runtime 1.23.2（MIT，Microsoft） · Basic Pitch 0.4.0（Apache-2.0，Spotify AB）。CPU 本地处理。</p>
    <p>SCNet / SCNet-large INT8 音轨分离模型：作者明确授予权重 MIT 许可，ONNX 转换由 audiojs 提供（MIT）。训练数据 MUSDB18-HQ 有研究／教育用途限制；权重本身为 MIT。</p>
    <p>人声音高采用本项目 TD-PSOLA；复音回退采用 Rubber Band 4.0.0 R3（GPL-2.0-or-later）。Signalsmith Stretch 1.3.2（MIT）用于引擎比较。</p>
      <p>ARA 2 使用 Celemony ARA SDK 2.3.0（Apache-2.0）及 JUCE 宿主支持。ARA 插件在主进程中运行。</p>
      <p><a href="https://github.com/Celemony/ARA_SDK/tree/releases/2.3.0" target="_blank" rel="noreferrer">ARA SDK 来源</a></p>
    <p><a href="https://github.com/breakfastquay/rubberband/tree/v4.0.0" target="_blank" rel="noreferrer">Rubber Band 来源</a>{" · "}
      <a href="https://github.com/Signalsmith-Audio/signalsmith-stretch" target="_blank" rel="noreferrer">Signalsmith Stretch 来源</a></p>
    <p><a href="https://github.com/microsoft/onnxruntime" target="_blank" rel="noreferrer">ONNX Runtime 来源</a>{" · "}
      <a href="https://github.com/spotify/basic-pitch/tree/v0.4.0" target="_blank" rel="noreferrer">Basic Pitch 来源</a></p>
    {error && <p role="alert">{error}</p>}{notices?.map((n) => <details key={n.name}><summary>{n.name}</summary><pre style={{ whiteSpace: "pre-wrap", maxHeight: 240, overflow: "auto" }}>{n.text}</pre></details>)}
  </details>;
}
