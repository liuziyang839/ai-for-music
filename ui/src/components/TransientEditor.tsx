import { useEffect, useState, type ReactNode } from "react";
import type { AudioWarp, Clip, GroovePhase, Session, TransientAnalysis, TransientMarker, TransientMode, TransientPlan, TransientPosition } from "../bridge/types";
import { barsBetween, formatBBT, noteName } from "../lib/music";
import { backend, cmd, openDrums, translateError, useStore } from "../store";
import { openGroove } from "./Groove";
import { Select } from "./Select";

const noMarkers: TransientMarker[] = [];
const divisions = [["1/4", 1], ["1/8", .5], ["1/16", .25], ["1/32", .125], ["1/8 三连音", 1 / 3], ["1/16 三连音", 1 / 6]] as const;
const statusName: Record<TransientPosition["status"], string> = {
  aligned: "对齐", pinned: "在原位设锚点", conflict: "冲突 · 保持原位", existing_anchor: "已有锚点",
  near_anchor: "靠近锚点", slice: "切片位置", skipped: "模板在这格没有参考点",
};

type Received<T> = { key: string; revision: number; data?: T; error?: string };

function PositionPreview({ warp, session, plan }: { warp: AudioWarp; session: Session; plan?: TransientPlan }) {
  const x = (beat: number) => 1000 * (beat - warp.startBeat) / warp.lengthBeats;
  const last = warp.startBeat + warp.lengthBeats;
  const bars = warp.lengthBeats <= 128 ? barsBetween(warp.startBeat, last, session) : [];
  return <svg className="transient-preview" viewBox="0 0 1000 45" preserveAspectRatio="none" aria-label="起音在工程中的当前位置与预览位置" role="img">
    <path className="transient-grid" d="M0 9H1000M0 35H1000" />
    {bars.filter((bar) => bar.start >= warp.startBeat).map((bar) => <line key={bar.start} className="transient-grid"
      x1={x(bar.start)} x2={x(bar.start)} y1="0" y2="45" />)}
    {plan?.positions.map(({ sourceSeconds, beforeBeat, targetBeat, status }) => <path key={sourceSeconds}
      className={`transient-position ${status}`} d={`M${x(beforeBeat)} 4V9L${x(targetBeat)} 35V41`} />)}
  </svg>;
}

export function TransientEditor({ clip, session, warp, warpRevision, renderWave, onApplied }: {
  clip: Clip; session: Session; warp: AudioWarp; warpRevision: number;
  renderWave: (range: [number, number]) => ReactNode; onApplied: () => void;
}) {
  const [sensitivity, setSensitivity] = useState(60);
  const [gap, setGap] = useState("50");
  const [mode, setMode] = useState<TransientMode>("quantize");
  const [grid, setGrid] = useState(.25);
  const [strength, setStrength] = useState(100);
  const [firstNote, setFirstNote] = useState("36");
  const [muteSource, setMuteSource] = useState(true);
  const [grooveId, setGrooveId] = useState("");
  const [groovePhase, setGroovePhase] = useState<GroovePhase>("clip");
  const [grooveTiming, setGrooveTiming] = useState(100);
  const [hidden, setHidden] = useState(new Set<number>());
  const [manual, setManual] = useState<number[]>([]);
  const [reload, setReload] = useState(0);
  const [applying, setApplying] = useState(false);
  const [jobId, setJobId] = useState<string>();
  const job = session.jobs.find((item) => item.jobId === jobId);
  const playing = useStore((s) => s.transport.playing);
  const busy = applying || !!jobId;
  const [scan, setScan] = useState<Received<TransientAnalysis>>();
  const [preview, setPreview] = useState<Received<TransientPlan>>();
  const visibleStart = Math.max(0, warp.sourceStart), visibleEnd = Math.min(warp.sourceEnd, warp.sourceDuration);
  const [rangeStart, setRangeStart] = useState(String(visibleStart));
  const [rangeEnd, setRangeEnd] = useState(String(Math.min(visibleEnd, visibleStart + 600)));
  const long = visibleEnd - visibleStart > 600;
  const first = long ? Number(rangeStart) : visibleStart, end = long ? Number(rangeEnd) : visibleEnd;
  const gapMs = Number(gap);
  const valid = first >= visibleStart && end <= visibleEnd && end > first && end - first <= 600 && gapMs >= 12 && gapMs <= 500;
  const scanKey = `${clip.id}:${clip.file}:${first}:${end}:${sensitivity}:${gapMs}:${session.revision}:${reload}`;
  const currentScan = scan?.key === scanKey && scan.revision === session.revision ? scan : undefined;
  const detection = currentScan?.data;
  const detected = detection?.markers ?? noMarkers;
  const marks = [...detected, ...manual.filter((s) => s > first && s < end && detected.every((m) => Math.abs(m.sourceSeconds - s) >= .001))
    .map((sourceSeconds) => ({ sourceSeconds, strength: 1, editable: true } as TransientMarker))].sort((a, b) => a.sourceSeconds - b.sourceSeconds);
  const selected = marks.filter((marker) => marker.editable && !hidden.has(marker.sourceSeconds));
  const captureMarks = marks.filter((marker) => !hidden.has(marker.sourceSeconds));
  const grooves = session.grooves ?? [];
  const groove = grooves.find((item) => item.id === grooveId) ?? grooves[0];
  const maxCuts = mode === "pads" ? 31 : 256;
  const validNote = firstNote.trim() !== "" && Number.isInteger(Number(firstNote)) && Number(firstNote) >= 0 && Number(firstNote) <= 127;
  const ready = detection?.status === "ready" && selected.length > 0 && selected.length <= maxCuts
    && (mode !== "pads" || validNote) && (mode !== "groove" || !!groove);
  const payload = { clipId: clip.id, sourceVersion: detection?.sourceVersion, mode,
    sourceSeconds: selected.map((m) => m.sourceSeconds), ...(mode === "quantize" ? { grid, strength: strength / 100 } : {}),
    ...(mode === "pads" ? { firstNote: Number(firstNote), muteSource } : {}),
    ...(mode === "groove" ? { grooveId: groove?.id, phase: groovePhase, timing: grooveTiming / 100 } : {}) };
  const payloadKey = JSON.stringify(payload);
  const previewKey = `${session.revision}:${payloadKey}`;
  const currentPreview = preview?.key === previewKey && preview.revision === session.revision ? preview : undefined;
  const plan = currentPreview?.data;
  const pads = plan?.pads ?? [];

  useEffect(() => {
    if (!job || job.running) return;
    setJobId(undefined);
    if (job.result?.ok && session.tracks.some((track) => track.id === job.result.trackId
      && track.clips.some((item) => item.id === job.result.clipId))) {
      openDrums(job.result.trackId, { id: job.result.clipId });
      useStore.getState().toast(`已生成 ${job.result.padCount} 个鼓垫及 MIDI`);
    }
  }, [job, session.tracks]);

  useEffect(() => {
    if (!valid || warpRevision !== session.revision) return;
    let active = true;
    let timer: number;
    const deadline = Date.now() + 90000;
    async function poll() {
      try {
        const r = await backend.request<TransientAnalysis>("audio.transients", { clipId: clip.id,
          startSeconds: first, endSeconds: end, sensitivity: sensitivity / 100, minimumGapMs: gapMs });
        if (!active) return;
        setScan({ key: scanKey, revision: r.revision, data: r.result,
          error: r.ok ? undefined : translateError(r.error ?? "起音检测失败") });
        if (r.ok && r.result?.status !== "ready") {
          if (Date.now() < deadline) timer = window.setTimeout(poll, 170);
          else setScan({ key: scanKey, revision: r.revision, error: "检测仍在进行，可再次读取结果" });
        }
      } catch {
        if (active) setScan({ key: scanKey, revision: session.revision, error: "无法连接音频引擎" });
      }
    }
    timer = window.setTimeout(poll, 110);
    return () => { active = false; window.clearTimeout(timer); };
  }, [clip.id, scanKey, valid, warpRevision, session.revision, first, end, sensitivity, gapMs]);

  useEffect(() => {
    if (!ready) return;
    let active = true;
    const timer = window.setTimeout(async () => {
      try {
        const r = await backend.request<TransientPlan>("audio.transient_preview", JSON.parse(payloadKey));
        if (active) setPreview({ key: previewKey, revision: r.revision, data: r.result,
          error: r.ok ? undefined : translateError(r.error ?? "起音预览失败") });
      } catch {
        if (active) setPreview({ key: previewKey, revision: session.revision, error: "无法连接音频引擎" });
      }
    }, 90);
    return () => { active = false; window.clearTimeout(timer); };
  }, [payloadKey, previewKey, ready, session.revision]);

  const labels = new Map(plan?.positions.map((p) => [p.sourceSeconds, p]));
  const toggle = (seconds: number) => setHidden((set) => {
    const next = new Set(set);
    if (next.has(seconds)) next.delete(seconds); else next.add(seconds);
    return next;
  });
  const capture = () => {
    if (detection?.status !== "ready" || !captureMarks.length) return;
    const strengths = new Map(detected.map((marker) => [marker.sourceSeconds, marker.strength]));
    openGroove({ mode: "capture", source: { clipId: clip.id }, audio: {
      sourceVersion: detection.sourceVersion,
      hits: captureMarks.map(({ sourceSeconds }) => ({ sourceSeconds, strength: strengths.get(sourceSeconds) })),
    } });
  };

  async function apply() {
    if (!ready || !plan?.canApply || busy || session.recording || (mode === "pads" && playing)) return;
    setApplying(true);
    try {
      const result = await cmd<TransientPlan>("audio.transient_apply", { ...payload, sourceVersion: plan.sourceVersion }, currentPreview!.revision);
      if (!result) return;
      if (result.jobId) {
        setJobId(result.jobId);
        return;
      }
      const state = useStore.getState();
      if (result.clipIds?.length) state.selectClips(result.clipIds, result.clipIds[0]);
      state.toast(mode === "slice" ? `已切成 ${result.sliceCount} 段` : mode === "groove"
        ? `已按律动移动 ${result.moved} 个起音` : `已添加 ${result.added} 个 Warp 锚点`);
      onApplied();
    } finally { setApplying(false); }
  }

  return <>
    <div className="warp-controls transient-controls">
      <label className="warp-field">灵敏度 <input className="input" type="range" min={0} max={100} value={sensitivity}
        aria-label="起音灵敏度" disabled={busy} onChange={(e) => setSensitivity(Number(e.target.value))} />{sensitivity}%</label>
      <label className="warp-field">最小间隔 (ms)<input className="input" type="number" min={12} max={500} value={gap}
        disabled={busy} onChange={(e) => setGap(e.target.value)} /></label>
      <button className="btn small" onClick={() => { setReload((n) => n + 1); setHidden(new Set()); setManual([]); }} disabled={busy}>重新检测</button>
      <button className="btn small" disabled={busy || !marks.length} onClick={() => setHidden(new Set())}>全选</button>
      <button className="btn small" disabled={busy || !(mode === "groove" ? captureMarks : selected).length}
        onClick={() => setHidden(new Set(marks.map((m) => m.sourceSeconds)))}>清空</button>
    </div>
    {long && <div className="warp-controls transient-controls">
      <label className="warp-field">源起点 (秒)<input className="input" type="number" step="any" value={rangeStart} onChange={(e) => setRangeStart(e.target.value)} /></label>
      <label className="warp-field">源终点 (秒)<input className="input" type="number" step="any" value={rangeEnd} onChange={(e) => setRangeEnd(e.target.value)} /></label>
      <span className="label">每次分析最多 600 秒</span>
    </div>}
    <div className={"warp-lanes transient-lanes" + (mode === "groove" ? " groove-lanes" : "")}>
      <div className="warp-label"><strong>源音频起音</strong><span>{detected.length} 个检测结果</span></div>
      <div className="warp-wave transient-wave" aria-label="起音波形，单击标记可排除，双击空处补点" onDoubleClick={(e) => {
        if (e.target !== e.currentTarget || busy || !valid || detection?.status !== "ready") return;
        const box = e.currentTarget.getBoundingClientRect();
        const at = Number((first + (end - first) * ((e.clientX - box.left) / box.width)).toFixed(6));
        if (at > first + .002 && at < end - .002 && marks.every((m) => Math.abs(at - m.sourceSeconds) >= .002))
          setManual((current) => [...current, at]);
      }}>
        {valid && renderWave([first, end])}
        {valid && marks.map((m, i) => {
          const position = labels.get(m.sourceSeconds);
          const active = (m.editable || mode === "groove") && !hidden.has(m.sourceSeconds);
          const status = position ? ` · ${statusName[position.status]} · ${formatBBT(position.targetBeat, session)}` : "";
          return <button key={m.sourceSeconds} className={`transient-marker ${active ? " picked" : ""} ${position?.status ?? ""}`}
            style={{ left: `clamp(6px, ${100 * (m.sourceSeconds - first) / (end - first)}%, calc(100% - 6px))` }}
            title={`${m.sourceSeconds.toFixed(3)} 秒${status}`} aria-label={`起音 ${i + 1}，${m.sourceSeconds.toFixed(3)} 秒${status}`}
            aria-pressed={active} disabled={(!m.editable && mode !== "groove") || busy} onClick={() => toggle(m.sourceSeconds)}
            onDoubleClick={(e) => { e.stopPropagation(); const beat = position?.beforeBeat ?? m.beat;
              if (beat !== undefined && !session.recording) void cmd("transport.seek", { beat }); }} />;
        })}
      </div>
      <div className="warp-label"><strong>工程预览</strong><span>{mode === "pads" ? "切点 → 触发拍" : "原拍 → 目标拍"}</span></div>
      <div className="warp-wave"><PositionPreview warp={warp} session={session} plan={plan} /></div>
    </div>
    <div className="warp-controls transient-controls">
      <label className="warp-field">操作<Select className="input" value={mode} disabled={busy} onChange={(e) => setMode(e.target.value as TransientMode)}>
        <option value="quantize">对齐网格</option><option value="slice">按起音切片</option>
        <option value="pads">切到鼓垫</option><option value="groove">律动</option></Select></label>
      {mode === "quantize" && <>
        <label className="warp-field">网格<Select className="input" value={grid} disabled={busy} onChange={(e) => setGrid(Number(e.target.value))}>
          {divisions.map(([label, value]) => <option value={value} key={value}>{label}</option>)}
        </Select></label>
        <label className="warp-field">力度 <input className="input" type="range" min={0} max={100} value={strength}
          aria-label="起音对齐力度" disabled={busy} onChange={(e) => setStrength(Number(e.target.value))} />{strength}%</label>
      </>}
      <button className="btn primary small" disabled={!ready || !plan?.canApply || busy || session.recording || (mode === "pads" && playing)}
        onClick={() => void apply()}>{mode === "pads" ? "生成鼓垫与 MIDI" : mode === "slice" ? "应用切片"
          : mode === "groove" ? "应用律动" : "应用对齐"}</button>
      {mode === "groove" && <>
        <button className="btn small" disabled={busy || detection?.status !== "ready" || !captureMarks.length || captureMarks.length > 512}
          onClick={capture}>保存律动…</button>
        {grooves.length > 0 && <label className="warp-field">模板<Select className="input groove-choice" value={groove?.id ?? ""} disabled={busy}
          onChange={(e) => setGrooveId(e.target.value)}>
          {grooves.map((item) => <option key={item.id} value={item.id}>{item.name}</option>)}
        </Select></label>}
      </>}
      {mode === "pads" && <>
        <label className="warp-field">起始音符<input className="input pad-first-note" type="number" min={0} max={127} value={firstNote}
          aria-label="起始 MIDI 音符"
          disabled={busy} onChange={(e) => setFirstNote(e.target.value)} /></label>
        <label className="warp-field"><input type="checkbox" checked={muteSource} disabled={busy}
          onChange={(e) => setMuteSource(e.target.checked)} />静音原片段</label>
      </>}
    </div>
    {mode === "groove" && groove && <div className="warp-controls transient-controls transient-groove-settings">
      <label className="warp-field">时序 <input className="input" type="range" min={0} max={100} value={grooveTiming}
        aria-label="音频律动时序" disabled={busy} onChange={(e) => setGrooveTiming(Number(e.target.value))} />{grooveTiming}%</label>
      <label className="warp-field">起算点<Select className="input" value={groovePhase} disabled={busy}
        onChange={(e) => setGroovePhase(e.target.value as GroovePhase)}><option value="clip">片段起点</option>
        <option value="bar">所在小节起点</option></Select></label>
    </div>}
    <div className="transient-message" aria-live="polite">
      {!valid ? "请输入有效分析范围及 12–500 ms 间隔" : currentScan?.error ? currentScan.error : detection?.status !== "ready"
        ? detection?.progress ? `正在检测起音 · ${detection.progress}%` : "正在检测起音…"
        : mode === "groove" && !groove ? "从选中的起音保存一个律动"
        : selected.length > maxCuts ? `已选 ${selected.length} 个 · 请减少到 ${maxCuts} 个以内`
        : !selected.length ? "可单击标记恢复选择，双击波形空处补点" : currentPreview?.error ? currentPreview.error
        : mode === "pads" && !validNote ? "请输入 0 至 127 的起始 MIDI 音符"
        : jobId ? "正在生成鼓垫采样与 MIDI…"
        : !plan || (mode === "pads" && !pads.length) ? "正在预览…" : mode === "slice" ? `已选 ${selected.length} 个起音 · 将切成 ${plan.sliceCount} 段`
        : mode === "pads" ? `${pads.length} 个鼓垫 · ${noteName(pads[0].note)}–${noteName(pads[pads.length - 1].note)} · 保留片段 Warp 和淡变${playing ? " · 停止播放后生成" : ""}`
        : mode === "groove" ? `${plan.moved} 个起音将移位${plan.conflicts ? ` · ${plan.conflicts} 个冲突保留原位` : ""}`
        : `已选 ${selected.length} 个 · ${plan.added} 个新锚点 · ${plan.moved} 个对齐${plan.conflicts ? ` · ${plan.conflicts} 个冲突` : ""}`}
      {detection?.limited && " · 仅显示最明显的 512 个"}
    </div>
  </>;
}
