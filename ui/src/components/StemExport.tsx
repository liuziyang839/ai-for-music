import { useState } from "react";
import type { Session, StemMode } from "../bridge/types";
import { formatBBT, formatTime, isMixTrack, trackKindNames } from "../lib/music";
import { cmd, useStore } from "../store";
import * as I from "./Icons";

export function openStemExport() {
  useStore.getState().set({ showStemExport: true });
}

export function StemExport() {
  const show = useStore((s) => s.showStemExport);
  const session = useStore((s) => s.session);
  return show && session ? <ExportDialog key={session.projectPath} session={session} /> : null;
}

function ExportDialog({ session }: { session: Session }) {
  const [mode, setMode] = useState<StemMode>("mix_stems");
  const [range, setRange] = useState<"song" | "loop">("song");
  const [sampleRate, setSampleRate] = useState(48000);
  const [bitDepth, setBitDepth] = useState(32);
  const [tailSeconds, setTailSeconds] = useState(0);
  const [includeMix, setIncludeMix] = useState(true);
  const [excluded, setExcluded] = useState(new Set<string>());
  const [submitting, setSubmitting] = useState(false);
  const close = () => useStore.getState().set({ showStemExport: false });
  const canUseLoop = session.loop.endBeat > session.loop.startBeat;
  const useLoop = range === "loop" && canUseLoop;
  const candidates = session.tracks.filter((t) => {
    if (t.kind === "instrument_output" && !t.instrumentOutput?.enabled) return false;
    return mode === "mix_stems" ? !t.outputId || t.outputId === "master" : !isMixTrack(t.kind) || t.kind === "instrument_output";
  });
  const trackIds = candidates.filter((t) => !excluded.has(t.id)).map((t) => t.id);
  const startBeat = useLoop ? session.loop.startBeat : 0;
  const endBeat = useLoop ? session.loop.endBeat : Math.max(1, session.lengthBeats);
  const tail = useLoop ? 0 : tailSeconds;
  const approximateTime = (endBeat - startBeat) * 60 / session.bpm + tail;
  const busy = submitting || session.jobs.some((job) => job.running);

  async function start() {
    if (busy || trackIds.length === 0) return;
    setSubmitting(true);
    const result = await cmd("render.stems", { mode, trackIds, startBeat, endBeat, sampleRate, bitDepth, tailSeconds: tail, includeMix });
    setSubmitting(false);
    if (result) close();
  }

  return (
    <div className="modal-back" onPointerDown={close}>
      <div className="modal stem-dialog" role="dialog" aria-modal="true" aria-labelledby="stem-title" onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead">
          <I.Export size={14} /><span id="stem-title" className="title">分轨导出 WAV</span>
          <button className="btn flat icon small" title="关闭导出设置" onClick={close}><I.X size={13} /></button>
        </div>
        <div className="stem-options">
          <div className="stem-field">
            <label htmlFor="stem-mode" className="label">导出内容</label>
            <select id="stem-mode" className="input" autoFocus value={mode} onChange={(e) => {
              setMode(e.target.value as StemMode); setExcluded(new Set());
            }}>
              <option value="mix_stems">主输出前分轨</option>
              <option value="tracks">逐轨重混</option>
            </select>
          </div>
          <p className="stem-explainer">{mode === "mix_stems"
            ? "每条直通主输出的通道各写一份 WAV。分组包含其源轨，返回包含发送效果。保留当前静音和独奏，省略主输出处理。"
            : "每条素材轨各写一份 WAV，保留轨上效果、音量、声像和自动化。包含静音与独奏之外的素材轨，分组与返回留给后续混音。"}</p>
          <div className="stem-settings">
            <div className="stem-field">
              <label className="label" htmlFor="stem-range">范围</label>
              <select id="stem-range" className="input" value={useLoop ? "loop" : "song"} onChange={(e) => setRange(e.target.value as typeof range)}>
                <option value="song">整首</option><option value="loop" disabled={!canUseLoop}>循环标记之间</option>
              </select>
            </div>
            <div className="stem-field">
              <label className="label" htmlFor="stem-rate">采样率</label>
              <select id="stem-rate" className="input" value={sampleRate} onChange={(e) => setSampleRate(Number(e.target.value))}>
                <option value={44100}>44.1 kHz</option><option value={48000}>48 kHz</option><option value={96000}>96 kHz</option>
              </select>
            </div>
            <div className="stem-field">
              <label className="label" htmlFor="stem-bits">位深</label>
              <select id="stem-bits" className="input" value={bitDepth} onChange={(e) => setBitDepth(Number(e.target.value))}>
                <option value={32}>32 位浮点</option><option value={24}>24 位 PCM</option>
              </select>
            </div>
            <div className="stem-field">
              <label className="label" htmlFor="stem-tail">尾音</label>
              <select id="stem-tail" className="input" disabled={useLoop} value={tail} onChange={(e) => setTailSeconds(Number(e.target.value))}>
                {[0, 2, 5, 10].map((seconds) => <option key={seconds} value={seconds}>{seconds} 秒</option>)}
              </select>
            </div>
          </div>
          <div className="stem-tracks-head">
            <span className="label">通道 {trackIds.length} / {candidates.length}</span>
            <button className="btn flat small" onClick={() => setExcluded(new Set())}>全选</button>
            <button className="btn flat small" onClick={() => setExcluded(new Set(candidates.map((t) => t.id)))}>清空选择</button>
          </div>
          <div className="stem-tracks">
            {candidates.map((track) => (
              <label className="stem-track" key={track.id}>
                <input type="checkbox" checked={!excluded.has(track.id)} onChange={(e) => {
                  const next = new Set(excluded);
                  if (e.target.checked) next.delete(track.id); else next.add(track.id);
                  setExcluded(next);
                }} />
                <i style={{ background: track.color }} />
                <span className="stem-track-name">{track.name}</span>
                <span className="label">{trackKindNames[track.kind]}</span>
              </label>
            ))}
            {candidates.length === 0 && <p className="empty">工程中没有符合当前方式的通道。</p>}
          </div>
          <label className="stem-reference"><input type="checkbox" checked={includeMix} onChange={(e) => setIncludeMix(e.target.checked)} />同时导出主混音参考</label>
        </div>
        <div className="stem-footer">
          <span title={`${formatBBT(startBeat, session)} 至 ${formatBBT(endBeat, session)}`}>
            {trackIds.length + Number(includeMix)} 个等长 WAV · 约 {formatTime(approximateTime)}
          </span>
          <button className="btn primary" onClick={start} disabled={busy || !trackIds.length}
            title={busy ? "等待当前扫描或导出任务完成" : "导出到工程的 Exports 文件夹"}>导出</button>
        </div>
      </div>
    </div>
  );
}
