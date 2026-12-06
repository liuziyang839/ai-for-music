import { useEffect, useState } from "react";
import type { DrumPad, DrumPattern, Session, Track } from "../bridge/types";
import { noteName } from "../lib/music";
import { addPlugin } from "../plugins";
import { backend, cmd, findSceneCell, useStore } from "../store";
import * as I from "./Icons";
import { Group, ValueKnob } from "./device/kit";
import { auditionDrum, DRUM_NAMES, drumName, laneColor, PatternEditor } from "./DrumSteps";
import "./drums.css";
import { Select } from "./Select";
import { KitFromLibrary, PadCandidates, stepPad, WheelButton } from "./DrumLibrary";
import { drumMapKey, GM_KIT, useDrumMap } from "../lib/drumMap";

const PAD_NAMES = DRUM_NAMES;
const padName = drumName;
const newDrumTrack = () => addPlugin({ builtin: "drum_rack", instrument: true, name: "鼓组采样器" }, null);

export function Drums() {
  const session = useStore((s) => s.session);
  const selectedTrack = useStore((s) => s.selectedTrackId);
  const selectedClips = useStore((s) => s.selectedClipIds);
  const editorClip = useStore((s) => s.editClipId);
  const preferred = useStore((s) => s.drumPatternId);
  const playing = useStore((s) => s.transport.playing);
  const tab = useStore((s) => s.drumTab);
  const setTab = (drumTab: typeof tab) => useStore.setState({ drumTab });
  const [busy, setBusy] = useState(false);
  const [loaded, setLoaded] = useState<{ value: DrumPattern; revision: number; project: string }>();
  const [loadError, setLoadError] = useState("");
  const available = session?.tracks.filter((t) => t.kind === "instrument" && !t.frozen) ?? [];
  const track = available.find((t) => t.id === selectedTrack) ?? available.find((t) => t.drumRack) ?? available[0];
  const selected = selectedClips.length === 1 ? track?.clips.find((clip) => clip.id === selectedClips[0]) : undefined;
  const cell = selectedClips.length === 0 ? findSceneCell(session, editorClip) : undefined;
  const reference = selected ?? (cell?.trackId === track?.id ? cell?.clip : undefined);
  const referenceId = reference?.drumPatternId;
  const patterns = session?.drumPatterns ?? [];
  const patternId = patterns.find((p) => p.id === (preferred ?? referenceId))?.id ?? patterns[0]?.id;
  const revision = session?.revision;
  const project = session?.projectPath ?? "";
  const locked = !!session?.recording || busy;
  const padLocked = locked || playing;
  const drumMap = useDrumMap(track);
  const mapKey = drumMapKey(track);

  useEffect(() => {
    if (!patternId) return;
    let live = true;
    setLoadError("");
    void backend.request<DrumPattern>("drum.pattern_get", { patternId }).then((response) => {
      if (!live) return;
      if (response.ok && response.result) setLoaded({ value: response.result, revision: response.revision, project });
      else setLoadError(response.error ?? "无法读取节奏");
    }).catch(() => { if (live) setLoadError("无法读取节奏"); });
    return () => { live = false; };
  }, [patternId, project, revision]);

  if (!session) return null;
  const current = loaded && loaded.value.id === patternId && loaded.project === project ? loaded : undefined;
  const pattern = current?.value;
  const ready = !!current && current.revision === revision && !locked;
  const choose = (id: string | null) => useStore.setState({ drumPatternId: id });
  const create = async () => {
    // every drum the target instrument plays (its pads, the drum synth's drums, a drum kit's keys; else a GM kit)
    const lanes = (drumMap?.entries.map((entry) => entry.note) ?? GM_KIT).slice(0, 32).map((note) => ({ note, steps: [] }));
    setBusy(true);
    const made = await cmd<DrumPattern>("drum.pattern_save", { name: `节奏 ${patterns.length + 1}`, lanes }, revision);
    setBusy(false);
    if (made) { choose(made.id); setTab("patterns"); }
  };
  const clone = async (forClip: boolean) => {
    if (!ready || !pattern) return;
    setBusy(true);
    const name = pattern.name.slice(0, 90) + " · 变奏";
    const made = await cmd<DrumPattern>("drum.pattern_clone",
      { patternId: pattern.id, name, ...(forClip && reference ? { clipId: reference.id } : {}) }, revision);
    setBusy(false);
    if (made) choose(made.id);
  };
  const remove = async () => {
    if (!ready || !pattern || pattern.references) return;
    if (await cmd("drum.pattern_remove", { patternId: pattern.id }, revision)) choose(null);
  };
  return <div className="drums">
    <div className="drum-bar">
      {cell && <button className="btn small" onClick={() => useStore.setState({ dock: "scenes" })}>返回场景</button>}
      <div className="dev-seg" role="group" aria-label="鼓组页面">
        <button aria-pressed={tab === "patterns"} onClick={() => setTab("patterns")}>节奏</button>
        <button aria-pressed={tab === "pads"} onClick={() => setTab("pads")}>鼓垫</button>
      </div>
      <Select className="input" aria-label="目标乐器轨" value={track?.id ?? ""} onChange={(e) => useStore.getState().selectTrack(e.target.value)}>
        <option value="" disabled>选择乐器轨</option>
        {available.map((t) => <option value={t.id} key={t.id}>{t.name}</option>)}
      </Select>
      {tab === "patterns" && <>
        <span className="drum-bar-sep" />
        <Select className="input" aria-label="共享节奏" value={patternId ?? ""} onChange={(e) => choose(e.target.value)}>
          <option value="" disabled>选择节奏</option>
          {patterns.map((p) => <option value={p.id} key={p.id}>{p.name} · {p.references} 处</option>)}
        </Select>
        <button className="btn primary small" disabled={locked} onClick={create}><I.Plus size={12} />新建节奏</button>
        <button className="btn small" disabled={!ready} onClick={() => clone(false)}>复制到库</button>
        {referenceId === patternId && referenceId && <button className="btn small" disabled={!ready} onClick={() => clone(true)}>仅此片段另存</button>}
        {pattern?.references === 0 && <button className="btn flat small" disabled={!ready} onClick={remove}>删除未用节奏</button>}
      </>}
      <span className="drum-bar-fill" />
      {tab === "pads" && selected?.type === "midi" && <button className="btn small"
        onClick={() => useStore.setState({ dock: "editor", editClipId: selected.id })}><I.Piano size={12} />编辑 MIDI</button>}
      {tab === "pads" && <KitFromLibrary trackId={track?.id} disabled={padLocked} />}
      <button className="btn small" disabled={locked} onClick={async () => { await newDrumTrack(); setTab("pads"); }}>
        <I.Plus size={12} />新建鼓轨
      </button>
      <button className="btn small" disabled={locked} onClick={() => addPlugin({ builtin: "afm_drum_machine", instrument: true, name: "鼓机" }, null)}>合成鼓机</button>
    </div>
    {tab === "pads" ? track?.drumRack ? <PadEditor key={track.id} track={track} session={session} locked={padLocked} />
      : <div className="drum-empty"><strong>这条轨道没有鼓组采样器</strong><span>点上方「从采样库组鼓」自动装一套鼓，或点「新建鼓轨」后在鼓垫上逐个加载采样。</span></div>
      : current ? <PatternEditor key={project + current.value.id} pattern={current.value} revision={current.revision}
        track={track} reference={reference} session={session} locked={!ready} choose={choose} drumMap={drumMap} drumMapKey={mapKey} />
        : <div className="drum-empty">{loadError ? <strong>{loadError}</strong> : patternId ? <span>正在读取节奏…</span> : <>
          <strong>还没有节奏</strong><span>点「新建节奏」，在格子上点亮鼓点。节奏可以摆到编曲或场景中，由鼓组采样器或任何 MIDI 鼓音源演奏。</span></>}</div>}
  </div>;
}

const bankName = (first: number) => noteName(first);
/** Pads laid out like a hardware 4×4 grid: lowest note bottom-left. */
const PAD_ORDER = [12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3];

function PadEditor({ track, session, locked }: { track: Track; session: Session; locked: boolean }) {
  const pads = track.drumRack?.pads ?? [];
  const first = pads.find((pad) => !pad.missing)?.note ?? 36;
  const [bank, setBank] = useState(() => Math.floor(first / 16) * 16);
  const [note, setNote] = useState(first);
  const [busy, setBusy] = useState(false);
  const selected = pads.find((pad) => pad.note === note);
  const disabled = locked || busy;
  const load = async () => {
    const path = await backend.dialog("import_audio", "选择鼓垫采样");
    if (!path) return;
    if (useStore.getState().session?.projectPath !== session.projectPath) return;
    setBusy(true);
    await cmd("drum.pad_set", { trackId: track.id, note, path, ...(selected ? {} : { name: PAD_NAMES[note] ?? path.split(/[\\/]/).pop() }) }, session.revision);
    setBusy(false);
  };
  const usedBanks = new Set(pads.map((pad) => Math.floor(pad.note / 16) * 16));
  return <div className="drum-pads-view">
    <div className="drum-pad-side">
      <div className="dev-seg drum-banks" role="group" aria-label="音区">
        {Array.from({ length: 8 }, (_, i) => i * 16).map((start) => <button key={start} aria-pressed={bank === start}
          className={usedBanks.has(start) ? "used" : undefined} title={`音区 ${start}–${start + 15}`}
          onClick={() => { setBank(start); setNote(start); }}>{bankName(start)}</button>)}
      </div>
      <div className="drum-pads">
        {PAD_ORDER.map((offset) => {
          const pitch = bank + offset;
          const pad = pads.find((item) => item.note === pitch);
          const state = pad?.missing ? " missing" : pad?.muted ? " muted" : pad ? " loaded" : "";
          return <WheelButton type="button" key={pitch} onStep={(dir) => { if (pad && !locked) { setNote(pitch); void stepPad(track.id, pitch, pad.libraryPath, dir); } }}
            className={"drum-pad" + (pitch === note ? " selected" : "") + state}
            aria-pressed={pitch === note} title={pad?.file ? pad.file + " · 点击试听 · 滚轮换同类采样" : "空鼓垫：选中后加载采样"} style={{ ["--lane" as string]: laneColor(pitch, padName(pitch, track)) }}
            onClick={() => { setNote(pitch); if (pad && !pad.missing && !pad.muted) auditionDrum(track, pitch); }}>
            <strong>{padName(pitch, track)}</strong>
            <span>{noteName(pitch)} · {pitch}</span>
            <small>{pad?.missing ? "采样缺失" : pad?.muted ? "静音" : pad ? `${pad.seconds.toFixed(2)} 秒` : "空"}</small>
          </WheelButton>;
        })}
      </div>
    </div>
    <div className="drum-pad-detail">
      <div className="drum-pad-head">
        <div className="drum-pad-title"><strong>{padName(note, track)}</strong><span>{noteName(note)} · MIDI {note}</span></div>
        <span className="drum-bar-fill" />
        <button className="btn small" disabled={!selected || selected.missing || selected.muted} onClick={() => auditionDrum(track, note)}><I.Play size={12} />试听</button>
        {selected && <PadCandidates trackId={track.id} note={note} current={selected.libraryPath} disabled={disabled} />}
        <button className="btn primary small" disabled={disabled} onClick={load}>{selected ? "从文件替换…" : "加载采样"}</button>
        {selected && <button className="btn flat small" disabled={disabled} onClick={() =>
          cmd("drum.pad_remove", { trackId: track.id, note }, session.revision)}>清空鼓垫</button>}
      </div>
      {selected ? <PadFields key={note + ":" + session.revision} pad={selected} disabled={disabled}
        save={(fields) => cmd("drum.pad_set", { trackId: track.id, note, ...fields }, session.revision)} />
        : <div className="drum-pad-empty">这个鼓垫还没有采样。点「加载采样」选择音频文件。</div>}
    </div>
  </div>;
}

function PadFields({ pad, disabled, save }: { pad: DrumPad; disabled: boolean; save: (p: Record<string, unknown>) => Promise<unknown> }) {
  const [name, setName] = useState(pad.name);
  const commitName = () => { const next = name.trim(); if (next && next !== pad.name) void save({ name: next }); else setName(pad.name); };
  const length = Math.max(pad.seconds, .001);
  return <div className="drum-pad-fields">
    <div className="drum-pad-file" title={pad.file}>
      <input className="input drum-name" aria-label="鼓垫名称" value={name} maxLength={100} disabled={disabled}
        onChange={(e) => setName(e.target.value)} onBlur={commitName} onKeyDown={(e) => { if (e.key === "Enter") e.currentTarget.blur(); }} />
      <span className={pad.missing ? "missing" : undefined}>{pad.missing ? "采样缺失：" : ""}{pad.file.split(/[\\/]/).pop()}</span>
    </div>
    <div className="drum-knobs">
      <Group title="音量">
        <div className="dev-row">
          <ValueKnob label="增益" value={pad.gainDb} min={-60} max={12} defaultValue={0} disabled={disabled}
            format={(v) => `${v > 0 ? "+" : ""}${v.toFixed(1)} dB`} onCommit={(gainDb) => save({ gainDb: Math.round(gainDb * 10) / 10 })} />
          <ValueKnob label="声像" value={pad.pan} min={-1} max={1} bipolar defaultValue={0} disabled={disabled}
            format={(v) => Math.abs(v) < .005 ? "居中" : `${v < 0 ? "左" : "右"} ${Math.round(Math.abs(v) * 100)}`} onCommit={(pan) => save({ pan: Math.round(pan * 100) / 100 })} />
        </div>
      </Group>
      <Group title="音高与区段">
        <div className="dev-row">
          <ValueKnob label="移调" value={pad.tune} min={-24} max={24} bipolar defaultValue={0} disabled={disabled}
            format={(v) => `${v > 0 ? "+" : ""}${v.toFixed(1)} st`} onCommit={(tune) => save({ tune: Math.round(tune * 10) / 10 })} />
          {!pad.missing && <>
            <ValueKnob label="起点" value={pad.startSeconds} min={0} max={length} defaultValue={0} disabled={disabled}
              format={(v) => `${v.toFixed(3)} s`} onCommit={(startSeconds) => save({ startSeconds: Math.min(startSeconds, pad.endSeconds) })} />
            <ValueKnob label="终点" value={pad.endSeconds} min={0} max={length} defaultValue={pad.seconds} disabled={disabled}
              format={(v) => `${v.toFixed(3)} s`} onCommit={(endSeconds) => save({ endSeconds: Math.max(endSeconds, pad.startSeconds) })} />
          </>}
        </div>
      </Group>
      <Group title="播放">
        <div className="dev-col">
          <Select className="input drum-choke" aria-label="互斥组" title="同组鼓垫相互截断，例如闭镲截断开镲" value={pad.choke} disabled={disabled}
            onChange={(e) => void save({ choke: Number(e.target.value) })}>
            <option value={0}>互斥组：关闭</option>
            {Array.from({ length: 16 }, (_, i) => i + 1).map((group) => <option key={group} value={group}>互斥组 {group}</option>)}
          </Select>
          <div className="dev-row">
            <button type="button" className="dev-toggle" aria-pressed={pad.gated} disabled={disabled} title="开启后，MIDI 音符结束时截断采样"
              onClick={() => void save({ gated: !pad.gated })}>跟随音符时值</button>
            <button type="button" className="dev-toggle warn" aria-pressed={pad.muted} disabled={disabled}
              onClick={() => void save({ muted: !pad.muted })}>静音</button>
          </div>
        </div>
      </Group>
    </div>
  </div>;
}
