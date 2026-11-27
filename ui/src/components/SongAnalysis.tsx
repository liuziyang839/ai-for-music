// Song analysis (Logic Smart Tempo + chord detection, Studio One audio-to-chord-track, Capo/Moises candidates):
// one job finds beats, bars, tempo, key and chords; preview, swap candidates, then apply the lanes you want.
import { useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { SongAnalysisFailure, SongAnalysisJob, SongAnalysisResult, SongBeatModel, SongChord, SongChordCandidate } from "../bridge/types";
import { chordSymbol, romanNumeral } from "../lib/chordPads";
import { backend, cmd, translateError, useStore } from "../store";
import * as I from "./Icons";
import "./song-analysis.css";

const panel = create<{ clipId: string | null }>(() => ({ clipId: null }));
export const openSongAnalysis = (clipId: string) => panel.setState({ clipId });
const close = () => panel.setState({ clipId: null });

const KEYS = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
const symbol = (c: SongChordCandidate) => chordSymbol({ root: c.root, quality: c.quality, inversion: 0, bass: c.bass ?? null });
const pct = (v: number) => `${Math.round(v * 100)}%`;
type TempoMode = "none" | "constant" | "curve";
type Snap = "beat" | "bar" | "none";

export function SongAnalysisDialog() {
  const clipId = panel((s) => s.clipId);
  const clip = useStore((s) => s.session?.tracks.flatMap((t) => t.clips).find((c) => c.id === clipId));
  useEffect(() => {
    if (!clipId) return;
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") { e.stopImmediatePropagation(); close(); } };
    window.addEventListener("keydown", esc, true);
    return () => window.removeEventListener("keydown", esc, true);
  }, [clipId]);
  if (!clipId || !clip) return null;
  return <div className="modal-back" onPointerDown={close}>
    <div className="modal song-an" role="dialog" aria-modal="true" aria-label="分析歌曲" onPointerDown={(e) => e.stopPropagation()}>
      <SongAnalysisBody key={clipId} clipId={clipId} name={clip.name} />
    </div>
  </div>;
}

function SongAnalysisBody({ clipId, name }: { clipId: string; name: string }) {
  const [model, setModel] = useState<SongBeatModel>("beat-this-small0");
  const [jobId, setJobId] = useState<string | null>(null);
  const [progress, setProgress] = useState<{ value: number; message?: string | null } | null>(null);
  const [result, setResult] = useState<SongAnalysisResult | null>(null);
  const [failure, setFailure] = useState("");
  const [tempo, setTempo] = useState<TempoMode>("curve");
  const [chords, setChords] = useState(true);
  const [key, setKey] = useState(true);
  const [snap, setSnap] = useState<Snap>("beat");
  const [picked, setPicked] = useState<number | null>(null);
  const [applying, setApplying] = useState(false);

  const start = async () => {
    setFailure(""); setResult(null); setPicked(null);
    const r = await cmd<{ jobId: string }>("analysis.song", { clipId, beatModel: model });
    if (!r) return;
    setJobId(r.jobId);
    setProgress({ value: 0 });
  };
  useEffect(() => {
    if (!jobId || result) return;
    let alive = true, t: ReturnType<typeof setTimeout>;
    const poll = async () => {
      const r = await backend.request<SongAnalysisJob>("jobs.get", { jobId });
      if (!alive) return;
      if (!r.ok || !r.result) { setFailure(translateError(r.error ?? "读取分析进度失败")); setProgress(null); return; }
      const j = r.result;
      if (j.running) { setProgress({ value: j.progress ?? 0, message: j.message }); t = setTimeout(poll, 300); return; }
      setProgress(null);
      const res = j.result as SongAnalysisResult | SongAnalysisFailure | null;
      if (res && res.ok) setResult(res);
      else if (res && !res.ok && res.cancelled) setJobId(null);
      else setFailure(res && !res.ok ? (res.errorCode === "model_missing" ? "拍点模型缺失，请改用「智能速度」或重新安装" : translateError(res.error)) : "分析没有结果");
    };
    void poll();
    return () => { alive = false; clearTimeout(t); };
  }, [jobId, result]);
  const cancel = async () => { await backend.request("analysis.cancel", { jobId }); setJobId(null); setProgress(null); };

  const pickAlt = async (index: number, alternative: number) => {
    if (!jobId) return;
    const row = await cmd<SongChord>("analysis.chord_pick", { jobId, index, alternative });
    if (row && result) setResult({ ...result, chords: result.chords.map((c, i) => i === index ? row : c) });
  };
  const apply = async () => {
    if (!jobId || applying) return;
    setApplying(true);
    const ok = await cmd("analysis.song_apply", { jobId, tempo, chords, key, snap });
    setApplying(false);
    if (ok !== undefined) {
      const parts = [tempo === "curve" ? "速度图跟随音频" : tempo === "constant" ? "工程速度" : "", chords ? "和弦轨" : "", key ? "调性" : ""].filter(Boolean);
      useStore.getState().toast(`已写入${parts.join("、")}（一步撤销可还原）`);
      close();
    }
  };

  const nothing = tempo === "none" && !chords && !key;
  return <>
    <div className="phead"><span className="title">分析歌曲</span><span className="song-an-sub">{name}</span>
      <button className="btn flat icon small" aria-label="关闭" onClick={close}><I.X size={13} /></button></div>
    {!result ? <div className="song-an-start">
      <p className="song-an-lead">从音频里找出<b>拍点、小节线、速度变化、调性和和弦</b>。先看结果，再决定写进工程的哪几项。</p>
      <div className="song-an-row"><span>拍点模型</span>
        <div className="hub-seg song-an-seg" role="radiogroup" aria-label="拍点模型">
          <button type="button" role="radio" aria-checked={model === "beat-this-small0"} className={model === "beat-this-small0" ? "on" : ""} onClick={() => setModel("beat-this-small0")}>Beat This!<small>推荐 · 强拍更准</small></button>
          <button type="button" role="radio" aria-checked={model === "smart-tempo"} className={model === "smart-tempo" ? "on" : ""} onClick={() => setModel("smart-tempo")}>智能速度<small>原有算法 · 更快</small></button>
        </div></div>
      {progress ? <div className="song-an-progress">
        <progress max={1} value={progress.value} aria-label="分析进度" />
        <span>{progress.message || "正在分析…"}</span>
        <button type="button" className="btn flat small" onClick={() => void cancel()}>取消</button>
      </div> : <div className="song-an-actions">
        {failure && <span className="song-an-error">{failure}</span>}
        <span className="smp-spacer" />
        <button type="button" className="btn on" onClick={() => void start()}>开始分析</button>
      </div>}
    </div> : <Result result={result} picked={picked} setPicked={setPicked} pickAlt={pickAlt}
      tempo={tempo} setTempo={setTempo} chords={chords} setChords={setChords} keyOn={key} setKey={setKey} snap={snap} setSnap={setSnap}
      footer={<div className="song-an-actions">
        <button type="button" className="btn flat small" onClick={() => { setResult(null); setJobId(null); }}>重新分析</button>
        <span className="smp-spacer" />
        <button type="button" className="btn" onClick={close}>取消</button>
        <button type="button" className="btn on" disabled={nothing || applying} onClick={() => void apply()}>{applying ? "正在写入…" : "写入工程"}</button>
      </div>} clipId={clipId} />}
  </>;
}

function Result({ result, picked, setPicked, pickAlt, tempo, setTempo, chords, setChords, keyOn, setKey, snap, setSnap, footer, clipId }: {
  result: SongAnalysisResult; picked: number | null; setPicked: (i: number | null) => void; pickAlt: (i: number, a: number) => void;
  tempo: TempoMode; setTempo: (t: TempoMode) => void; chords: boolean; setChords: (v: boolean) => void;
  keyOn: boolean; setKey: (v: boolean) => void; snap: Snap; setSnap: (s: Snap) => void; footer: React.ReactNode; clipId: string;
}) {
  const k = result.key;
  const bpms = result.tempo.curve.map((p) => p.bpm);
  const lo = bpms.length ? Math.min(...bpms) : result.tempo.bpm, hi = bpms.length ? Math.max(...bpms) : result.tempo.bpm;
  const lowConf = result.chords.filter((c) => c.confidence < 0.5).length;
  return <div className="song-an-result">
    <div className="song-an-cards">
      <div className="song-an-card"><small>速度</small><b>{result.tempo.bpm.toFixed(1)}<em>BPM</em></b>
        <span>{result.tempo.stable ? "速度稳定" : `变速 ${lo.toFixed(0)}–${hi.toFixed(0)}`}</span></div>
      <div className="song-an-card"><small>拍号</small><b>{result.meter.num}/{result.meter.den}</b><span>把握 {pct(result.meter.confidence)}</span></div>
      <div className="song-an-card"><small>调性</small><b>{k ? `${KEYS[k.root]} ${k.scale === "minor" ? "小调" : "大调"}` : "—"}</b>
        <span>{k?.alt ? `和弦统计更像 ${KEYS[k.alt.root]} ${k.alt.scale === "minor" ? "小调" : "大调"}` : k ? `把握 ${pct(k.confidence)}` : "没有明确调性"}</span></div>
      <div className="song-an-card"><small>和弦</small><b>{result.chords.length}<em>段</em></b>
        <span>{lowConf ? `${lowConf} 段把握不大，点开换候选` : "可以点任意一段换候选"}</span></div>
    </div>
    <Timeline result={result} picked={picked} setPicked={setPicked} pickAlt={pickAlt} clipId={clipId} />
    <div className="song-an-apply">
      <div className="song-an-opt">
        <span className="song-an-opt-name">速度图</span>
        <div className="hub-seg song-an-seg sm" role="radiogroup" aria-label="速度图">
          {([["curve", "跟随音频", "工程速度跟着音频变，小节线对齐原曲强拍；音频本身不变"], ["constant", "固定 BPM", "设成平均速度，并把第一个强拍对到小节起点"], ["none", "不改", "保留现在的工程速度"]] as const)
            .map(([id, label, tip]) => <button key={id} type="button" role="radio" aria-checked={tempo === id} className={tempo === id ? "on" : ""} title={tip} onClick={() => setTempo(id)}>{label}</button>)}
        </div>
      </div>
      <label className="song-an-opt"><span className="song-an-opt-name">和弦轨</span>
        <input type="checkbox" checked={chords} onChange={(e) => setChords(e.target.checked)} /><span>写入 {result.chords.length} 段和弦</span>
        {chords && <div className="hub-seg song-an-seg sm" role="radiogroup" aria-label="和弦边界吸附" onClick={(e) => e.preventDefault()}>
          {([["beat", "吸附到拍"], ["bar", "吸附到小节"], ["none", "不吸附"]] as const)
            .map(([id, label]) => <button key={id} type="button" role="radio" aria-checked={snap === id} className={snap === id ? "on" : ""} onClick={() => setSnap(id)}>{label}</button>)}
        </div>}</label>
      <label className="song-an-opt"><span className="song-an-opt-name">调性</span>
        <input type="checkbox" checked={keyOn} disabled={!k} onChange={(e) => setKey(e.target.checked)} /><span>{k ? `设为 ${KEYS[k.root]} ${k.scale === "minor" ? "小调" : "大调"}` : "没有可写入的调性"}</span></label>
    </div>
    <div className="song-an-foot-note">模型：{result.models.beat === "beat-this-small0" ? "Beat This!" : "智能速度"} · {result.models.chord} · 分析 {result.audioSeconds.toFixed(0)} 秒音频用了 {result.elapsedSeconds.toFixed(1)} 秒</div>
    {footer}
  </div>;
}

function Timeline({ result, picked, setPicked, pickAlt, clipId }: {
  result: SongAnalysisResult; picked: number | null; setPicked: (i: number | null) => void; pickAlt: (i: number, a: number) => void; clipId: string;
}) {
  const { start, end } = result.range;
  const dur = Math.max(0.001, end - start);
  const [zoom, setZoom] = useState(() => Math.max(1, Math.min(8, dur / 40)));
  const scroller = useRef<HTMLDivElement>(null);
  const [wave, setWave] = useState("");
  useEffect(() => {
    let live = true;
    void backend.request<{ peaks: number[] }>("audio.peaks", { clipId, points: 2048, view: "source", startSeconds: start, endSeconds: end }).then((r) => {
      if (!live) return;
      const p = r.result?.peaks ?? [];
      const peak = p.reduce((m, v) => Math.max(m, Math.abs(v)), 0) || 1;
      const parts: string[] = [];
      for (let i = 0; i + 1 < p.length; i += 2) parts.push(`M${i / 2} ${(20 - p[i] / peak * 19).toFixed(1)}V${(20 - p[i + 1] / peak * 19).toFixed(1)}`);
      setWave(parts.join(""));
    });
    return () => { live = false; };
  }, [clipId, start, end]);
  const x = (t: number) => `${(t - start) / dur * 100}%`;
  const w = (a: number, b: number) => `${Math.max(0, (b - a) / dur * 100)}%`;
  const bars = useMemo(() => result.downbeats.map((t, i) => ({ t, n: i + 1 })), [result.downbeats]);
  const k = result.key;
  const chord = picked != null ? result.chords[picked] : null;
  return <div className="song-an-tl-wrap">
    <div className="song-an-tl-tools">
      <span>和弦与小节</span><small>自动识别的和弦是草稿，真实录音上大约一半准确，写入前请过一遍。把握低的颜色较淡，点一段看候选</small><span className="smp-spacer" />
      <button type="button" className="btn flat icon small" onClick={() => setZoom((z) => Math.max(1, z / 1.5))} aria-label="缩小">−</button>
      <button type="button" className="btn flat icon small" onClick={() => setZoom((z) => Math.min(16, z * 1.5))} aria-label="放大">+</button>
    </div>
    <div className="song-an-tl" ref={scroller}>
      <div className="song-an-tl-inner" style={{ width: `${zoom * 100}%` }}>
        <div className="song-an-bars">{bars.map((b) => <span key={b.n} style={{ left: x(b.t) }}>{b.n}</span>)}</div>
        <div className="song-an-chords">
          {result.chords.map((c, i) => <button key={i} type="button" style={{ left: x(c.start), width: w(c.start, c.end), opacity: 0.45 + 0.55 * Math.min(1, c.confidence) }}
            className={"song-an-chord" + (picked === i ? " on" : "") + (c.confidence < 0.5 ? " unsure" : "")}
            title={`${symbol(c)} · 把握 ${pct(c.confidence)}`} onClick={() => setPicked(picked === i ? null : i)}>
            <b>{symbol(c)}</b>{k && <small>{romanNumeral({ root: c.root, quality: c.quality, inversion: 0, bass: c.bass ?? null }, k.root, k.scale)}</small>}
          </button>)}
        </div>
        <div className="song-an-wave">
          <svg viewBox="0 0 1024 40" preserveAspectRatio="none" aria-hidden><path d={wave} /></svg>
          {result.beats.map((b, i) => <i key={i} className={result.downbeats.includes(b.t) ? "down" : ""} style={{ left: x(b.t) }} />)}
        </div>
      </div>
    </div>
    {chord && picked != null && <div className="song-an-cands" role="radiogroup" aria-label="候选和弦">
      <span className="song-an-cands-time">{chord.start.toFixed(2)}–{chord.end.toFixed(2)} 秒</span>
      {[chord as SongChordCandidate, ...chord.alternatives.filter((a) => symbol(a) !== symbol(chord))].slice(0, 4).map((a, j) => {
        const altIndex = j === 0 ? -1 : chord.alternatives.findIndex((x) => x === a);
        return <button key={j} type="button" role="radio" aria-checked={j === 0} className={"song-an-cand" + (j === 0 ? " on" : "")}
          disabled={j === 0} onClick={() => pickAlt(picked, altIndex)}>
          <b>{symbol(a)}</b><span className="bar"><i style={{ width: pct(a.confidence) }} /></span><small>{pct(a.confidence)}</small>
        </button>;
      })}
    </div>}
  </div>;
}
