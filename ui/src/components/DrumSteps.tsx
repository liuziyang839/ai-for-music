// Step rack for shared drum patterns. Modeled on FL's channel rack and Logic's
// step sequencer: one row per drum, compact square steps grouped by beat, a
// colour per instrument family, horizontal scrolling instead of pages, click the
// row name to hear it, mouse wheel over a lit step to change its velocity, drag across
// steps to paint (right-drag erases), and a velocity-shape menu for accents.
import { useEffect, useRef, useState, type FormEvent } from "react";
import { ACCENT_SHAPES, paintStep, shapeVelocities } from "../lib/drumAccents";
import type { Clip, DrumLane, DrumPattern, DrumStep, Session, Track } from "../bridge/types";
import { noteName, snapBeat } from "../lib/music";
import { arrangerApi, backend, cmd, openDrums, transportRef, useStore } from "../store";
import { openMenu } from "./Menu";
import { ValueKnob } from "./device/kit";
import { Select } from "./Select";
import { rowsFor, sameRows, type DrumMap } from "../lib/drumMap";

export const DRUM_NAMES: Record<number, string> = { 35: "底鼓 2", 36: "底鼓", 37: "鼓边", 38: "军鼓", 39: "拍手", 40: "电子军鼓",
  41: "低通鼓", 42: "闭镲", 43: "落地通鼓", 44: "脚踏镲", 45: "中通鼓", 46: "开镲", 47: "中高通鼓", 48: "高通鼓",
  49: "碎音镲", 50: "高通鼓 2", 51: "叮叮镲", 52: "中国镲", 53: "镲帽", 54: "铃鼓", 55: "溅镲", 56: "牛铃", 57: "碎音镲 2", 59: "叮叮镲 2" };
export const RATES: [number, string][] = [[1, "1/4"], [0.5, "1/8"], [1 / 3, "1/8 三连"], [0.25, "1/16"], [1 / 6, "1/16 三连"],
  [0.125, "1/32"], [1 / 12, "1/32 三连"], [0.0625, "1/64"]];
export const rateName = (beats: number) => RATES.find(([value]) => Math.abs(value - beats) < 1e-6)?.[1] ?? `${beats.toFixed(3)} 拍`;

/** Instrument family of a drum row, from its name first and its General MIDI note second. */
type Family = "kick" | "snare" | "clap" | "hat" | "open" | "tom" | "cymbal" | "perc";
const FAMILY_COLOR: Record<Family, string> = {
  kick: "#ef5f5f", snare: "#f0b43c", clap: "#e879b9", hat: "#3fc6d6", open: "#4ea3f0", tom: "#a27cf0", cymbal: "#7fb7ff", perc: "#6fcf7f",
};
function family(note: number, name: string): Family {
  const n = name.toLowerCase();
  if (/底鼓|kick|bd\b|808/.test(n)) return "kick";
  if (/拍手|clap|snap|响指/.test(n)) return "clap";
  if (/军鼓|snare|sd\b|鼓边|rim/.test(n)) return "snare";
  if (/开镲|open/.test(n)) return "open";
  if (/镲|hat|hh/.test(n) && !/碎音|叮叮|crash|ride|溅|中国/.test(n)) return "hat";
  if (/碎音|叮叮|crash|ride|溅|中国|cymbal/.test(n)) return "cymbal";
  if (/通鼓|tom/.test(n)) return "tom";
  if ([35, 36].includes(note)) return "kick";
  if ([38, 40, 37].includes(note)) return "snare";
  if (note === 39) return "clap";
  if ([42, 44].includes(note)) return "hat";
  if (note === 46) return "open";
  if ([41, 43, 45, 47, 48, 50].includes(note)) return "tom";
  if ([49, 51, 52, 55, 57, 59].includes(note)) return "cymbal";
  return "perc";
}
export const laneColor = (note: number, name: string) => FAMILY_COLOR[family(note, name)];

export const drumName = (note: number, track?: Track, map?: DrumMap | null) =>
  track?.drumRack?.pads.find((pad) => pad.note === note)?.name ?? map?.entries.find((entry) => entry.note === note)?.name ?? DRUM_NAMES[note] ?? noteName(note);
/** Change a row's step rate, moving every hit to the nearest step of the new grid. */
function retime(row: DrumLane, from: number, to: number, lengthBeats: number): DrumLane {
  const count = Math.max(1, Math.round(lengthBeats / to));
  const moved = new Map<number, DrumStep>();
  for (const step of row.steps) {
    const index = Math.min(count - 1, Math.round(step.index * from / to));
    if (!moved.has(index)) moved.set(index, { ...step, index });
  }
  return { ...row, stepBeats: to, cycle: 0, steps: [...moved.values()].sort((a, b) => a.index - b.index) };
}
const defaultHit = (index: number): DrumStep => ({ index, velocity: 100, repeats: 1, offset: 0, gate: 0.8 });

/** Hear one drum through the track's instrument (drum rack, drum machine or any MIDI drum plugin). */
export function auditionDrum(track: Track | undefined, note: number, velocity = 110) {
  if (!track) return;
  if (track.drumRack?.pads.some((pad) => pad.note === note && !pad.missing && !pad.muted)) {
    void backend.request("drum.pad_audition", { trackId: track.id, note, velocity });
    return;
  }
  void backend.request("note.preview", { trackId: track.id, pitch: note, velocity, on: true });
  setTimeout(() => void backend.request("note.preview", { trackId: track.id, pitch: note, on: false }), 220);
}

const STEP_PX = 24;          // width of one 1/16 step at zoom 1
const ZOOMS = [0.75, 1, 1.35];

export function PatternEditor({ pattern, revision, track, reference, session, locked, choose, drumMap, drumMapKey }: {
  pattern: DrumPattern; revision: number; track?: Track; reference?: Clip; session: Session; locked: boolean; choose: (id: string) => void;
  /** The target instrument's drums: the rows follow them once per pattern and instrument (a row deleted by hand stays deleted). */
  drumMap?: DrumMap | null; drumMapKey?: string;
}) {
  const [cursor, setCursor] = useState<{ note: number; index: number }>();
  const [busy, setBusy] = useState(false);
  const [zoom, setZoom] = useState(1);
  const [draft, setDraft] = useState<Record<string, number>>({});   // wheel velocity edits not yet saved
  const [start, setStart] = useState("");
  const [sceneId, setSceneId] = useState("");
  const [linked, setLinked] = useState(true);
  const disabled = locked || busy;
  const synced = useRef(new Set<string>());
  useEffect(() => {
    if (!drumMap || !drumMapKey || disabled) return;
    const key = `${pattern.id}|${drumMapKey}`;
    if (synced.current.has(key)) return;
    synced.current.add(key);
    const rows = rowsFor(pattern.lanes, drumMap, (note) => ({ note, cycle: 0, steps: [] }));
    if (!sameRows(rows, pattern.lanes)) void update({ lanes: rows });
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [drumMap, drumMapKey, pattern.id, disabled]);
  const latest = useRef(pattern);
  latest.current = pattern;
  const wheelTimer = useRef<ReturnType<typeof setTimeout>>();
  useEffect(() => () => clearTimeout(wheelTimer.current), []);
  // Paint stroke: lanes edited by the current drag, saved once on release (one undo step).
  const [stroke, setStroke] = useState<Record<number, DrumLane> | null>(null);
  const strokeRef = useRef<Record<number, DrumLane> | null>(null);
  const paint = useRef<{ on: boolean; note: number; last: number } | null>(null);
  useEffect(() => { setDraft({}); setStroke(null); strokeRef.current = null; }, [revision]);
  const lane = pattern.lanes.find((row) => row.note === cursor?.note);
  const hit = lane?.steps.find((step) => step.index === cursor?.index);
  const ownReference = reference?.drumPatternId === pattern.id;
  const perRowRates = pattern.lanes.some((row) => row.stepBeats !== undefined);   // native support for per-row rates
  const pxPerBeat = (STEP_PX / 0.25) * ZOOMS[zoom];
  const beats = pattern.lengthBeats;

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
  // Wheel over a lit step: change velocity live, save once the wheel rests.
  const wheel = (row: DrumLane, step: DrumStep, event: React.WheelEvent) => {
    if (disabled) return;
    const key = `${row.note}:${step.index}`;
    const amount = (event.deltaY < 0 ? 1 : -1) * (event.shiftKey ? 1 : 4);
    setDraft((current) => {
      const next = Math.max(1, Math.min(127, (current[key] ?? step.velocity) + amount));
      clearTimeout(wheelTimer.current);
      wheelTimer.current = setTimeout(() => {
        const live = latest.current.lanes.find((item) => item.note === row.note);
        const target = live?.steps.find((item) => item.index === step.index);
        if (live && target) void updateHit(live, { ...target, velocity: next }, step.index);
      }, 280);
      return { ...current, [key]: next };
    });
    setCursor({ note: row.note, index: step.index });
  };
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
  const rowMenu = (row: DrumLane, event: React.MouseEvent) => {
    const rate = row.stepBeats ?? pattern.stepBeats;
    openMenu(event, [
      { header: `${drumName(row.note, track, drumMap)} · MIDI ${row.note}` },
      ...(perRowRates ? RATES.map(([value, label]) => ({ label: `这一行用 ${label}`, checked: Math.abs(value - rate) < 1e-6,
        action: () => void updateLane(retime(row, rate, value, beats), row.note) })) : []),
      ...(perRowRates ? [{ sep: true as const }] : []),
      { header: "力度型" },
      ...accentItems(row),
      { sep: true as const },
      { label: "清空这一行", disabled: !row.steps.length, action: () => void updateLane({ ...row, steps: [] }, row.note) },
      { label: "移除这一行", danger: true, action: () => { setCursor(undefined); void updateLane(null, row.note); } },
    ]);
  };
  // Fill every step between the previous and current pointer position, so fast drags never skip cells.
  const paintAt = (row: DrumLane, index: number, cycle: number) => {
    const p = paint.current;
    if (!p) return;
    const current = strokeRef.current ?? {};
    let lane = current[row.note] ?? row;
    const from = p.note === row.note && p.last >= 0 ? p.last : index;
    for (let i = Math.min(from, index); i <= Math.max(from, index); i++) lane = paintStep(lane, i % cycle, p.on, defaultHit);
    p.note = row.note; p.last = index;
    strokeRef.current = { ...current, [row.note]: lane };
    setStroke(strokeRef.current);
  };
  const startPaint = (row: DrumLane, index: number, cycle: number, lit: boolean, event: React.PointerEvent) => {
    if (disabled || (event.button !== 0 && event.button !== 2)) return;
    setCursor({ note: row.note, index: index % cycle });
    if (event.button === 0 && lit) return;            // left on a lit step selects it for the inspector
    paint.current = { on: event.button === 0, note: row.note, last: -1 };
    strokeRef.current = {};
    paintAt(row, index, cycle);
  };
  const movePaint = (row: DrumLane, count: number, cycle: number, cellBeats: number, event: React.PointerEvent<HTMLElement>) => {
    const p = paint.current;
    if (!p || !(event.buttons & (p.on ? 1 : 2))) return;
    const x = event.clientX - event.currentTarget.getBoundingClientRect().left;
    const index = Math.floor(x / (cellBeats * pxPerBeat));
    if (index < 0 || index >= count || (p.note === row.note && p.last === index)) return;
    paintAt(row, index, cycle);
  };
  useEffect(() => {
    const end = () => {
      if (!paint.current) return;
      paint.current = null;
      const edited = strokeRef.current;
      if (!edited || !Object.keys(edited).length) { setStroke(null); return; }
      const lanes = latest.current.lanes.map((row) => edited[row.note] ?? row);
      void update({ lanes }).then(() => { if (strokeRef.current === edited) { strokeRef.current = null; setStroke(null); } });
    };
    window.addEventListener("pointerup", end);
    window.addEventListener("blur", end);
    return () => { window.removeEventListener("pointerup", end); window.removeEventListener("blur", end); };
  });
  const accentItems = (row: DrumLane | undefined) => {
    const rate = row ? row.stepBeats ?? pattern.stepBeats : pattern.stepBeats;
    return ACCENT_SHAPES.map((shape) => ({ label: shape.label, note: shape.note, disabled: !row || !row.steps.length || disabled,
      action: () => { if (row) void updateLane(shapeVelocities(row, rate, shape.id), row.note); } }));
  };
  const beatLines = Array.from({ length: Math.ceil(beats) + 1 }, (_, beat) => beat);

  return <div className="drum-pattern">
    <div className="drum-subbar">
      <PatternFields key={revision} pattern={pattern} disabled={disabled} save={update} />
      <span className="drum-chip" title="节奏长度">{Number(beats.toFixed(3))} 拍 · {pattern.references} 处引用</span>
      <span className="drum-bar-fill" />
      <button className="btn small" disabled={disabled || !lane?.steps.length}
        title={lane ? `给「${drumName(lane.note, track, drumMap)}」这一行套用力度型` : "先点一下要调整的鼓行"}
        onClick={(event) => openMenu(event, [{ header: lane ? `${drumName(lane.note, track, drumMap)} · 力度型` : "力度型" }, ...accentItems(lane)])}>力度型 ▾</button>
      <div className="dev-seg" role="group" aria-label="格子大小">
        {ZOOMS.map((_, index) => <button key={index} aria-pressed={zoom === index} title="格子大小" onClick={() => setZoom(index)}>{["小", "中", "大"][index]}</button>)}
      </div>
      {ownReference && <button className="btn small" disabled={disabled} title="保留音符，改为普通 MIDI"
        onClick={() => cmd("drum.pattern_detach", { clipId: reference.id }, revision)}>解除此处引用</button>}
    </div>
    <div className="drum-rack-scroll">
      <div className="drum-rack2" style={{ ["--beat" as string]: `${pxPerBeat}px`, width: 176 + beats * pxPerBeat + 16 }}>
        <div className="drum-ruler">
          <span className="drum-ruler-corner">鼓行 · 点名称试听</span>
          <div className="drum-ruler-beats">
            {beatLines.slice(0, -1).map((beat) => <span key={beat} className={beat % 4 === 0 ? "bar" : ""} style={{ left: beat * pxPerBeat }}>
              {beat % 4 === 0 ? `${beat / 4 + 1}` : `${Math.floor(beat / 4) + 1}.${(beat % 4) + 1}`}</span>)}
          </div>
        </div>
        {pattern.lanes.map((saved) => {
          const row = stroke?.[saved.note] ?? saved;
          const name = drumName(row.note, track, drumMap);
          const color = laneColor(row.note, name);
          const rate = row.stepBeats ?? pattern.stepBeats;
          const count = row.stepCount ?? Math.max(1, Math.round(beats / rate));
          const cycle = row.cycle || count;
          const active = cursor?.note === row.note;
          const cellWidth = rate * pxPerBeat;
          return <div className={"drum-row" + (active ? " active" : "")} key={row.note} style={{ ["--lane" as string]: color }}>
            <div className="drum-row-head">
              <button type="button" className="drum-row-name" title={`点击试听 · MIDI ${row.note} · 右键更多`}
                onClick={() => { setCursor({ note: row.note, index: cursor?.note === row.note ? cursor.index : 0 }); auditionDrum(track, row.note); }}
                onContextMenu={(event) => { event.preventDefault(); rowMenu(row, event); }}>
                <i className="drum-row-led" /><span>{name}</span>
              </button>
              <button type="button" className={"drum-row-rate" + (row.stepBeats !== undefined && Math.abs(rate - pattern.stepBeats) > 1e-6 ? " custom" : "")}
                title={perRowRates ? "这一行的步进速率：点击更改" : "步进速率（整个节奏）"} disabled={!perRowRates || disabled}
                onClick={(event) => rowMenu(row, event)}>{rateName(rate)}{row.cycle ? ` · ${row.cycle}` : ""}</button>
            </div>
            <div className="drum-row-steps" onPointerMove={(event) => movePaint(saved, count, cycle, rate, event)}>
              {Array.from({ length: count }, (_, index) => {
                const local = index % cycle;
                const step = row.steps.find((entry) => entry.index === local);
                const velocity = step ? draft[`${row.note}:${local}`] ?? step.velocity : 0;
                const beat = index * rate;
                const group = Math.floor(beat + 1e-6) % 2;
                const chance = step?.probability ?? 1;
                const label = `${name} 第 ${index + 1} 步`;
                return <button type="button" key={index} style={{ left: beat * pxPerBeat, width: Math.max(6, cellWidth - 2) }}
                  className={"drum-step" + (group ? " alt" : "") + (step ? " on" : "") + (index >= cycle ? " repeated" : "")
                    + (chance < 1 ? " chance" : "") + (active && cursor?.index === local ? " selected" : "")}
                  disabled={disabled} aria-label={label} aria-pressed={!!step}
                  title={step ? `${label} · 力度 ${velocity}${step.repeats > 1 ? ` · ${step.repeats} 连打` : ""}${chance < 1 ? ` · 概率 ${Math.round(chance * 100)}%` : ""} · 滚轮调力度 · 右键关闭` : label + " · 点击或拖过点亮"}
                  onPointerDown={(event) => startPaint(saved, index, cycle, !!step, event)}
                  onClick={(event) => { if (event.detail === 0) { setCursor({ note: row.note, index: local }); if (!step) void updateHit(row, defaultHit(local), local); } }}
                  onWheel={step ? (event) => wheel(row, step, event) : undefined}
                  onContextMenu={(event) => event.preventDefault()}>
                  {step && <i className="drum-vel" style={{ height: `${Math.max(18, velocity / 127 * 100)}%` }} />}
                  {step && step.repeats > 1 && <b className="drum-rep">{step.repeats}</b>}
                </button>;
              })}
            </div>
          </div>;
        })}
        <div className="drum-row drum-row-add">
          <Select className="input drum-add-lane" aria-label="添加鼓行" value="" disabled={disabled || pattern.lanes.length >= 32}
            onChange={(e) => { const note = Number(e.target.value); void update({ lanes: [...pattern.lanes, { note, cycle: 0, steps: [] }] }); setCursor({ note, index: 0 }); }}>
            <option value="" disabled>＋ 添加鼓行</option>
            {drumMap && drumMap.entries.some((entry) => !pattern.lanes.some((row) => row.note === entry.note)) && <optgroup label={`${drumMap.label}`}>
              {drumMap.entries.filter((entry) => !pattern.lanes.some((row) => row.note === entry.note))
                .map((entry) => <option key={`m${entry.note}`} value={entry.note}>{entry.name} · {entry.note}</option>)}
            </optgroup>}
            <optgroup label="全部音符">
              {Array.from({ length: 128 }, (_, note) => note).filter((note) => !pattern.lanes.some((row) => row.note === note))
                .map((note) => <option key={note} value={note}>{drumName(note, track, drumMap)} · {note}</option>)}
            </optgroup>
          </Select>
        </div>
      </div>
    </div>
    <div className="drum-inspector">
      {lane && cursor ? <StepFields key={`${cursor.note}:${cursor.index}:${revision}`} lane={lane} index={cursor.index} hit={hit}
        name={drumName(lane.note, track, drumMap)} color={laneColor(lane.note, drumName(lane.note, track, drumMap))}
        count={lane.stepCount ?? pattern.stepCount} locked={disabled}
        save={(cycle, step) => updateLane({ ...lane, cycle, steps: [...lane.steps.filter((item) => item.index !== cursor.index), ...(step ? [step] : [])] }, lane.note)}
        remove={() => { setCursor(undefined); void updateLane(null, lane.note); }} />
        : <div className="drum-step-fields"><span className="drum-hint"><b>点或拖过格子</b>点亮 · <b>右键拖</b>关闭 · 亮格上<b>滚轮</b>调力度 · <b>力度型</b>一键做重音 · <b>点鼓名</b>试听</span></div>}
    </div>
    <form className="drum-placement" onSubmit={place}>
      <span className="dev-group-title">放置</span>
      <Select className="input" aria-label="去向" value={sceneId} onChange={(e) => setSceneId(e.target.value)}>
        <option value="">编曲时间线</option>
        {(session.scenes ?? []).map((scene) => <option value={scene.id} key={scene.id}>{scene.name}</option>)}
      </Select>
      {!sceneId && <label>起点 <input className="input drum-num" type="number" min={0} max={1000000} step="any" placeholder="播放头"
        value={start} onChange={(e) => setStart(e.target.value)} /> 拍</label>}
      <button type="button" className="dev-toggle" aria-pressed={linked} title="开启后，编辑共享节奏会同步更新这里"
        onClick={() => setLinked(!linked)}>引用共享节奏</button>
      <button className="btn primary small" disabled={disabled || !track}>{sceneId ? "放入空场景单元" : "放到时间线"}</button>
    </form>
  </div>;
}

function StepFields({ lane, index, hit, name, color, count, locked, save, remove }: {
  lane: DrumLane; index: number; hit?: DrumStep; name: string; color: string; count: number; locked: boolean;
  save: (cycle: number, step: DrumStep | null) => Promise<void>; remove: () => void;
}) {
  const step = hit ?? defaultHit(index);
  const set = (fields: Partial<DrumStep>) => save(lane.cycle, { ...step, ...fields });
  return <div className="drum-step-fields" style={{ ["--lane" as string]: color }}>
    <div className="drum-step-title"><strong><i className="drum-row-led" />{name}</strong><span>{hit ? `第 ${index + 1} 步` : "这一步未点亮"}</span>
      <div className="dev-row">
        {hit && <button className="btn flat small" type="button" disabled={locked} onClick={() => save(lane.cycle, null)}>关闭此步</button>}
        <button className="btn flat small" type="button" disabled={locked || lane.steps.length > 0} title="清空这一行的步进后可以移除" onClick={remove}>移除空行</button>
      </div>
    </div>
    <ValueKnob label="行长度" value={lane.cycle} min={0} max={count} defaultValue={0} disabled={locked} title="这一行单独循环的步数，0 表示跟整个节奏一样长"
      format={(v) => Math.round(v) === 0 ? "整段" : `${Math.round(v)} 步`} onCommit={(cycle) => save(Math.round(cycle), hit ?? null)} />
    {hit && <>
      <ValueKnob label="力度" value={step.velocity} min={1} max={127} defaultValue={100} disabled={locked} format={(v) => String(Math.round(v))}
        color={color} onCommit={(velocity) => set({ velocity: Math.round(velocity) })} />
      <ValueKnob label="连打" value={step.repeats} min={1} max={8} defaultValue={1} disabled={locked} format={(v) => `×${Math.round(v)}`}
        onCommit={(repeats) => set({ repeats: Math.round(repeats) })} />
      <ValueKnob label="概率" value={(step.probability ?? 1) * 100} min={0} max={100} defaultValue={100} disabled={locked} format={(v) => `${Math.round(v)}%`}
        onCommit={(value) => set({ probability: Math.round(value) / 100 })} />
      <ValueKnob label="偏移" value={step.offset * 100} min={-25} max={25} bipolar defaultValue={0} disabled={locked}
        format={(v) => `${v > 0 ? "+" : ""}${Math.round(v)}%`} onCommit={(offset) => set({ offset: Math.round(offset) / 100 })} />
      <ValueKnob label="发音" value={step.gate * 100} min={10} max={100} defaultValue={80} disabled={locked} format={(v) => `${Math.round(v)}%`}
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
  const [swing, setSwing] = useState(String(Math.round(pattern.swing * 1000) / 10));
  const commitName = () => { const next = name.trim(); if (next && next !== pattern.name) void save({ name: next }); else setName(pattern.name); };
  const commitNumber = (text: string, current: number, min: number, max: number, key: string, reset: (value: string) => void) => {
    const next = Number(text);
    if (text.trim() && Number.isInteger(next) && next >= min && next <= max) { if (next !== current) void save({ [key]: next }); }
    else reset(String(current));
  };
  const enter = (e: React.KeyboardEvent<HTMLInputElement>) => { if (e.key === "Enter") e.currentTarget.blur(); };
  return <>
    <input className="input drum-name" aria-label="节奏名称" title="节奏名称" maxLength={100} value={name} disabled={disabled}
      onChange={(e) => setName(e.target.value)} onBlur={commitName} onKeyDown={enter} />
    <label className="drum-field" title="节奏总步数（按节奏的步进速率计）">步数<input className="input drum-num" type="number" min={1} max={128} step={1} value={stepCount} disabled={disabled}
      onChange={(e) => setCount(e.target.value)} onBlur={() => commitNumber(stepCount, pattern.stepCount, 1, 128, "stepCount", setCount)} onKeyDown={enter} /></label>
    <label className="drum-field" title="默认步进速率；每一行可以在鼓名右侧单独设置">速率<Select className="input" value={pattern.stepBeats} disabled={disabled} onChange={(e) => void save({ stepBeats: Number(e.target.value) })}>
      {!RATES.some(([value]) => Math.abs(value - pattern.stepBeats) < 1e-6) && <option value={pattern.stepBeats}>{pattern.stepBeats.toFixed(4)} 拍</option>}
      {RATES.filter(([value]) => value >= 0.125).map(([value, label]) => <option key={value} value={value}>{label}</option>)}
    </Select></label>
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
