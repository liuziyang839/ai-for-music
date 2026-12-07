// Vocal pitch editor (dock "pitch"): Melodyne / VariAudio-style note blobs over a paper pitch grid.
//   * Tools: 音高 (drag a note up/down, snapped to semitones, the scale or the chord sounding there; Alt = free),
//     漂移 (drag to straighten the slow drift), 颤音 (drag to scale the vibrato), 共振峰 (drag to shift the formants),
//     时间 (drag to move a note, its edges to change where it starts and ends).
//   * Snap: off / semitone / scale (root + mode, defaulting to the project key) / chord (the chord track at that time).
//   * Double-click a note to hear it; the playhead, the clip's waveform and the scale rows sit behind the notes.
//   * Smooth 2-D view: wheel scrolls pitch, Shift+wheel scrolls time, Ctrl+wheel zooms time and Alt+wheel zooms pitch,
//     both around the pointer; 适合 frames every note.
// Every change is one pitch.* command (one undo step); several notes move in one step through transposeCentsById.
import { useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import type { PointerEvent as ReactPointerEvent, WheelEvent as ReactWheelEvent } from "react";
import { backend, cmd, translateError, useStore } from "../store";
import { Select } from "./Select";

type Point = { seconds: number; nativeMidi: number; baseMidi: number; baseFormant: number };
type Blob = { id: string; first: number; end: number; centre: number; transpose: number; quantize: number;
  quantizeShift: number; drift: number; vibrato: number; formant: number; preserveFormants: boolean;
  curve: Point[]; time: { source: number; target: number }[] };
type Model = { version: number; sampleRate?: number; duration: number; monophonic: boolean; blobs: Blob[] };
type PitchState = { model?: Model; pending: boolean; ready: boolean; error?: string; warning?: string;
  sourceFirstSeconds: number; visibleSeconds: number };
type Job = { running: boolean; progress: number; result: { ok: boolean; error?: string } };
type Tool = "pitch" | "drift" | "vibrato" | "formant" | "time";
type Snap = "off" | "semitone" | "scale" | "chord";
/** A drag in progress: values per note id, drawn before the host has the edit. */
type Draft = { transpose?: Record<string, number>; drift?: number; vibrato?: number; formant?: number; first?: number; end?: number; id?: string };

const NAMES = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
const BLACK = new Set([1, 3, 6, 8, 10]);
const MODES: [string, string, number[]][] = [
  ["major", "大调", [0, 2, 4, 5, 7, 9, 11]], ["minor", "自然小调", [0, 2, 3, 5, 7, 8, 10]], ["harmonic", "和声小调", [0, 2, 3, 5, 7, 8, 11]],
  ["dorian", "多利亚", [0, 2, 3, 5, 7, 9, 10]], ["mixolydian", "混合利底亚", [0, 2, 4, 5, 7, 9, 10]],
  ["pentatonic", "五声大调", [0, 2, 4, 7, 9]], ["minorPentatonic", "五声小调", [0, 3, 5, 7, 10]], ["chromatic", "半音", [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11]],
];
const TOOLS: [Tool, string, string][] = [["pitch", "音高", "上下拖动改音高（按吸附方式对齐，Alt 自由），Shift 拖动移时间"],
  ["drift", "漂移", "上下拖动：向上拉直音高漂移"], ["vibrato", "颤音", "上下拖动：放大或减小颤音"],
  ["formant", "共振峰", "上下拖动：移动共振峰（音色变亮/变暗）"], ["time", "时间", "拖动音符移时间，拖两端改起止"]];
export const noteName = (midi: number) => `${NAMES[((Math.round(midi) % 12) + 12) % 12]}${Math.floor(Math.round(midi) / 12) - 1}`;

/** The pitch a note sounds at: centre + transpose + quantize, with drift and vibrato scaled around a 190 ms average. */
function targetPitches(blob: Blob, drift = blob.drift, vibrato = blob.vibrato) {
  let first = 0, end = 0, sum = 0;
  return blob.curve.map((point) => {
    while (end < blob.curve.length && blob.curve[end].seconds <= point.seconds + .095) sum += blob.curve[end++].baseMidi;
    while (first < end && blob.curve[first].seconds < point.seconds - .095) sum -= blob.curve[first++].baseMidi;
    const slow = sum / Math.max(1, end - first);
    return blob.centre + blob.transpose + blob.quantize * blob.quantizeShift
      + (slow - blob.centre) * (1 - drift) + (point.baseMidi - slow) * vibrato;
  });
}
const sounding = (blob: Blob, transpose = blob.transpose) => blob.centre + transpose + blob.quantize * blob.quantizeShift;
/** Nearest pitch whose pitch class is allowed (all twelve when the set is empty). */
function nearest(pitch: number, classes: number[]) {
  if (!classes.length) return Math.round(pitch);
  let best = Math.round(pitch), distance = Infinity;
  for (let p = Math.floor(pitch) - 7; p <= Math.ceil(pitch) + 7; p++)
    if (classes.includes(((p % 12) + 12) % 12) && Math.abs(p - pitch) < distance) { best = p; distance = Math.abs(p - pitch); }
  return best;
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
  const harmony = useStore((s) => s.session?.harmony);
  const clip = useStore((s) => s.session?.tracks.flatMap((t) => t.clips).find((c) => c.id === clipId));
  const transport = useStore((s) => s.transport);
  const [data, setData] = useState<PitchState>();
  const [selection, setSelection] = useState<string[]>([]);
  const [error, setError] = useState("");
  const [job, setJob] = useState<string>();
  const [progress, setProgress] = useState(0);
  const [submitting, setSubmitting] = useState(false);
  const [strength, setStrength] = useState(100);
  const [tool, setTool] = useState<Tool>("pitch");
  const [snap, setSnap] = useState<Snap>("semitone");
  const projectKey = harmony?.keys?.[0];
  const [root, setRoot] = useState(projectKey?.root ?? 0);
  const [mode, setMode] = useState(() => MODES.find(([id]) => id === projectKey?.scale)?.[0] ?? "major");
  const [draft, setDraft] = useState<Draft>();
  const [size, setSize] = useState({ width: 800, height: 300 });
  const [view, setView] = useState<{ start: number; span: number; top: number; row: number }>();
  const [peaks, setPeaks] = useState<number[]>([]);
  const map = useRef<HTMLDivElement>(null);
  const canvas = useRef<HTMLCanvasElement>(null);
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
    return () => { alive.current = false; cancelDrag.current?.(); void backend.request("sample.preview_stop", {}); };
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
          setJob(undefined);
          if (!response.result.result.ok) setError(translateError(response.result.result.error || "音高处理失败"));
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
    setSubmitting(false); setDraft(undefined);
    if (result?.jobId) { setProgress(0); setJob(result.jobId); }
    await load();
  }

  // ---- geometry ----
  useLayoutEffect(() => {
    const element = map.current;
    if (!element) return;
    const measure = () => setSize({ width: Math.max(100, element.clientWidth), height: Math.max(60, element.clientHeight) });
    measure();
    const observer = new ResizeObserver(measure);
    observer.observe(element);
    return () => observer.disconnect();
  }, [!!data?.model]);
  const blobs = data?.model?.blobs ?? [];
  const sourceFirst = data?.sourceFirstSeconds ?? 0;
  const sourceSpan = data?.visibleSeconds || data?.model?.duration || 1;
  /** Frame every note: the clip's visible stretch, the sung range plus a third on each side. */
  const fit = () => {
    let low = 127, high = 0;
    for (const blob of blobs) for (const p of [...targetPitches(blob), sounding(blob)]) { low = Math.min(low, p); high = Math.max(high, p); }
    if (!blobs.length) { low = 52; high = 76; }
    const rows = Math.max(12, high - low + 6);
    setView({ start: sourceFirst, span: sourceSpan, top: high + 3, row: Math.max(8, Math.min(40, size.height / rows)) });
  };
  // Until the user zooms or scrolls, the view keeps framing every note as the panel is resized.
  const touched = useRef(false);
  useEffect(() => { if (data?.model && (!view || !touched.current)) fit(); }, [!!data?.model, size.height, size.width]);
  const v = view ?? { start: sourceFirst, span: sourceSpan, top: 76, row: 14 };
  const pxPerSecond = size.width / v.span;
  const X = (seconds: number) => (seconds - v.start) * pxPerSecond;
  const Y = (midi: number) => (v.top - midi) * v.row;
  const secondsAt = (px: number) => v.start + px / pxPerSecond;
  const midiAt = (py: number) => v.top - py / v.row;

  // The clip's waveform behind the notes (source view, refetched when the view moves).
  useEffect(() => {
    if (!data?.model) return;
    const start = Math.max(0, v.start), end = Math.min(data.model.duration, v.start + v.span);
    if (end <= start) return;
    let active = true;
    const timer = setTimeout(() => void backend.request<{ peaks: number[] }>("audio.peaks", { clipId, points: Math.min(4096, Math.max(64, Math.round(size.width / 2))),
      view: "source", startSeconds: start, endSeconds: end }).then((r) => { if (active && r.ok && r.result) setPeaks(r.result.peaks ?? []); }), 120);
    return () => { active = false; clearTimeout(timer); };
  }, [clipId, data?.model?.duration, revision, Math.round(v.start * 20), Math.round(v.span * 20), size.width]);

  // ---- harmony: the scale and the chord at a note's time ----
  const scaleClasses = useMemo(() => (MODES.find(([id]) => id === mode)?.[2] ?? MODES[0][2]).map((c) => (c + root) % 12), [mode, root]);
  const bpm = transport.bpm || 120;
  const beatAt = (sourceSeconds: number) => (clip?.startBeat ?? 0) + (sourceSeconds - sourceFirst) * bpm / 60;
  const chordClasses = (blob: Blob) => {
    const beat = beatAt((blob.time[0].target + blob.time.at(-1)!.target) / 2);
    return harmony?.chords.find((c) => c.startBeat <= beat && beat < c.endBeat)?.pitchClasses ?? scaleClasses;
  };
  /** Where a note lands when moved to `pitch`, by the snap mode (Alt or snap off = free). */
  const snapped = (blob: Blob, pitch: number, free: boolean) =>
    free || snap === "off" ? pitch : snap === "semitone" ? Math.round(pitch) : nearest(pitch, snap === "scale" ? scaleClasses : chordClasses(blob));

  // ---- background: rows, scale, grid, waveform, playhead ----
  const playSeconds = clip?.startSeconds !== undefined ? transport.positionSeconds - clip.startSeconds + sourceFirst : -1;
  useEffect(() => {
    const element = canvas.current;
    if (!element) return;
    const dpr = window.devicePixelRatio || 1;
    element.width = Math.round(size.width * dpr); element.height = Math.round(size.height * dpr);
    const g = element.getContext("2d")!;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    const style = getComputedStyle(element);
    const css = (name: string, fallback: string) => style.getPropertyValue(name).trim() || fallback;
    g.fillStyle = css("--pe-paper", "#fbf8ef"); g.fillRect(0, 0, size.width, size.height);
    const lowRow = Math.floor(midiAt(size.height)), highRow = Math.ceil(v.top);
    for (let midi = lowRow; midi <= highRow; midi++) {
      const y = Y(midi + .5), pc = ((midi % 12) + 12) % 12;
      if (BLACK.has(pc)) { g.fillStyle = css("--pe-black-row", "rgba(67,81,85,.06)"); g.fillRect(0, y, size.width, v.row); }
      if ((snap === "scale" || snap === "chord") && !scaleClasses.includes(pc)) { g.fillStyle = css("--pe-out-row", "rgba(67,81,85,.05)"); g.fillRect(0, y, size.width, v.row); }
      g.fillStyle = pc === 0 ? css("--pe-grid-strong", "rgba(67,81,85,.3)") : css("--pe-grid", "rgba(67,81,85,.12)");
      g.fillRect(0, Math.round(y + v.row) - .5, size.width, 1);
    }
    // Time grid: whole seconds (half seconds when zoomed in).
    const step = v.span > 30 ? 5 : v.span > 8 ? 1 : .5;
    g.fillStyle = css("--pe-grid", "rgba(67,81,85,.12)");
    for (let t = Math.ceil(v.start / step) * step; t < v.start + v.span; t += step) g.fillRect(Math.round(X(t)), 0, 1, size.height);
    // Waveform band along the bottom, under everything.
    if (peaks.length) {
      const base = size.height - 2, depth = Math.min(48, size.height * .22);
      const start = Math.max(0, v.start), end = Math.min(data?.model?.duration ?? 0, v.start + v.span);
      g.beginPath(); g.moveTo(X(start), base);
      peaks.forEach((value, i) => g.lineTo(X(start + (end - start) * i / Math.max(1, peaks.length - 1)), base - Math.min(1, Math.abs(value)) * depth));
      g.lineTo(X(end), base); g.closePath();
      g.fillStyle = css("--pe-wave", "rgba(67,81,85,.16)"); g.fill();
    }
    if (playSeconds >= v.start && playSeconds <= v.start + v.span) {
      g.fillStyle = css("--pe-playhead", "#cb4b16"); g.fillRect(Math.round(X(playSeconds)) - .5, 0, 1.5, size.height);
    }
  }, [size, v.start, v.span, v.top, v.row, peaks, snap, scaleClasses, Math.round(playSeconds * 30)]);

  // ---- view: smooth 2-D zoom and scroll ----
  const clampView = (next: typeof v) => {
    const duration = data?.model?.duration ?? sourceSpan;
    const span = Math.max(.2, Math.min(duration * 1.5 + 1, next.span));
    const row = Math.max(6, Math.min(48, next.row));
    return { span, row, start: Math.max(-span * .25, Math.min(duration - span * .5, next.start)), top: Math.max(24 + size.height / row, Math.min(120, next.top)) };
  };
  const wheel = (event: ReactWheelEvent) => {
    if (!data?.model) return;
    event.preventDefault();
    touched.current = true;
    const rect = map.current!.getBoundingClientRect();
    const px = event.clientX - rect.left, py = event.clientY - rect.top;
    const delta = event.deltaMode === 1 ? event.deltaY * 16 : event.deltaY;
    if (event.ctrlKey || event.metaKey) {
      const factor = Math.exp(delta * .0025), at = secondsAt(px), span = v.span * factor;
      setView(clampView({ ...v, span, start: at - px / size.width * span }));
    } else if (event.altKey) {
      const factor = Math.exp(-delta * .0025), at = midiAt(py), row = v.row * factor;
      setView(clampView({ ...v, row, top: at + py / row }));
    } else if (event.shiftKey || Math.abs(event.deltaX) > Math.abs(event.deltaY)) {
      const dx = Math.abs(event.deltaX) > Math.abs(event.deltaY) ? event.deltaX : delta;
      setView(clampView({ ...v, start: v.start + dx / pxPerSecond }));
    } else setView(clampView({ ...v, top: v.top - delta / v.row / 2 }));
  };
  useEffect(() => {
    // React's wheel listener is passive; this one may cancel the page scroll.
    const element = map.current;
    if (!element) return;
    const stop = (event: WheelEvent) => event.preventDefault();
    element.addEventListener("wheel", stop, { passive: false });
    return () => element.removeEventListener("wheel", stop);
  }, [!!data?.model]);
  const zoom = (factor: number) => (touched.current = true, setView(clampView({ ...v, span: v.span * factor, start: v.start + v.span * (1 - factor) / 2 })));

  // ---- selection, audition, editing ----
  const selected = blobs.filter((blob) => selection.includes(blob.id));
  const current = selected[0];
  const audition = (blob: Blob) => {
    const rate = data?.model?.sampleRate ?? 48000;
    void backend.request("sample.audition", { clipId, start: Math.max(0, Math.floor(blob.first * rate)), end: Math.ceil(blob.end * rate) });
  };
  function drag(event: ReactPointerEvent, blob: Blob, edge?: "first" | "end") {
    if (busy || event.button !== 0) return;
    event.preventDefault(); event.stopPropagation();
    cancelDrag.current?.();
    if (event.ctrlKey || event.metaKey) {
      setSelection((previous) => previous.includes(blob.id) ? previous.filter((id) => id !== blob.id) : [...previous, blob.id]);
      return;
    }
    const group = selection.includes(blob.id) ? blobs.filter((b) => selection.includes(b.id)) : [blob];
    if (!selection.includes(blob.id)) setSelection([blob.id]);
    const target = event.currentTarget as HTMLElement;
    try { target.setPointerCapture(event.pointerId); } catch { /* Synthetic tests have no native pointer. */ }
    const start = { x: event.clientX, y: event.clientY, first: blob.time[0].target, end: blob.time.at(-1)!.target };
    const kind = edge ? "edge" : tool === "time" || (tool === "pitch" && event.shiftKey) ? "move" : tool;
    let moved = false;
    const value = (ev: PointerEvent): Draft => {
      const dx = ev.clientX - start.x, dy = ev.clientY - start.y;
      moved ||= Math.abs(dx) + Math.abs(dy) > 2;
      const seconds = dx / pxPerSecond;
      if (kind === "edge") return edge === "first" ? { id: blob.id, first: Math.min(start.end - .02, start.first + seconds), end: start.end }
        : { id: blob.id, first: start.first, end: Math.max(start.first + .02, start.end + seconds) };
      if (kind === "move") return { id: blob.id, first: start.first + seconds, end: start.end + seconds };
      if (kind === "drift") return { drift: Math.max(0, Math.min(1, blob.drift - dy / 120)) };
      if (kind === "vibrato") return { vibrato: Math.max(0, Math.min(2, blob.vibrato - dy / 80)) };
      if (kind === "formant") return { formant: Math.max(-24, Math.min(24, Math.round((blob.formant - dy / v.row) * 10) / 10)) };
      // Pitch: every note of the group moves by the same interval, each snapped on its own.
      const interval = -dy / v.row, transpose: Record<string, number> = {};
      for (const b of group) transpose[b.id] = (snapped(b, sounding(b) + interval, ev.altKey) - b.centre - b.quantize * b.quantizeShift) * 100;
      return { transpose };
    };
    const move = (ev: PointerEvent) => { if (ev.pointerId === event.pointerId) setDraft(value(ev)); };
    const remove = () => {
      window.removeEventListener("pointermove", move); window.removeEventListener("pointerup", up);
      window.removeEventListener("pointercancel", cancel); window.removeEventListener("blur", cancel);
      try { target.releasePointerCapture(event.pointerId); } catch { /* Capture may already be released. */ }
      cancelDrag.current = undefined;
    };
    const cancel = () => { remove(); if (alive.current) setDraft(undefined); };
    const up = (ev: PointerEvent) => {
      if (ev.pointerId !== event.pointerId) return;
      const next = value(ev); remove();
      if (!moved) { setDraft(undefined); return; }
      const ids = group.map((b) => b.id);
      if (next.transpose) void submit("pitch.edit", ids.length === 1 ? { blobIds: ids, transposeCents: next.transpose[blob.id] }
        : { blobIds: ids, transposeCentsById: next.transpose });
      else if (next.drift !== undefined) void submit("pitch.edit", { blobIds: ids, driftStrength: next.drift });
      else if (next.vibrato !== undefined) void submit("pitch.edit", { blobIds: ids, vibratoScale: next.vibrato });
      else if (next.formant !== undefined) void submit("pitch.edit", { blobIds: ids, formantSemitones: next.formant });
      else void submit("pitch.edit", { blobIds: [blob.id], targetFirstSeconds: Math.max(0, next.first!), targetEndSeconds: next.end });
    };
    cancelDrag.current = cancel;
    window.addEventListener("pointermove", move); window.addEventListener("pointerup", up);
    window.addEventListener("pointercancel", cancel); window.addEventListener("blur", cancel);
  }
  /** Snap the selection (or every note) to the chosen scale / chords, partly with the strength below 100 %. */
  const correct = (what: "pitch" | "drift") => {
    const group = selected.length ? selected : blobs;
    if (!group.length) return;
    const amount = strength / 100;
    if (what === "drift") { void submit("pitch.edit", { blobIds: group.map((b) => b.id), driftStrength: amount }); return; }
    const transpose: Record<string, number> = {};
    for (const b of group) {
      const goal = snap === "chord" ? nearest(sounding(b), chordClasses(b)) : snap === "off" ? sounding(b) : nearest(sounding(b), snap === "semitone" ? [] : scaleClasses);
      transpose[b.id] = (b.transpose + (goal - sounding(b)) * amount) * 100;
    }
    void submit("pitch.edit", { blobIds: group.map((b) => b.id), transposeCentsById: transpose });
  };

  const keyRows = useMemo(() => {
    const rows: number[] = [];
    for (let midi = Math.ceil(v.top); midi >= Math.floor(midiAt(size.height)); midi--) rows.push(midi);
    return rows;
  }, [v.top, v.row, size.height]);
  const shown = current ? (draft?.transpose?.[current.id] !== undefined ? sounding(current, draft.transpose[current.id] / 100) : sounding(current)) : 0;
  const cents = current ? Math.round((shown - Math.round(shown)) * 100) : 0;
  const keyLabel = `${NAMES[root]} ${MODES.find(([id]) => id === mode)?.[1] ?? ""}`;

  return <section className="pitch-editor" aria-label="人声音高编辑">
    <div className="pitch-toolbar" role="toolbar" aria-label="音高编辑工具">
      <div className="pitch-group"><span className="pitch-group-title">分析</span>
        <button type="button" className="pitch-button" disabled={busy} onClick={() => void submit("pitch.analyze")}>检测音符</button>
        {!!data?.model && !data.ready && !busy && <button type="button" className="pitch-button" onClick={() => void submit("pitch.render")}>重新生成缓存</button>}
        {busy && <span role="status" className="pitch-progress"><i style={{ width: `${Math.round(progress * 100)}%` }} />{Math.round(progress * 100)}%</span>}
      </div>
      <div className="pitch-group"><span className="pitch-group-title">工具</span>
        <div className="dev-seg" role="radiogroup" aria-label="编辑工具">{TOOLS.map(([id, label, hint]) =>
          <button key={id} type="button" role="radio" aria-checked={tool === id} aria-pressed={tool === id} title={hint} onClick={() => setTool(id)}>{label}</button>)}</div>
      </div>
      <div className="pitch-group"><span className="pitch-group-title">吸附</span>
        <div className="dev-seg" role="radiogroup" aria-label="音高吸附">{([["off", "关"], ["semitone", "半音"], ["scale", "音阶"], ["chord", "和弦"]] as const).map(([id, label]) =>
          <button key={id} type="button" role="radio" aria-checked={snap === id} aria-pressed={snap === id}
            title={id === "chord" ? "吸附到和弦轨上这个音符所在位置的和弦音（没有和弦时用音阶）" : undefined} onClick={() => setSnap(id)}>{label}</button>)}</div>
        <Select className="input pitch-select" aria-label="音阶主音" value={root} onChange={(event) => setRoot(Number(event.target.value))}>
          {NAMES.map((name, i) => <option key={name} value={i}>{name}</option>)}
        </Select>
        <Select className="input pitch-select wide" aria-label="音阶" value={mode} onChange={(event) => setMode(event.target.value)}>
          {MODES.map(([id, label]) => <option key={id} value={id}>{label}</option>)}
        </Select>
      </div>
      <div className="pitch-group"><span className="pitch-group-title">修正</span>
        <label className="pitch-strength" title="量化音高和拉直漂移的强度">强度
          <input type="range" min={0} max={100} value={strength} aria-label="修正强度" onChange={(event) => setStrength(Number(event.target.value))} />
          <output>{strength}%</output></label>
        <button type="button" className="pitch-button" disabled={busy || !blobs.length || snap === "off"} title="所选音符（未选时为全部）按吸附方式对齐音高"
          onClick={() => correct("pitch")}>量化音高</button>
        <button type="button" className="pitch-button" disabled={busy || !blobs.length} title="所选音符（未选时为全部）拉直漂移" onClick={() => correct("drift")}>拉直漂移</button>
      </div>
      <div className="pitch-group"><span className="pitch-group-title">音符</span>
        <button type="button" className="pitch-button" disabled={busy || selected.length !== 1}
          title="在播放头处切开（播放头不在音符内时从中间切开）"
          onClick={() => void submit("pitch.split", { blobId: current.id, sourceSeconds: playSeconds > current.first && playSeconds < current.end ? playSeconds : (current.first + current.end) / 2 })}>切开</button>
        <button type="button" className="pitch-button" disabled={busy || selection.length < 2} onClick={() => void submit("pitch.merge", { blobIds: selection })}>粘合</button>
        <button type="button" className="pitch-button" disabled={busy || !selection.length} onClick={() => void submit("pitch.reset", { blobIds: selection })}>重置所选</button>
        <button type="button" className="pitch-button" disabled={busy || !blobs.length} onClick={() => void submit("pitch.reset")}>全部重置</button>
      </div>
      <div className="pitch-group"><span className="pitch-group-title">视图</span>
        <button type="button" className="pitch-button icon" aria-label="缩小时间" onClick={() => zoom(1.5)}>−</button>
        <button type="button" className="pitch-button icon" aria-label="放大时间" onClick={() => zoom(1 / 1.5)}>+</button>
        <button type="button" className="pitch-button" onClick={fit} title="显示全部音符">适合</button>
      </div>
      <div className="pitch-group end">
        <button type="button" className="pitch-button" disabled={busy || !blobs.length} onClick={() => void submit("pitch.bounce")}>固化为新音频</button>
      </div>
    </div>
    {(error || data?.error) && <div role="alert" className="pitch-message">{error || translateError(data!.error!)}</div>}
    {data?.warning && <div role="status" className="pitch-message">{data.warning}</div>}
    {!data?.model && !busy && <div className="empty">点击“检测音符”载入音高曲线。</div>}
    {!!data?.model && <div className="pitch-body">
      <div className="pitch-keys" aria-hidden>
        {keyRows.map((midi) => <div key={midi} className={"pitch-key" + (BLACK.has(((midi % 12) + 12) % 12) ? " black" : "") + (midi % 12 === 0 ? " c" : "")}
          style={{ top: Y(midi + .5), height: v.row }}>{midi % 12 === 0 || v.row >= 16 ? noteName(midi) : ""}</div>)}
      </div>
      <div ref={map} className={`pitch-map tool-${tool}`} onWheel={wheel} onPointerDown={(event) => { if (event.target === event.currentTarget || event.target === canvas.current) setSelection([]); }}>
        <canvas ref={canvas} className="pitch-canvas" style={{ width: size.width, height: size.height }} />
        {blobs.filter((blob) => blob.time.at(-1)!.target > v.start && blob.time[0].target < v.start + v.span).map((blob) => {
          const isDraft = draft && (draft.transpose?.[blob.id] !== undefined || draft.id === blob.id || (selection.includes(blob.id) && (draft.drift !== undefined || draft.vibrato !== undefined || draft.formant !== undefined)));
          const transpose = isDraft && draft!.transpose?.[blob.id] !== undefined ? draft!.transpose[blob.id] / 100 : blob.transpose;
          const drift = isDraft && draft!.drift !== undefined ? draft!.drift : blob.drift;
          const vibrato = isDraft && draft!.vibrato !== undefined ? draft!.vibrato : blob.vibrato;
          const formant = isDraft && draft!.formant !== undefined ? draft!.formant : blob.formant;
          const left = isDraft && draft!.id === blob.id && draft!.first !== undefined ? draft!.first : blob.time[0].target;
          const right = isDraft && draft!.id === blob.id && draft!.end !== undefined ? draft!.end : blob.time.at(-1)!.target;
          const centre = sounding(blob, transpose);
          const pitches = targetPitches({ ...blob, transpose }, drift, vibrato);
          const width = Math.max(4, X(right) - X(left)), height = Math.max(8, v.row);
          const span = blob.end - blob.first || 1;
          const points = blob.curve.map((point, i) => `${((point.seconds - blob.first) / span * width).toFixed(1)},${(height / 2 - (pitches[i] - centre) * v.row).toFixed(1)}`).join(" ");
          const chosen = selection.includes(blob.id);
          return <div key={blob.id} data-blob-id={blob.id} role="button" tabIndex={0}
            aria-label={`音符 ${noteName(centre)}${Math.abs(centre - Math.round(centre)) > .005 ? ` ${Math.round((centre - Math.round(centre)) * 100)} 音分` : ""}`}
            className={`pitch-blob${chosen ? " selected" : ""}`}
            style={{ left: X(left), width, top: Y(centre) - height / 2, height, ["--blob" as string]: color }}
            onPointerDown={(event) => drag(event, blob)} onDoubleClick={() => audition(blob)}
            onKeyDown={(event) => {
              if (event.key === "Enter" || event.key === " ") { event.preventDefault(); setSelection((ids) => event.ctrlKey ? [...new Set([...ids, blob.id])] : [blob.id]); }
              if (event.key === "ArrowUp" || event.key === "ArrowDown") {
                event.preventDefault();
                const step = event.key === "ArrowUp" ? 1 : -1;
                const next = event.altKey ? sounding(blob) + step * .1 : snapped(blob, Math.round(sounding(blob)) + step, false);
                void submit("pitch.edit", { blobIds: [blob.id], transposeCents: (next - blob.centre - blob.quantize * blob.quantizeShift) * 100 });
              }
            }}>
            <svg width={width} height={height} aria-hidden="true"><polyline points={points} /></svg>
            {Math.abs(formant) > .05 && <span className="pitch-formant" style={{ top: height / 2 - formant * Math.min(3, v.row / 6) }} title={`共振峰 ${formant.toFixed(1)} 半音`} />}
            {(tool === "time" || chosen) && <>
              <span className="pitch-edge first" title="拖动改开始" onPointerDown={(event) => drag(event, blob, "first")} />
              <span className="pitch-edge end" title="拖动改结束" onPointerDown={(event) => drag(event, blob, "end")} />
            </>}
          </div>;
        })}
        <span className="pitch-hint" aria-hidden>滚轮 上下 · Shift 左右 · Ctrl 缩放时间 · Alt 缩放音高 · 双击试听</span>
      </div>
      <aside className="pitch-inspector" aria-label="所选音符">
        <div className="pitch-lcd" aria-live="polite">
          <small>{selected.length > 1 ? `${selected.length} 个音符` : current ? "所选音符" : "音阶"}</small>
          <strong>{current ? noteName(shown) : keyLabel}</strong>
          <span>{current ? `${cents > 0 ? "+" : ""}${cents} 音分` : snap === "chord" ? "吸附：和弦" : snap === "scale" ? "吸附：音阶" : snap === "semitone" ? "吸附：半音" : "吸附：关"}</span>
        </div>
        {current ? <>
          <PitchSlider label="音高" unit="音分" value={Math.round(current.transpose * 100)} min={-1200} max={1200} step={1} disabled={busy}
            commit={(value) => void submit("pitch.edit", selected.length > 1
              ? { blobIds: selection, transposeCentsById: Object.fromEntries(selected.map((b) => [b.id, b.transpose * 100 + (value - current.transpose * 100)])) }
              : { blobIds: selection, transposeCents: value })} />
          <PitchSlider label="拉直漂移" unit="%" value={Math.round(current.drift * 100)} min={0} max={100} step={1} disabled={busy}
            commit={(value) => void submit("pitch.edit", { blobIds: selection, driftStrength: value / 100 })} />
          <PitchSlider label="颤音缩放" unit="%" value={Math.round(current.vibrato * 100)} min={0} max={200} step={1} disabled={busy}
            commit={(value) => void submit("pitch.edit", { blobIds: selection, vibratoScale: value / 100 })} />
          <PitchSlider label="共振峰偏移" unit="半音" value={Math.round(current.formant * 10) / 10} min={-24} max={24} step={.1} disabled={busy}
            commit={(value) => void submit("pitch.edit", { blobIds: selection, formantSemitones: value })} />
          <button type="button" className="dev-toggle" aria-pressed={current.preserveFormants} disabled={busy}
            onClick={() => void submit("pitch.edit", { blobIds: selection, preserveFormants: !current.preserveFormants })}>保持共振峰</button>
          <div className="pitch-times">
            <span>开始 <b>{current.time[0].target.toFixed(3)} s</b></span>
            <span>长度 <b>{(current.time.at(-1)!.target - current.time[0].target).toFixed(3)} s</b></span>
          </div>
          <button type="button" className="pitch-button" onClick={() => audition(current)}>▶ 试听</button>
        </> : <p className="pitch-note">点选音符（Ctrl 多选）查看和调整。拖动音符按当前工具编辑，双击试听。</p>}
      </aside>
    </div>}
  </section>;
}

/** A labelled slider with a typed value: drags preview locally and commits one edit on release. */
function PitchSlider({ label, unit, value, min, max, step, disabled, commit }: {
  label: string; unit: string; value: number; min: number; max: number; step: number; disabled: boolean; commit: (value: number) => void;
}) {
  const [draft, setDraft] = useState<number>();
  const shown = draft ?? value;
  const done = () => { if (draft !== undefined && draft !== value) commit(draft); setDraft(undefined); };
  return <label className="pitch-slider">
    <span>{label}</span>
    <input type="range" aria-label={label} min={min} max={max} step={step} value={shown} disabled={disabled}
      onChange={(event) => setDraft(Number(event.target.value))} onPointerUp={done} onKeyUp={done} onBlur={done} />
    <output>{step < 1 ? shown.toFixed(1) : shown}<small>{unit}</small></output>
  </label>;
}
