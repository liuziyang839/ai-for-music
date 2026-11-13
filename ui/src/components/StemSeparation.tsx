import { useEffect, useState } from "react";
import { create } from "zustand";
import { backend, cmd, useStore } from "../store";
import { Group, Readout } from "./device/kit";
import "./stem-separation.css";

type Mode = "four" | "vocals" | "instrumental";
type Quality = "fast" | "high";
type Status = { running: boolean; progress: number; message?: string; remainingSeconds?: number;
  provider?: string; device?: string; threads?: number; fallbackReason?: string;
  result?: { ok: boolean; cancelled?: boolean; error?: string; folderId?: string; elapsedSeconds?: number } };
const panel = create<{ clipId: string | null; open: boolean }>(() => ({ clipId: null, open: false }));
export const openStemSeparation = (clipId: string) => panel.setState({ clipId, open: true });

export function estimatedSeparationSeconds(seconds: number, quality: Quality) {
  const segment = 485100, step = Math.floor(segment / 4), border = segment - step;
  const frames = Math.max(1, Math.round(seconds * 44100));
  const padded = frames + (frames > 2 * border ? 2 * border : 0);
  return 6 + Math.max(1, Math.ceil((padded - segment) / step) + 1) * (quality === "fast" ? 1.2 : 3.0);
}
const duration = (seconds: number) => seconds >= 60 ? `${Math.ceil(seconds / 60)} 分钟` : `${Math.ceil(seconds)} 秒`;

function useStatus(jobId?: string) {
  const [status, setStatus] = useState<Status>();
  const [error, setError] = useState("");
  useEffect(() => {
    setStatus(undefined); setError("");
    if (!jobId) return;
    let alive = true, timer: ReturnType<typeof setTimeout>;
    async function poll() {
      try {
        const response = await backend.request<Status>("stems.status", { jobId });
        if (!alive) return;
        if (!response.ok || !response.result) { setError(response.error || "无法读取分离进度"); return; }
        setStatus(response.result);
        if (response.result.running) timer = setTimeout(poll, 250);
      } catch { if (alive) setError("无法连接分离任务，请稍后重试"); }
    }
    void poll(); return () => { alive = false; clearTimeout(timer); };
  }, [jobId]);
  return { status, error };
}

export function StemSeparationTask({ jobId }: { jobId: string }) {
  const { status, error } = useStatus(jobId);
  return <span className="item job" role="status">
    {error || `正在分离音轨 ${Math.round((status?.progress || 0) * 100)}%`}
    {!!status?.remainingSeconds && ` · 剩余约 ${duration(status.remainingSeconds)}`}
    <button className="btn flat small" onClick={() => void backend.request("stems.cancel", { jobId })}>取消分离</button>
  </span>;
}

export function StemSeparationDialog() {
  const { clipId } = panel();
  const project = useStore((s) => s.session?.projectPath);
  return clipId ? <SeparationPanel key={project + clipId} clipId={clipId} /> : null;
}

function SeparationPanel({ clipId }: { clipId: string }) {
  const open = panel((s) => s.open);
  const clip = useStore((s) => s.session?.tracks.flatMap((t) => t.clips).find((c) => c.id === clipId));
  const bpm = useStore((s) => s.session?.bpm || 120);
  const playing = useStore((s) => s.session?.playing || s.session?.recording || false);
  const [mode, setMode] = useState<Mode>("four");
  const [quality, setQuality] = useState<Quality>("fast");
  const [lossless, setLossless] = useState(true);
  const [jobId, setJob] = useState<string>();
  const [submitting, setSubmitting] = useState(false);
  const [error, setError] = useState("");
  const [estimate, setEstimate] = useState<{ estimatedSeconds: number; measured?: boolean; provider?: string }>();
  const { status, error: pollError } = useStatus(jobId);
  useEffect(() => {
    let alive = true;
    setEstimate(undefined);
    if (open && backend.native) void backend.request<{ estimatedSeconds: number; measured?: boolean; provider?: string }>("stems.estimate", { clipId, quality })
      .then((response) => { if (alive && response.ok && response.result) setEstimate(response.result); }).catch(() => {});
    return () => { alive = false; };
  }, [open, clipId, quality, playing, jobId, status?.running]);
  const busy = submitting || !!jobId && (!status || status.running);
  async function start() {
    if (busy) return;
    setSubmitting(true); setError("");
    try {
      const result = await cmd<{ jobId: string }>("stems.separate", { clipId, mode, quality, lossless });
      if (result) setJob(result.jobId); else setError("无法启动音轨分离，请检查片段后重试");
    } finally { setSubmitting(false); }
  }
  async function cancel() {
    const response = await backend.request("stems.cancel", { jobId });
    if (!response.ok) setError(response.error || "取消分离失败");
  }
  if (!open || !clip) return null;
  const expectedSeconds = estimate?.estimatedSeconds ?? estimatedSeparationSeconds(clip.lengthBeats * 60 / bpm, quality);
  const result = status?.result;
  return <div className="modal-back"><section className="modal stem-separation" role="dialog" aria-modal="true" aria-label="分离音轨">
    <div className="phead"><span className="title">分离音轨 · {clip.name}</span>
      <button className="btn small" onClick={() => panel.setState({ open: false })}>关闭</button></div>
    <div className="stem-separation-body">
      <p>结果放入新的文件夹轨，原片段静音并保留。完成后可一步撤销。</p>
      <fieldset disabled={busy} className="stem-separation-options">
        <Group title="分离方案"><div className="dev-seg vertical" role="group" aria-label="分离方案">
          {([["four", "人声 / 鼓 / 贝斯 / 其他"], ["vocals", "只提取人声（人声 + 伴奏）"], ["instrumental", "去除人声（只保留伴奏）"]] as const)
            .map(([value, label]) => <button key={value} type="button" aria-pressed={mode === value} onClick={() => setMode(value)}>{label}</button>)}
        </div></Group>
        <Group title="质量"><div className="dev-seg" role="group" aria-label="分离质量">
          <button type="button" aria-pressed={quality === "fast"} onClick={() => setQuality("fast")}>快速</button>
          <button type="button" aria-pressed={quality === "high"} onClick={() => setQuality("high")}>高质量</button>
        </div></Group>
        <Group title="重建"><button type="button" className="dev-toggle" aria-pressed={lossless} onClick={() => setLossless(!lossless)}>无损重建</button>
          <small>将残差并入其他或伴奏，避免分离时丢失声音。</small></Group>
      </fieldset>
      <div className="dev-row"><Readout label={busy ? "预计剩余" : "预计耗时"} value={duration(busy ? status?.remainingSeconds || expectedSeconds : expectedSeconds)} />
        <Readout label="处理进度" value={`${Math.round((status?.progress || 0) * 100)}%`} /></div>
      <small role="status">{status?.provider === "DmlExecutionProvider" ? `GPU · ${status.device || "DirectML"}`
        : status?.provider === "CPUExecutionProvider" ? status.fallbackReason ? "已改用 CPU" : "CPU"
        : "自动选择 CPU / GPU"}{!busy && estimate?.measured ? " · 按本机实测估算" : ""}</small>
      {busy && <div role="status"><progress aria-label="音轨分离进度" max={1} value={status?.progress || 0} />
        <span>{status?.message || "正在准备音轨"}</span></div>}
      {(error || pollError || result && !result.ok) && <p role="alert">{error || pollError || result?.error}</p>}
      {result?.ok && <p role="status">音轨已放入文件夹，可使用撤销恢复。</p>}
      <div className="stem-separation-actions">
        {busy ? <button className="btn" disabled={!jobId || submitting} onClick={cancel}>取消分离</button>
          : <button className="btn on" disabled={!backend.native} onClick={start}>开始分离</button>}
      </div>
    </div>
  </section></div>;
}
