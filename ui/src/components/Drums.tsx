import { useEffect, useState, type FormEvent } from "react";
import type { Clip, DrumLane, DrumPad, DrumPattern, DrumStep, Session, Track } from "../bridge/types";
import { noteName, snapBeat } from "../lib/music";
import { addPlugin } from "../plugins";
import { arrangerApi, backend, cmd, findSceneCell, openDrums, transportRef, useStore } from "../store";
import * as I from "./Icons";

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

  if (!backend.native || !session) return <div className="roll-empty">在桌面版打开鼓组采样器。</div>;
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
    <div className="drum-toolbar">
      {cell && <button className="btn small" onClick={() => useStore.setState({ dock: "scenes" })}>返回场景</button>}
      <div className="seg">
        <button className={"btn small" + (tab === "patterns" ? " on" : "")} onClick={() => setTab("patterns")}>节奏</button>
        <button className={"btn small" + (tab === "pads" ? " on" : "")} onClick={() => setTab("pads")}>鼓垫</button>
      </div>
      <select className="input" aria-label="目标乐器轨" value={track?.id ?? ""} onChange={(e) => useStore.getState().selectTrack(e.target.value)}>
        <option value="" disabled>选择乐器轨</option>
        {available.map((t) => <option value={t.id} key={t.id}>{t.name}</option>)}
      </select>
      <button className="btn small" disabled={locked} onClick={async () => { await newDrumTrack(); setTab("pads"); }}>
        <I.Plus size={12} />新建鼓轨
      </button>
      <button className="btn small" disabled={locked} onClick={() => addPlugin({ builtin: "afm_drum_machine", instrument: true, name: "鼓机" }, null)}>合成鼓机</button>
      {tab === "pads" && selected?.type === "midi" && <button className="btn small"
        onClick={() => useStore.setState({ dock: "editor", editClipId: selected.id })}><I.Piano size={12} />编辑 MIDI</button>}
      {playing && <span className="label">停止播放后编辑</span>}
    </div>
    {tab === "pads" ? track?.drumRack ? <PadEditor key={track.id} track={track} session={session} locked={locked} />
      : <div className="drum-empty">新建鼓轨，在鼓垫上加载采样。也可以从左侧浏览器添加鼓组采样器。</div> : <>
      <div className="drum-toolbar drum-pattern-toolbar">
        <select className="input" aria-label="共享节奏" value={patternId ?? ""} onChange={(e) => choose(e.target.value)}>
          <option value="" disabled>选择节奏</option>
          {patterns.map((p) => <option value={p.id} key={p.id}>{p.name} · {p.references} 处</option>)}
        </select>
        <button className="btn primary small" disabled={locked} onClick={create}><I.Plus size={12} />新建节奏</button>
        <button className="btn small" disabled={!ready} onClick={() => clone(false)}>复制到库</button>
        {referenceId === patternId && referenceId && <button className="btn small" disabled={!ready} onClick={() => clone(true)}>仅此片段另存</button>}
        {pattern?.references === 0 && <button className="btn flat small" disabled={!ready} onClick={remove}>删除未用节奏</button>}
      </div>
      {current ? <PatternEditor key={project + current.value.id} pattern={current.value} revision={current.revision}
        track={track} reference={reference} session={session} locked={!ready} choose={choose} />
        : <div className="drum-empty">{loadError || (patternId ? "正在读取节奏…" : "新建节奏后点亮鼓格。可摆到编曲或场景中，使用鼓组采样器或其他 MIDI 鼓音源播放。")}</div>}
    </>}
  </div>;
}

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
  return <>
    <div className="drum-toolbar">
      <label>音区 <select className="input" value={bank} onChange={(e) => { setBank(Number(e.target.value)); setNote(Number(e.target.value)); }}>
        {Array.from({ length: 8 }, (_, i) => i * 16).map((first) => <option key={first} value={first}>{first}–{first + 15}</option>)}
      </select></label>
      <span className="label">{padName(note, track)} · MIDI {note}</span>
      <button className="btn primary small" disabled={disabled} onClick={load}>{selected ? "替换采样" : "加载采样"}</button>
      <button className="btn small" disabled={disabled || !selected || selected.missing || selected.muted} onClick={() => audition(note)}><I.Play size={12} />试听</button>
      {selected && <button className="btn flat small" disabled={disabled} onClick={() =>
        cmd("drum.pad_remove", { trackId: track.id, note }, session.revision)}>清空鼓垫</button>}
    </div>
    <div className="drum-pads">
      {Array.from({ length: 16 }, (_, i) => bank + i).map((pitch) => {
        const pad = pads.find((item) => item.note === pitch);
        return <button type="button" key={pitch} className={"drum-pad" + (pitch === note ? " selected" : "") + (pad && !pad.missing ? " loaded" : "")}
          aria-pressed={pitch === note} title={pad?.file || "选中鼓垫后加载采样"} onClick={() => setNote(pitch)}
          onDoubleClick={() => { if (!disabled && pad && !pad.missing && !pad.muted) void audition(pitch); }}>
          <span>{pitch} · {noteName(pitch)}</span><strong>{padName(pitch, track)}</strong>
          <small>{pad?.missing ? "采样缺失" : pad?.muted ? "静音" : pad ? `${pad.seconds.toFixed(2)} 秒` : "空"}</small>
        </button>;
      })}
    </div>
    {selected && <PadFields key={note + ":" + session.revision} pad={selected} disabled={disabled}
      save={(fields) => cmd("drum.pad_set", { trackId: track.id, note, ...fields }, session.revision)} />}
  </>;
}

function PadFields({ pad, disabled, save }: { pad: DrumPad; disabled: boolean; save: (p: Record<string, unknown>) => Promise<unknown> }) {
  const [draft, setDraft] = useState(pad);
  const update = <K extends keyof DrumPad,>(key: K, value: DrumPad[K]) => setDraft({ ...draft, [key]: value });
  return <form className="drum-fields" onSubmit={(e) => {
    e.preventDefault();
    const { name, gainDb, pan, tune, choke, gated, muted, startSeconds, endSeconds } = draft;
    void save({ name, gainDb, pan, tune, choke, gated, muted, ...(pad.missing ? {} : { startSeconds, endSeconds }) });
  }}>
    <label>名称 <input className="input drum-name" value={draft.name} maxLength={100} required disabled={disabled} onChange={(e) => update("name", e.target.value)} /></label>
    <Numeric label="增益 dB" value={draft.gainDb} change={(v) => update("gainDb", v)} min={-60} max={12} step="any" disabled={disabled} />
    <Numeric label="声像" value={draft.pan} change={(v) => update("pan", v)} min={-1} max={1} step="any" disabled={disabled} />
    <Numeric label="移调" value={draft.tune} change={(v) => update("tune", v)} min={-24} max={24} step="any" disabled={disabled} />
    <Numeric label="互斥组" value={draft.choke} change={(v) => update("choke", v)} min={0} max={16} step={1} disabled={disabled}
      title="同组鼓垫相互截断，例如闭镲截断开镲。0 表示关闭。" />
    {!pad.missing && <>
      <Numeric label="起点 秒" value={draft.startSeconds} change={(v) => update("startSeconds", v)} min={0} max={pad.seconds} step="any" disabled={disabled} />
      <Numeric label="终点 秒" value={draft.endSeconds} change={(v) => update("endSeconds", v)} min={0} max={pad.seconds} step="any" disabled={disabled} />
    </>}
    <label title="勾选后，MIDI 音符结束时截断采样"><input type="checkbox" checked={draft.gated} onChange={(e) => update("gated", e.target.checked)} disabled={disabled} />跟随音符时值</label>
    <label><input type="checkbox" checked={draft.muted} onChange={(e) => update("muted", e.target.checked)} disabled={disabled} />静音</label>
    <button className="btn small" disabled={disabled}>应用鼓垫设置</button>
  </form>;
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
  return <>
    <div className="drum-toolbar">
      <span className="label">{pattern.stepCount} 步 · {Number(pattern.lengthBeats.toFixed(3))} 拍 · {pattern.references} 处引用</span>
      <button className="btn small" disabled={shown === 0} onClick={() => setPage(shown - 1)}>上一页</button>
      <span className="label">{shown + 1} / {pages}</span>
      <button className="btn small" disabled={shown >= pages - 1} onClick={() => setPage(shown + 1)}>下一页</button>
      <select className="input" aria-label="添加鼓行" value="" disabled={disabled || pattern.lanes.length >= 32}
        onChange={(e) => { const note = Number(e.target.value); void update({ lanes: [...pattern.lanes, { note, cycle: 0, steps: [] }] }); setCursor({ note, index: 0 }); }}>
        <option value="" disabled>＋鼓行</option>
        {Array.from({ length: 128 }, (_, note) => note).filter((note) => !pattern.lanes.some((row) => row.note === note))
          .map((note) => <option key={note} value={note}>{padName(note, track)} · {note}</option>)}
      </select>
      {ownReference && <button className="btn small" disabled={disabled} title="保留音符，改为普通 MIDI"
        onClick={() => cmd("drum.pattern_detach", { clipId: reference.id }, revision)}>解除此处引用</button>}
    </div>
    <div className="drum-grid-scroll">
      <div className="steps-grid drum-grid" style={{ gridTemplateColumns: `120px repeat(${steps.length}, minmax(25px, 1fr))` }}>
        <span className="label">鼓行 / 音高</span>
        {steps.map((index) => <span className="step-number" key={index}>{index + 1}</span>)}
        {pattern.lanes.map((row) => {
          const cycle = row.cycle || pattern.stepCount;
          return <div className="step-row" key={row.note}>
            <button className={"btn small drum-row-name" + (cursor?.note === row.note ? " on" : "")}
              onClick={() => setCursor({ note: row.note, index: 0 })} title={`MIDI ${row.note} · ${cycle} 步循环`}>
              {padName(row.note, track)} <span className="label">{row.note}</span>
            </button>
            {steps.map((index) => {
              const local = index % cycle;
              const step = row.steps.find((entry) => entry.index === local);
              const name = `${padName(row.note, track)} 第 ${index + 1} 步`;
              const beat = index * pattern.stepBeats;
              return <button type="button" key={index}
                className={"step-cell drum-cell" + (step ? " on" : "") + (index >= cycle ? " repeated" : "")
                  + (cursor?.note === row.note && cursor.index === local ? " selected" : "")
                  + (Math.abs(beat - Math.round(beat)) < 1e-6 ? " beat" : "")}
                disabled={disabled} aria-label={name} aria-pressed={!!step}
                title={step ? `${name} · 力度 ${step.velocity} · ${step.repeats} 击 · 右键关闭` : name + " · 点亮"}
                onClick={() => { setCursor({ note: row.note, index: local }); if (!step) void updateHit(row, defaultHit(local), local); }}
                onContextMenu={(event) => {
                  event.preventDefault(); setCursor({ note: row.note, index: local });
                  if (step) void updateHit(row, null, local);
                }}>{step ? (step.repeats > 1 ? "×" + step.repeats : step.velocity) : ""}</button>;
            })}
          </div>;
        })}
      </div>
    </div>
    {lane && cursor && <StepFields key={`${cursor.note}:${cursor.index}:${revision}`} lane={lane} index={cursor.index} hit={hit}
      name={padName(lane.note, track)} count={pattern.stepCount} locked={disabled}
      save={(cycle, step) => updateLane({ ...lane, cycle, steps: [...lane.steps.filter((item) => item.index !== cursor.index), ...(step ? [step] : [])] }, lane.note)}
      remove={() => { setCursor(undefined); void updateLane(null, lane.note); }} />}
    <details className="drum-details">
      <summary>节奏设置</summary>
      <PatternFields key={revision} pattern={pattern} disabled={disabled} save={update} />
    </details>
    <form className="drum-fields drum-placement" onSubmit={place}>
      <label>去向 <select className="input" value={sceneId} onChange={(e) => setSceneId(e.target.value)}>
        <option value="">编曲时间线</option>
        {(session.scenes ?? []).map((scene) => <option value={scene.id} key={scene.id}>{scene.name}</option>)}
      </select></label>
      {!sceneId && <label>起点 拍 <input className="input" type="number" min={0} max={1000000} step="any" placeholder="播放头"
        value={start} onChange={(e) => setStart(e.target.value)} /></label>}
      <label title="勾选后，编辑共享节奏会更新这里"><input type="checkbox" checked={linked} onChange={(e) => setLinked(e.target.checked)} />引用共享节奏</label>
      <button className="btn primary small" disabled={disabled || !track}>{sceneId ? "放入空场景单元" : "放到时间线"}</button>
    </form>
    <div className="step-hint">点空格启用。点亮格编辑力度、连打和偏移，右键关闭。较短鼓行的重复格共用同一步。</div>
  </>;
}

function Numeric({ label, value, change, min, max, step, disabled, title }: {
  label: string; value: number; change: (n: number) => void; min: number; max: number; step: number | "any"; disabled: boolean; title?: string;
}) {
  return <label title={title}>{label} <input className="input" type="number" required min={min} max={max} step={step} value={value}
    onChange={(e) => change(Number(e.target.value))} disabled={disabled} /></label>;
}

function StepFields({ lane, index, hit, name, count, locked, save, remove }: {
  lane: DrumLane; index: number; hit?: DrumStep; name: string; count: number; locked: boolean;
  save: (cycle: number, step: DrumStep | null) => Promise<void>; remove: () => void;
}) {
  const [cycle, setCycle] = useState(lane.cycle);
  const [step, setStep] = useState(hit ?? defaultHit(index));
  return <form className="drum-fields" onSubmit={(e) => { e.preventDefault(); void save(cycle, hit ? step : null); }}>
    <strong>{name}{hit && ` · 第 ${index + 1} 步`}</strong>
    <Numeric label="行循环" value={cycle} change={setCycle} min={0} max={count} step={1} disabled={locked} title="0 表示使用整个节奏长度" />
    {hit && <>
      <Numeric label="力度" value={step.velocity} change={(velocity) => setStep({ ...step, velocity })} min={1} max={127} step={1} disabled={locked} />
      <Numeric label="连打" value={step.repeats} change={(repeats) => setStep({ ...step, repeats })} min={1} max={8} step={1} disabled={locked} />
      <Numeric label="概率 %" value={(step.probability ?? 1) * 100} change={(value) => setStep({ ...step, probability: value / 100 })}
        min={0} max={100} step="any" disabled={locked} />
      <Numeric label="偏移 %" value={Number((step.offset * 100).toFixed(3))} change={(offset) => setStep({ ...step, offset: offset / 100 })}
        min={-25} max={25} step="any" disabled={locked} />
      <Numeric label="发音 %" value={Number((step.gate * 100).toFixed(3))} change={(gate) => setStep({ ...step, gate: gate / 100 })}
        min={10} max={100} step="any" disabled={locked} />
      <button className="btn flat small" type="button" disabled={locked} onClick={() => save(lane.cycle, null)}>关闭此步</button>
    </>}
    <button className="btn small" disabled={locked}>应用</button>
    <button className="btn flat small" type="button" disabled={locked || lane.steps.length > 0} title="清空这一行的步进后可以移除" onClick={remove}>移除空行</button>
  </form>;
}

function PatternFields({ pattern, disabled, save }: {
  pattern: DrumPattern; disabled: boolean; save: (p: Record<string, unknown>) => Promise<void>;
}) {
  const [name, setName] = useState(pattern.name);
  const [stepCount, setCount] = useState(pattern.stepCount);
  const [stepBeats, setBeats] = useState(pattern.stepBeats);
  const [swing, setSwing] = useState(pattern.swing);
  const [seed, setSeed] = useState(pattern.seed ?? 0);
  return <form className="drum-fields" onSubmit={(e) => { e.preventDefault(); void save({ name, stepCount, stepBeats, swing, seed }); }}>
    <label>名称 <input className="input drum-name" maxLength={100} required value={name} onChange={(e) => setName(e.target.value)} disabled={disabled} /></label>
    <Numeric label="总步数" value={stepCount} change={setCount} min={1} max={128} step={1} disabled={disabled} />
    <Numeric label="概率种子" value={seed} change={setSeed} min={0} max={2147483647} step={1} disabled={disabled} />
    <label>分辨率 <select className="input" value={stepBeats} disabled={disabled} onChange={(e) => setBeats(Number(e.target.value))}>
      {!GRIDS.some(([value]) => value === stepBeats) && <option value={stepBeats}>{stepBeats.toFixed(4)} 拍</option>}
      {GRIDS.map(([value, label]) => <option key={value} value={value}>{label}</option>)}
    </select></label>
    <Numeric label="摇摆 %" value={Number((swing * 100).toFixed(3))} change={(value) => setSwing(value / 100)}
      min={0} max={40} step="any" disabled={disabled} title="延后每对步进的第二格，百分比相对一步长度" />
    <button className="btn small" disabled={disabled}>保存节奏设置</button>
  </form>;
}
