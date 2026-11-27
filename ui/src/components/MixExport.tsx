// Mix / cue export: formats (WAV, AIFF, FLAC, MP3, OGG), bit depth and dither, sample rate, and a
// loudness target (streaming -14, Apple -16, broadcast -23 LUFS…) verified after rendering — then a
// report with before/after loudness and true peak, like Logic's Bounce + a loudness meter check.
import { useEffect, useRef, useState } from "react";
import type { AudioExportOptions, ExportLoudnessReport } from "../bridge/types";
import { backend, cmd } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";
import "./mix-export.css";

type Format = NonNullable<AudioExportOptions["format"]>;
const FORMATS: { id: Format; label: string; tip: string }[] = [
  { id: "wav", label: "WAV", tip: "无损，通用" },
  { id: "aiff", label: "AIFF", tip: "无损，Mac 常用" },
  { id: "flac", label: "FLAC", tip: "无损压缩，约一半大小" },
  { id: "mp3", label: "MP3", tip: "有损，分享和试听" },
  { id: "ogg", label: "OGG", tip: "有损，体积小" },
];
const TARGETS: { id: string; label: string; lufs?: number; tp?: number; tip: string }[] = [
  { id: "off", label: "不处理", tip: "保持工程原有电平" },
  { id: "stream", label: "流媒体 −14", lufs: -14, tp: -1, tip: "Spotify、YouTube、网易云等" },
  { id: "apple", label: "Apple −16", lufs: -16, tp: -1, tip: "Apple Music 声音检查" },
  { id: "broadcast", label: "广播 −23", lufs: -23, tp: -1, tip: "EBU R128 广播标准" },
  { id: "custom", label: "自定义", tip: "自己设定目标响度和峰值上限" },
];
const SAVED = "afm.mixexport";
type Saved = { format: Format; rate: number; bits: 16 | 24 | 32; dither: "tpdf" | "shaped" | "none"; kbps: number; quality: number; target: string; lufs: number; tp: number };
const load = (): Partial<Saved> => { try { return JSON.parse(localStorage.getItem(SAVED) ?? "{}"); } catch { return {}; } };
const keep = (v: Saved) => { try { localStorage.setItem(SAVED, JSON.stringify(v)); } catch { /* storage blocked */ } };

type Job = { id: string; progress: number; done: boolean; ok: boolean; error?: string; path?: string; loudness?: ExportLoudnessReport };

export function MixExportPanel({ bounds, cueName, close }: { bounds: Record<string, unknown>; cueName?: string; close: () => void }) {
  const s = useRef(load()).current;
  const [format, setFormat] = useState<Format>(s.format ?? "wav");
  const [rate, setRate] = useState(s.rate ?? 48000);
  const [bits, setBits] = useState<16 | 24 | 32>(s.bits ?? 24);
  const [dither, setDither] = useState<"tpdf" | "shaped" | "none">(s.dither ?? "tpdf");
  const [kbps, setKbps] = useState(s.kbps ?? 320);
  const [quality, setQuality] = useState(s.quality ?? 6);
  const [target, setTarget] = useState(s.target ?? "off");
  const [lufs, setLufs] = useState(s.lufs ?? -14);
  const [tp, setTp] = useState(s.tp ?? -1);
  const [job, setJob] = useState<Job | null>(null);
  const lossy = format === "mp3" || format === "ogg";
  const pcm = format === "wav" || format === "aiff";
  const effBits = format === "flac" ? 24 : bits;
  const preset = TARGETS.find((t) => t.id === target)!;
  const loudness = target === "off" ? undefined : { mode: "normalize" as const, targetLufs: preset.lufs ?? lufs, truePeakDb: preset.tp ?? tp };

  useEffect(() => {
    if (!job || job.done) return;
    const t = setInterval(async () => {
      const r = await backend.request<{ running: boolean; progress: number; result?: { ok: boolean; error?: string; path?: string; loudness?: ExportLoudnessReport } }>("jobs.get", { jobId: job.id });
      if (!r.ok || !r.result) return;
      const st = r.result;
      if (st.running) { setJob((j) => j && { ...j, progress: st.progress ?? j.progress }); return; }
      setJob((j) => j && { ...j, done: true, progress: 1, ok: !!st.result?.ok, error: st.result?.error, path: st.result?.path, loudness: st.result?.loudness });
    }, 400);
    return () => clearInterval(t);
  }, [job]);

  const start = async () => {
    const params: Record<string, unknown> = { ...bounds, format, sampleRate: rate,
      ...(pcm ? { bitDepth: bits, ...(bits === 16 ? { dither } : {}) } : {}),
      ...(format === "mp3" ? { bitrateKbps: kbps } : {}), ...(format === "ogg" ? { quality } : {}),
      ...(loudness ? { loudness } : {}) };
    const r = await cmd<{ jobId: string }>(bounds.cueId ? "render.cue" : "render.start", params);
    if (!r) return;
    keep({ format, rate, bits, dither, kbps, quality, target, lufs, tp });
    setJob({ id: r.jobId, progress: 0, done: false, ok: false });
  };

  if (job) return <div className="mx">
    <div className="mx-head"><span className="mx-icon"><I.Export size={16} /></span><div><h3>{job.done ? (job.ok ? "导出完成" : "导出失败") : "正在导出…"}</h3>
      <small>{FORMATS.find((f) => f.id === format)?.label}{pcm ? ` · ${effBits} 位` : format === "mp3" ? ` · ${kbps} kbps` : ""} · {(rate / 1000).toFixed(1).replace(/\.0$/, "")} kHz{loudness ? ` · 目标 ${loudness.targetLufs} LUFS` : ""}</small></div></div>
    <div className="mx-body">
      {!job.done && <div className="mx-progress"><i style={{ width: `${Math.round(job.progress * 100)}%` }} /></div>}
      {job.done && !job.ok && <p className="mx-error">{job.error ?? "导出没有完成"}</p>}
      {job.done && job.ok && job.loudness && <LoudnessReport r={job.loudness} />}
      {job.done && job.ok && job.path && <p className="mx-path" title={job.path}>{job.path}</p>}
    </div>
    <div className="mx-foot">
      {job.done && job.ok && <button type="button" className="hub-pill ghost" onClick={() => void backend.revealExport(job.id)}><I.Folder size={13} />在资源管理器中显示</button>}
      <span style={{ flex: 1 }} />
      {job.done ? <button type="button" className="hub-pill primary wide" onClick={close}>完成</button>
        : <button type="button" className="hub-pill" onClick={() => void backend.request("jobs.cancel", { jobId: job.id })}>取消</button>}
    </div>
  </div>;

  return <div className="mx">
    <div className="mx-head"><span className="mx-icon"><I.Export size={16} /></span>
      <div><h3>{cueName ? `导出耳返混音 · ${cueName}` : "导出混音"}</h3>
        <small>{bounds.markerId ? "范围：所选段落" : bounds.chainId ? "范围：所选播放顺序" : `范围：第 ${Number(bounds.startBeat).toFixed(2)} 至 ${Number(bounds.endBeat).toFixed(2)} 拍`} · 保存到工程 Exports 文件夹</small></div>
      <span style={{ flex: 1 }} /><button type="button" className="hub-close" title="关闭 (Esc)" onClick={close}><I.X size={12} /></button></div>
    <div className="mx-body">
      <div className="mx-label">格式</div>
      <div className="mx-formats" role="radiogroup" aria-label="格式">
        {FORMATS.map((f) => <button key={f.id} type="button" role="radio" aria-checked={format === f.id} className={"mx-format" + (format === f.id ? " on" : "")}
          onClick={() => { setFormat(f.id); if (f.id === "mp3" && rate === 96000) setRate(48000); }}><b>{f.label}</b><small>{f.tip}</small></button>)}
      </div>
      <div className="mx-label">音质</div>
      <div className="hub-form">
        <div className="hub-form-row"><span>采样率</span>
          <Select className="input" aria-label="采样率" value={rate} onChange={(e) => setRate(Number(e.target.value))}>
            <option value={44100}>44.1 kHz（CD、流媒体）</option><option value={48000}>48 kHz（视频）</option>{format !== "mp3" && <option value={96000}>96 kHz</option>}
          </Select></div>
        {pcm && <div className="hub-form-row"><span>位深</span>
          <div className="hub-seg" role="radiogroup">{([16, 24, 32] as const).map((b) => <button key={b} type="button" role="radio" aria-checked={bits === b} className={bits === b ? "on" : ""}
            onClick={() => setBits(b)}>{b === 32 ? "32 位浮点" : `${b} 位`}</button>)}</div></div>}
        {pcm && bits === 16 && <div className="hub-form-row"><span>抖动</span>
          <div className="hub-seg" role="radiogroup">{([["tpdf", "TPDF"], ["shaped", "噪声整形"], ["none", "关闭"]] as const).map(([id, l]) => <button key={id} type="button" role="radio" aria-checked={dither === id}
            className={dither === id ? "on" : ""} onClick={() => setDither(id)}>{l}</button>)}</div></div>}
        {format === "flac" && <div className="hub-form-row"><span>位深</span><span className="mx-fixed">24 位</span></div>}
        {format === "mp3" && <div className="hub-form-row"><span>码率</span>
          <Select className="input" aria-label="MP3 码率" value={kbps} onChange={(e) => setKbps(Number(e.target.value))}>
            {[128, 160, 192, 224, 256, 320].map((k) => <option key={k} value={k}>{k} kbps{k === 320 ? "（最高）" : k === 128 ? "（最小）" : ""}</option>)}
          </Select></div>}
        {format === "ogg" && <label className="hub-form-row"><span>质量</span>
          <input type="range" min={0} max={10} step={1} value={quality} onChange={(e) => setQuality(Number(e.target.value))} className="mx-range" />
          <span className="mx-fixed">{quality}</span></label>}
      </div>
      {pcm && bits === 16 && <p className="mx-hint">转 16 位时加一点抖动噪声，能避免安静段落出现量化失真；噪声整形把噪声推到人耳不敏感的高频。</p>}
      {lossy && <p className="mx-hint">有损格式适合分享；母带存档建议用 WAV / AIFF / FLAC。</p>}
      <div className="mx-label">响度</div>
      <div className="mx-targets" role="radiogroup" aria-label="响度目标">
        {TARGETS.map((t) => <button key={t.id} type="button" role="radio" aria-checked={target === t.id} title={t.tip}
          className={"mx-target" + (target === t.id ? " on" : "")} onClick={() => setTarget(t.id)}><b>{t.label}</b>{t.lufs !== undefined && <small>LUFS</small>}</button>)}
      </div>
      {target === "custom" && <div className="hub-form">
        <label className="hub-form-row"><span>目标</span><input className="hub-input num" type="number" min={-70} max={0} step={0.5} value={lufs} onChange={(e) => setLufs(Number(e.target.value))} /><em className="mx-unit">LUFS</em></label>
        <label className="hub-form-row"><span>峰值上限</span><input className="hub-input num" type="number" min={-20} max={0} step={0.1} value={tp} onChange={(e) => setTp(Number(e.target.value))} /><em className="mx-unit">dBTP</em></label>
      </div>}
      <p className="mx-hint">{target === "off" ? "不改电平。导出后仍会给出响度报告。" : `先测整首的积分响度，整体调到 ${loudness!.targetLufs} LUFS，再用真峰值限制器把峰值压在 ${loudness!.truePeakDb} dBTP 以下；导出后重新测量，误差超过 0.1 LU 会报错。`}</p>
    </div>
    <div className="mx-foot"><span style={{ flex: 1 }} />
      <button type="button" className="hub-pill" onClick={close}>取消</button>
      <button type="button" className="hub-pill primary wide" onClick={() => void start()}>导出</button>
    </div>
  </div>;
}

function LoudnessReport({ r }: { r: ExportLoudnessReport }) {
  const f = (v: number, d = 1) => (v <= -120 ? "—" : v.toFixed(d));
  const rows: [string, string, string][] = [
    ["积分响度", `${f(r.before.integratedLufs)} LUFS`, `${f(r.after.integratedLufs)} LUFS`],
    ["真峰值", `${f(r.before.truePeakDb)} dBTP`, `${f(r.after.truePeakDb)} dBTP`],
    ["响度范围", `${f(r.before.lra)} LU`, `${f(r.after.lra)} LU`],
  ];
  return <div className="mx-report">
    <div className="mx-report-grid">
      <span /><b>导出前</b><b>导出后</b>
      {rows.flatMap(([k, a, b]) => [<span key={k + "k"}>{k}</span>, <span key={k + "a"}>{a}</span>, <span key={k + "b"} className="strong">{b}</span>])}
    </div>
    <div className="mx-report-foot">
      <span>增益 {r.appliedGainDb > 0 ? "+" : ""}{r.appliedGainDb.toFixed(2)} dB</span>
      {r.errorLu !== undefined && <span className={Math.abs(r.errorLu) <= 0.1 ? "ok" : "bad"}>与目标相差 {r.errorLu.toFixed(2)} LU</span>}
    </div>
  </div>;
}
