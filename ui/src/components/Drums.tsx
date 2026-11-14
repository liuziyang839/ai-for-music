import { useEffect, useState, type FormEvent } from "react";
import type { Clip, DrumLane, DrumPad, DrumPattern, DrumStep, Session, Track } from "../bridge/types";
import { noteName, snapBeat } from "../lib/music";
import { addPlugin } from "../plugins";
import { arrangerApi, backend, cmd, findSceneCell, openDrums, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { Group, ValueKnob } from "./device/kit";
import "./drums.css";

const PAD_NAMES: Record<number, string> = { 35: "底鼓 2", 36: "底鼓", 37: "鼓边", 38: "军鼓", 39: "拍手", 40: "电子军鼓",
  41: "低通鼓", 42: "闭镲", 43: "落地通鼓", 44: "脚踏镲", 45: "中通鼓", 46: "开镲", 47: "中高通鼓", 48: "高通鼓",
  49: "碎音镲", 51: "叮叮镲" };
const GRIDS: [number, string][] = [[1, "1/4"], [0.5, "1/8"], [1 / 3, "八分三连音"], [0.25, "1/16"], [1 / 6, "十六分三连音"], [0.125, "1/32"]];
const STEPS_PER_PAGE = 16;
const padName = (note: number, track?: Track) =>
  track?.drumRack?.pads.find((pad) => pad.note === note)?.name ?? PAD_NAMES[note] ?? noteName(note);
const defaultHit = (index: number): DrumStep => ({ index, velocity: 100, repeats: 1, offset: 0, gate: 0.8 });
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
  const locked = playing || !!session?.recording || busy;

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
    const mapped = track?.drumRack?.pads.map((pad) => pad.note) ?? [];
    const lanes = (mapped.length ? mapped : [36, 38, 42, 46]).map((note) => ({ note, steps: [] }));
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
      <select className="input" aria-label="目标乐器轨" value={track?.id ?? ""} onChange={(e) => useStore.getState().selectTrack(e.target.value)}>
        <option value="" disabled>选择乐器轨</option>
        {available.map((t) => <option value={t.id} key={t.id}>{t.name}</option>)}
      </select>
      {tab === "patterns" && <>
        <span className="drum-bar-sep" />
        <select className="input" aria-label="共享节奏" value={patternId ?? ""} onChange={(e) => choose(e.target.value)}>
          <option value="" disabled>选择节奏</option>
          {patterns.map((p) => <option value={p.id} key={p.id}>{p.name} · {p.references} 处</option>)}
        </select>
        <button className="btn primary small" disabled={locked} onClick={create}><I.Plus size={12} />新建节奏</button>
        <button className="btn small" disabled={!ready} onClick={() => clone(false)}>复制到库</button>
        {referenceId === patternId && referenceId && <button className="btn small" disabled={!ready} onClick={() => clone(true)}>仅此片段另存</button>}
        {pattern?.references === 0 && <button className="btn flat small" disabled={!ready} onClick={remove}>删除未用节奏</button>}
      </>}
      <span className="drum-bar-fill" />
      {playing && <span className="drum-lock" role="status">停止播放后编辑</span>}
      {tab === "pads" && selected?.type === "midi" && <button className="btn small"
        onClick={() => useStore.setState({ dock: "editor", editClipId: selected.id })}><I.Piano size={12} />编辑 MIDI</button>}
      <button className="btn small" disabled={locked} onClick={async () => { await newDrumTrack(); setTab("pads"); }}>
        <I.Plus size={12} />新建鼓轨
      </button>
      <button className="btn small" disabled={locked} onClick={() => addPlugin({ builtin: "afm_drum_machine", instrument: true, name: "鼓机" }, null)}>合成鼓机</button>
    </div>
    {tab === "pads" ? track?.drumRack ? <PadEditor key={track.id} track={track} session={session} locked={locked} />
      : <div className="drum-empty"><strong>这条轨道没有鼓组采样器</strong><span>点右上角「新建鼓轨」，然后在鼓垫上加载采样。也可以从左侧浏览器拖入鼓组采样器。</span></div>
      : current ? <PatternEditor key={project + current.value.id} pattern={current.value} revision={current.revision}
        track={track} reference={reference} session={session} locked={!ready} choose={choose} />
        : <div className="drum-empty">{loadError ? <strong>{loadError}</strong> : patternId ? <span>正在读取节奏…</span> : <>
          <strong>还没有节奏</strong><span>点「新建节奏」，在格子上点亮鼓点。节奏可以摆到编曲或场景中，由鼓组采样器或任何 MIDI 鼓音源演奏。</span></>}</div>}
  </div>;
}

const PERCENT = (value: number) => `${Math.round(value)}%`;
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
  const audition = (pitch: number) => cmd("drum.pad_audition", { trackId: track.id, note: pitch, velocity: 110 });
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
          return <button type="button" key={pitch} className={"drum-pad" + (pitch === note ? " selected" : "") + state}
            aria-pressed={pitch === note} title={(pad?.file || "空鼓垫：选中后加载采样") + " · 双击试听"} onClick={() => setNote(pitch)}
            onDoubleClick={() => { if (!disabled && pad && !pad.missing && !pad.muted) void audition(pitch); }}>
            <strong>{padName(pitch, track)}</strong>
            <span>{noteName(pitch)} · {pitch}</span>
            <small>{pad?.missing ? "采样缺失" : pad?.muted ? "静音" : pad ? `${pad.seconds.toFixed(2)} 秒` : "空"}</small>
          </button>;
        })}
      </div>
    </div>
    <div className="drum-pad-detail">
      <div className="drum-pad-head">
        <div className="drum-pad-title"><strong>{padName(note, track)}</strong><span>{noteName(note)} · MIDI {note}</span></div>
        <span className="drum-bar-fill" />
        <button className="btn small" disabled={disabled || !selected || selected.missing || selected.muted} onClick={() => audition(note)}><I.Play size={12} />试听</button>
        <button className="btn primary small" disabled={disabled} onClick={load}>{selected ? "替换采样" : "加载采样"}</button>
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
          <select className="input drum-choke" aria-label="互斥组" title="同组鼓垫相互截断，例如闭镲截断开镲" value={pad.choke} disabled={disabled}
            onChange={(e) => void save({ choke: Number(e.target.value) })}>
            <option value={0}>互斥组：关闭</option>
            {Array.from({ length: 16 }, (_, i) => i + 1).map((group) => <option key={group} value={group}>互斥组 {group}</option>)}
          </select>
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

function PatternEditor({ pattern, revision, track, reference, session, locked, choose }: {
  pattern: DrumPattern; revision: number; track?: Track; reference?: Clip; session: Session; locked: boolean; choose: (id: string) => void;
}) {
  const [page, setPage] = useState(0);
  const [cursor, setCursor] = useState<{ note: number; index: number }>();
  const [busy, setBusy] = useState(false);
  const [start, setStart] = useState("");
  const [sceneId, setSceneId] = useState("");
  const [linked, setLinked] = useState(true);
  const disabled = locked || busy;
  const pages = Math.ceil(pattern.stepCount / STEPS_PER_PAGE);
  const shown = Math.min(page, pages - 1);
  const first = shown * STEPS_PER_PAGE;
  const steps = Array.from({ length: Math.min(STEPS_PER_PAGE, pattern.stepCount - first) }, (_, i) => first + i);
  const lane = pattern.lanes.find((row) => row.note === cursor?.note);
  const hit = lane?.steps.find((step) => step.index === cursor?.index);
  const ownReference = reference?.drumPatternId === pattern.id;
  const stepsPerBeat = Math.max(1, Math.round(1 / pattern.stepBeats));
  const grid = GRIDS.find(([value]) => Math.abs(value - pattern.stepBeats) < 1e-9)?.[1] ?? `${pattern.stepBeats.toFixed(3)} 拍`;
  const update = async (fields: Record<string, unknown>) => {
    if (disabled) return;
    setBusy(true);
    await cmd("drum.pattern_save", { patternId: pattern.id, ...fields }, revision);
    setBusy(false);
  };
  const updateLane = (replacement: DrumLane | null, note: number) => update({
    lanes: replacement ? pattern.lanes.map((row) => row.note === note ? replacement : row) : pattern.lanes.filter((row) => row.note !== note),
  });
  const updateHit = (row: DrumLane, step: DrumStep | null, index: number) => updateLane({
    ...row, steps: [...row.steps.filter((cell) => cell.index !== index), ...(step ? [step] : [])],
  }, row.note);
  const place = async (event: FormEvent) => {
    event.preventDefault();
    if (disabled || !track) return;
    const startBeat = start === "" ? Math.max(0, snapBeat(transportRef.current.positionBeats, useStore.getState().snap, session)) : Number(start);
    setBusy(true);
    const made = await cmd<{ clipId: string }>("drum.pattern_place", {
      trackId: track.id, patternId: pattern.id, linked, ...(sceneId ? { sceneId } : { startBeat }),
    }, revision);
    setBusy(false);
    if (made) {
      if (sceneId) useStore.setState({ dock: "scenes", editClipId: made.clipId, selectedClipIds: [] });
      else {
        const inserted = useStore.getState().session?.tracks.find((t) => t.id === track.id)?.clips.find((clip) => clip.id === made.clipId);
        if (inserted) openDrums(track.id, inserted);
        choose(pattern.id);
        arrangerApi.revealBeat?.(startBeat);
      }
    }
  };
  const auditionTrack = track?.drumRack ? track : undefined;
  return <div className="drum-pattern">
    <div className="drum-subbar">
      <PatternFields key={revision} pattern={pattern} disabled={disabled} save={update} />
      <span className="drum-chip" title="节奏长度">{Number(pattern.lengthBeats.toFixed(3))} 拍 · {grid}</span>
      <span className="drum-chip">{pattern.references} 处引用</span>
      {pages > 1 && <div className="dev-seg" role="group" aria-label="步进页">
        {Array.from({ length: pages }, (_, i) => <button key={i} aria-pressed={i === shown} onClick={() => setPage(i)}>
          {i * STEPS_PER_PAGE + 1}–{Math.min(pattern.stepCount, (i + 1) * STEPS_PER_PAGE)}</button>)}
      </div>}
      <span className="drum-bar-fill" />
      {ownReference && <button className="btn small" disabled={disabled} title="保留音符，改为普通 MIDI"
        onClick={() => cmd("drum.pattern_detach", { clipId: reference.id }, revision)}>解除此处引用</button>}
    </div>
    <div className="drum-rack-scroll">
      <div className="drum-rack" style={{ gridTemplateColumns: `minmax(128px, 168px) repeat(${steps.length}, minmax(22px, 1fr))` }}>
        <span className="drum-rack-corner">鼓行</span>
        {steps.map((index) => <span className={"step-number" + (index % stepsPerBeat === 0 ? " beat" : "")} key={index}>{index + 1}</span>)}
        {pattern.lanes.map((row) => {
          const cycle = row.cycle || pattern.stepCount;
          const active = cursor?.note === row.note;
          return <div className="step-row" key={row.note}>
            <div className={"drum-chan" + (active ? " on" : "")}>
              {auditionTrack && <button type="button" className="drum-chan-play" title="试听" aria-label={`试听 ${padName(row.note, track)}`}
                onClick={() => void cmd("drum.pad_audition", { trackId: auditionTrack.id, note: row.note, velocity: 110 })}><I.Play size={9} /></button>}
              <button type="button" className="drum-chan-name" onClick={() => setCursor({ note: row.note, index: 0 })} title={`MIDI ${row.note} · ${cycle} 步循环`}>
                <span>{padName(row.note, track)}</span><small>{row.cycle ? `${row.cycle} 步循环 · ` : ""}{row.note}</small>
              </button>
            </div>
            {steps.map((index) => {
              const local = index % cycle;
              const step = row.steps.find((entry) => entry.index === local);
              const name = `${padName(row.note, track)} 第 ${index + 1} 步`;
              const group = Math.floor(index / stepsPerBeat) % 2;
              const chance = step?.probability ?? 1;
              return <button type="button" key={index}
                className={"drum-cell" + (group ? " alt" : "") + (step ? " on" : "") + (index >= cycle ? " repeated" : "")
                  + (chance < 1 ? " chance" : "") + (active && cursor?.index === local ? " selected" : "")}
                disabled={disabled} aria-label={name} aria-pressed={!!step}
                title={step ? `${name} · 力度 ${step.velocity}${step.repeats > 1 ? ` · ${step.repeats} 连打` : ""}${chance < 1 ? ` · 概率 ${Math.round(chance * 100)}%` : ""} · 右键关闭` : name + " · 点击点亮"}
                onClick={() => { setCursor({ note: row.note, index: local }); if (!step) void updateHit(row, defaultHit(local), local); }}
                onContextMenu={(event) => {
                  event.preventDefault(); setCursor({ note: row.note, index: local });
                  if (step) void updateHit(row, null, local);
                }}>
                {step && <i className="drum-vel" style={{ height: `${Math.max(14, step.velocity / 127 * 100)}%` }} />}
                {step && step.repeats > 1 && <b className="drum-rep">×{step.repeats}</b>}
              </button>;
            })}
          </div>;
        })}
        <div className="step-row">
          <select className="input drum-add-lane" aria-label="添加鼓行" value="" disabled={disabled || pattern.lanes.length >= 32}
            onChange={(e) => { const note = Number(e.target.value); void update({ lanes: [...pattern.lanes, { note, cycle: 0, steps: [] }] }); setCursor({ note, index: 0 }); }}>
            <option value="" disabled>＋ 添加鼓行</option>
            {Array.from({ length: 128 }, (_, note) => note).filter((note) => !pattern.lanes.some((row) => row.note === note))
              .map((note) => <option key={note} value={note}>{padName(note, track)} · {note}</option>)}
          </select>
        </div>
      </div>
    </div>
    <div className="drum-inspector">
      {lane && cursor ? <StepFields key={`${cursor.note}:${cursor.index}:${revision}`} lane={lane} index={cursor.index} hit={hit}
        name={padName(lane.note, track)} count={pattern.stepCount} locked={disabled}
        save={(cycle, step) => updateLane({ ...lane, cycle, steps: [...lane.steps.filter((item) => item.index !== cursor.index), ...(step ? [step] : [])] }, lane.note)}
        remove={() => { setCursor(undefined); void updateLane(null, lane.note); }} />
        : <div className="drum-step-fields"><span className="drum-hint">点击格子点亮鼓点，右键关闭。<br />选中亮格后，在这里调节力度、连打、概率和偏移。</span></div>}
    </div>
    <form className="drum-placement" onSubmit={place}>
      <span className="dev-group-title">放置</span>
      <select className="input" aria-label="去向" value={sceneId} onChange={(e) => setSceneId(e.target.value)}>
        <option value="">编曲时间线</option>
        {(session.scenes ?? []).map((scene) => <option value={scene.id} key={scene.id}>{scene.name}</option>)}
      </select>
      {!sceneId && <label>起点 <input className="input drum-num" type="number" min={0} max={1000000} step="any" placeholder="播放头"
        value={start} onChange={(e) => setStart(e.target.value)} /> 拍</label>}
      <button type="button" className="dev-toggle" aria-pressed={linked} title="开启后，编辑共享节奏会同步更新这里"
        onClick={() => setLinked(!linked)}>引用共享节奏</button>
      <button className="btn primary small" disabled={disabled || !track}>{sceneId ? "放入空场景单元" : "放到时间线"}</button>
    </form>
  </div>;
}

function StepFields({ lane, index, hit, name, count, locked, save, remove }: {
  lane: DrumLane; index: number; hit?: DrumStep; name: string; count: number; locked: boolean;
  save: (cycle: number, step: DrumStep | null) => Promise<void>; remove: () => void;
}) {
  const step = hit ?? defaultHit(index);
  const set = (fields: Partial<DrumStep>) => save(lane.cycle, { ...step, ...fields });
  return <div className="drum-step-fields">
    <div className="drum-step-title"><strong>{name}</strong><span>{hit ? `第 ${index + 1} 步` : "这一步未点亮"}</span>
      <div className="dev-row">
        {hit && <button className="btn flat small" type="button" disabled={locked} onClick={() => save(lane.cycle, null)}>关闭此步</button>}
        <button className="btn flat small" type="button" disabled={locked || lane.steps.length > 0} title="清空这一行的步进后可以移除" onClick={remove}>移除空行</button>
      </div>
    </div>
    <ValueKnob label="行循环" value={lane.cycle} min={0} max={count} defaultValue={0} disabled={locked} title="这一行单独循环的步数，0 表示使用整个节奏长度"
      format={(v) => Math.round(v) === 0 ? "整段" : `${Math.round(v)} 步`} onCommit={(cycle) => save(Math.round(cycle), hit ?? null)} />
    {hit && <>
      <ValueKnob label="力度" value={step.velocity} min={1} max={127} defaultValue={100} disabled={locked} format={(v) => String(Math.round(v))}
        onCommit={(velocity) => set({ velocity: Math.round(velocity) })} />
      <ValueKnob label="连打" value={step.repeats} min={1} max={8} defaultValue={1} disabled={locked} format={(v) => `×${Math.round(v)}`}
        onCommit={(repeats) => set({ repeats: Math.round(repeats) })} />
      <ValueKnob label="概率" value={(step.probability ?? 1) * 100} min={0} max={100} defaultValue={100} disabled={locked} format={PERCENT}
        onCommit={(value) => set({ probability: Math.round(value) / 100 })} />
      <ValueKnob label="偏移" value={step.offset * 100} min={-25} max={25} bipolar defaultValue={0} disabled={locked}
        format={(v) => `${v > 0 ? "+" : ""}${Math.round(v)}%`} onCommit={(offset) => set({ offset: Math.round(offset) / 100 })} />
      <ValueKnob label="发音" value={step.gate * 100} min={10} max={100} defaultValue={80} disabled={locked} format={PERCENT}
        onCommit={(gate) => set({ gate: Math.round(gate) / 100 })} />
    </>}
  </div>;
}

function PatternFields({ pattern, disabled, save }: {
  pattern: DrumPattern; disabled: boolean; save: (p: Record<string, unknown>) => Promise<void>;
}) {
  const [name, setName] = useState(pattern.name);
  const [stepCount, setCount] = useState(String(pattern.stepCount));
  const [seed, setSeed] = useState(String(pattern.seed ?? 0));
  const commitName = () => { const next = name.trim(); if (next && next !== pattern.name) void save({ name: next }); else setName(pattern.name); };
  const commitNumber = (text: string, current: number, min: number, max: number, key: string, reset: (value: string) => void) => {
    const next = Number(text);
    if (text.trim() && Number.isInteger(next) && next >= min && next <= max) { if (next !== current) void save({ [key]: next }); }
    else reset(String(current));
  };
  const enter = (e: React.KeyboardEvent<HTMLInputElement>) => { if (e.key === "Enter") e.currentTarget.blur(); };
  const [swing, setSwing] = useState(String(Math.round(pattern.swing * 1000) / 10));
  return <>
    <input className="input drum-name" aria-label="节奏名称" title="节奏名称" maxLength={100} value={name} disabled={disabled}
      onChange={(e) => setName(e.target.value)} onBlur={commitName} onKeyDown={enter} />
    <label className="drum-field" title="节奏总步数">步数<input className="input drum-num" type="number" min={1} max={128} step={1} value={stepCount} disabled={disabled}
      onChange={(e) => setCount(e.target.value)} onBlur={() => commitNumber(stepCount, pattern.stepCount, 1, 128, "stepCount", setCount)} onKeyDown={enter} /></label>
    <label className="drum-field" title="每一步的时值">分辨率<select className="input" value={pattern.stepBeats} disabled={disabled} onChange={(e) => void save({ stepBeats: Number(e.target.value) })}>
      {!GRIDS.some(([value]) => value === pattern.stepBeats) && <option value={pattern.stepBeats}>{pattern.stepBeats.toFixed(4)} 拍</option>}
      {GRIDS.map(([value, label]) => <option key={value} value={value}>{label}</option>)}
    </select></label>
    <label className="drum-field" title="延后每对步进的第二格，百分比相对一步长度，0–40">摇摆<input className="input drum-num" type="number" min={0} max={40} step="any" value={swing} disabled={disabled}
      onChange={(e) => setSwing(e.target.value)} onKeyDown={enter} onBlur={() => {
        const next = Number(swing);
        if (swing.trim() && next >= 0 && next <= 40) { if (Math.abs(next / 100 - pattern.swing) > 1e-9) void save({ swing: next / 100 }); }
        else setSwing(String(Math.round(pattern.swing * 1000) / 10));
      }} />%</label>
    <label className="drum-field" title="概率步进的随机种子；相同种子每次播放结果一致">种子<input className="input drum-num" type="number" min={0} max={2147483647} step={1} value={seed} disabled={disabled}
      onChange={(e) => setSeed(e.target.value)} onBlur={() => commitNumber(seed, pattern.seed ?? 0, 0, 2147483647, "seed", setSeed)} onKeyDown={enter} /></label>
  </>;
}
