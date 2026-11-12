import { useEffect, useRef, useState } from "react";
import type { PointerEvent as ReactPointerEvent } from "react";
import { backend, cmd, translateError, useStore } from "../store";

type Point = { seconds: number; nativeMidi: number; baseMidi: number; baseFormant: number };
type Blob = { id: string; first: number; end: number; centre: number; transpose: number; quantize: number;
  quantizeShift: number; drift: number; vibrato: number; formant: number; preserveFormants: boolean;
  curve: Point[]; time: { source: number; target: number }[] };
type Model = { version: number; duration: number; monophonic: boolean; blobs: Blob[] };
type PitchState = { model?: Model; pending: boolean; ready: boolean; error?: string; warning?: string;
  sourceFirstSeconds: number; visibleSeconds: number };
type Job = { running: boolean; progress: number; result: { ok: boolean; error?: string } };

function targetPitches(blob: Blob) {
  let first = 0, end = 0, sum = 0;
  return blob.curve.map((point) => {
    while (end < blob.curve.length && blob.curve[end].seconds <= point.seconds + .095) sum += blob.curve[end++].baseMidi;
    while (first < end && blob.curve[first].seconds < point.seconds - .095) sum -= blob.curve[first++].baseMidi;
    const slow = sum / Math.max(1, end - first);
    return blob.centre + blob.transpose + blob.quantize * blob.quantizeShift
      + (slow - blob.centre) * (1 - blob.drift) + (point.baseMidi - slow) * blob.vibrato;
  });
}

export function openPitch(clipId: string, trackId?: string) {
  useStore.getState().set({ dock: "pitch", dockOpen: true, editClipId: clipId,
    selectedClipIds: [clipId], ...(trackId ? { selectedTrackId: trackId } : {}) });
}

export function PitchEditor() {
  const session = useStore((s) => s.session);
  const id = useStore((s) => s.selectedClipIds[0] ?? s.editClipId);
  const track = session?.tracks.find((t) => t.clips.some((c) => c.id === id));
  const clip = track?.clips.find((c) => c.id === id);
  if (!clip || clip.type !== "audio") return <div className="empty">选中音频片段以编辑音高。</div>;
  return <PitchPanel key={`${session?.projectPath}:${id}`} clipId={clip.id} color={track!.color} />;
}

function PitchPanel({ clipId, color }: { clipId: string; color: string }) {
  const revision = useStore((s) => s.session?.revision);
  const [data, setData] = useState<PitchState>();
  const [selection, setSelection] = useState<string[]>([]);
  const [error, setError] = useState("");
  const [job, setJob] = useState<string>();
  const [progress, setProgress] = useState(0);
  const [submitting, setSubmitting] = useState(false);
  const [quantize, setQuantize] = useState(100);
  const [preview, setPreview] = useState<{ id: string; transpose?: number; first?: number; end?: number }>();
  const map = useRef<HTMLDivElement>(null);
  const cancelDrag = useRef<() => void>();
  const alive = useRef(true);
  const busy = submitting || !!job || !!data?.pending;
  async function load() {
    const response = await backend.request<PitchState>("pitch.get", { clipId });
    if (!alive.current) return;
    if (response.ok && response.result) {
      setData(response.result);
      const ids = response.result.model?.blobs.map((blob) => blob.id) ?? [];
      setSelection((previous) => previous.filter((id) => ids.includes(id)));
    } else setError(translateError(response.error || "无法读取音高编辑"));
  }
  useEffect(() => {
    alive.current = true;
    return () => { alive.current = false; cancelDrag.current?.(); };
  }, []);
  useEffect(() => { void load(); }, [revision]);
  useEffect(() => {
    if (!job && !data?.pending) return;
    let active = true;
    const timer = setInterval(async () => {
      if (job) {
        const response = await backend.request<Job>("jobs.get", { jobId: job });
        if (!active) return;
        if (response.ok && response.result) {
          setProgress(response.result.progress ?? 0);
          if (response.result.running) return;
          if (!response.result.running) {
            setJob(undefined);
            if (!response.result.result.ok) setError(translateError(response.result.result.error || "音高处理失败"));
          }
        } else { setJob(undefined); setError(translateError(response.error || "无法读取音高任务")); }
      }
      await load();
    }, 100);
    return () => { active = false; clearInterval(timer); };
  }, [job, data?.pending]);
  async function submit(method: string, params: Record<string, unknown> = {}) {
    if (busy) return;
    setSubmitting(true); setError("");
    const result = await cmd<{ jobId?: string }>(method, { clipId, ...params });
    if (!alive.current) return;
    setSubmitting(false); setPreview(undefined);
    if (result?.jobId) { setProgress(0); setJob(result.jobId); }
    await load();
  }
  const blobs = data?.model?.blobs ?? [];
  const selected = blobs.filter((blob) => selection.includes(blob.id));
  const current = selected[0];
  const first = data?.sourceFirstSeconds ?? 0;
  const duration = data?.visibleSeconds || data?.model?.duration || 1;
  const visible = blobs.filter((blob) => blob.end > first && blob.first < first + duration);
  let minimum = 127, maximum = 0;
  for (const blob of visible) {
    const draft = preview?.id === blob.id ? preview : undefined;
    const transpose = draft?.transpose !== undefined ? draft.transpose / 100 : blob.transpose;
    const pitches = targetPitches({ ...blob, transpose });
    for (const pitch of [...pitches, blob.centre + transpose + blob.quantize * blob.quantizeShift]) {
      minimum = Math.min(minimum, pitch);
      maximum = Math.max(maximum, pitch);
    }
  }
  const low = visible.length ? Math.floor(minimum - 3) : 48;
  const high = visible.length ? Math.ceil(maximum + 3) : 72;
  const row = 20;
  const x = (seconds: number) => (seconds - first) / duration * 100;
  function drag(event: ReactPointerEvent, blob: Blob, stretch = false) {
    if (busy || event.button !== 0) return;
    event.preventDefault();
    cancelDrag.current?.();
    if (event.shiftKey && !stretch && event.ctrlKey) {
      setSelection((previous) => previous.includes(blob.id) ? previous.filter((id) => id !== blob.id) : [...previous, blob.id]);
      return;
    }
    setSelection([blob.id]);
    const target = event.currentTarget as HTMLElement;
    try { target.setPointerCapture(event.pointerId); } catch { /* Synthetic tests have no native pointer. */ }
    const width = map.current!.getBoundingClientRect().width;
    const initial = { x: event.clientX, y: event.clientY, first: blob.time[0].target, end: blob.time.at(-1)!.target };
    const moveTime = event.shiftKey;
    let moved = false;
    const value = (ev: PointerEvent) => {
      const dx = ev.clientX - initial.x, dy = ev.clientY - initial.y;
      moved ||= Math.abs(dx) + Math.abs(dy) > 2;
      if (stretch) return { id: blob.id, first: initial.first, end: initial.end + dx / width * duration };
      if (moveTime) return { id: blob.id, first: initial.first + dx / width * duration, end: initial.end + dx / width * duration };
      const cents = blob.transpose * 100 - dy / row * 100;
      return { id: blob.id, transpose: ev.altKey ? cents : Math.round(cents / 100) * 100 };
    };
    const move = (ev: PointerEvent) => { if (ev.pointerId === event.pointerId) setPreview(value(ev)); };
    const remove = () => {
      window.removeEventListener("pointermove", move); window.removeEventListener("pointerup", up);
      window.removeEventListener("pointercancel", cancel); window.removeEventListener("blur", cancel);
      try { target.releasePointerCapture(event.pointerId); } catch { /* Capture may already be released. */ }
      cancelDrag.current = undefined;
    };
    const cancel = () => { remove(); if (alive.current) setPreview(undefined); };
    const up = (ev: PointerEvent) => {
      if (ev.pointerId !== event.pointerId) return;
      const next = value(ev); remove(); setPreview(undefined);
      if (moved) void submit("pitch.edit", { blobIds: [blob.id], ...(next.transpose !== undefined
        ? { transposeCents: next.transpose } : { targetFirstSeconds: next.first, targetEndSeconds: next.end }) });
    };
    cancelDrag.current = cancel;
    window.addEventListener("pointermove", move); window.addEventListener("pointerup", up);
    window.addEventListener("pointercancel", cancel); window.addEventListener("blur", cancel);
  }
  const selectedIds = { blobIds: selection };
  return <section className="pitch-editor" aria-label="人声音高编辑">
    <div className="pitch-toolbar dev-controls">
      <div className="dev-group"><span className="dev-group-title">分析</span><div className="dev-row">
        <button className="btn small" disabled={busy} onClick={() => void submit("pitch.analyze")}>检测音符</button>
        {!!data?.model && !data.ready && !busy && <button className="btn small" onClick={() => void submit("pitch.render")}>重新生成缓存</button>}
        {busy && <span role="status" className="pitch-progress"><i style={{ width: `${Math.round(progress * 100)}%` }} />{Math.round(progress * 100)}%</span>}
      </div></div>
      <div className="dev-group"><span className="dev-group-title">调式</span><div className="dev-row">
        <label className="dev-field">强度<input aria-label="量化强度" type="number" min="0" max="100" value={quantize}
          onChange={(event) => setQuantize(Math.max(0, Math.min(100, Number(event.target.value))))} /><small>%</small></label>
        <button className="btn small" disabled={busy || !selection.length} onClick={() => void submit("pitch.quantize", { ...selectedIds, strength: quantize / 100 })}>量化到工程调式</button>
      </div></div>
      <div className="dev-group"><span className="dev-group-title">音符</span><div className="dev-row">
        <button className="btn small" disabled={busy || selected.length !== 1} onClick={() => void submit("pitch.split", { blobId: current.id, sourceSeconds: (current.first + current.end) / 2 })}>切开</button>
        <button className="btn small" disabled={busy || selection.length < 2} onClick={() => void submit("pitch.merge", selectedIds)}>粘合</button>
      </div></div>
      <div className="dev-group"><span className="dev-group-title">重置</span><div className="dev-row">
        <button className="btn small" disabled={busy || !selection.length} onClick={() => void submit("pitch.reset", selectedIds)}>重置所选</button>
        <button className="btn small" disabled={busy || !blobs.length} onClick={() => void submit("pitch.reset")}>全部重置</button>
      </div></div>
      <div className="dev-group"><span className="dev-group-title">输出</span>
        <button className="btn small" disabled={busy || !blobs.length} onClick={() => void submit("pitch.bounce")}>固化为新音频</button></div>
    </div>
    {(error || data?.error) && <div role="alert" className="pitch-message">{error || translateError(data!.error!)}</div>}
    {data?.warning && <div role="status" className="pitch-message">{data.warning}</div>}
    {!!blobs.length && <div className="pitch-controls dev-controls">
      <span className="pitch-hint">纵向移调 · Alt 自由音高 · Shift 移动时间 · 右边缘伸缩 · Ctrl+Shift 多选</span>
      {current && <>
        <PitchNumber key={`${current.id}:drift:${current.drift}`} label="拉直漂移" value={current.drift * 100} min={0} max={100} unit="%" disabled={busy}
          onCommit={(value) => void submit("pitch.edit", { ...selectedIds, driftStrength: value / 100 })} />
        <PitchNumber key={`${current.id}:vibrato:${current.vibrato}`} label="颤音缩放" value={current.vibrato * 100} min={0} max={200} unit="%" disabled={busy}
          onCommit={(value) => void submit("pitch.edit", { ...selectedIds, vibratoScale: value / 100 })} />
        <PitchNumber key={`${current.id}:formant:${current.formant}`} label="共振峰偏移" value={current.formant} min={-24} max={24} step={.1} unit="半音" disabled={busy}
          onCommit={(value) => void submit("pitch.edit", { ...selectedIds, formantSemitones: value })} />
        <button type="button" className="dev-toggle" aria-pressed={current.preserveFormants} disabled={busy}
          onClick={() => void submit("pitch.edit", { ...selectedIds, preserveFormants: !current.preserveFormants })}>保持共振峰</button>
      </>}
    </div>}
    {!data?.model && !busy && <div className="empty">点击“检测音符”载入音高曲线。</div>}
    <div className="pitch-scroll">
      <div className="pitch-axis" style={{ height: (high - low + 1) * row }}>{Array.from({ length: high - low + 1 }, (_, i) => {
        const midi = high - i;
        return <div key={midi} style={{ height: row }}>{["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"][(midi % 12 + 12) % 12]}{Math.floor(midi / 12) - 1}</div>;
      })}</div>
      <div ref={map} className="pitch-map" style={{ height: (high - low + 1) * row }}>
        {visible.map((blob) => {
          const draft = preview?.id === blob.id ? preview : undefined;
          const transpose = draft?.transpose !== undefined ? draft.transpose / 100 : blob.transpose;
          const left = draft?.first ?? blob.time[0].target, right = draft?.end ?? blob.time.at(-1)!.target;
          const shift = transpose + blob.quantize * blob.quantizeShift;
          const midi = blob.centre + shift;
          const top = (high - midi) * row;
          const pitches = targetPitches({ ...blob, transpose });
          const points = blob.curve.map((point, index) => `${(point.seconds - blob.first) / (blob.end - blob.first) * 1000},${50 - (pitches[index] - midi) * 100}`).join(" ");
          return <div key={blob.id} data-blob-id={blob.id} role="button" aria-label={`音符 ${blob.centre.toFixed(2)}`}
            tabIndex={0} className={`pitch-blob${selection.includes(blob.id) ? " selected" : ""}`}
            style={{ left: `${x(left)}%`, width: `${(right - left) / duration * 100}%`, top, height: row, backgroundColor: color }}
            onPointerDown={(event) => drag(event, blob)} onKeyDown={(event) => {
              if (event.key === "Enter" || event.key === " ") { event.preventDefault(); setSelection((ids) => event.ctrlKey ? [...new Set([...ids, blob.id])] : [blob.id]); }
              if (event.key === "ArrowUp" || event.key === "ArrowDown") {
                event.preventDefault(); void submit("pitch.edit", { blobIds: [blob.id], transposeCents: blob.transpose * 100 + (event.key === "ArrowUp" ? 100 : -100) });
              }
            }}>
            <svg viewBox="0 0 1000 100" preserveAspectRatio="none" aria-hidden="true"><polyline points={points} /></svg>
            <span className="pitch-resize" onPointerDown={(event) => { event.stopPropagation(); drag(event, blob, true); }} title="伸缩音符" />
          </div>;
        })}
      </div>
    </div>
  </section>;
}

function PitchNumber({ label, value, min, max, step = 1, unit, disabled, onCommit }: {
  label: string; value: number; min: number; max: number; step?: number; unit: string; disabled: boolean; onCommit: (value: number) => void;
}) {
  return <label className="dev-field">{label}<input aria-label={label} type="number" defaultValue={value.toFixed(2)} min={min} max={max} step={step} disabled={disabled}
    onBlur={(event) => { const next = event.currentTarget.valueAsNumber; if (Number.isFinite(next) && next >= min && next <= max && next !== value) onCommit(next); }}
    onKeyDown={(event) => { if (event.key === "Enter") event.currentTarget.blur(); }} /><small>{unit}</small></label>;
}
