import { useEffect, useState } from "react";
import type { Clip, CrossfadeCurve, CrossfadePlan, Session } from "../bridge/types";
import { fadeGain } from "../lib/fades";
import { backend, cmd, translateError, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";

export function crossfadePair(session: Session | null, ids: string[]): [Clip, Clip] | null {
  if (!session || ids.length !== 2) return null;
  for (const track of session.tracks) {
    const pair = track.clips.filter((clip) => clip.type === "audio" && ids.includes(clip.id));
    if (pair.length === 2 && !track.frozen) return pair.sort((a, b) => a.startBeat - b.startBeat) as [Clip, Clip];
  }
  return null;
}

export function openCrossfade(ids = useStore.getState().selectedClipIds) {
  const state = useStore.getState();
  const pair = crossfadePair(state.session, ids);
  if (!pair) return state.toast("请先选中同一条轨道上的两个音频片段");
  state.set({ crossfadeIds: [pair[0].id, pair[1].id] });
}

function CurvePreview({ curve }: { curve: CrossfadeCurve }) {
  const points = (incoming: boolean) => Array.from({ length: 33 }, (_, i) => {
    const phase = i / 32;
    return `${8 + 344 * phase},${65 - 55 * fadeGain(curve, incoming ? phase : 1 - phase)}`;
  }).join(" ");
  return <svg className="crossfade-graph" viewBox="0 0 360 74" role="img" aria-label="前段淡出，后段淡入">
    <path className="crossfade-grid" d="M8 10H352M8 37.5H352M8 65H352M180 10V65" />
    <polyline points={points(false)} className="crossfade-out" />
    <polyline points={points(true)} className="crossfade-in" />
  </svg>;
}

export function CrossfadeDialog() {
  const session = useStore((s) => s.session);
  const ids = useStore((s) => s.crossfadeIds);
  if (!session || !ids) return null;
  const pair = crossfadePair(session, ids);
  return <CrossfadeForm key={`${session.projectPath}:${ids.join(",")}`} ids={ids} pair={pair} session={session} />;
}

function CrossfadeForm({ ids, pair, session }: { ids: [string, string]; pair: [Clip, Clip] | null; session: Session }) {
  const [text, setText] = useState("");
  const [curve, setCurve] = useState<CrossfadeCurve>(() => pair?.[0].fadeOutCurve === "linear"
    && (pair[0].fadeOutMs ?? 0) > 0 && pair[1].fadeInCurve === "linear" && (pair[1].fadeInMs ?? 0) > 0 ? "linear" : "equal_power");
  const [busy, setBusy] = useState(false);
  const [preview, setPreview] = useState<{ key: string; revision: number; plan?: CrossfadePlan; error?: string }>();
  const hasPair = pair !== null;
  const length = text === "" ? undefined : Number(text);
  const valid = length === undefined || (Number.isFinite(length) && length >= 0 && length <= 86400000);
  const key = `${session.revision}:${text}:${curve}`;
  const shown = preview?.key === key && preview.revision === session.revision ? preview : undefined;
  const plan = shown?.plan;
  const close = () => useStore.getState().set({ crossfadeIds: null });
  const [leftClipId, rightClipId] = ids;

  useEffect(() => {
    if (!hasPair || !valid) return;
    let live = true;
    const timer = window.setTimeout(async () => {
      try {
        const r = await backend.request<CrossfadePlan>("clip.crossfade_preview", { leftClipId, rightClipId, curve,
          ...(length === undefined ? {} : { lengthMs: length }) });
        if (live) setPreview({ key, revision: r.revision, plan: r.result,
          error: r.ok ? undefined : translateError(r.error ?? "无法预览交叉淡变") });
      } catch {
        if (live) setPreview({ key, revision: session.revision, error: "无法连接音频引擎" });
      }
    }, 110);
    return () => { live = false; window.clearTimeout(timer); };
  }, [key, session.revision, leftClipId, rightClipId, length, curve, hasPair, valid]);

  return <div className="modal-back" onPointerDown={() => { if (!busy) close(); }}>
    <form className="modal crossfade-modal" role="dialog" aria-modal="true" aria-label="交叉淡变"
      onPointerDown={(e) => e.stopPropagation()} onSubmit={async (e) => {
        e.preventDefault();
        if (!plan || busy || session.recording) return;
        setBusy(true);
        const result = await cmd<CrossfadePlan>("clip.crossfade", { leftClipId, rightClipId, curve,
          ...(length === undefined ? {} : { lengthMs: length }) }, shown?.revision);
        setBusy(false);
        if (result) close();
      }}>
      <div className="phead"><I.Wave size={14} /><span className="title">交叉淡变</span>
        <button type="button" className="btn icon flat" onClick={close} disabled={busy} title="关闭"><I.X size={14} /></button>
      </div>
      <div className="crossfade-body">
        <div className="crossfade-labels"><span title={pair?.[0].name}>{pair?.[0].name ?? "前段"}</span><span title={pair?.[1].name}>{pair?.[1].name ?? "后段"}</span></div>
        {plan?.lengthMs !== 0 && <CurvePreview curve={curve} />}
        <div className="crossfade-settings">
          <label>长度 (ms)<input className="input" type="number" min={0} max={86400000} step="any" autoFocus
            placeholder="按当前接缝" value={text} disabled={busy} onChange={(e) => setText(e.target.value)} /></label>
          <label>曲线<Select className="input" value={curve} disabled={busy} onChange={(e) => setCurve(e.target.value as CrossfadeCurve)}>
            <option value="equal_power">等功率</option><option value="linear">等增益</option>
          </Select></label>
        </div>
        <div className="crossfade-result" aria-live="polite">
          {!pair ? "所选片段已移除或不可编辑" : !valid ? "请输入有效的毫秒数" : shown?.error ? shown.error : !plan ? "正在计算接缝…"
            : plan.lengthMs === 0 ? `收拢到 ${plan.startSeconds.toFixed(3)} 秒并恢复硬切`
            : `${Number(plan.lengthMs.toFixed(3))} ms · ${plan.startSeconds.toFixed(3)}–${plan.endSeconds.toFixed(3)} 秒${plan.clamped ? " · 已按可用素材缩短" : ""}`}
        </div>
        <p className="label">留空沿用当前重叠。刚好相接时尝试 20 ms。填 0 把两端收拢到接缝中点。</p>
        <div className="crossfade-actions"><button type="button" className="btn" disabled={busy} onClick={close}>取消</button>
          <button className="btn primary" disabled={!plan || busy || session.recording}>{plan?.lengthMs === 0 ? "恢复硬切" : "应用交叉淡变"}</button></div>
      </div>
    </form>
  </div>;
}
