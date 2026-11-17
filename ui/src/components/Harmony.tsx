import { useEffect, useState, type FormEvent } from "react";
import type { ChordVoicing, HarmonyCatalog, HarmonyChord, HarmonyChordInput, HarmonyKey, HarmonyPart, HarmonyPreview, Session } from "../bridge/types";
import { barAt, formatBBT, noteName, snapBeat } from "../lib/music";
import { arrangerApi, backend, cmd, transportRef, useStore, type SongMapView } from "../store";
import { BeatField } from "./Controls";
import * as I from "./Icons";
import { Select } from "./Select";

const CHORD_BAND = 22;
const KEY_BAND = 18;
const TONES = ["C", "C♯", "D", "D♯", "E", "F", "F♯", "G", "G♯", "A", "A♯", "B"];
const QUALITY: Record<string, string> = {
  major: "大三", minor: "小三", diminished: "减三", augmented: "增三", sus2: "挂二", sus4: "挂四", power: "五度",
  sixth: "大六", minor6: "小六", dominant7: "属七", major7: "大七", minor7: "小七", half_diminished7: "半减七",
  diminished7: "减七", minor_major7: "小大七", add9: "加九", dominant9: "属九", major9: "大九", minor9: "小九",
};
const SCALES: Record<string, string> = {
  off: "关闭", major: "大调", minor: "自然小调", harmonic_minor: "和声小调", melodic_minor: "旋律小调",
  dorian: "多利亚", phrygian: "弗里吉亚", lydian: "利底亚", mixolydian: "混合利底亚",
  locrian: "洛克里亚", major_pentatonic: "大调五声音阶", minor_pentatonic: "小调五声音阶",
};
const STYLES = { chords: "和弦铺底", bass: "贝斯", arp: "上行琶音" };
type HarmonyView = Extract<SongMapView, { page: "harmony" }>;

const atPlayhead = (s: Session) => Math.max(0, snapBeat(transportRef.current.positionBeats, useStore.getState().snap, s));
const chordInputs = (s: Session): HarmonyChordInput[] =>
  (s.harmony?.chords ?? []).map(({ symbol: _symbol, pitchClasses: _classes, ...input }) => input);
const keyInputs = (s: Session) => (s.harmony?.keys ?? []).map(({ beat, root, scale }) => ({ beat, root, scale }));
const keyAt = (s: Session, beat: number) => {
  const keys = s.harmony?.keys ?? [];
  for (let i = keys.length - 1; i >= 0; i--) if (keys[i].beat <= beat + 1e-8) return keys[i];
};
const keyLabel = (key: HarmonyKey) => key.scale === "off" ? "关闭调号" : TONES[key.root] + " " + (SCALES[key.scale] ?? key.scale);
const instruments = (s: Session) => s.tracks.filter((track) => track.kind === "instrument" && !track.frozen);

export function openHarmony(options: Omit<HarmonyView, "page"> = {}) {
  useStore.setState({ songMapView: { page: "harmony", ...options } });
}

export function harmonyBandHeight(session: Session | null) {
  return (session?.harmony?.chords.length ? CHORD_BAND : 0) + (session?.harmony?.keys.length ? KEY_BAND : 0);
}

export function HarmonyBands({ session, top, scroll, ppb }: { session: Session; top: number; scroll: number; ppb: number }) {
  const chords = session.harmony?.chords ?? [];
  const keys = session.harmony?.keys ?? [];
  return <>
    {chords.length > 0 && <div className="map-band harmony-band" style={{ top, height: CHORD_BAND }}>
      {chords.map((chord) => {
        const left = Math.max(0, (chord.startBeat - scroll) * ppb);
        const width = (chord.endBeat - scroll) * ppb - left;
        if (width <= 0) return null;
        return <button className="harmony-chip" key={chord.id} style={{ left, width: Math.max(6, width - 1) }}
          title={chord.symbol + " · " + formatBBT(chord.startBeat, session) + " 至 " + formatBBT(chord.endBeat, session)}
          aria-label={"编辑和弦 " + chord.symbol}
          onPointerDown={(e) => e.stopPropagation()} onDoubleClick={(e) => e.stopPropagation()}
          onClick={() => openHarmony({ chordId: chord.id })}>{chord.symbol}</button>;
      })}
    </div>}
    {keys.length > 0 && <div className="map-band harmony-key-band" style={{ top: top + (chords.length ? CHORD_BAND : 0), height: KEY_BAND }}>
      {keys.map((key, index) => {
        const left = Math.max(0, (key.beat - scroll) * ppb);
        const width = ((keys[index + 1]?.beat ?? Infinity) - scroll) * ppb - left;
        if (width <= 0) return null;
        return <button className="map-meter" key={key.beat} style={{ left, maxWidth: Math.max(7, width - 2) }}
          title={keyLabel(key)} aria-label={"编辑调号 " + keyLabel(key)}
          onPointerDown={(e) => e.stopPropagation()} onDoubleClick={(e) => e.stopPropagation()}
          onClick={() => openHarmony({ tab: "keys", beat: key.beat })}>{keyLabel(key)}</button>;
      })}
    </div>}
  </>;
}

function PitchSelect({ value, change, label = "根音", off }: { value: number; change: (value: number) => void; label?: string; off?: boolean }) {
  return <label className="stem-field">{label}
    <Select className="input" value={value} onChange={(e) => change(Number(e.target.value))}>
      {off && <option value={-1}>按转位</option>}
      {TONES.map((tone, i) => <option value={i} key={tone}>{tone}</option>)}
    </Select>
  </label>;
}

function ChordEditor({ session, catalog, initial, beat }: { session: Session; catalog: HarmonyCatalog; initial?: HarmonyChord; beat: number }) {
  const [root, setRoot] = useState(initial?.root ?? keyAt(session, beat)?.root ?? 0);
  const [quality, setQuality] = useState(initial?.quality ?? (keyAt(session, beat)?.scale === "minor" ? "minor" : "major"));
  const [bass, setBass] = useState(initial?.bass ?? -1);
  const [inversion, setInversion] = useState(initial?.inversion ?? 0);
  const [start, setStart] = useState(String(initial?.startBeat ?? beat));
  const next = session.harmony?.chords.find((chord) => chord.startBeat > beat + 1e-8);
  const [end, setEnd] = useState(String(initial?.endBeat ?? Math.min(barAt(beat, session).end, next?.startBeat ?? Infinity)));
  const [played, setPlayed] = useState<number[]>([]);
  const available = instruments(session);
  const selectedTrackId = useStore((s) => s.selectedTrackId);
  const [auditionTrack, setAuditionTrack] = useState(available.find((t) => t.id === selectedTrackId)?.id ?? available[0]?.id ?? "");
  const playing = useStore((s) => s.transport.playing);
  const [busy, setBusy] = useState(false);
  const locked = playing || !!session.recording || busy;
  const def = catalog.qualities.find((item) => item.id === quality)!;
  const voicing: ChordVoicing = { root, quality, bass: bass < 0 ? null : bass, inversion };
  const symbol = TONES[root] + def.suffix + (bass >= 0 ? "/" + TONES[bass] : "");
  const save = async (event: FormEvent) => {
    event.preventDefault();
    if (locked || !start || !end || Number(end) <= Number(start)) return;
    setBusy(true);
    const row = { ...voicing, startBeat: Number(start), endBeat: Number(end), ...(initial ? { id: initial.id } : {}) };
    const chords = [...chordInputs(session).filter((chord) => chord.id !== initial?.id), row];
    const saved = await cmd<{ chords: HarmonyChord[] }>("harmony.replace", { chords }, session.revision);
    setBusy(false);
    if (saved) {
      const id = saved.chords.find((chord) => Math.abs(chord.startBeat - row.startBeat) < 1e-8)?.id;
      arrangerApi.revealBeat?.(row.startBeat);
      openHarmony({ chordId: id });
    }
  };
  return <form className="harmony-editor-form" onSubmit={save}>
    <div className="harmony-hero"><strong>{symbol}</strong><span>{initial ? "编辑和弦" : "新和弦"}</span></div>
    <div className="harmony-fields">
      <PitchSelect value={root} change={setRoot} />
      <label className="stem-field">类型<Select className="input" value={quality} onChange={(e) => { setQuality(e.target.value); setInversion(0); }}>
        {catalog.qualities.map(({ id, suffix }) => <option key={id} value={id}>{QUALITY[id] ?? id}{suffix ? " · " + suffix : ""}</option>)}
      </Select></label>
      <label className="stem-field">转位<Select className="input" value={inversion} onChange={(e) => setInversion(Number(e.target.value))}>
        {Array.from({ length: def.toneCount }, (_, i) => <option key={i} value={i}>{i ? "转位 " + i : "原位"}</option>)}
      </Select></label>
      <PitchSelect label="指定低音" value={bass} change={setBass} off />
      <BeatField label="起点（四分音符拍）" value={start} setValue={setStart} session={session} locked={locked} />
      <BeatField label="终点（四分音符拍）" value={end} setValue={setEnd} session={session} locked={locked} />
    </div>
    <div className="harmony-audition">
      <Select className="input" aria-label="试听乐器轨" value={auditionTrack} onChange={(e) => setAuditionTrack(e.target.value)}>
        <option value="" disabled>选择试听乐器轨</option>
        {available.map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
      </Select>
      <button className="btn small" type="button" disabled={!auditionTrack || locked} onClick={async () => {
        const result = await cmd<{ pitches: number[] }>("harmony.audition", { trackId: auditionTrack, ...voicing });
        if (result) setPlayed(result.pitches);
      }}><I.Play size={13} />试听</button>
      {played.length > 0 && <span className="label">{played.map(noteName).join(" · ")}</span>}
    </div>
    <div className="harmony-actions">
      <button className="btn primary" type="submit" disabled={locked || !start || !end || Number(end) <= Number(start)}>保存和弦</button>
      {initial && <button className="btn flat" type="button" disabled={locked} onClick={async () => {
        if (await cmd("harmony.replace", { chords: chordInputs(session).filter((chord) => chord.id !== initial.id) }, session.revision))
          openHarmony({ beat: initial.startBeat });
      }}>删除</button>}
    </div>
  </form>;
}

function KeyEditor({ session, catalog, beat }: { session: Session; catalog: HarmonyCatalog; beat: number }) {
  const existing = session.harmony?.keys.find((key) => Math.abs(key.beat - beat) < 1e-8);
  const active = existing ?? keyAt(session, beat);
  const [position, setPosition] = useState(String(beat));
  const [root, setRoot] = useState(active?.root ?? 0);
  const [mode, setMode] = useState(active?.scale === "off" ? "major" : active?.scale ?? "major");
  const locked = useStore((s) => s.transport.playing) || !!session.recording;
  return <form className="harmony-editor-form" onSubmit={async (event) => {
    event.preventDefault();
    const keys = [...keyInputs(session).filter((key) => Math.abs(key.beat - (existing?.beat ?? Number(position))) > 1e-8),
      { beat: Number(position), root, scale: mode }];
    if (await cmd("harmony.replace", { keys }, session.revision)) openHarmony({ tab: "keys", beat: Number(position) });
  }}>
    <div className="harmony-hero"><strong>{TONES[root]} {SCALES[mode]}</strong><span>用于钢琴卷帘的调号高亮</span></div>
    <div className="harmony-fields">
      <PitchSelect label="主音" value={root} change={setRoot} />
      <label className="stem-field">音阶<Select className="input" value={mode} onChange={(e) => setMode(e.target.value)}>
        {catalog.scales.map((id) => <option value={id} key={id}>{SCALES[id] ?? id}</option>)}
      </Select></label>
      <BeatField label="生效拍点" value={position} setValue={setPosition} session={session} locked={locked} />
    </div>
    <div className="harmony-actions">
      <button className="btn primary" disabled={locked || !position}>保存调号</button>
      {existing && <button className="btn flat" type="button" disabled={locked} onClick={() => cmd("harmony.replace", {
        keys: keyInputs(session).filter((key) => key.beat !== existing.beat),
      }, session.revision)}>删除</button>}
    </div>
  </form>;
}

function PartPreview({ preview }: { preview: HarmonyPreview }) {
  const visible = preview.notes.slice(0, 600);
  if (!visible.length) return <div className="harmony-midi-preview empty">该区间没有可生成的音符</div>;
  const low = Math.min(...visible.map((note) => note.pitch)), high = Math.max(...visible.map((note) => note.pitch));
  const beatWidth = 540 / (preview.endBeat - preview.startBeat);
  const rowHeight = 66 / (high - low + 1);
  return <div className="harmony-midi-preview">
    <span className="label">{preview.notes.length} 音符 · {noteName(low)}–{noteName(high)}</span>
    <svg role="img" aria-label="和弦生成音符预览" viewBox="0 0 540 70" preserveAspectRatio="none">
      {visible.map((note, i) => <rect key={i} x={note.startBeat * beatWidth} y={2 + (high - note.pitch) * rowHeight}
        width={Math.max(1, note.lengthBeats * beatWidth - 1)} height={Math.max(1, rowHeight - 1)} rx={1.5} />)}
    </svg>
  </div>;
}

function PartEditor({ session, clipId }: { session: Session; clipId?: string }) {
  const chords = session.harmony?.chords ?? [];
  const available = instruments(session);
  const owner = session.tracks.find((track) => track.clips.some((clip) => clip.id === clipId));
  const editing = owner?.clips.find((clip) => clip.id === clipId && clip.harmonyPart);
  const selected = useStore((s) => s.selectedTrackId);
  const [trackId, setTrack] = useState(owner?.id ?? available.find((t) => t.id === selected)?.id ?? available[0]?.id ?? "");
  const [start, setStart] = useState(String(editing?.startBeat ?? chords[0]?.startBeat ?? atPlayhead(session)));
  const [end, setEnd] = useState(String(editing ? editing.startBeat + editing.lengthBeats : chords.at(-1)?.endBeat ?? barAt(Number(start), session).end));
  const [part, setPart] = useState<HarmonyPart>(editing?.harmonyPart ?? { style: "chords", octave: 4, velocity: 92, stepBeats: 0.5, gate: 0.82 });
  const [linked, setLinked] = useState(true);
  const [preview, setPreview] = useState<{ value: HarmonyPreview; revision: number } | null>(null);
  const [busy, setBusy] = useState(false);
  const playing = useStore((s) => s.transport.playing);
  const locked = playing || !!session.recording || busy;
  const ready = !!start && !!end && Number(end) > Number(start);
  const validPreview = preview && preview.revision === session.revision;
  const fields = { ...part, startBeat: Number(start), endBeat: Number(end) };
  const update = (change: Partial<HarmonyPart>) => { setPart({ ...part, ...change }); setPreview(null); };
  const render = async (event: FormEvent) => {
    event.preventDefault();
    if (locked || !validPreview || !trackId) return;
    setBusy(true);
    const result = await cmd<{ clipId: string; noteCount: number }>(editing ? "harmony.part_set" : "harmony.generate",
      editing ? { ...part, clipId: editing.id } : { ...fields, trackId, linked }, preview.revision);
    setBusy(false);
    if (result) {
      useStore.setState({ songMapView: null, dock: "editor", dockOpen: true, selectedTrackId: trackId,
        editClipId: result.clipId, selectedClipIds: [result.clipId] });
      arrangerApi.revealBeat?.(Number(start));
      useStore.getState().toast("已生成 " + result.noteCount + " 个音符");
    }
  };
  const fillRange = (first: number, last: number) => { setStart(String(first)); setEnd(String(last)); setPreview(null); };
  return <form className="harmony-editor-form harmony-part-form" onSubmit={render}>
    <div className="harmony-hero"><strong>{editing ? editing.name : "生成和声声部"}</strong>
      <span>从和弦轨生成标准 MIDI，经选定乐器轨播放</span></div>
    <div className="harmony-fields">
      <label className="stem-field">目标乐器轨<Select className="input" value={trackId} disabled={!!editing} onChange={(e) => setTrack(e.target.value)}>
        <option value="" disabled>请选择乐器轨</option>
        {available.map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
      </Select></label>
      <label className="stem-field">声部<Select className="input" value={part.style} onChange={(e) => {
        const style = e.target.value as HarmonyPart["style"];
        update({ style, octave: style === "bass" ? 2 : 4 });
      }}>{Object.entries(STYLES).map(([value, label]) => <option key={value} value={value}>{label}</option>)}</Select></label>
      <label className="stem-field">八度<input type="number" className="input" min={0} max={6} step={1}
        value={part.octave} onChange={(e) => update({ octave: Number(e.target.value) })} /></label>
      <label className="stem-field">力度<input type="number" className="input" min={1} max={127} step={1}
        value={part.velocity} onChange={(e) => update({ velocity: Number(e.target.value) })} /></label>
      {part.style !== "chords" && <>
        <label className="stem-field">步长<Select className="input" value={part.stepBeats} onChange={(e) => update({ stepBeats: Number(e.target.value) })}>
          {[[2, "二分"], [1, "四分"], [0.5, "八分"], [0.25, "十六分"], [0.125, "三十二分"]].map(([value, label]) =>
            <option key={value} value={value}>{label}</option>)}
        </Select></label>
        <label className="stem-field">发音比例<input type="number" className="input" min={0.1} max={1} step={0.01}
          value={part.gate} onChange={(e) => update({ gate: Number(e.target.value) })} /></label>
      </>}
      <BeatField label="起点" value={start} setValue={(value) => { setStart(value); setPreview(null); }} session={session} locked={locked || !!editing} />
      <BeatField label="终点" value={end} setValue={(value) => { setEnd(value); setPreview(null); }} session={session} locked={locked || !!editing} />
    </div>
    {!editing && <div className="harmony-audition">
      <button className="btn small" type="button" disabled={!chords.length} onClick={() => fillRange(chords[0].startBeat, chords.at(-1)!.endBeat)}>整条和弦轨</button>
      <button className="btn small" type="button" disabled={session.loop.endBeat <= session.loop.startBeat}
        onClick={() => fillRange(session.loop.startBeat, session.loop.endBeat)}>使用循环区间</button>
      <label className="harmony-check"><input type="checkbox" checked={linked} onChange={(e) => setLinked(e.target.checked)} />跟随和弦轨</label>
    </div>}
    {validPreview ? <PartPreview preview={preview.value} /> : preview ? <p className="label">工程已改变，请重新预览</p> : null}
    <div className="harmony-actions">
      <button className="btn" type="button" disabled={!ready || busy} onClick={async () => {
        setBusy(true);
        const result = await cmd<HarmonyPreview>("harmony.preview", fields);
        setBusy(false);
        if (result) setPreview({ value: result, revision: session.revision });
      }}>预览音符</button>
      <button className="btn primary" type="submit" disabled={locked || !validPreview || !trackId || (!editing && !preview?.value.notes.length)}>
        {editing ? "应用声部设置" : "生成 MIDI"}
      </button>
      {editing && <button className="btn flat" type="button" disabled={locked} onClick={async () => {
        if (await cmd("harmony.detach", { clipId: editing.id }, session.revision)) useStore.setState({ songMapView: null });
      }}>解除联动</button>}
    </div>
  </form>;
}

export function HarmonyEditor({ session, view }: { session: Session; view: HarmonyView }) {
  const [catalog, setCatalog] = useState<HarmonyCatalog | null>(null);
  useEffect(() => {
    let active = true;
    void cmd<HarmonyCatalog>("harmony.get").then((result) => { if (active && result) setCatalog(result); });
    return () => { active = false; };
  }, []);
  if (!backend.native) return <p className="empty">在桌面版使用和弦轨。</p>;
  if (!catalog) return <p className="empty">正在读取和弦和音阶…</p>;
  const tab = view.tab ?? "chords";
  const chords = session.harmony?.chords ?? [];
  const keys = session.harmony?.keys ?? [];
  const chord = chords.find((entry) => entry.id === view.chordId);
  const position = view.beat ?? atPlayhead(session);
  const addChord = () => {
    const beat = atPlayhead(session);
    const occupied = chords.find((entry) => entry.startBeat <= beat && entry.endBeat > beat);
    openHarmony({ beat: occupied?.endBeat ?? beat });
  };
  return <div className="harmony-body">
    <div className="harmony-tabs">
      {([["chords", "和弦事件"], ["keys", "调号"], ["parts", "生成声部"]] as const).map(([page, label]) =>
        <button className={"btn small" + (tab === page ? " on" : "")} key={page} onClick={() => openHarmony({ tab: page })}>{label}</button>)}
    </div>
    {tab === "parts" ? <PartEditor key={view.clipId ?? "new"} session={session} clipId={view.clipId} />
      : <div className="harmony-layout">
        <div className="harmony-list">
          <button className="btn small" onClick={tab === "chords" ? addChord : () => openHarmony({ tab: "keys", beat: atPlayhead(session) })}>
            <I.Plus size={12} />{tab === "chords" ? "新增和弦" : "在播放头设调号"}
          </button>
          {tab === "chords" ? chords.map((item) => <button className={"harmony-list-item" + (item.id === chord?.id ? " on" : "")}
            key={item.id} onClick={() => openHarmony({ chordId: item.id })}>
            <strong>{item.symbol}</strong><span>{formatBBT(item.startBeat, session)} → {formatBBT(item.endBeat, session)}</span>
          </button>) : keys.map((key) => <button className={"harmony-list-item" + (key.beat === position ? " on" : "")}
            key={key.beat} onClick={() => openHarmony({ tab: "keys", beat: key.beat })}>
            <strong>{keyLabel(key)}</strong><span>{formatBBT(key.beat, session)}</span>
          </button>)}
          {(tab === "chords" ? !chords.length : !keys.length) && <span className="empty">从右侧填写第一条事件。</span>}
        </div>
        {tab === "chords" ? <ChordEditor key={chord?.id ?? position} session={session} catalog={catalog} initial={chord} beat={position} />
          : <KeyEditor key={position} session={session} catalog={catalog} beat={position} />}
      </div>}
  </div>;
}
