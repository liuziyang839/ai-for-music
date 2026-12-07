// Dialogs for the arranger's audio clip edits that need settings (as in Logic and Cubase):
// * 剥离静音 (Strip Silence): threshold, shortest silence, pre-attack / post-release, shortest region and cut fades, with a
//   live picture of the clip's level, the threshold and the regions that will stay (audio.silence_detect), applied in one
//   undo step (clip.strip_silence);
// * 重复 (Repeat): copies the selected clips N times one after another (clip.repeat).
import { useEffect, useState } from "react";
import { create } from "zustand";
import { backend, cmd, translateError, useStore } from "../store";
import "./audio-edit.css";
import * as I from "./Icons";

type Dialog = { kind: "strip"; clipId: string } | { kind: "repeat"; clipIds: string[] } | null;
const useDialog = create<{ dialog: Dialog }>(() => ({ dialog: null }));
const close = () => useDialog.setState({ dialog: null });

/** Opens Strip Silence for one audio clip. */
export function openStripSilence(clipId: string) { useDialog.setState({ dialog: { kind: "strip", clipId } }); }
/** Opens Repeat for the given clips (all of them repeat the same number of times). */
export function openRepeat(clipIds: string[]) { if (clipIds.length) useDialog.setState({ dialog: { kind: "repeat", clipIds } }); }

export function AudioEditDialogs() {
  const dialog = useDialog((s) => s.dialog);
  if (!dialog) return null;
  return dialog.kind === "strip" ? <StripSilence key={dialog.clipId} clipId={dialog.clipId} /> : <Repeat key={dialog.clipIds.join(",")} clipIds={dialog.clipIds} />;
}

type Detection = { startBeat: number; lengthBeats: number; regions: [number, number][]; silentFraction: number; levels: number[] };
type Settings = { thresholdDb: number; minSilenceMs: number; preMs: number; postMs: number; minRegionMs: number; fadeMs: number };
const DEFAULTS: Settings = { thresholdDb: -40, minSilenceMs: 100, preMs: 10, postMs: 60, minRegionMs: 30, fadeMs: 5 };
const KEY = "afm.stripSilence";
function savedSettings(): Settings {
  try { return { ...DEFAULTS, ...JSON.parse(localStorage.getItem(KEY) ?? "{}") }; } catch { return DEFAULTS; }
}

const FIELDS: { key: keyof Settings; label: string; min: number; max: number; step: number; unit: string; hint: string }[] = [
  { key: "thresholdDb", label: "阈值", min: -96, max: 0, step: 1, unit: "dB", hint: "电平低于它算静音" },
  { key: "minSilenceMs", label: "最短静音", min: 1, max: 10000, step: 10, unit: "ms", hint: "比它短的停顿不切开（例如字与字之间）" },
  { key: "preMs", label: "起音前留", min: 0, max: 2000, step: 5, unit: "ms", hint: "每段开头多留一点，保住起音" },
  { key: "postMs", label: "释音后留", min: 0, max: 5000, step: 10, unit: "ms", hint: "每段结尾多留一点，保住尾音" },
  { key: "minRegionMs", label: "最短片段", min: 0, max: 10000, step: 5, unit: "ms", hint: "比它短的声音（咔哒、杂音）一起去掉" },
  { key: "fadeMs", label: "切口淡化", min: 0, max: 500, step: 1, unit: "ms", hint: "新切口加的淡入淡出，避免爆音" },
];

function StripSilence({ clipId }: { clipId: string }) {
  const session = useStore((s) => s.session);
  const clip = session?.tracks.flatMap((t) => t.clips).find((c) => c.id === clipId);
  const [settings, setSettings] = useState<Settings>(savedSettings);
  const [result, setResult] = useState<{ key: string; detection?: Detection; error?: string }>();
  const [busy, setBusy] = useState(false);
  const { fadeMs, ...detect } = settings;
  const key = `${session?.revision}:${JSON.stringify(detect)}`;
  const shown = result?.key === key ? result : undefined;
  useEffect(() => {
    if (!clip) return;
    let live = true;
    const timer = window.setTimeout(async () => {
      try {
        const r = await backend.request<Detection>("audio.silence_detect", { clipId, ...detect });
        if (live) setResult({ key, detection: r.ok ? r.result : undefined, error: r.ok ? undefined : translateError(r.error ?? "无法检测静音") });
      } catch { if (live) setResult({ key, error: "无法连接音频引擎" }); }
    }, 120);
    return () => { live = false; window.clearTimeout(timer); };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [key, clipId, !!clip]);
  const set = (k: keyof Settings, value: number) => setSettings((s) => {
    const next = { ...s, [k]: value };
    try { localStorage.setItem(KEY, JSON.stringify(next)); } catch { /* per-viewer convenience only */ }
    return next;
  });
  const detection = shown?.detection;
  const apply = async () => {
    if (!detection || busy) return;
    setBusy(true);
    const done = await cmd<{ clipIds: string[]; removed: number }>("clip.strip_silence", { clipId, ...settings });
    setBusy(false);
    if (done) { useStore.getState().toast(`剥离静音：保留 ${done.clipIds.length} 段，去掉 ${done.removed} 段（可撤销）`); close(); }
  };
  return <div className="modal-back" onPointerDown={() => { if (!busy) close(); }}>
    <form className="modal strip-modal" role="dialog" aria-modal="true" aria-label="剥离静音" onPointerDown={(e) => e.stopPropagation()}
      onSubmit={(e) => { e.preventDefault(); void apply(); }}>
      <div className="phead"><I.Wave size={14} /><span className="title">剥离静音{clip ? ` · ${clip.name}` : ""}</span>
        <button type="button" className="btn icon flat" onClick={close} disabled={busy} title="关闭"><I.X size={14} /></button>
      </div>
      <div className="strip-body">
        <LevelPicture detection={detection} thresholdDb={settings.thresholdDb} />
        <div className="strip-settings">
          {FIELDS.map((f) => <label key={f.key} title={f.hint}>
            <span>{f.label}</span>
            {f.key === "thresholdDb"
              ? <input type="range" min={f.min} max={f.max} step={f.step} value={settings[f.key]} disabled={busy} onChange={(e) => set(f.key, Number(e.target.value))} aria-label="阈值" />
              : null}
            <input className="input" type="number" min={f.min} max={f.max} step={f.step} value={settings[f.key]} disabled={busy}
              onChange={(e) => { const v = Number(e.target.value); if (Number.isFinite(v)) set(f.key, Math.max(f.min, Math.min(f.max, v))); }} />
            <small>{f.unit}</small>
          </label>)}
        </div>
        <div className="strip-result" aria-live="polite">
          {!clip ? "这个片段已移除" : shown?.error ? shown.error : !detection ? "正在分析…"
            : detection.regions.length === 0 ? "整段都低于阈值：把阈值调低一些"
            : `保留 ${detection.regions.length} 段 · 去掉约 ${Math.round(detection.silentFraction * 100)}% 的静音`}
        </div>
        <div className="strip-actions">
          <button type="button" className="btn flat" disabled={busy} onClick={() => { setSettings(DEFAULTS); try { localStorage.removeItem(KEY); } catch { /* ignore */ } }}>恢复默认</button>
          <span style={{ flex: 1 }} />
          <button type="button" className="btn" disabled={busy} onClick={close}>取消</button>
          <button className="btn primary" disabled={!detection?.regions.length || busy || !!session?.recording}>剥离</button>
        </div>
      </div>
    </form>
  </div>;
}

/** The clip's level over time (dB, -60..0), the threshold line, and the regions that stay (shaded). */
function LevelPicture({ detection, thresholdDb }: { detection?: Detection; thresholdDb: number }) {
  const W = 400, H = 96, y = (db: number) => 4 + (1 - (Math.max(-60, Math.min(0, db)) + 60) / 60) * (H - 8);
  const levels = detection?.levels ?? [];
  const x = (i: number) => levels.length > 1 ? i / (levels.length - 1) * W : 0;
  const beatX = (beat: number) => detection && detection.lengthBeats > 0 ? (beat - detection.startBeat) / detection.lengthBeats * W : 0;
  const path = levels.map((db, i) => `${i ? "L" : "M"}${x(i).toFixed(1)} ${y(db).toFixed(1)}`).join("");
  return <svg className="strip-graph" viewBox={`0 0 ${W} ${H}`} preserveAspectRatio="none" role="img" aria-label="片段电平、阈值和保留的区段">
    {detection?.regions.map(([a, b], i) => <rect key={i} className="strip-keep" x={beatX(a)} y={0} width={Math.max(1, beatX(b) - beatX(a))} height={H} />)}
    {levels.length > 1 && <path className="strip-level" d={`${path}L${W} ${H}L0 ${H}Z`} />}
    <line className="strip-threshold" x1={0} x2={W} y1={y(thresholdDb)} y2={y(thresholdDb)} />
  </svg>;
}

function Repeat({ clipIds }: { clipIds: string[] }) {
  const [count, setCount] = useState(3);
  const [busy, setBusy] = useState(false);
  const apply = async () => {
    if (busy || !(count >= 1 && count <= 64)) return;
    setBusy(true);
    const ids: string[] = [];
    for (const clipId of clipIds) {
      const r = await cmd<{ clipIds: string[] }>("clip.repeat", { clipId, count: Math.round(count) });
      if (!r) break;
      ids.push(...r.clipIds);
    }
    setBusy(false);
    if (ids.length) close();
  };
  return <div className="modal-back" onPointerDown={() => { if (!busy) close(); }}>
    <form className="modal repeat-modal" role="dialog" aria-modal="true" aria-label="重复片段" onPointerDown={(e) => e.stopPropagation()}
      onSubmit={(e) => { e.preventDefault(); void apply(); }}>
      <div className="phead"><I.Layers size={14} /><span className="title">重复{clipIds.length > 1 ? ` ${clipIds.length} 个片段` : "片段"}</span>
        <button type="button" className="btn icon flat" onClick={close} disabled={busy} title="关闭"><I.X size={14} /></button>
      </div>
      <div className="strip-body">
        <label className="repeat-count">次数<input className="input" type="number" min={1} max={64} step={1} value={count} autoFocus disabled={busy}
          onChange={(e) => setCount(Number(e.target.value))} /></label>
        <p className="label">接在原片段后面，一个挨一个复制；整次重复可以一步撤销。</p>
        <div className="strip-actions"><span style={{ flex: 1 }} />
          <button type="button" className="btn" disabled={busy} onClick={close}>取消</button>
          <button className="btn primary" disabled={busy || !(count >= 1 && count <= 64)}>重复</button></div>
      </div>
    </form>
  </div>;
}
