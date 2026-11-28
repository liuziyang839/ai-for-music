// Realtime pitch correction (Auto-Tune / Logic Pitch Correction / Cubase Pitch Correct, simplified).
// The display scrolls the last four seconds: grey is what was sung, accent is what comes out,
// bands mark the notes it may tune to. The one-octave keyboard shows the target notes; click a
// key to exclude it (or, with a custom scale, to add / remove it).
import { useEffect, useRef, useState } from "react";
import type { PitchTunePoint, PitchTuneTelemetry, Track } from "../../bridge/types";
import { useCanvas } from "../../lib/canvas";
import { backend, cmd, useStore } from "../../store";
import type { Param } from "../Devices";
import { Select } from "../Select";
import { DeviceKnob, Group, isOn, normalize, paramMap, Segmented, Toggle, valueOf, type DeviceContext } from "./kit";
import { FONT_AXIS, token } from "./theme";
import "./pitch-tune.css";

export const PITCH_TUNE_WIDTH = 1060;
const NAMES = ["C", "C♯", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"];
const BLACK = new Set([1, 3, 6, 8, 10]);
const SCALES: [string, string][] = [["chromatic", "半音阶"], ["major", "大调"], ["minor", "自然小调"], ["harmonic_minor", "和声小调"],
  ["melodic_minor", "旋律小调"], ["dorian", "多利亚"], ["phrygian", "弗里几亚"], ["lydian", "利底亚"], ["mixolydian", "混合利底亚"],
  ["locrian", "洛克利亚"], ["major_pentatonic", "大调五声"], ["minor_pentatonic", "小调五声"], ["custom", "自定义"]];
// Interval masks relative to the root, bit i = semitone i (same table as the device).
const MASKS = [0xfff, 0xab5, 0x5ad, 0x9ad, 0xaad, 0x6ad, 0x5ab, 0xad5, 0x6b5, 0x56b, 0x295, 0x4a9];
const WINDOW = 4;
const noteName = (midi: number) => NAMES[((Math.round(midi) % 12) + 12) % 12] + (Math.floor(Math.round(midi) / 12) - 1);
const pc = (n: number) => ((n % 12) + 12) % 12;

/** Pulls telemetry increments (~30 Hz) into a rolling four-second history. */
function usePitchHistory(instanceId: string) {
  const points = useRef<PitchTunePoint[]>([]);
  const [latest, setLatest] = useState<PitchTuneTelemetry | null>(null);
  useEffect(() => {
    let active = true, after = 0, busy = false;
    const pull = async () => {
      if (busy) return;
      busy = true;
      try {
        const r = await backend.request<PitchTuneTelemetry>("plugin.telemetry", { instanceId, afterSequence: after });
        if (!active || !r.ok || !r.result) return;
        const t = r.result;
        if (t.truncated) points.current = [];
        if (t.history?.length) {
          points.current.push(...t.history);
          const end = points.current[points.current.length - 1].sequence;
          const keep = points.current.findIndex((p) => p.sequence >= end - WINDOW * 100 - 20);
          if (keep > 0) points.current.splice(0, keep);
        }
        after = t.nextSequence ?? after;
        setLatest(t);
      } finally { busy = false; }
    };
    void pull();
    const id = setInterval(() => void pull(), 33);
    return () => { active = false; clearInterval(id); };
  }, [instanceId]);
  return { points, latest };
}

export function PitchTunePanel({ ctx, params }: { ctx: DeviceContext; params: Param[] }) {
  const p = paramMap(params);
  const { points, latest } = usePitchHistory(ctx.plugin.id);
  const source = Math.round(valueOf(p("scaleSource")));
  const root = Math.round(valueOf(p("root")));
  const scale = Math.round(valueOf(p("scale")));
  const custom = scale === SCALES.length - 1;
  const bypassed = Array.from({ length: 12 }, (_, i) => isOn(p(`bypass.${i}`)));
  // Fixed scales are known locally (instant feedback); other sources come from the device.
  const local = custom ? Array.from({ length: 12 }, (_, i) => i).filter((i) => isOn(p(`custom.${i}`)))
    : Array.from({ length: 12 }, (_, i) => i).filter((i) => MASKS[scale] & (1 << i)).map((i) => pc(i + root));
  const targets = new Set(source === 0 ? local.filter((i) => !bypassed[i]) : (latest?.activeNotes ?? []).map(pc));
  const scaleSet = new Set(source === 0 ? local : [...targets, ...bypassed.flatMap((b, i) => b ? [i] : [])]);

  // vertical window follows the singer, smoothly
  const centre = useRef(64);
  const canvas = useCanvas((g, w, h) => {
    const list = points.current;
    const voiced = list.filter((q) => q.inputMidi !== null).slice(-80);
    if (voiced.length) {
      const mid = voiced.reduce((s, q) => s + q.inputMidi!, 0) / voiced.length;
      centre.current += (mid - centre.current) * .08;
    }
    const span = 15, lo = centre.current - span / 2, left = 34;
    const y = (m: number) => h - (m - lo) / span * h;
    const band = h / span;
    for (let n = Math.floor(lo); n <= Math.ceil(lo + span); n++) {
      const yy = y(n);
      if (targets.has(pc(n))) { g.fillStyle = token("--dev-curve-fill"); g.fillRect(left, yy - band / 2, w - left, band); }
      g.strokeStyle = token(pc(n) === 0 ? "--dev-grid-strong" : "--dev-grid"); g.lineWidth = 1;
      g.beginPath(); g.moveTo(left, Math.round(yy) + .5); g.lineTo(w, Math.round(yy) + .5); g.stroke();
      g.font = FONT_AXIS; g.fillStyle = token(targets.has(pc(n)) ? "--text-2" : "--dev-axis");
      if (band >= 9 || pc(n) === 0) g.fillText(noteName(n), 4, yy + 3);
    }
    if (!list.length) return;
    // 10 ms per point by sequence: transport loops make the seconds jump back
    const end = list[list.length - 1].sequence;
    const x = (seq: number) => left + (1 - (end - seq) * .01 / WINDOW) * (w - left);
    const trace = (value: (q: PitchTunePoint) => number | null, color: string, width: number, alpha = 1) => {
      g.strokeStyle = color; g.lineWidth = width; g.globalAlpha = alpha; g.lineJoin = "round";
      g.beginPath(); let pen = false, prev: PitchTunePoint | null = null;
      for (const q of list) {
        if (end - q.sequence > WINDOW * 100) { prev = q; continue; }
        const v = value(q);
        if (v === null || !prev || q.sequence - prev.sequence > 2 || Math.abs(q.seconds - prev.seconds) > .05) pen = false;
        prev = q;
        if (v === null) continue;
        if (pen) g.lineTo(x(q.sequence), y(v)); else { g.moveTo(x(q.sequence), y(v)); pen = true; }
      }
      g.stroke(); g.globalAlpha = 1;
    };
    trace((q) => q.inputMidi, token("--text-2"), 1.2, .7);
    trace((q) => q.inputMidi === null ? null : q.inputMidi + q.correctionCents / 100, token("--dev-curve"), 2);
  }, { signature: () => [points.current.length, points.current[points.current.length - 1]?.sequence, centre.current.toFixed(2), [...targets].join()] });

  const now = latest && latest.inputMidi !== null ? latest : null;
  const out = now ? now.inputMidi! + now.correctionCents / 100 : null;
  const off = now && now.targetMidi !== null ? Math.round((now.inputMidi! - now.targetMidi) * 100) : null;
  const latency = latest?.latencySamples ? `${(latest.latencySamples / (latest.sampleRate || 48000) * 1000).toFixed(0)} ms` : "";

  const keyClick = (i: number, alt: boolean) => {
    const id = custom && source === 0 && !alt ? `custom.${i}` : `bypass.${i}`;
    const param = p(id);
    if (param) void ctx.set(param, isOn(param) ? 0 : 1);
  };
  const choose = (id: string, value: number) => { const param = p(id); if (param) void ctx.set(param, normalize(param, value)); };

  return <div className="dev-body stack ptune">
    <div className="ptune-top">
      <div className="dev-display ptune-graph" aria-label="实时音高：灰线是原声，彩线是修正后">
        <canvas ref={canvas} />
        <span className="dev-hint">灰线原声 · 彩线修正后 · 色带是可修正到的音{latency && ` · 延迟 ${latency}`}</span>
      </div>
      <div className="ptune-now" aria-live="off">
        <span className="ptune-note">{out === null ? "—" : noteName(latest!.targetMidi ?? out)}</span>
        <div className="ptune-cents" aria-label="原声偏离目标的音分">
          <i className="ptune-cents-zero" />
          {off !== null && <b style={{ left: `${50 + Math.max(-50, Math.min(50, off))}%` }} className={Math.abs(off) <= 10 ? "ok" : ""} />}
          <span>−50</span><span>0</span><span>+50</span>
        </div>
        <small>{off === null ? (latest?.inputMidi === null ? "没有检测到音高" : "—") : `原声偏 ${off > 0 ? "+" : ""}${off} 音分`}</small>
        {now && <small>修正 {now.correctionCents > 0 ? "+" : ""}{Math.round(now.correctionCents)} 音分</small>}
      </div>
    </div>

    <div className="ptune-scale">
      <div className="ptune-keys" role="group" aria-label="目标音">
        {Array.from({ length: 12 }, (_, i) => {
          const inScale = scaleSet.has(i), byp = bypassed[i], live = now && latest!.targetMidi !== null && pc(Math.round(latest!.targetMidi)) === i;
          const white = [0, 2, 4, 5, 7, 9, 11].indexOf(i);
          const pos = BLACK.has(i) ? { left: ([0, 2, 4, 5, 7, 9, 11].indexOf(i - 1) + 1) * 31 - 11 } : { left: white * 31 };
          return <button type="button" key={i} style={pos} className={"ptune-key" + (BLACK.has(i) ? " black" : "") + (inScale ? " in" : "") + (byp ? " byp" : "") + (live ? " live" : "")}
            aria-pressed={inScale && !byp} title={`${NAMES[i]}${byp ? "：已排除，唱到这个音时不修正" : inScale ? "：会修正到这个音" : "：不在音阶里"}\n${custom && source === 0 ? "点击加入或移出音阶 · Alt+点击排除" : "点击排除 / 恢复这个音"}`}
            onClick={(e) => keyClick(i, e.altKey)}>{NAMES[i]}</button>;
        })}
      </div>
      <span className="ptune-scale-hint">{source === 0 && custom ? "点键加入或移出音阶，Alt+点击排除" : "点键排除某个音：唱到它时保持原样"}</span>
    </div>

    <div className="dev-controls ptune-controls">
      <Group title="目标音来源" className="ptune-src">
        <Segmented ctx={ctx} param={p("scaleSource")} labels={["固定音阶", "跟随调号", "跟随和弦", "MIDI 轨"]} />
        {source === 0 && <div className="dev-row ptune-row">
          <Select className="input" aria-label="根音" value={root} onChange={(e) => choose("root", Number(e.target.value))}>
            {NAMES.map((n, i) => <option key={n} value={i}>{n}</option>)}
          </Select>
          <Select className="input" aria-label="音阶" value={scale} onChange={(e) => choose("scale", Number(e.target.value))}>
            {SCALES.map(([id, label], i) => <option key={id} value={i}>{label}</option>)}
          </Select>
        </div>}
        {source === 1 && <span className="ptune-note-line">用和弦轨上的调号；没有调号时按固定音阶</span>}
        {source === 2 && <div className="dev-row ptune-row"><Toggle ctx={ctx} param={p("chordScale")} label="加入调内音" />
          <span className="ptune-note-line">只修到当前和弦的音{isOn(p("chordScale")) ? "和调内音" : ""}</span></div>}
        {source === 3 && <MidiSource instanceId={ctx.plugin.id} />}
      </Group>
      <Group title="修正">
        <div className="dev-row">
          <DeviceKnob ctx={ctx} param={p("retuneMs")} label="速度" size="l" />
          <DeviceKnob ctx={ctx} param={p("humanize")} label="长音放松" />
          <DeviceKnob ctx={ctx} param={p("flexCents")} label="容差" />
        </div>
      </Group>
      <Group title="表情">
        <div className="dev-row">
          <DeviceKnob ctx={ctx} param={p("vibrato")} label="颤音" />
          <DeviceKnob ctx={ctx} param={p("transpose")} label="移调" bipolar />
          <DeviceKnob ctx={ctx} param={p("detune")} label="微调" bipolar size="s" />
        </div>
      </Group>
      <Group title="共振峰">
        <div className="dev-row"><Toggle ctx={ctx} param={p("formant")} label="保持" />
          <DeviceKnob ctx={ctx} param={p("formantShift")} label="移动" bipolar size="s" /></div>
      </Group>
      <Group title="输入" className="ptune-input">
        <Segmented ctx={ctx} param={p("range")} labels={["女高", "女低", "男高", "男低", "乐器", "自定"]} ariaLabel="输入音域" />
        <div className="dev-row">
          <Segmented ctx={ctx} param={p("latencyMode")} labels={["低延迟", "高质量"]} ariaLabel="延迟模式" />
          <DeviceKnob ctx={ctx} param={p("mix")} label="干湿" size="s" />
          <DeviceKnob ctx={ctx} param={p("a4")} label="A4" size="s" />
        </div>
        {Math.round(valueOf(p("range"))) === 5 && <div className="dev-row">
          <DeviceKnob ctx={ctx} param={p("rangeMinHz")} label="下限" size="s" />
          <DeviceKnob ctx={ctx} param={p("rangeMaxHz")} label="上限" size="s" />
        </div>}
      </Group>
    </div>
  </div>;
}

function MidiSource({ instanceId }: { instanceId: string }) {
  const tracks = useStore((s) => s.session?.tracks ?? []) as Track[];
  const [trackId, setTrackId] = useState<string | null>(null);
  useEffect(() => {
    void backend.request<{ trackId: string | null }>("plugin.pitch_tune_get", { instanceId }).then((r) => r.ok && setTrackId(r.result?.trackId ?? null));
  }, [instanceId]);
  const midi = tracks.filter((t) => t.clips.some((c) => c.type === "midi"));
  const pick = async (id: string | null) => {
    setTrackId(id);
    await cmd("plugin.pitch_tune_set_midi_source", { instanceId, trackId: id });
  };
  return <div className="dev-row ptune-row">
    <Select className="input" aria-label="跟随的 MIDI 轨" value={trackId ?? ""} onChange={(e) => void pick(e.target.value || null)}>
      <option value="">选一条 MIDI 轨…</option>
      {midi.map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
    </Select>
    <span className="ptune-note-line">{trackId ? "唱到哪个音由这条轨上正在响的音决定" : "还没有选轨"}</span>
  </div>;
}
