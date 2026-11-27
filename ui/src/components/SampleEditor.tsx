// Unified sample editor (Cubase Sample Editor + Direct Offline Processing, FL Edison):
// sample-accurate selection, non-destructive processing list, A/B preview, measure, selection to clip / file.
import { useCallback, useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import type { Clip, SampleDeviceRef, SampleDeviceSource, SampleEdit, SampleEditOp, SampleEditParams, SampleEditorState, SampleMeasure, SamplePeaks, SamplePlayback } from "../bridge/types";
import { backend, cmd, translateError, useStore } from "../store";
import * as I from "./Icons";
import "./sample-editor.css";

export function openSampleEditor(clipId: string, trackId?: string) {
  const store = useStore.getState();
  if (trackId) store.selectTrack(trackId);
  store.set({ dock: "sample", dockOpen: true, editClipId: clipId, selectedClipIds: [clipId] });
}

export function SampleEditor() {
  const session = useStore((s) => s.session);
  const id = useStore((s) => s.selectedClipIds[0] ?? s.editClipId);
  const track = session?.tracks.find((t) => t.clips.some((c) => c.id === id));
  const clip = track?.clips.find((c) => c.id === id);
  if (!session || !clip || clip.type !== "audio")
    return <div className="empty takes-empty">双击音频片段打开采样编辑器，或选中一个音频片段后切换到此页。</div>;
  if (clip.takeStack) return <div className="empty takes-empty">这是录次合成片段。先在"录次"里合并成普通音频，再做采样编辑。</div>;
  return <SampleEditorView key={`${session.projectPath}:${clip.id}`} clip={clip} color={track!.color} />;
}

type Sel = { a: number; b: number };
type View = { start: number; end: number };
type Draft = { op: SampleEditOp; params: SampleEditParams };
/** Params plus the loudness fields of `normalize` (mode "peak" | "lufs"). */
type Loose = Omit<SampleEditParams, "mode"> & { mode?: string; targetLufs?: number; truePeakDb?: number };

const OP_NAMES: Record<SampleEditOp | "plugin", string> = {
  gain: "增益", normalize: "标准化", fade_in: "淡入", fade_out: "淡出", silence: "静音", reverse: "反向", invert: "反相",
  dc_remove: "去除直流", delete: "删除", crop: "裁剪", insert_silence: "插入空白", paste: "粘贴", pitch_shift: "变调", time_stretch: "伸缩",
  plugin: "插件处理",
};
const CURVES: [NonNullable<SampleEditParams["curve"]>, string][] = [["linear", "线性"], ["equal_power", "等功率"], ["exponential", "指数"], ["smooth", "平滑"]];
// Ops that need values open a card with A/B preview; the rest apply at once (every step stays in the list).
const PARAM_OPS = new Set<SampleEditOp>(["gain", "normalize", "fade_in", "fade_out", "insert_silence", "pitch_shift", "time_stretch", "plugin"]);
const GROUPS: [string, SampleEditOp[]][] = [
  ["电平", ["gain", "normalize", "fade_in", "fade_out", "silence"]],
  ["波形", ["reverse", "invert", "dc_remove"]],
  ["剪辑", ["delete", "crop", "insert_silence"]],
  ["时间与音高", ["pitch_shift", "time_stretch"]],
  ["效果器", ["plugin"]],
];
const DEFAULTS: Partial<Record<SampleEditOp, SampleEditParams>> = {
  gain: { db: 3 }, normalize: { mode: "peak", targetDb: -1, targetLufs: -14, truePeakDb: -1 } as unknown as SampleEditParams,
  fade_in: { curve: "equal_power" }, fade_out: { curve: "equal_power" },
  insert_silence: { samples: 0 }, pitch_shift: { semitones: 0, cents: 0 }, time_stretch: { ratio: 1 },
};
// Selection-less ops (insert / paste) work at the cursor; the rest need a non-empty range or apply to the whole file.
const POINT_OPS = new Set<SampleEditOp>(["insert_silence", "paste"]);
const RANGE_ONLY = new Set<SampleEditOp>(["delete", "crop"]);

/** Process-wide clipboard: a range of another clip's current render. */
let clipboard: { clipId: string; start: number; end: number; name: string } | null = null;

const SNAP_KEY = "afm.sample.zeroSnap";
const readSnap = () => { try { return localStorage.getItem(SNAP_KEY) !== "0"; } catch { return true; } };

function fmtTime(frames: number, sr: number) {
  const s = Math.max(0, frames / sr);
  const m = Math.floor(s / 60);
  return `${m}:${(s - m * 60).toFixed(3).padStart(6, "0")}`;
}
const fmtDb = (v: number) => v <= -119 ? "−∞" : (v > 0 ? "+" : "") + v.toFixed(1);

function describe(e: SampleEdit, sr: number) {
  const p = e.params as unknown as Loose;
  switch (e.op) {
    case "gain": return `${fmtDb(p.db ?? 0)} dB`;
    case "normalize": {
      if (p.mode !== "lufs") return `峰值 ${fmtDb(p.targetDb ?? 0)} dB`;
      const r = e.result;
      const got = r && r.kind === "lufs" && !("skipped" in r) ? ` · 实际 ${fmtDb(r.appliedGainDb)} dB${r.truePeakLimited ? "（受真峰值限制）" : ""}` : "";
      return `${p.targetLufs} LUFS${got}`;
    }
    case "fade_in": case "fade_out": return CURVES.find(([c]) => c === p.curve)?.[1] ?? "";
    case "insert_silence": return `${((p.samples ?? 0) / sr).toFixed(3)} 秒`;
    case "pitch_shift": return `${(p.semitones ?? 0) > 0 ? "+" : ""}${p.semitones ?? 0} 半音${p.cents ? ` ${p.cents > 0 ? "+" : ""}${p.cents} 音分` : ""}`;
    case "time_stretch": return `${Math.round((p.ratio ?? 1) * 100)}% 长度`;
    case "paste": return p.mode === "overwrite" ? "覆盖" : "插入";
    case "plugin": return (e.deviceName ?? "") + (e.result && e.result.kind === "plugin" && !("skipped" in e.result) && e.result.tailSeconds > 0 ? ` · 尾音 ${e.result.tailSeconds.toFixed(1)} 秒` : "");
    default: return "";
  }
}

function SampleEditorView({ clip, color }: { clip: Clip; color: string }) {
  const revision = useStore((s) => s.session?.revision ?? 0);
  const sessionClips = useStore((s) => s.session?.tracks);
  const [info, setInfo] = useState<SampleEditorState | null>(null);
  const [error, setError] = useState("");
  const [view, setView] = useState<View | null>(null);
  const [sel, setSel] = useState<Sel | null>(null);
  const [snapZero, setSnapZero] = useState(readSnap);
  const [draft, setDraft] = useState<Draft | null>(null);
  const [scopeAll, setScopeAll] = useState(false);
  const [busy, setBusy] = useState(false);
  const [playing, setPlaying] = useState<null | "source" | "preview">(null);
  const [loop, setLoop] = useState(false);
  const [measure, setMeasure] = useState<SampleMeasure | null>(null);
  const [renderProgress, setRenderProgress] = useState<number | null>(null);
  const root = useRef<HTMLDivElement>(null);
  const playTimer = useRef<ReturnType<typeof setTimeout>>();

  const load = useCallback(async () => {
    const r = await backend.request<SampleEditorState>("sample.get", { clipId: clip.id });
    if (r.ok && r.result) { setInfo(r.result); setError(""); }
    else setError(translateError(r.error ?? "读取音频失败"));
  }, [clip.id]);
  useEffect(() => { void load(); }, [load, revision]);

  const sr = info?.sourceSampleRate ?? 48000;
  const total = info?.renderLength ?? 0;
  // Keep the view inside the render when its length changes (delete, crop, stretch).
  useEffect(() => {
    if (!total) return;
    setView((v) => {
      if (!v) return { start: 0, end: total };
      const len = Math.min(total, v.end - v.start);
      const start = Math.max(0, Math.min(v.start, total - len));
      return start === v.start && start + len === v.end ? v : { start, end: start + len };
    });
    setSel((s) => s && { a: Math.min(s.a, total), b: Math.min(s.b, total) });
  }, [total]);

  // Render job progress.
  useEffect(() => {
    if (info?.renderStatus !== "rendering" || !info.jobId) { setRenderProgress(null); return; }
    let alive = true, t: ReturnType<typeof setTimeout>;
    const poll = async () => {
      const r = await backend.request<{ running: boolean; progress?: number }>("jobs.get", { jobId: info.jobId });
      if (!alive) return;
      if (r.ok && r.result?.running) { setRenderProgress(r.result.progress ?? 0); t = setTimeout(poll, 300); }
      else { setRenderProgress(null); void load(); }
    };
    void poll();
    return () => { alive = false; clearTimeout(t); };
  }, [info?.renderStatus, info?.jobId, load]);

  const range = sel && sel.b !== sel.a ? { start: Math.min(sel.a, sel.b), end: Math.max(sel.a, sel.b) } : null;
  const cursor = sel ? Math.min(sel.a, sel.b) : 0;

  // Measure the selection, or the whole render.
  useEffect(() => {
    if (!total) return;
    const t = setTimeout(() => {
      void backend.request<SampleMeasure>("sample.measure", { clipId: clip.id, start: range?.start ?? 0, end: range?.end ?? total })
        .then((r) => setMeasure(r.ok && r.result ? r.result : null));
    }, 160);
    return () => clearTimeout(t);
  }, [clip.id, range?.start, range?.end, total, info?.renderPath]);

  const stopPlay = useCallback(() => {
    clearTimeout(playTimer.current);
    setPlaying(null);
    void backend.request("sample.preview_stop", {});
  }, []);
  useEffect(() => () => { clearTimeout(playTimer.current); void backend.request("sample.preview_stop", {}); }, []);
  const played = (kind: "source" | "preview", r?: SamplePlayback | { jobId: string }) => {
    clearTimeout(playTimer.current);
    if (!r) { setPlaying(null); return; }
    setPlaying(kind);
    const frames = "frames" in r ? r.frames : 0;
    if (!("loop" in r && r.loop) && frames) playTimer.current = setTimeout(() => setPlaying(null), frames / sr * 1000 + 250);
  };
  const audition = async () => {
    if (playing === "source") return stopPlay();
    const r = await cmd<SamplePlayback>("sample.audition", { clipId: clip.id, start: range?.start ?? cursor, end: range?.end ?? total, loop });
    played("source", r);
  };
  const editRange = (op: SampleEditOp) => {
    if (POINT_OPS.has(op)) return { start: cursor, end: cursor };
    return range ?? { start: 0, end: total };
  };
  const preview = async () => {
    if (!draft) return;
    if (playing === "preview") return stopPlay();
    const r = await cmd<SamplePlayback | { jobId: string }>("sample.preview", { clipId: clip.id, op: draft.op, ...editRange(draft.op), params: draft.params, space: "render" });
    played("preview", r);
  };

  const apply = async (op: SampleEditOp, params: SampleEditParams = {}) => {
    if (busy) return;
    if (RANGE_ONLY.has(op) && !range) { useStore.getState().toast("先在波形上拖出一段选区"); return; }
    if (op === "crop" && range && range.start === 0 && range.end === total) return;
    stopPlay();
    setBusy(true);
    const r = await cmd<SampleEditorState>("sample.edit", { clipId: clip.id, op, ...editRange(op), params, space: "render", ...(scopeAll ? { scope: "all" } : {}) });
    setBusy(false);
    if (!r) return;
    setDraft(null);
    if (op === "delete" && range) setSel({ a: range.start, b: range.start });
    else if (op === "crop") setSel(null);
    void load();
  };
  const pick = (op: SampleEditOp) => {
    if (PARAM_OPS.has(op)) setDraft((d) => d?.op === op ? null : { op, params: { ...DEFAULTS[op] } });
    else void apply(op);
  };
  const mutate = async (method: "sample.update" | "sample.remove" | "sample.clear", p: Record<string, unknown>) => {
    if (busy) return;
    setBusy(true);
    await cmd(method, { clipId: clip.id, ...p });
    setBusy(false);
    void load();
  };

  const copy = () => { if (range) clipboard = { clipId: clip.id, ...range, name: clip.name }; };
  const paste = (overwrite = false) => {
    if (!clipboard) return;
    void apply("paste", { sourceClipId: clipboard.clipId, sourceStart: clipboard.start, sourceEnd: clipboard.end, mode: overwrite ? "overwrite" : "insert", sourceSpace: "render" } as unknown as SampleEditParams);
  };
  const toClip = async () => {
    if (!range) return;
    const r = await cmd<{ clipId: string }>("sample.to_clip", { clipId: clip.id, ...range });
    if (r) useStore.getState().toast("选区已变成新片段，放在原位置的同一轨");
  };
  const exportSel = async () => {
    const r0 = range ?? { start: 0, end: total };
    const stamp = new Date().toISOString().slice(0, 19).replace(/[-:T]/g, "");
    const r = await cmd<{ path: string }>("sample.export", { clipId: clip.id, ...r0, path: `Exports/${clip.name || "audio"}-选区-${stamp}.wav`, format: "wav", bitDepth: 24 });
    if (r) useStore.getState().toast(`已导出：${r.path}`);
  };

  const snapEdge = async (frame: number) => {
    if (!snapZero) return frame;
    const r = await backend.request<{ found: boolean; sample: number | null }>("sample.zero_crossing", { clipId: clip.id, sample: frame, direction: "nearest" });
    return r.ok && r.result?.found && r.result.sample != null ? r.result.sample : frame;
  };
  const commitSel = async (s: Sel) => {
    if (s.a === s.b) { setSel({ a: s.a, b: s.a }); return; }
    const [a, b] = await Promise.all([snapEdge(s.a), snapEdge(s.b)]);
    setSel(a === b ? s : { a, b });
  };

  const zoom = (factor: number, anchor?: number) => setView((v) => {
    if (!v || !total) return v;
    const len = v.end - v.start;
    const nextLen = Math.max(32, Math.min(total, Math.round(len * factor)));
    const at = anchor ?? (range ? (range.start + range.end) / 2 : v.start + len / 2);
    const k = (at - v.start) / len;
    const start = Math.max(0, Math.min(total - nextLen, Math.round(at - k * nextLen)));
    return { start, end: start + nextLen };
  });
  const fit = () => total && setView({ start: 0, end: total });
  const zoomSel = () => {
    if (!range) return;
    const pad = Math.round((range.end - range.start) * 0.05);
    setView({ start: Math.max(0, range.start - pad), end: Math.min(total, range.end + pad) });
  };

  const onKey = (e: React.KeyboardEvent) => {
    const t = e.target as HTMLElement;
    if (t.closest("input, textarea, select")) return;
    const mod = e.ctrlKey || e.metaKey;
    let handled = true;
    if (e.key === "Delete" || e.key === "Backspace") void apply("delete");
    else if (mod && e.key.toLowerCase() === "a") setSel({ a: 0, b: total });
    else if (mod && e.key.toLowerCase() === "c") copy();
    else if (mod && e.key.toLowerCase() === "x") { copy(); void apply("delete"); }
    else if (mod && e.key.toLowerCase() === "v") paste(e.shiftKey);
    else if (e.key === "Enter") void audition();
    else if (e.key === "Escape") { if (draft) setDraft(null); else if (playing) stopPlay(); else setSel(null); }
    else if (!mod && e.key.toLowerCase() === "z") e.shiftKey ? fit() : zoomSel();
    else if (!mod && (e.key === "=" || e.key === "+")) zoom(0.5);
    else if (!mod && e.key === "-") zoom(2);
    else handled = false;
    if (handled) { e.preventDefault(); e.stopPropagation(); }
  };

  const sharing = useMemo(() => {
    if (!info) return 0;
    let n = 0;
    for (const t of sessionClips ?? []) for (const c of t.clips)
      if (c.id !== clip.id && c.type === "audio" && (c.sampleEditor?.sourcePath ?? c.file) === info.sourcePath) n++;
    return n;
  }, [sessionClips, info?.sourcePath, clip.id]);

  if (error) return <div className="empty takes-empty">{error}</div>;
  if (!info || !view) return <div className="empty takes-empty">正在读取音频…</div>;
  const edits = info.sampleEdits;
  const active = edits.filter((e) => e.enabled).length;
  const selLen = range ? range.end - range.start : 0;

  return <div className="smp" ref={root} tabIndex={0} onKeyDown={onKey} aria-label="采样编辑器">
    <div className="smp-bar">
      <div className="smp-group">
        <button type="button" className={"btn small" + (playing === "source" ? " on" : "")} onClick={() => void audition()}
          title={`试听${range ? "选区" : "整段"}（Enter）`}>{playing === "source" ? <I.Stop size={12} /> : <I.Play size={12} />}试听</button>
        <button type="button" className={"btn flat icon small" + (loop ? " on" : "")} aria-pressed={loop} onClick={() => setLoop(!loop)} title="循环试听"><I.Loop size={13} /></button>
      </div>
      <div className="smp-group">
        <button type="button" className="btn flat icon small" onClick={() => zoom(2)} title="缩小（−）">−</button>
        <button type="button" className="btn flat icon small" onClick={() => zoom(0.5)} title="放大（=）">+</button>
        <button type="button" className="btn flat small" onClick={fit} title="显示整段（Shift+Z）">整段</button>
        <button type="button" className="btn flat small" disabled={!range} onClick={zoomSel} title="缩放到选区（Z）">选区</button>
      </div>
      <button type="button" className={"btn flat small" + (snapZero ? " on" : "")} aria-pressed={snapZero}
        title="选区边缘吸附到最近的零交叉点，剪切处不会有咔哒声"
        onClick={() => { const v = !snapZero; setSnapZero(v); try { localStorage.setItem(SNAP_KEY, v ? "1" : "0"); } catch { /* convenience only */ } }}>
        <I.Magnet size={12} />零交叉</button>
      <SelReadout sel={range} cursor={cursor} sr={sr} />
      <span className="smp-spacer" />
      <button type="button" className="btn flat small" disabled={!range} onClick={() => void toClip()} title="把选区变成同一轨上的新片段">选区转片段</button>
      <button type="button" className="btn flat small" onClick={() => void exportSel()} title={`把${range ? "选区" : "整段"}导出成 WAV 文件到工程 Exports 文件夹`}><I.Export size={12} />导出</button>
    </div>
    <div className="smp-main">
      <div className="smp-wave-col">
        <Overview clipId={clip.id} total={total} view={view} setView={setView} color={color} renderKey={info.renderPath} />
        <Wave clipId={clip.id} total={total} sr={sr} channels={2} view={view} setView={setView} sel={sel} setSel={setSel}
          commitSel={commitSel} color={color} renderKey={info.renderPath + ":" + info.renderLength} zoom={zoom} />
        {(info.renderStatus === "rendering" || renderProgress != null) && <div className="smp-rendering">
          <progress max={1} value={renderProgress ?? undefined} />正在渲染处理结果…旧结果继续播放</div>}
        {info.renderStatus === "error" && <div className="smp-rendering error">渲染失败：{info.renderError ?? "未知错误"}。片段保持上一次的结果。</div>}
        {info.renderStatus === "missing" && <div className="smp-rendering error">找不到原始音频文件，无法重建处理结果。</div>}
      </div>
      <aside className="smp-side">
        <div className="smp-meter" title={range ? "选区的电平" : "整段的电平"}>
          <span><small>峰值</small>{measure ? fmtDb(measure.peakDb) : "…"}</span>
          <span><small>真峰值</small>{measure ? fmtDb(measure.truePeakDb) : "…"}</span>
          <span><small>RMS</small>{measure ? fmtDb(measure.rmsDb) : "…"}</span>
          <span><small>LUFS</small>{measure ? (measure.integratedLufs <= -119 ? "−∞" : measure.integratedLufs.toFixed(1)) : "…"}</span>
        </div>
        <div className="smp-ops">
          <div className="smp-ops-head">处理<small>{range ? `选区 ${(selLen / sr).toFixed(3)} 秒` : "整段"}</small></div>
          {GROUPS.map(([name, ops]) => <div key={name} className="smp-op-group">
            <span className="smp-op-label">{name}</span>
            <div className="smp-op-btns">{ops.map((op) => <button key={op} type="button" disabled={busy || (RANGE_ONLY.has(op) && !range)}
              className={"smp-op" + (draft?.op === op ? " on" : "")} onClick={() => pick(op)}
              title={RANGE_ONLY.has(op) && !range ? "先拖出一段选区" : POINT_OPS.has(op) ? "在光标处插入" : undefined}>{OP_NAMES[op]}{PARAM_OPS.has(op) ? "…" : ""}</button>)}</div>
          </div>)}
          <div className="smp-op-group">
            <span className="smp-op-label">剪贴板</span>
            <div className="smp-op-btns">
              <button type="button" className="smp-op" disabled={!range} onClick={copy} title="复制选区（Ctrl+C）">复制</button>
              <button type="button" className="smp-op" disabled={!clipboard || busy} onClick={() => paste(false)}
                title={clipboard ? `在光标处插入「${clipboard.name}」的 ${((clipboard.end - clipboard.start) / sr).toFixed(3)} 秒（Ctrl+V）` : "先复制一段"}>粘贴</button>
              <button type="button" className="smp-op" disabled={!clipboard || busy} onClick={() => paste(true)} title="从光标处覆盖（Ctrl+Shift+V）">覆盖粘贴</button>
            </div>
          </div>
          {draft && <DraftCard clipId={clip.id} draft={draft} setDraft={setDraft} sr={sr} busy={busy} previewing={playing === "preview"}
            onPreview={() => void preview()} onApply={() => void apply(draft.op, draft.params)} onCancel={() => { setDraft(null); if (playing === "preview") stopPlay(); }} />}
          {sharing > 0 && <label className="smp-scope"><input type="checkbox" checked={scopeAll} onChange={(e) => setScopeAll(e.target.checked)} />
            同时改另外 {sharing} 个用这段音频的片段</label>}
        </div>
        <div className="smp-list">
          <div className="smp-ops-head">处理列表<small>{edits.length ? `${active} / ${edits.length} 生效` : ""}</small>
            {edits.length > 0 && <button type="button" className="btn flat small" disabled={busy} onClick={() => void mutate("sample.clear", {})}
              title="清空处理列表，回到原始音频（可撤销）">恢复原始</button>}</div>
          {!edits.length ? <p className="smp-empty">还没有处理。所有处理都不改原始文件，可以随时关掉或删除。</p>
            : <ol>{edits.map((e, i) => <li key={e.id} className={e.enabled ? "" : "off"}>
              <input type="checkbox" checked={e.enabled} disabled={busy} aria-label={`${e.enabled ? "关闭" : "开启"} ${OP_NAMES[e.op as SampleEditOp]}`}
                onChange={() => void mutate("sample.update", { id: e.id, enabled: !e.enabled })} />
              <span className="n">{i + 1}</span>
              <span className="w"><b>{OP_NAMES[e.op as SampleEditOp] ?? e.op}</b><small>{e.result && "skipped" in e.result ? "已跳过：这段在前面的步骤里被删掉了" : describe(e, sr)}</small></span>
              <span className="r" title="作用在原始音频的这一段">{e.start === 0 && e.end === info.sourceLength ? "整段" : `${fmtTime(e.start, sr)}${e.end !== e.start ? `–${fmtTime(e.end, sr)}` : ""}`}</span>
              <button type="button" className="btn flat icon small" disabled={busy} aria-label="删除这一步" onClick={() => void mutate("sample.remove", { id: e.id })}><I.X size={11} /></button>
            </li>)}</ol>}
          <div className="smp-foot">原始文件不会被改写 · {info.sourceSampleRate / 1000} kHz · {fmtTime(info.renderLength, sr)}</div>
        </div>
      </aside>
    </div>
  </div>;
}

function SelReadout({ sel, cursor, sr }: { sel: { start: number; end: number } | null; cursor: number; sr: number }) {
  return <div className="smp-readout" aria-live="polite">
    {sel ? <>
      <span><small>起点</small>{fmtTime(sel.start, sr)}</span>
      <span><small>终点</small>{fmtTime(sel.end, sr)}</span>
      <span><small>长度</small>{fmtTime(sel.end - sel.start, sr)}<em>{(sel.end - sel.start).toLocaleString()} 采样</em></span>
    </> : <span><small>光标</small>{fmtTime(cursor, sr)}<em>{cursor.toLocaleString()}</em></span>}
  </div>;
}

function DraftCard({ clipId, draft, setDraft, sr, busy, previewing, onPreview, onApply, onCancel }: {
  clipId: string; draft: Draft; setDraft: (d: Draft) => void; sr: number; busy: boolean; previewing: boolean;
  onPreview: () => void; onApply: () => void; onCancel: () => void;
}) {
  const p = draft.params as unknown as Loose;
  const set = (patch: Record<string, unknown>) => setDraft({ ...draft, params: { ...draft.params, ...patch } as SampleEditParams });
  const num = (label: string, key: string, value: number | undefined, min: number, max: number, step: number, unit: string, scale = 1) =>
    <label className="smp-field"><span>{label}</span>
      <input className="input" type="number" min={min} max={max} step={step} value={value == null ? "" : +(value / scale).toFixed(4)}
        onChange={(e) => { const v = Number(e.target.value); if (Number.isFinite(v)) { const x = Math.min(max, Math.max(min, v)) * scale; set({ [key]: key === "samples" ? Math.round(x) : Math.round(x * 1e6) / 1e6 }); } }} />
      <em>{unit}</em></label>;
  let body: React.ReactNode = null;
  switch (draft.op) {
    case "gain": body = <>{num("增益", "db", p.db, -48, 24, 0.5, "dB")}
      <input type="range" className="smp-range" min={-24} max={24} step={0.5} value={p.db ?? 0} onChange={(e) => set({ db: Number(e.target.value) })} aria-label="增益" /></>; break;
    case "normalize": body = <>
      <div className="dev-seg smp-seg" role="group" aria-label="标准化方式">
        <button type="button" aria-pressed={p.mode !== "lufs"} onClick={() => set({ mode: "peak" })}>峰值</button>
        <button type="button" aria-pressed={p.mode === "lufs"} onClick={() => set({ mode: "lufs" })}>响度 LUFS</button>
      </div>
      {p.mode === "lufs" ? <>{num("目标响度", "targetLufs", p.targetLufs, -40, -5, 0.5, "LUFS")}{num("真峰值上限", "truePeakDb", p.truePeakDb, -12, 0, 0.1, "dBTP")}
        <p className="smp-hint">超过真峰值上限时会少加一点增益，不做限幅。</p></>
        : num("目标峰值", "targetDb", p.targetDb, -24, 0, 0.1, "dBFS")}</>; break;
    case "fade_in": case "fade_out": body = <div className="smp-curves" role="radiogroup" aria-label="曲线">
      {CURVES.map(([c, label]) => <button key={c} type="button" role="radio" aria-checked={p.curve === c} className={p.curve === c ? "on" : ""} onClick={() => set({ curve: c })}>
        <FadeGlyph curve={c} out={draft.op === "fade_out"} />{label}</button>)}</div>; break;
    case "insert_silence": body = num("长度", "samples", p.samples, 0, 600, 0.01, "秒", sr); break;
    case "pitch_shift": body = <>{num("半音", "semitones", p.semitones, -24, 24, 1, "半音")}{num("音分", "cents", p.cents, -100, 100, 1, "音分")}
      <p className="smp-hint">长度不变。只处理选区，选区外不动。</p></>; break;
    case "time_stretch": body = <>{num("新长度", "ratio", p.ratio, 25, 400, 1, "%", 0.01)}
      <p className="smp-hint">音高不变。选区后面的音频跟着前移或后移。</p></>; break;
    case "plugin": body = <DevicePicker clipId={clipId} value={draft.params.fromDevice}
      onChange={(d) => set({ fromDevice: { trackId: d.trackId, pluginId: d.pluginId } })}
      tail={draft.params.tailSeconds ?? null} setTail={(v) => set({ tailSeconds: v })} />; break;
  }
  const invalid = (draft.op === "insert_silence" && !(p.samples && p.samples > 0)) || (draft.op === "plugin" && !draft.params.fromDevice);
  return <div className="smp-draft">
    <div className="smp-draft-head"><b>{OP_NAMES[draft.op]}</b><button type="button" className="btn flat icon small" aria-label="取消" onClick={onCancel}><I.X size={11} /></button></div>
    {body}
    <div className="smp-draft-actions">
      <button type="button" className={"btn small" + (previewing ? " on" : "")} disabled={invalid} onClick={onPreview} title="只听处理后的结果，不写进工程">
        {previewing ? <I.Stop size={11} /> : <I.Play size={11} />}试听结果</button>
      <span className="smp-spacer" />
      <button type="button" className="btn small on" disabled={busy || invalid} onClick={onApply}>应用</button>
    </div>
  </div>;
}

/** Pick a live effect on any track (Logic / Cubase: tweak it while listening, then print it into the selection). */
function DevicePicker({ clipId, value, onChange, tail, setTail }: {
  clipId: string; value?: SampleDeviceRef; onChange: (d: SampleDeviceSource) => void; tail: number | null; setTail: (v: number | null) => void;
}) {
  const [list, setList] = useState<SampleDeviceSource[] | null>(null);
  useEffect(() => {
    void backend.request<SampleDeviceSource[]>("sample.device_sources", { clipId }).then((r) => {
      const l = r.ok && Array.isArray(r.result) ? r.result : [];
      setList(l);
      if (!value && l.length) onChange(l.find((d) => !d.bypassed) ?? l[0]);
    });
  }, [clipId]);
  if (!list) return <p className="smp-hint">正在读取效果器…</p>;
  if (!list.length) return <p className="smp-hint">工程里还没有音频效果器。先在任意轨道上插一个效果器、边听边调好，再回来把它渲染进选区。</p>;
  const groups = new Map<string, SampleDeviceSource[]>();
  for (const d of list) groups.set(d.trackName, [...(groups.get(d.trackName) ?? []), d]);
  return <>
    <div className="smp-devs" role="radiogroup" aria-label="效果器">
      {[...groups].map(([track, ds]) => <div key={track} className="smp-dev-group">
        <span className="smp-dev-track">{track}</span>
        {ds.map((d) => {
          const on = value?.trackId === d.trackId && value.pluginId === d.pluginId;
          return <button key={d.trackId + d.pluginId} type="button" role="radio" aria-checked={on} className={"smp-dev" + (on ? " on" : "")} onClick={() => onChange(d)}>
            <span>{d.name}</span><small>{d.kind === "builtin" ? "内置" : d.kind.toUpperCase()}{d.bypassed ? " · 已旁路" : ""}</small></button>;
        })}
      </div>)}
    </div>
    <label className="smp-field"><span>尾音</span>
      <input className="input" type="number" min={0} max={60} step={0.5} placeholder="自动" value={tail ?? ""}
        onChange={(e) => setTail(e.target.value === "" ? null : Math.min(60, Math.max(0, Number(e.target.value))))} /><em>秒</em></label>
    <p className="smp-hint">用这个效果器现在的设置处理选区（旁路状态不影响）。之后再改轨道上的参数，已经处理的音频不变。混响、延迟的尾音会叠到选区后面。</p>
  </>;
}

function FadeGlyph({ curve, out }: { curve: string; out: boolean }) {
  const pts: string[] = [];
  for (let i = 0; i <= 16; i++) {
    const x = i / 16;
    const t = out ? 1 - x : x;
    const y = curve === "linear" ? t : curve === "equal_power" ? Math.sin(t * Math.PI / 2) : curve === "exponential" ? t * t : t * t * (3 - 2 * t);
    pts.push(`${(x * 22 + 1).toFixed(1)},${(13 - y * 12).toFixed(1)}`);
  }
  return <svg width="24" height="14" viewBox="0 0 24 14" aria-hidden><polyline points={pts.join(" ")} fill="none" stroke="currentColor" strokeWidth="1.4" /></svg>;
}

// ---------- waveform drawing ----------

function useWidth(ref: React.RefObject<HTMLElement>) {
  const [w, setW] = useState(0);
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setW(Math.floor(el.clientWidth)));
    ro.observe(el);
    setW(Math.floor(el.clientWidth));
    return () => ro.disconnect();
  }, [ref]);
  return w;
}

function cssVar(el: Element, name: string, fallback: string) {
  return getComputedStyle(el).getPropertyValue(name).trim() || fallback;
}

/** Fetch peaks (or raw samples when zoomed in far) for one channel over a view. */
function usePeaks(clipId: string, start: number, end: number, width: number, channel: number | undefined, key: string) {
  const [data, setData] = useState<SamplePeaks | null>(null);
  useEffect(() => {
    if (!width || end <= start) return;
    let live = true;
    const t = setTimeout(() => {
      void backend.request<SamplePeaks>("sample.peaks", { clipId, startSample: Math.floor(start), endSample: Math.ceil(end), width: Math.min(65536, width), ...(channel != null ? { channel } : {}) })
        .then((r) => { if (live && r.ok && r.result) setData(r.result); });
    }, 16);
    return () => { live = false; clearTimeout(t); };
  }, [clipId, start, end, width, channel, key]);
  return data;
}

function drawLane(ctx: CanvasRenderingContext2D, d: SamplePeaks, view: View, x0: number, y0: number, w: number, h: number, ink: string, clip = "#ff4d4f") {
  const mid = y0 + h / 2, amp = h / 2 - 2;
  const len = view.end - view.start;
  ctx.fillStyle = ink; ctx.strokeStyle = ink;
  if (d.mode === "peaks") {
    const n = d.values.length / 2;
    const span = d.endSample - d.startSample;
    for (let i = 0; i < n; i++) {
      const f = d.startSample + span * i / n;
      const x = x0 + (f - view.start) / len * w;
      const lo = d.values[2 * i], hi = d.values[2 * i + 1];
      const top = mid - Math.max(-1, Math.min(1, hi)) * amp, bot = mid - Math.max(-1, Math.min(1, lo)) * amp;
      ctx.fillRect(Math.floor(x), top, Math.max(1, w / n + 0.5), Math.max(1, bot - top));
      // Over full scale: mark the lane edge red (Edison / Sound Forge clip indicator).
      if (hi > 1 || lo < -1) {
        ctx.fillStyle = clip;
        if (hi > 1) ctx.fillRect(Math.floor(x), y0 + 1, Math.max(1, w / n + 0.5), 2);
        if (lo < -1) ctx.fillRect(Math.floor(x), y0 + h - 3, Math.max(1, w / n + 0.5), 2);
        ctx.fillStyle = ink;
      }
    }
  } else {
    const n = d.values.length;
    const px = w / len;
    ctx.lineWidth = 1.25;
    ctx.beginPath();
    for (let i = 0; i < n; i++) {
      const x = x0 + (d.startSample + i - view.start) * px;
      const y = mid - Math.max(-1, Math.min(1, d.values[i])) * amp;
      i ? ctx.lineTo(x, y) : ctx.moveTo(x, y);
    }
    ctx.stroke();
    if (px >= 6) for (let i = 0; i < n; i++) {
      const x = x0 + (d.startSample + i - view.start) * px;
      ctx.beginPath(); ctx.arc(x, mid - Math.max(-1, Math.min(1, d.values[i])) * amp, 2, 0, Math.PI * 2); ctx.fill();
    }
  }
}

function niceStep(seconds: number) {
  const steps = [0.0001, 0.0002, 0.0005, 0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300];
  return steps.find((s) => s >= seconds) ?? 600;
}

function Wave({ clipId, total, sr, view, setView, sel, setSel, commitSel, color, renderKey, zoom }: {
  clipId: string; total: number; sr: number; channels: number; view: View; setView: (v: View) => void;
  sel: Sel | null; setSel: (s: Sel | null) => void; commitSel: (s: Sel) => void; color: string; renderKey: string;
  zoom: (factor: number, anchor?: number) => void;
}) {
  const box = useRef<HTMLDivElement>(null);
  const canvas = useRef<HTMLCanvasElement>(null);
  const width = useWidth(box);
  const [height, setHeight] = useState(160);
  useLayoutEffect(() => {
    const el = box.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setHeight(Math.max(80, el.clientHeight)));
    ro.observe(el);
    return () => ro.disconnect();
  }, []);
  const left = usePeaks(clipId, view.start, view.end, width, 0, renderKey);
  const right = usePeaks(clipId, view.start, view.end, width, 1, renderKey);
  const stereo = (left?.channels ?? 1) > 1;
  const RULER = 18;

  useEffect(() => {
    const c = canvas.current;
    if (!c || !width) return;
    const dpr = window.devicePixelRatio || 1;
    c.width = width * dpr; c.height = height * dpr;
    const ctx = c.getContext("2d")!;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, width, height);
    const text3 = cssVar(c, "--text-3", "#777"), line = cssVar(c, "--line", "#333"), accent = cssVar(c, "--accent", "#4d8dff");
    const len = view.end - view.start;
    const toX = (f: number) => (f - view.start) / len * width;
    // ruler
    ctx.fillStyle = cssVar(c, "--panel-2", "#26272a"); ctx.fillRect(0, 0, width, RULER);
    ctx.font = "10px " + cssVar(c, "--mono", "monospace"); ctx.textBaseline = "middle";
    const step = niceStep(len / sr / Math.max(1, width / 90));
    const first = Math.ceil(view.start / sr / step) * step;
    for (let s = first; s * sr <= view.end; s += step) {
      const x = Math.round(toX(s * sr)) + 0.5;
      ctx.fillStyle = line; ctx.fillRect(x, RULER - 5, 1, 5); ctx.fillRect(x, RULER, 1, height - RULER);
      ctx.fillStyle = text3;
      const m = Math.floor(s / 60), rest = s - m * 60;
      const digits = step < 0.001 ? 4 : step < 0.01 ? 3 : step < 0.1 ? 2 : step < 1 ? 1 : 0;
      ctx.fillText(`${m}:${rest.toFixed(digits).padStart(digits ? digits + 3 : 2, "0")}`, x + 3, RULER / 2);
    }
    // selection
    if (sel) {
      const a = toX(Math.min(sel.a, sel.b)), b = toX(Math.max(sel.a, sel.b));
      if (b - a >= 1) { ctx.fillStyle = cssVar(c, "--accent-soft", "#1f2c44"); ctx.fillRect(a, RULER, b - a, height - RULER); }
      ctx.fillStyle = accent;
      ctx.fillRect(Math.round(a), RULER, 1, height - RULER);
      if (b - a >= 1) ctx.fillRect(Math.round(b) - 1, RULER, 1, height - RULER);
    }
    // lanes
    const lanes = stereo ? 2 : 1;
    const laneH = (height - RULER) / lanes;
    for (let i = 0; i < lanes; i++) {
      const y = RULER + i * laneH;
      ctx.fillStyle = line; ctx.fillRect(0, Math.round(y + laneH / 2), width, 1);
      if (i) ctx.fillRect(0, Math.round(y), width, 1);
      const d = i ? right : left;
      if (d) drawLane(ctx, d, view, 0, y, width, laneH, color, cssVar(c, "--rec", "#ff4d4f"));
    }
    // the end of the audio
    if (view.end >= total) { const x = toX(total); ctx.fillStyle = line; ctx.fillRect(x, RULER, width - x, height - RULER); }
  }, [left, right, width, height, view, sel, color, sr, total, stereo]);

  const frameAt = (clientX: number) => {
    const r = canvas.current!.getBoundingClientRect();
    return Math.round(Math.max(0, Math.min(total, view.start + (clientX - r.left) / r.width * (view.end - view.start))));
  };
  const down = (e: React.PointerEvent) => {
    if (e.button !== 0) return;
    (e.currentTarget as HTMLElement).focus?.();
    const f = frameAt(e.clientX);
    // Shift extends from the far edge, or drag an existing edge when grabbed near it.
    let anchor = f;
    if (sel) {
      const lo = Math.min(sel.a, sel.b), hi = Math.max(sel.a, sel.b);
      const pxPerFrame = canvas.current!.clientWidth / (view.end - view.start);
      const near = (x: number) => Math.abs(x - f) * pxPerFrame < 5;
      if (e.shiftKey) anchor = Math.abs(f - lo) < Math.abs(f - hi) ? hi : lo;
      else if (hi > lo && near(lo)) anchor = hi;
      else if (hi > lo && near(hi)) anchor = lo;
    }
    let cur: Sel = { a: anchor, b: f };
    setSel(cur);
    const target = e.currentTarget as HTMLElement;
    target.setPointerCapture(e.pointerId);
    const move = (ev: PointerEvent) => { cur = { a: anchor, b: frameAt(ev.clientX) }; setSel(cur); };
    const up = () => { target.removeEventListener("pointermove", move); target.removeEventListener("pointerup", up); commitSel(cur); };
    target.addEventListener("pointermove", move);
    target.addEventListener("pointerup", up);
  };
  // Native wheel listener so preventDefault works (React's is passive).
  useEffect(() => {
    const el = canvas.current;
    if (!el) return;
    const wheel = (e: WheelEvent) => {
      e.preventDefault();
      if (e.ctrlKey || e.metaKey) { zoom(e.deltaY > 0 ? 1.25 : 0.8, frameAt(e.clientX)); return; }
      const len = view.end - view.start;
      const d = (Math.abs(e.deltaX) > Math.abs(e.deltaY) ? e.deltaX : e.deltaY) / el.clientWidth * len;
      const start = Math.max(0, Math.min(total - len, Math.round(view.start + d)));
      setView({ start, end: start + len });
    };
    el.addEventListener("wheel", wheel, { passive: false });
    return () => el.removeEventListener("wheel", wheel);
  });
  return <div className="smp-wave" ref={box}>
    <canvas ref={canvas} style={{ width, height }} onPointerDown={down} onDoubleClick={() => setSel({ a: 0, b: total })}
      aria-label="波形：拖动选择，Ctrl+滚轮缩放，滚轮平移，双击全选" />
  </div>;
}

function Overview({ clipId, total, view, setView, color, renderKey }: {
  clipId: string; total: number; view: View; setView: (v: View) => void; color: string; renderKey: string;
}) {
  const box = useRef<HTMLDivElement>(null);
  const canvas = useRef<HTMLCanvasElement>(null);
  const width = useWidth(box);
  const d = usePeaks(clipId, 0, total, width, undefined, renderKey);
  const H = 26;
  useEffect(() => {
    const c = canvas.current;
    if (!c || !width || !d) return;
    const dpr = window.devicePixelRatio || 1;
    c.width = width * dpr; c.height = H * dpr;
    const ctx = c.getContext("2d")!;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, width, H);
    ctx.globalAlpha = 0.75;
    drawLane(ctx, d.valueChannels > 1 && d.mode === "peaks" ? { ...d, values: d.values } : d, { start: 0, end: total }, 0, 0, width, H, color);
    ctx.globalAlpha = 1;
  }, [d, width, color, total]);
  const all = view.start === 0 && view.end >= total;
  const a = view.start / total * 100, b = view.end / total * 100;
  const down = (e: React.PointerEvent) => {
    const r = box.current!.getBoundingClientRect();
    const len = view.end - view.start;
    const at = (x: number) => { const f = (x - r.left) / r.width * total - len / 2; const s = Math.round(Math.max(0, Math.min(total - len, f))); setView({ start: s, end: s + len }); };
    at(e.clientX);
    const t = e.currentTarget as HTMLElement;
    t.setPointerCapture(e.pointerId);
    const move = (ev: PointerEvent) => at(ev.clientX);
    const up = () => { t.removeEventListener("pointermove", move); t.removeEventListener("pointerup", up); };
    t.addEventListener("pointermove", move); t.addEventListener("pointerup", up);
  };
  return <div className="smp-overview" ref={box} onPointerDown={down} title="整段概览：拖动移动视图">
    <canvas ref={canvas} style={{ width, height: H }} />
    {!all && <div className="smp-viewport" style={{ left: `${a}%`, width: `${Math.max(0.4, b - a)}%` }} />}
  </div>;
}
