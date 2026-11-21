import { useEffect, useState } from "react";
import type { PlaybackPlan, Session, StemMode } from "../bridge/types";
import { formatBBT, formatTime, isMixTrack, trackKindNames } from "../lib/music";
import { backend, cmd, translateError, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";

export function openStemExport(markerId?: string, chainId?: string) {
  useStore.getState().set({ showStemExport: true, stemMarkerId: markerId ?? null, stemChainId: chainId ?? null });
}

export function StemExport() {
  const show = useStore((s) => s.showStemExport);
  const session = useStore((s) => s.session);
  const markerId = useStore((s) => s.stemMarkerId);
  const chainId = useStore((s) => s.stemChainId);
  return show && session ? <ExportDialog key={`${session.projectPath}:${markerId ?? ""}:${chainId ?? ""}`}
    session={session} markerId={markerId} chainId={chainId} /> : null;
}

function ExportDialog({ session, markerId, chainId }: { session: Session; markerId: string | null; chainId: string | null }) {
  const [mode, setMode] = useState<StemMode>("mix_stems");
  const [range, setRange] = useState(chainId ? `chain:${chainId}` : markerId ? `marker:${markerId}` : "song");
  const [sampleRate, setSampleRate] = useState(48000);
  const [bitDepth, setBitDepth] = useState(32);
  const [format, setFormat] = useState("wav");
  const [tailSeconds, setTailSeconds] = useState(0);
  const [includeMix, setIncludeMix] = useState(true);
  const [excluded, setExcluded] = useState(new Set<string>());
  const [submitting, setSubmitting] = useState(false);
  const close = () => useStore.getState().set({ showStemExport: false, stemMarkerId: null, stemChainId: null });
  const canUseLoop = session.loop.endBeat > session.loop.startBeat;
  const useLoop = range === "loop" && canUseLoop;
  const markers = (session.markers ?? []).filter((m) => m.endBeat !== null);
  const rangeMarkerId = range.startsWith("marker:") ? range.slice("marker:".length) : null;
  const rangeChainId = range.startsWith("chain:") ? range.slice("chain:".length) : null;
  const marker = markers.find((m) => m.id === rangeMarkerId);
  const missingMarker = !!rangeMarkerId && !marker;
  const chain = session.chains?.find((order) => order.id === rangeChainId);
  const missingChain = !!rangeChainId && !chain;
  const candidates = session.tracks.filter((t) => {
    if (t.kind === "instrument_output" && !t.instrumentOutput?.enabled) return false;
    return mode === "mix_stems" ? !t.outputId || t.outputId === "master" : !isMixTrack(t.kind) || t.kind === "instrument_output";
  });
  const trackIds = candidates.filter((t) => !excluded.has(t.id)).map((t) => t.id);
  const startBeat = marker?.startBeat ?? (useLoop ? session.loop.startBeat : 0);
  const endBeat = marker?.endBeat ?? (useLoop ? session.loop.endBeat : Math.max(1, session.lengthBeats));
  const tail = useLoop || marker ? 0 : tailSeconds;
  const [rangeSeconds, setRangeSeconds] = useState<number | null>(null);
  const [chainPreview, setChainPreview] = useState<{ id: string; revision: number; seconds?: number; error?: string } | null>(null);
  const matchingPreview = chainPreview?.id === rangeChainId && chainPreview?.revision === session.revision ? chainPreview : null;
  const tempoKey = JSON.stringify(session.tempoMap ?? []);
  useEffect(() => {
    if (rangeChainId) return;
    let live = true;
    setRangeSeconds(null);
    void backend.request<{ seconds: number }[]>("tempo.convert", { beats: [startBeat, endBeat] }).then((response) => {
      if (live && response.ok && response.result?.length === 2)
        setRangeSeconds(response.result[1].seconds - response.result[0].seconds);
    });
    return () => { live = false; };
  }, [startBeat, endBeat, tempoKey, rangeChainId]);
  const chainRevision = rangeChainId ? session.revision : null;
  useEffect(() => {
    if (!rangeChainId || missingChain) return;
    let live = true;
    void backend.request<PlaybackPlan>("chain.preview", { chainId: rangeChainId }).then((r) => {
      if (live) setChainPreview({ id: rangeChainId, revision: r.revision, seconds: r.result?.seconds,
        error: r.ok ? undefined : translateError(r.error ?? "无法读取播放顺序") });
    });
    return () => { live = false; };
  }, [rangeChainId, missingChain, chainRevision]);
  const duration = rangeChainId ? matchingPreview?.seconds ?? null : rangeSeconds;
  const blocked = missingMarker || (rangeChainId !== null && (missingChain || duration === null));
  const busy = submitting || session.jobs.some((job) => job.running);

  async function start() {
    if (busy || blocked || trackIds.length === 0) return;
    setSubmitting(true);
    const bounds = rangeChainId ? { chainId: rangeChainId } : rangeMarkerId ? { markerId: rangeMarkerId } : { startBeat, endBeat };
    const result = await cmd("render.stems", { mode, trackIds, ...bounds, format, sampleRate: format === "mp3" && sampleRate > 48000 ? 48000 : sampleRate,
      ...(format === "wav" || format === "aiff" ? { bitDepth, ...(bitDepth === 16 ? { dither: "tpdf" } : {}) } : format === "mp3" ? { bitrateKbps: 320 } : format === "ogg" ? { quality: 8 } : { bitDepth: 24 }), tailSeconds: tail, includeMix },
      rangeChainId ? session.revision : undefined);
    setSubmitting(false);
    if (result) close();
  }

  return (
    <div className="modal-back" onPointerDown={close}>
      <div className="modal stem-dialog" role="dialog" aria-modal="true" aria-labelledby="stem-title" onPointerDown={(e) => e.stopPropagation()}>
        <div className="phead">
          <I.Export size={14} /><span id="stem-title" className="title">分轨导出 WAV / FLAC</span>
          <button className="btn flat icon small" title="关闭导出设置" onClick={close}><I.X size={13} /></button>
        </div>
        <div className="stem-options">
          <div className="stem-field">
            <label htmlFor="stem-mode" className="label">导出内容</label>
            <Select id="stem-mode" className="input" autoFocus value={mode} onChange={(e) => {
              setMode(e.target.value as StemMode); setExcluded(new Set());
            }}>
              <option value="mix_stems">主输出前分轨</option>
              <option value="tracks">逐轨重混</option>
            </Select>
          </div>
          <p className="stem-explainer">{mode === "mix_stems"
            ? "每条直通主输出的通道各写一份音频。分组包含其源轨，返回包含发送效果。保留当前静音和独奏，省略主输出处理。"
            : "每条素材轨各写一份音频，保留轨上效果、音量、声像和自动化。包含静音与独奏之外的素材轨，分组与返回留给后续混音。"}</p>
          <div className="stem-settings">
            <div className="stem-field">
              <label className="label" htmlFor="stem-range">范围</label>
              <Select id="stem-range" className="input" value={rangeMarkerId || rangeChainId ? range : useLoop ? "loop" : "song"} onChange={(e) => setRange(e.target.value)}>
                <option value="song">整首</option><option value="loop" disabled={!canUseLoop}>循环标记之间</option>
                {missingMarker && <option value={range} disabled>原段落范围已移除</option>}
                {markers.map((m) => <option key={m.id} value={`marker:${m.id}`}>段落 · {m.name}</option>)}
                {missingChain && <option value={range} disabled>播放顺序已移除</option>}
                {session.chains?.map((order) => <option key={order.id} value={`chain:${order.id}`}>播放顺序 · {order.name}</option>)}
              </Select>
            </div>
            <div className="stem-field">
              <label className="label" htmlFor="stem-rate">采样率</label>
              <Select id="stem-rate" className="input" value={sampleRate} onChange={(e) => setSampleRate(Number(e.target.value))}>
                <option value={44100}>44.1 kHz</option><option value={48000}>48 kHz</option><option value={96000}>96 kHz</option>
              </Select>
            </div>
            <div className="stem-field">
              <label className="label" htmlFor="stem-bits">位深</label>
              <Select id="stem-bits" className="input" value={bitDepth} onChange={(e) => setBitDepth(Number(e.target.value))}>
                {(format === "wav" || format === "aiff") && <option value={32}>32 位浮点</option>}<option value={24}>24 位 PCM</option>{(format === "wav" || format === "aiff") && <option value={16}>16 位 PCM（加抖动）</option>}
              </Select>
            </div>
            <div className="stem-field">
              <label className="label" htmlFor="stem-tail">尾音</label>
              <Select id="stem-tail" className="input" disabled={useLoop || !!marker} value={tail} onChange={(e) => setTailSeconds(Number(e.target.value))}>
                {[0, 2, 5, 10].map((seconds) => <option key={seconds} value={seconds}>{seconds} 秒</option>)}
              </Select>
            </div>
            <div className="stem-field"><label className="label" htmlFor="stem-format">格式</label>
              <Select id="stem-format" className="input" value={format} onChange={e => { setFormat(e.target.value); if (e.target.value === "flac") setBitDepth(24); }}>
                <option value="wav">WAV</option><option value="aiff">AIFF</option><option value="flac">FLAC（无损）</option><option value="mp3">MP3 320 kbps</option><option value="ogg">OGG</option>
              </Select>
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
          <span title={chain?.name ?? (missingMarker ? undefined : `${formatBBT(startBeat, session)} 至 ${formatBBT(endBeat, session)}`)}>
            {missingMarker || missingChain ? "请重新选择导出范围" : rangeChainId && duration === null ? matchingPreview?.error ?? "正在核对播放顺序…"
              : `${trackIds.length + Number(includeMix)} 个等长 ${format.toUpperCase()}${duration === null ? "" : ` · 约 ${formatTime(duration + tail)}`}`}
          </span>
          <button className="btn primary" onClick={start} disabled={busy || blocked || !trackIds.length}
            title={busy ? "等待当前扫描或导出任务完成" : "导出到工程的 Exports 文件夹"}>导出</button>
        </div>
      </div>
    </div>
  );
}
