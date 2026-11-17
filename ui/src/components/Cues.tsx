// Cue (headphone) mixes: one column per cue, one row per track, each cell is that track's send into that cue.
// Cubase-style "up to 4 cues, every track has its own level in each"; nothing here touches the main mix.
import { useEffect, useRef, useState } from "react";
import type { Cue, MetronomeTarget, Track } from "../bridge/types";
import { backend, cmd, getMeters, useStore } from "../store";
import { Knob, useWheelValue } from "./Knob";
import { EditableText } from "./Controls";
import { dragPointer, useCanvas } from "../lib/canvas";
import { dbToFaderPos, faderPosToDb, formatPan, trackKindNames } from "../lib/music";
import { MAX_CUES, cueSourceTracks, cueSummary, formatSendDb, outputPairs, outputText, sendFor } from "../lib/cues";
import type { LiveTarget } from "../lib/liveParameter";
import type { AudioDevices } from "./AudioSettings";
import { openCueExport } from "./FileExchange";
import { openMenu, type MenuItem } from "./Menu";
import * as I from "./Icons";
import "./cues.css";
import { Select } from "./Select";

const MAX_DB = 6;
const css = (vars: Record<string, string | number>) => vars as React.CSSProperties;

/** Horizontal send fader: drag, wheel (Shift fine), double-click for 0 dB. A ghost bar has no send yet. */
function LevelBar({ db, onCommit, live, ghost, disabled, label }: {
  db: number; onCommit: (db: number) => unknown; live?: LiveTarget; ghost?: boolean; disabled?: boolean; label: string;
}) {
  const { v, dragChange, ref, beginDrag, endDrag, cancelDrag, reset } = useWheelValue(db, {
    onCommit: (value) => onCommit(value) as void, live, disabled,
    adjust: (value, steps, fine) => {
      const next = Math.max(-60, value) + steps * (fine ? 0.1 : 1);
      return next <= -60 ? -100 : Math.min(Math.max(MAX_DB, value), Number(next.toFixed(3)));
    },
  });
  const pos = dbToFaderPos(v, MAX_DB);
  const down = (e: React.PointerEvent) => {
    if (disabled || e.button !== 0) return;
    const w = Math.max(1, ref.current!.clientWidth);
    const p0 = pos;
    let last = v;
    beginDrag();
    dragPointer(e, (dx, _dy, ev) => {
      const p = Math.max(0, Math.min(1, p0 + (dx * (ev.shiftKey ? 0.15 : 1)) / w));
      last = Math.round(faderPosToDb(p, MAX_DB) * 10) / 10;
      dragChange(last);
    }, () => endDrag(last), cancelDrag);
  };
  return (
    <div ref={ref} className={"cue-level" + (ghost ? " ghost" : "")} aria-disabled={disabled} role="slider" aria-label={label}
      aria-valuemin={-100} aria-valuemax={MAX_DB} aria-valuenow={Math.round(v * 10) / 10} aria-valuetext={formatSendDb(v) + " dB"}
      style={css({ "--pos": pos })} onPointerDown={down} onDoubleClick={() => { if (!disabled) reset(0); }}
      title={`${label} ${formatSendDb(v)} dB · 拖动或滚轮调节 · Shift 微调 · 双击回到 0 dB`}>
      <div className="cue-level-fill" />
      <div className="cue-level-unity" style={css({ left: `${dbToFaderPos(0, MAX_DB) * 100}%` })} />
      <span className="cue-level-db">{ghost ? "加入" : formatSendDb(v)}</span>
    </div>
  );
}

/** Stereo cue output meter from the 30 Hz meter stream (Meters.cues). */
function CueMeter({ cueId }: { cueId: string }) {
  const hold = useRef([0, 0, 0]);
  const ref = useCanvas((ctx, w, h) => {
    const v = getMeters().cues?.[cueId] ?? [0, 0];
    const H = hold.current, now = performance.now();
    for (let c = 0; c < 2; c++) if (v[c] >= H[c]) { H[c] = v[c]; H[2] = now; }
    if (now - H[2] > 1400) { H[0] *= 0.94; H[1] *= 0.94; }
    const pos = (g: number) => Math.max(0, Math.min(1, ((g > 0 ? 20 * Math.log10(g) : -100) + 60) / 66));
    const rh = Math.floor((h - 1) / 2);
    for (let c = 0; c < 2; c++) {
      const y = c * (rh + 1), lit = pos(v[c]) * w;
      for (let x = 0; x < w; x += 3) {
        const p = x / w, col = p > 0.91 ? "255,74,74" : p > 0.78 ? "242,201,76" : "79,212,94";
        ctx.fillStyle = x < lit ? `rgb(${col})` : `rgba(${col},0.1)`;
        ctx.fillRect(x, y, 2, rh);
      }
      if (H[c] > 0.001) { ctx.fillStyle = H[c] > 1 ? "#ff4a4a" : "#e8ebee"; ctx.fillRect(Math.min(w - 2, pos(H[c]) * w), y, 2, rh); }
    }
  }, { pauseOffscreen: true });
  return <div className="cue-meter"><canvas ref={ref} /></div>;
}

function SendCell({ cue, track, recording }: { cue: Cue; track: Track; recording: boolean }) {
  const send = sendFor(cue, track.id);
  const set = (p: Record<string, unknown>) => cmd("cue.send_set", { cueId: cue.id, trackId: track.id, ...p });
  const live = (parameter?: "pan"): LiveTarget | undefined => send
    ? { method: "cue.send_set", params: { trackId: track.id, cueId: cue.id, ...(parameter ? { parameter } : {}) } } : undefined;
  const menu = (e: React.MouseEvent) => openMenu(e, [
    { header: `${track.name} → ${cue.name}` },
    { label: "设为 0 dB", action: () => set({ db: 0 }) },
    { label: "推子前（主推子不影响耳返）", checked: !send || send.preFader, action: () => set({ preFader: true }) },
    { label: "推子后（跟随主推子）", checked: !!send && !send.preFader, action: () => set({ preFader: false }) },
    { sep: true },
    { label: "从这个耳返移除", danger: true, disabled: !send || recording, note: recording ? "录音中不能移除" : undefined,
      action: () => cmd("cue.send_remove", { cueId: cue.id, trackId: track.id }) },
  ]);
  return (
    <div className={"cue-cell" + (send ? "" : " empty") + (send && !send.enabled ? " off" : "")} onContextMenu={menu}>
      <button className={"cue-on" + (send?.enabled ? " on" : "")} aria-pressed={!!send?.enabled}
        title={send ? (send.enabled ? "关掉这条发送（保留电平）" : "打开这条发送") : "加入这个耳返（0 dB）"}
        onClick={() => set(send ? { enabled: !send.enabled } : { db: 0, enabled: true })} />
      <LevelBar db={send?.db ?? -100} ghost={!send} live={live()} label={`${track.name} 送到 ${cue.name}`} onCommit={(db) => set({ db })} />
      <Knob size={20} value={send?.pan ?? 0} min={-1} max={1} bipolar disabled={!send} color={cue.color} live={live("pan")}
        title={`耳返声像 ${formatPan(send?.pan ?? 0)}`} onCommit={(pan) => set({ pan: Math.abs(pan) < 0.02 ? 0 : Math.round(pan * 100) / 100 })} />
      <button className={"cue-pf" + (send && !send.preFader ? " post" : "")} disabled={!send}
        title={send && !send.preFader ? "推子后：跟随这条轨的主推子。点击改为推子前" : "推子前：主推子怎么动，耳返都不变。点击改为推子后"}
        onClick={() => send && set({ preFader: !send.preFader })}>{send && !send.preFader ? "后" : "前"}</button>
    </div>
  );
}

function CueHead({ cue, cues, channels, listening, recording }: { cue: Cue; cues: Cue[]; channels: string[]; listening: boolean; recording: boolean }) {
  const set = (p: Record<string, unknown>) => cmd("cue.set", { cueId: cue.id, ...p });
  const pairs = outputPairs(channels, cues, cue.id);
  const colorTimer = useRef<number>();
  const session = useStore((st) => st.session);
  const menu = (e: React.MouseEvent) => openMenu(e, [
    { header: cue.name },
    { label: "从主混音复制电平", icon: <I.Sliders />, disabled: recording, note: recording ? "录音中不能复制" : "按每条轨现在的推子和声像设置发送（可撤销）",
      action: () => cmd("cue.copy_main", { cueId: cue.id }) },
    { label: "所有发送改为推子前", disabled: !cue.sends.some((x) => !x.preFader),
      action: async () => { for (const x of cue.sends) if (!x.preFader) await cmd("cue.send_set", { cueId: cue.id, trackId: x.trackId, preFader: true }); } },
    { label: "导出这个耳返的混音…", icon: <I.Export />, disabled: recording, action: () => openCueExport(cue.id) },
    { sep: true },
    { label: "删除耳返", icon: <I.Trash />, danger: true, disabled: recording, note: recording ? "录音中不能删除" : undefined,
      action: () => cmd("cue.remove", { cueId: cue.id }) },
  ] as MenuItem[]);
  const value = cue.output ? cue.output.channels.join("/") : "";
  return (
    <div className="cue-head" onContextMenu={menu}>
      <div className="cue-head-top">
        <label className="cue-swatch" title="颜色">
          <input type="color" value={cue.color} onChange={(e) => {
            const color = e.target.value;
            clearTimeout(colorTimer.current);
            colorTimer.current = window.setTimeout(() => void set({ color }), 200);
          }} />
        </label>
        <EditableText className="cue-name" value={cue.name} onCommit={(name) => set({ name })} />
        <button className="cue-more" title="更多" aria-label={`${cue.name} 更多操作`} onClick={menu}>⋯</button>
      </div>
      <div className="cue-head-row">
        <button className={"cue-listen" + (listening ? " on" : "")} aria-pressed={listening}
          title={listening ? "回到主混音" : "在主输出临时听这个耳返（不改工程，不影响导出）"}
          onClick={() => cmd("cue.listen", { cueId: listening ? null : cue.id })}><I.Headphones size={12} />{listening ? "监听中" : "监听"}</button>
        <Select className="input cue-out" value={value} disabled={recording} aria-label={`${cue.name} 输出声道`}
          title={recording ? "录音中不能改输出声道" : channels.length <= 2 ? "当前声卡只有 1/2 两个输出声道" : "耳返从声卡的哪一对声道出去"}
          onChange={(e) => set({ output: e.target.value ? { channels: e.target.value.split("/").map(Number) } : null })}>
          <option value="">不接声卡</option>
          {pairs.map((p) => <option key={p.label} value={p.channels.join("/")} disabled={!!p.takenBy}>
            {p.label}{p.takenBy ? ` · ${p.takenBy} 在用` : ""}</option>)}
          {cue.output && !pairs.some((p) => p.channels.join("/") === value) && <option value={value}>{value} · 当前声卡没有</option>}
        </Select>
        <button className={"toggle m" + (cue.muted ? " on" : "")} aria-pressed={cue.muted} title="静音这个耳返" onClick={() => set({ muted: !cue.muted })}>M</button>
      </div>
      <div className="cue-head-sub">
        <span>{cueSummary(cue, session)}</span>
        <span>{channels.length <= 2 && !cue.output ? "声卡只有 1/2 · 用「监听」试听" : `输出 ${outputText(cue)}`}</span>
      </div>
    </div>
  );
}

function CueFoot({ cue }: { cue: Cue }) {
  const set = (p: Record<string, unknown>) => cmd("cue.set", { cueId: cue.id, ...p });
  const click = cue.clickDb !== null;
  return (
    <div className="cue-foot">
      <div className="cue-foot-row">
        <span className="cue-foot-label">总量</span>
        <LevelBar db={cue.gainDb} label={`${cue.name} 总量`} onCommit={(gainDb) => set({ gainDb })} />
      </div>
      <CueMeter cueId={cue.id} />
      <div className="cue-foot-row">
        <button className={"cue-click" + (click ? " on" : "")} aria-pressed={click} title={click ? "关掉这个耳返里的节拍器" : "在这个耳返里加入节拍器"}
          onClick={() => set({ clickDb: click ? null : -12 })}><I.Metronome size={12} /></button>
        <LevelBar db={cue.clickDb ?? -100} ghost={!click} label={`${cue.name} 节拍器`} onCommit={(clickDb) => set({ clickDb })} />
      </div>
    </div>
  );
}

const TARGETS: [MetronomeTarget, string, string][] = [
  ["main", "主输出", "节拍器只进主输出，耳返里没有"],
  ["cues", "只进耳返", "主输出不响，打开了节拍器的耳返才响（录音常用）"],
  ["both", "都有", "主输出和打开了节拍器的耳返都响"],
];

export function Cues() {
  const s = useStore((st) => st.session);
  const [channels, setChannels] = useState<string[]>([]);
  const audioKey = useStore((st) => st.session?.projectPath);
  useEffect(() => {
    let alive = true;
    void backend.request<AudioDevices>("audio.devices").then((r) => { if (alive && r.ok) setChannels(r.result?.current.outputChannelNames ?? []); });
    return () => { alive = false; };
  }, [audioKey]);
  if (!s) return null;
  const cues = s.cues ?? [];
  const tracks = cueSourceTracks(s);
  const recording = !!s.recording;
  const target = s.metronomeTarget ?? "both";
  const listen = cues.find((c) => c.id === s.cueListen);
  const add = async (copy = false) => {
    const made = await cmd<Cue>("cue.add", {});
    if (made && copy) await cmd("cue.copy_main", { cueId: made.id });
  };
  const addTitle = recording ? "录音中不能新建耳返" : cues.length >= MAX_CUES ? `最多 ${MAX_CUES} 个耳返` : "新建一个耳返混音";

  return (
    <div className="cue">
      <div className="cue-bar">
        <button className="btn small" disabled={recording || cues.length >= MAX_CUES} title={addTitle} onClick={() => add()}><I.Plus size={12} />新建耳返</button>
        <span className="cue-count">{cues.length}/{MAX_CUES}</span>
        <span className="cue-sep" />
        <span className="cue-label"><I.Metronome size={12} />节拍器</span>
        <div className="seg" role="group" aria-label="节拍器去向">
          {TARGETS.map(([t, label, tip]) => <button key={t} className={"btn" + (target === t ? " on" : "")} aria-pressed={target === t} title={tip}
            onClick={() => cmd("transport.metronome_target", { target: t })}>{label}</button>)}
        </div>
        {!s.metronome && <button className="cue-hint" title="打开节拍器" onClick={() => cmd("transport.metronome", { enabled: true })}>节拍器没开 · 打开</button>}
        <span className="cue-fill" />
        {listen && <div className="cue-listening" style={css({ "--c": listen.color })}>
          <I.Headphones size={12} /><span>主输出正在播放「{listen.name}」</span>
          <button className="btn small" onClick={() => cmd("cue.listen", { cueId: null })}>回到主混音</button>
        </div>}
      </div>

      {!cues.length ? (
        <div className="cue-empty">
          <I.Headphones size={28} />
          <strong>耳返混音</strong>
          <span>给录音的人单独一份耳机混音。每条轨在每个耳返里有自己的电平和声像，默认推子前：主推子、静音和独奏都不影响耳返，混音导出也不包含它。最多 {MAX_CUES} 个。</span>
          <div className="cue-empty-actions">
            <button className="btn" disabled={recording} onClick={() => add(true)}>新建并复制主混音</button>
            <button className="btn" disabled={recording} onClick={() => add()}>新建空耳返</button>
          </div>
        </div>
      ) : (
        <div className="cue-scroll">
          <div className="cue-grid" style={css({ "--n": cues.length })}>
            <div className="cue-corner cue-corner-head">
              <span>轨道</span>
              <small>每格是这条轨送进耳返的量</small>
            </div>
            {cues.map((c) => <div key={c.id} className="cue-col-head" style={css({ "--c": c.color })}>
              <CueHead cue={c} cues={cues} channels={channels} listening={s.cueListen === c.id} recording={recording} /></div>)}

            {tracks.map((t) => {
              const disabled = t.enabled === false;
              return [
                <div key={t.id} className={"cue-track" + (disabled ? " disabled" : "")} style={css({ "--lane": t.color })}>
                  <span className="cue-track-name">{t.name}</span>
                  {disabled ? <em title="禁用的轨道在主输出和耳返里都没有声音">已禁用</em>
                    : t.muted ? <em title="主输出静音不影响耳返">主输出静音</em>
                    : t.kind !== "audio" && t.kind !== "instrument" ? <em>{trackKindNames[t.kind] ?? t.kind}</em> : null}
                </div>,
                ...cues.map((c) => <div key={t.id + c.id} className={"cue-slot" + (disabled ? " disabled" : "")} style={css({ "--c": c.color })}>
                  <SendCell cue={c} track={t} recording={recording} /></div>),
              ];
            })}
            {!tracks.length && <div className="cue-none">还没有可以送进耳返的轨道</div>}

            <div className="cue-corner cue-corner-foot"><span>耳返输出</span><small>总量 · 电平 · 节拍器</small></div>
            {cues.map((c) => <div key={c.id} className="cue-col-foot" style={css({ "--c": c.color })}><CueFoot cue={c} /></div>)}
          </div>
        </div>
      )}
    </div>
  );
}
