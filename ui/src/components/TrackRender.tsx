import { useState } from "react";
import type { Session, Track } from "../bridge/types";
import { formatBBT } from "../lib/music";
import { backend, cmd, useStore, type TrackRenderAction } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";

function sourceClips(track: Track, session: Session) {
  if (track.kind !== "instrument_output") return track.clips;
  if (!track.instrumentOutput?.enabled) return [];
  return session.tracks.find((source) => source.id === track.instrumentOutput?.trackId)?.clips ?? [];
}

export function canBounceTrack(track: Track, session: Session | null) {
  return !!session && track.kind !== "group" && track.kind !== "return" && sourceClips(track, session).length > 0;
}

export function openTrackRender(trackId: string, operation: TrackRenderAction["operation"], clipIds: string[] = []) {
  useStore.getState().set({ trackRenderAction: { trackId, operation, clipIds } });
}

export function TrackRenderDialog() {
  const action = useStore((s) => s.trackRenderAction);
  const session = useStore((s) => s.session);
  const track = session?.tracks.find((t) => t.id === action?.trackId);
  return action && session && track ? <RenderDialog key={session.projectPath + track.id + action.operation}
    action={action} session={session} track={track} /> : null;
}

function RenderDialog({ action, session, track }: { action: TrackRenderAction; session: Session; track: Track }) {
  const freeze = action.operation === "freeze";
  const [mode, setMode] = useState<"pre_fader" | "instrument">("pre_fader");
  const [range, setRange] = useState<"track" | "selection" | "loop">(action.clipIds.length ? "selection" : "track");
  const [muteSource, setMuteSource] = useState(!track.armed && !action.clipIds.length);
  const [tailSeconds, setTailSeconds] = useState(action.clipIds.length ? 0 : 2);
  const [submitting, setSubmitting] = useState(false);
  const close = () => useStore.getState().set({ trackRenderAction: null });
  const clips = sourceClips(track, session);
  const selected = clips.filter((clip) => action.clipIds.includes(clip.id));
  const first = Math.min(...clips.map((clip) => clip.startBeat));
  const last = Math.max(...clips.map((clip) => clip.startBeat + clip.lengthBeats));
  const loop = session.loop;
  const canLoop = loop.endBeat > loop.startBeat && loop.startBeat < last && loop.endBeat > first;
  const hasInstrument = track.plugins.some((plugin) => plugin.type === "instrument");
  const activeRange = freeze || (range === "selection" && !selected.length) || (range === "loop" && !canLoop) ? "track" : range;
  const start = activeRange === "loop" ? loop.startBeat : activeRange === "selection" ? Math.min(...selected.map((c) => c.startBeat)) : first;
  const end = activeRange === "loop" ? loop.endBeat : activeRange === "selection" ? Math.max(...selected.map((c) => c.startBeat + c.lengthBeats)) : last;
  const full = start <= first && end >= last;
  const canAddTail = end >= last;
  const busy = submitting || session.jobs.some((job) => job.running);
  const blocked = !backend.native || session.recording || (freeze && (session.playing || track.armed || track.canFreeze === false));
  const title = freeze ? "冻结轨道" : "转为音频轨";

  async function startRender() {
    if (busy || blocked || !clips.length) return;
    const params: Record<string, unknown> = { trackId: track.id, tailSeconds: canAddTail ? tailSeconds : 0 };
    if (freeze) params.mode = mode;
    else {
      if (activeRange !== "track") Object.assign(params, { startBeat: start, endBeat: end });
      params.muteSource = full && !track.armed && muteSource;
    }
    setSubmitting(true);
    const result = await cmd(freeze ? "track.freeze" : "track.bounce", params);
    setSubmitting(false);
    if (result) close();
  }

  return (
    <div className="modal-back" onPointerDown={close}>
      <div className="modal stem-dialog" role="dialog" aria-modal="true" aria-labelledby="track-render-title"
        onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead">
          {freeze ? <I.Freeze size={14} /> : <I.Wave size={14} />}
          <span className="title" id="track-render-title">{title} · {track.name}</span>
          <button className="btn flat icon small" title="关闭渲染设置" onClick={close}><I.X size={13} /></button>
        </div>
        <div className="stem-options">
          {freeze ? <>
            <label className="stem-field">
              <span className="label">冻结内容</span>
              <Select className="input" value={mode} autoFocus onChange={(e) => setMode(e.target.value as typeof mode)}>
                <option value="pre_fader">片段、音源和插入效果</option>
                <option value="instrument" disabled={!hasInstrument}>只冻结音源，效果仍可调</option>
              </Select>
            </label>
            <p className="stem-explainer">原轨改为播放渲染好的音频，推子、声像和发送可以继续调。解冻时恢复原来的片段和设备。</p>
          </> : <>
            <label className="stem-field">
              <span className="label">渲染范围</span>
              <Select className="input" value={activeRange} autoFocus onChange={(e) => {
                setRange(e.target.value as typeof range);
                if (e.target.value !== "track") setMuteSource(false);
              }}>
                <option value="track">整条轨道</option>
                <option value="selection" disabled={!selected.length}>所选片段的时间范围</option>
                <option value="loop" disabled={!canLoop}>循环标记之间</option>
              </Select>
            </label>
            <p className="stem-explainer">把插入效果写进音频，新轨沿用源轨的混音设置和分组。生成的片段可以直接裁剪、拆分和淡变。</p>
            <label className="stem-reference"><input type="checkbox" disabled={!full || track.armed} checked={full && !track.armed && muteSource}
              onChange={(e) => setMuteSource(e.target.checked)} />完成后静音源轨，保留原来的片段和设备</label>
          </>}
          <label className="stem-field">
            <span className="label">追加尾音</span>
            <Select className="input" disabled={!canAddTail} value={canAddTail ? tailSeconds : 0}
              onChange={(e) => setTailSeconds(Number(e.target.value))}>
              {[0, 2, 5, 10, 20].map((n) => <option key={n} value={n}>{n} 秒</option>)}
            </Select>
          </label>
        </div>
        <div className="stem-footer">
          <span>{!backend.native ? "请在桌面程序中渲染" : session.recording ? "请先停止录音" : freeze && session.playing ? "请先停止播放" : freeze && track.armed ? "请先关闭录音准备 R"
            : clips.length ? `${formatBBT(start, session)} 至 ${formatBBT(end, session)} · 32 位浮点 WAV` : "轨道里还没有片段"}</span>
          <button className="btn primary" onClick={startRender} disabled={busy || blocked || !clips.length}>{freeze ? "冻结" : "生成音频轨"}</button>
        </div>
      </div>
    </div>
  );
}
