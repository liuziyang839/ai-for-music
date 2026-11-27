import { useEffect, useState } from "react";
import type { StemModelProgress, StemModelStatus, StemSeparationTier } from "../bridge/types";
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

const TIERS: { id: StemSeparationTier; label: string; tip: string; model: string; badge?: string }[] = [
  { id: "fast", label: "快速", tip: "四轨分离，速度最快，适合先听听效果", model: "SCNet" },
  { id: "quality", label: "高质量", tip: "四轨分离，鼓和贝斯更干净，耗时约两倍", model: "SCNet-large" },
  { id: "vocals", label: "人声专用", tip: "只分人声和伴奏，人声最干净、残留最少", model: "Mel-Band RoFormer", badge: "最佳人声" },
];
const mb = (bytes: number) => bytes >= 1e9 ? `${(bytes / 1e9).toFixed(1)} GB` : `${Math.round(bytes / 1e6)} MB`;

/** Separation model tiers and the explicit, resumable download of optional models. */
function useStemModels(open: boolean) {
  const [models, setModels] = useState<StemModelStatus[] | null>(null);
  const [download, setDownload] = useState<(StemModelProgress) | null>(null);
  const refresh = async () => {
    const r = await backend.request<{ tiers: StemModelStatus[] }>("stems.models_status", {});
    if (r.ok && r.result) setModels(r.result.tiers);
  };
  useEffect(() => { if (open) void refresh(); }, [open]);
  useEffect(() => {
    if (!download?.jobId) return;
    let alive = true, timer: ReturnType<typeof setTimeout>;
    const off = backend.on?.("afm_stem_model_progress", (p: StemModelProgress) => { if (alive && p.jobId === download.jobId) setDownload(p); });
    // Polling covers hosts that do not push progress events.
    const poll = async () => {
      const r = await backend.request<StemModelProgress & { running: boolean }>("jobs.get", { jobId: download.jobId });
      if (!alive) return;
      if (r.ok && r.result) {
        setDownload((d) => d && d.jobId === download.jobId ? { ...d, ...r.result, jobId: d.jobId, id: d.id } : d);
        if (!r.result.running) { void refresh(); return; }
      }
      timer = setTimeout(poll, 400);
    };
    void poll();
    return () => { alive = false; clearTimeout(timer); off?.(); };
  }, [download?.jobId]);
  useEffect(() => {
    if (download?.state === "completed") {
      void refresh();
      useStore.getState().toast("人声专用模型已下载并校验，可以开始分离");
      setDownload(null);
    } else if (download?.state === "cancelled") setDownload(null);
  }, [download?.state]);
  const startDownload = async (m: StemModelStatus) => {
    const r = await cmd<{ jobId: string; id: string }>("stems.model_download", { id: m.id });
    if (r) setDownload({ jobId: r.jobId, id: r.id, receivedBytes: 0, totalBytes: m.bytes, state: "downloading" });
  };
  const cancelDownload = async () => { if (download) await backend.request("stems.cancel", { jobId: download.jobId }); };
  return { models, download, startDownload, cancelDownload };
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
  const [tier, setTier] = useState<StemSeparationTier>("fast");
  const quality: Quality = tier === "fast" ? "fast" : "high";
  const { models, download, startDownload, cancelDownload } = useStemModels(open);
  const tierModel = models?.find((m) => m.tier === tier);
  const needsDownload = !!tierModel && !tierModel.bundled && !tierModel.downloaded;
  const pickTier = (t: StemSeparationTier) => { setTier(t); if (t === "vocals" && mode === "four") setMode("vocals"); };
  const [lossless, setLossless] = useState(true);
  const [jobId, setJob] = useState<string>();
  const [submitting, setSubmitting] = useState(false);
  const [error, setError] = useState("");
  const [estimate, setEstimate] = useState<{ estimatedSeconds: number; measured?: boolean; provider?: string }>();
  const { status, error: pollError } = useStatus(jobId);
  useEffect(() => {
    let alive = true;
    setEstimate(undefined);
    if (open && backend.native) void backend.request<{ estimatedSeconds: number; measured?: boolean; provider?: string }>("stems.estimate", { clipId, tier })
      .then((response) => { if (alive && response.ok && response.result) setEstimate(response.result); }).catch(() => {});
    return () => { alive = false; };
  }, [open, clipId, tier, playing, jobId, status?.running, tierModel?.downloaded]);
  const busy = submitting || !!jobId && (!status || status.running);
  async function start() {
    if (busy) return;
    setSubmitting(true); setError("");
    try {
      const result = await cmd<{ jobId: string }>("stems.separate", { clipId, mode, tier, lossless });
      if (result) setJob(result.jobId); else setError("无法启动音轨分离，请检查片段后重试");
    } finally { setSubmitting(false); }
  }
  async function cancel() {
    const response = await backend.request("stems.cancel", { jobId });
    if (!response.ok) setError(response.error || "取消分离失败");
  }
  if (!open || !clip) return null;
  const clipSeconds = clip.lengthBeats * 60 / bpm;
  const expectedSeconds = estimate?.estimatedSeconds ?? (tierModel?.estimatedSecondsPerMinute
    ? 6 + clipSeconds / 60 * tierModel.estimatedSecondsPerMinute : estimatedSeparationSeconds(clipSeconds, quality));
  const result = status?.result;
  return <div className="modal-back"><section className="modal stem-separation" role="dialog" aria-modal="true" aria-label="分离音轨">
    <div className="phead"><span className="title">分离音轨 · {clip.name}</span>
      <button className="btn small" onClick={() => panel.setState({ open: false })}>关闭</button></div>
    <div className="stem-separation-body">
      <p>结果放入新的文件夹轨，原片段静音并保留。完成后可一步撤销。</p>
      <fieldset disabled={busy} className="stem-separation-options">
        <Group title="分离方案"><div className="dev-seg vertical" role="group" aria-label="分离方案">
          {([["four", "人声 / 鼓 / 贝斯 / 其他"], ["vocals", "只提取人声（人声 + 伴奏）"], ["instrumental", "去除人声（只保留伴奏）"]] as const)
            .map(([value, label]) => <button key={value} type="button" aria-pressed={mode === value} disabled={value === "four" && tier === "vocals"}
              title={value === "four" && tier === "vocals" ? "人声专用档只分人声和伴奏" : undefined} onClick={() => setMode(value)}>{label}</button>)}
        </div></Group>
        <Group title="模型"><div className="stem-tiers" role="radiogroup" aria-label="分离模型">
          {TIERS.map((t) => {
            const m = models?.find((x) => x.tier === t.id);
            const missing = !!m && !m.bundled && !m.downloaded;
            const dl = download && m && download.id === m.id ? download : null;
            return <div key={t.id} role="radio" aria-checked={tier === t.id} tabIndex={0}
              className={"stem-tier" + (tier === t.id ? " on" : "") + (missing ? " missing" : "")}
              onClick={() => pickTier(t.id)} onKeyDown={(e) => { if (e.key === " " || e.key === "Enter") { e.preventDefault(); pickTier(t.id); } }}>
              <div className="stem-tier-head"><b>{t.label}</b>{t.badge && <span className="stem-tier-badge">{t.badge}</span>}</div>
              <small>{t.tip}</small>
              <span className="stem-tier-meta">{m?.name ?? t.model}{m?.estimatedSecondsPerMinute ? ` · 每分钟约 ${duration(m.estimatedSecondsPerMinute)}` : ""}</span>
              {missing && !dl && <button type="button" className="btn small stem-tier-dl" onClick={(e) => { e.stopPropagation(); pickTier(t.id); void startDownload(m!); }}>
                下载模型 · {mb(m!.bytes)}</button>}
              {dl && <div className="stem-tier-progress" onClick={(e) => e.stopPropagation()}>
                <progress max={1} value={dl.totalBytes ? dl.receivedBytes / dl.totalBytes : 0} aria-label="模型下载进度" />
                <span>{dl.state === "verifying" ? "正在校验…" : dl.state === "failed" ? `下载失败：${dl.error ?? ""}` : `${mb(dl.receivedBytes)} / ${mb(dl.totalBytes)}`}</span>
                {(dl.state === "downloading" || dl.state === "verifying") && <button type="button" className="btn flat small" onClick={() => void cancelDownload()}>取消</button>}
                {dl.state === "failed" && <button type="button" className="btn flat small" onClick={() => void startDownload(m!)}>继续下载</button>}
              </div>}
            </div>;
          })}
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
          : <button className="btn on" disabled={!backend.native || needsDownload} title={needsDownload ? "先下载这个档位的模型" : undefined} onClick={start}>开始分离</button>}
      </div>
    </div>
  </section></div>;
}
