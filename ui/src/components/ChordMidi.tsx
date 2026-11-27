// "生成 MIDI": performs a chord progression in an accompaniment pattern (with shaped velocities)
// and writes it into the project as a MIDI clip. Like Logic's Session Player / Chord Trigger bounce.
import { useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { Note } from "../bridge/types";
import { noteEvents, PATTERNS, performChords, voiceProgression, type PatternId } from "../lib/chordPerform";
import { BASIC_FAMILY, patternInfo, resolvePattern, usePatternCatalog } from "../lib/patternCatalog";
import type { AccompPattern } from "../lib/accompPatterns";
import { symbol, type Chord } from "../lib/chordSuggest";
import { barAt } from "../lib/music";
import { backend, cmd, refreshSession, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";

type Prefs = { pattern: string; chordBars: 0.5 | 1 | 2; bpm: number | null };
const useChordMidi = create<{ chords: Chord[] | null; prefs: Prefs | null }>(() => ({ chords: null, prefs: null }));
export const openChordMidi = (chords: Chord[], prefs: Prefs) => useChordMidi.setState({ chords, prefs });

const SAVED = "afm.chordmidi";
type Saved = { pattern: string; chordBars: 0.5 | 1 | 2; dynamics: number; humanize: number; octave: number; bass: boolean; repeat: number; at: "playhead" | "start" };
const load = (): Partial<Saved> => { try { return JSON.parse(localStorage.getItem(SAVED) ?? "{}"); } catch { return {}; } };
const keep = (v: Saved) => { try { localStorage.setItem(SAVED, JSON.stringify(v)); } catch { /* storage blocked */ } };
const NEW_TRACK = "__new__";

export function ChordMidiDialog() {
  const { chords, prefs } = useChordMidi();
  if (!chords || !prefs) return null;
  return <Dialog chords={chords} prefs={prefs} />;
}

function Dialog({ chords, prefs }: { chords: Chord[]; prefs: Prefs }) {
  const session = useStore((s) => s.session)!;
  const selectedTrackId = useStore((s) => s.selectedTrackId);
  const saved = useMemo(load, []);
  const [pattern, setPattern] = useState<string>(prefs.pattern ?? saved.pattern ?? "block");
  const catalog = usePatternCatalog();
  const [family, setFamily] = useState<string>(() => patternInfo(prefs.pattern ?? saved.pattern ?? "block").family);
  const resolved = resolvePattern(pattern);
  const [chordBars, setChordBars] = useState<0.5 | 1 | 2>(prefs.chordBars ?? saved.chordBars ?? 1);
  const [dynamics, setDynamics] = useState(saved.dynamics ?? 0.55);
  const [humanize, setHumanize] = useState(saved.humanize ?? 0.35);
  const [octave, setOctave] = useState(saved.octave ?? 4);
  const [bass, setBass] = useState(saved.bass ?? true);
  const [repeat, setRepeat] = useState(saved.repeat ?? 1);
  const [at, setAt] = useState<"playhead" | "start">(saved.at ?? "playhead");
  const instruments = session.tracks.filter((t) => t.kind === "instrument" && !t.frozen);
  const [target, setTarget] = useState(() => instruments.find((t) => t.id === selectedTrackId)?.id ?? instruments[0]?.id ?? NEW_TRACK);
  const [busy, setBusy] = useState(false);
  const [playing, setPlaying] = useState(false);
  const timers = useRef<number[]>([]);
  const close = () => { stop(); useChordMidi.setState({ chords: null, prefs: null }); };

  const bar = session.timeSig.numerator * 4 / session.timeSig.denominator;
  const chordBeats = bar * chordBars;
  const all = useMemo(() => Array.from({ length: repeat }, () => chords).flat(), [chords, repeat]);
  const notes = useMemo(() => performChords(voiceProgression(all, { octave, bass }),
    { pattern: resolved, chordBeats, barBeats: bar, bpm: session.bpm, dynamics, humanize, seed: 11 }), [all, octave, bass, resolved, chordBeats, bar, session.bpm, dynamics, humanize]);
  const length = all.length * chordBeats;

  function stop() {
    for (const t of timers.current) clearTimeout(t);
    timers.current = [];
    setPlaying(false);
    const id = target === NEW_TRACK ? instruments[0]?.id : target;
    if (id) void backend.request("chordpads.audition", { trackId: id, stopAll: true });
  }
  useEffect(() => () => stop(), []); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); e.stopImmediatePropagation(); close(); } };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  });

  const preview = () => {
    if (playing) { stop(); return; }
    const id = target === NEW_TRACK ? instruments[0]?.id : target;
    if (!id) { useStore.getState().toast("先选一条乐器轨来试听"); return; }
    if (transportRef.current.playing) { useStore.getState().toast("先停止播放，再试听", "info"); return; }
    stop();
    setPlaying(true);
    const ms = 60000 / Math.max(20, prefs.bpm ?? session.bpm);
    noteEvents(notes).forEach((ev, k) => {
      const voice = `gen-${k % 24}`;
      const pitches = [...new Set(ev.notes.map((n) => n.pitch))];
      const velocity = Math.round(ev.notes.reduce((s, n) => s + n.velocity, 0) / ev.notes.length);
      const len = Math.max(...ev.notes.map((n) => n.lengthBeats));
      timers.current.push(window.setTimeout(() => void backend.request("chordpads.audition", { trackId: id, voice, on: true, pitches, velocity }), ev.at * ms));
      timers.current.push(window.setTimeout(() => void backend.request("chordpads.audition", { trackId: id, voice, on: false }), (ev.at + len) * ms - 4));
    });
    timers.current.push(window.setTimeout(() => setPlaying(false), length * ms + 50));
  };

  const create = async () => {
    if (busy) return;
    setBusy(true);
    stop();
    let trackId = target;
    if (trackId === NEW_TRACK) {
      const r = await cmd<{ trackId: string }>("track.add", { name: `伴奏 ${PATTERNS.find((p) => p.id === pattern)?.label ?? ""}`.trim(), kind: "instrument" });
      if (!r) { setBusy(false); return; }
      trackId = r.trackId;
    }
    const start = at === "start" ? 0 : barAt(Math.max(0, transportRef.current.positionBeats), session).start;
    const name = chords.slice(0, 4).map((c) => symbol(c)).join(" ") + (chords.length > 4 ? " …" : "");
    const r = await cmd<{ clipId: string }>("midi.add", { trackId, name, startBeat: start, lengthBeats: length,
      notes: notes.map((n) => ({ pitch: n.pitch, startBeat: n.startBeat, lengthBeats: n.lengthBeats, velocity: n.velocity })) });
    setBusy(false);
    if (!r) return;
    keep({ pattern, chordBars, dynamics, humanize, octave, bass, repeat, at });
    await refreshSession();
    const st = useStore.getState();
    st.selectTrack(trackId);
    st.selectClips([r.clipId], r.clipId);
    st.toast(`已生成 MIDI 片段：${all.length} 个和弦，${notes.length} 个音符 · Ctrl+Z 撤销`);
    close();
  };

  return <div className="modal-back" onPointerDown={(e) => { if (e.target === e.currentTarget) close(); }}>
    <div className="modal chord-midi" role="dialog" aria-modal="true" aria-label="生成 MIDI 片段">
      <header className="cm-head">
        <span className="cm-icon"><I.Midi size={16} /></span>
        <div><h3>生成 MIDI 片段</h3><p>{chords.map((c) => symbol(c)).join(" · ")}</p></div>
        <span style={{ flex: 1 }} />
        <button type="button" className="btn flat icon" title="关闭 (Esc)" onClick={close}><I.X /></button>
      </header>
      <div className="cm-body">
        <section>
          <div className="cm-label">伴奏型</div>
          <div className="cm-families" role="tablist" aria-label="风格">
            {[BASIC_FAMILY, ...catalog.families.map((f) => f.family)].map((f) => <button key={f} type="button" role="tab" aria-selected={family === f}
              className={family === f ? "on" : ""} onClick={() => setFamily(f)}>{f}</button>)}
          </div>
          {family === BASIC_FAMILY ? <div className="cm-patterns" role="radiogroup" aria-label="伴奏型">
            {PATTERNS.map((p) => <button key={p.id} type="button" role="radio" aria-checked={pattern === p.id}
              className={"cm-pattern" + (pattern === p.id ? " on" : "")} onClick={() => setPattern(p.id)}>
              <PatternGlyph id={p.id} /><b>{p.label}</b><small>{p.tip}</small></button>)}
          </div> : catalog.families.filter((f) => f.family === family).flatMap((f) => f.styles).map((st) => <div key={st.style} className="cm-style">
            <div className="cm-style-label">{st.label}</div>
            <div className="cm-patterns" role="radiogroup" aria-label={st.label}>
              {st.patterns.map((p) => <button key={p.id} type="button" role="radio" aria-checked={pattern === p.id} title={p.tip}
                className={"cm-pattern" + (pattern === p.id ? " on" : "")} onClick={() => setPattern(p.id)}>
                <AccompGlyph p={p} /><b>{p.name}</b><small>{p.meter[0]}/{p.meter[1]} · {p.source === "POP909" ? "POP909" : "乐理"}</small></button>)}
            </div>
          </div>)}
          {family !== BASIC_FAMILY && !catalog.loaded && <p className="cm-note">正在载入风格库…</p>}
        </section>
        <section className="cm-roll-wrap">
          <Roll notes={notes} length={length} bar={bar} chordBeats={chordBeats} chords={all} />
        </section>
        <section className="cm-grid">
          <label className="cm-field"><span className="cm-label">每个和弦</span>
            <div className="seg" role="radiogroup">{([0.5, 1, 2] as const).map((b) => <button key={b} type="button" role="radio" aria-checked={chordBars === b}
              className={"btn small" + (chordBars === b ? " on" : "")} onClick={() => setChordBars(b)}>{b === 0.5 ? "半小节" : `${b} 小节`}</button>)}</div></label>
          <label className="cm-field"><span className="cm-label">重复</span>
            <div className="seg" role="radiogroup">{[1, 2, 4].map((n) => <button key={n} type="button" role="radio" aria-checked={repeat === n}
              className={"btn small" + (repeat === n ? " on" : "")} onClick={() => setRepeat(n)}>{n} 遍</button>)}</div></label>
          <label className="cm-field"><span className="cm-label">力度 <em>{dynamics < 0.35 ? "轻柔" : dynamics > 0.7 ? "有力" : "适中"}</em></span>
            <input type="range" min={0} max={1} step={0.01} value={dynamics} onChange={(e) => setDynamics(Number(e.target.value))} /></label>
          <label className="cm-field"><span className="cm-label">人性化 <em>{humanize < 0.15 ? "机械" : humanize > 0.6 ? "松弛" : "自然"}</em></span>
            <input type="range" min={0} max={1} step={0.01} value={humanize} onChange={(e) => setHumanize(Number(e.target.value))} /></label>
          <label className="cm-field"><span className="cm-label">音区</span>
            <div className="seg" role="radiogroup">{[3, 4, 5].map((o) => <button key={o} type="button" role="radio" aria-checked={octave === o}
              className={"btn small" + (octave === o ? " on" : "")} onClick={() => setOctave(o)}>{o === 3 ? "低" : o === 4 ? "中" : "高"}</button>)}</div></label>
          <label className="cm-field cm-check"><input type="checkbox" checked={bass} onChange={(e) => setBass(e.target.checked)} />加低音（根音或转位低音）</label>
          <label className="cm-field"><span className="cm-label">放到</span>
            <Select className="input" aria-label="放到哪条轨道" value={target} onChange={(e) => setTarget(e.target.value)}>
              {instruments.map((t) => <option key={t.id} value={t.id}>{t.name}</option>)}
              <option value={NEW_TRACK}>新建乐器轨</option>
            </Select></label>
          <label className="cm-field"><span className="cm-label">位置</span>
            <div className="seg" role="radiogroup">
              <button type="button" role="radio" aria-checked={at === "playhead"} className={"btn small" + (at === "playhead" ? " on" : "")} onClick={() => setAt("playhead")}>播放头所在小节</button>
              <button type="button" role="radio" aria-checked={at === "start"} className={"btn small" + (at === "start" ? " on" : "")} onClick={() => setAt("start")}>第 1 小节</button>
            </div></label>
        </section>
        <p className="cm-note">力度按拍子强弱、和弦变化和乐句起伏自动安排：强拍和低音稍重，内声部稍轻，最高音突出旋律线。生成后是普通 MIDI 片段，可以在钢琴卷帘里继续改。</p>
      </div>
      <footer className="cm-foot">
        <button type="button" className={"btn" + (playing ? " on" : "")} onClick={preview}>{playing ? <><I.Stop size={12} />停止</> : <><I.Play size={12} />试听</>}</button>
        <span className="cm-stat">{all.length} 个和弦 · {notes.length} 个音符 · {Math.round(length / bar * 10) / 10} 小节</span>
        <span style={{ flex: 1 }} />
        <button type="button" className="btn flat" onClick={close}>取消</button>
        <button type="button" className="btn primary" disabled={busy || !notes.length} onClick={() => void create()}>{busy ? "正在生成…" : "生成到工程"}</button>
      </footer>
    </div>
  </div>;
}

/** Mini piano roll of the generated part; bar opacity follows velocity. */
function Roll({ notes, length, bar, chordBeats, chords }: { notes: Note[]; length: number; bar: number; chordBeats: number; chords: Chord[] }) {
  const w = 640, h = 132;
  const lo = Math.min(...notes.map((n) => n.pitch), 48) - 1, hi = Math.max(...notes.map((n) => n.pitch), 72) + 1;
  const x = (b: number) => (b / Math.max(length, 1)) * w;
  const y = (p: number) => h - ((p - lo + 1) / (hi - lo + 1)) * (h - 16);
  const rowH = Math.max(1.5, (h - 16) / (hi - lo + 1) - 0.6);
  return <svg className="cm-roll" viewBox={`0 0 ${w} ${h}`} preserveAspectRatio="none" aria-label="生成结果预览">
    {Array.from({ length: Math.ceil(length / bar) + 1 }, (_, i) => <line key={i} x1={x(i * bar)} x2={x(i * bar)} y1={14} y2={h} className="cm-roll-bar" />)}
    {chords.map((c, i) => <text key={i} x={x(i * chordBeats) + 3} y={10} className="cm-roll-chord">{symbol(c)}</text>)}
    {notes.map((n, i) => <rect key={i} x={x(n.startBeat)} y={y(n.pitch)} width={Math.max(1.5, x(n.lengthBeats) - 0.8)} height={rowH} rx={1}
      className="cm-roll-note" style={{ opacity: 0.35 + (n.velocity / 127) * 0.65 }} />)}
  </svg>;
}

/** Mini picture of a style pattern: chord hits on top, single tones in the middle, bass at the bottom. */
function AccompGlyph({ p }: { p: AccompPattern }) {
  const bar = p.meter[0] * 4 / p.meter[1];
  const row = (h: AccompPattern["hits"][number]) => h.role === "chord" ? 0 : h.role === "tone" && h.register !== "bass" ? 1 : 2;
  return <svg viewBox="0 0 16 12" width="40" height="30" className="cm-glyph" aria-hidden>
    {p.hits.map((h, i) => <rect key={i} x={(h.at / bar) * 16} y={1 + row(h) * 3.6} width={Math.max(0.6, (h.len / bar) * 16 - 0.3)} height={2.6} rx={0.8} opacity={0.45 + h.velocity * 0.55} />)}
  </svg>;
}

function PatternGlyph({ id }: { id: PatternId }) {
  const marks: Record<PatternId, [number, number, number][]> = {
    block: [[0, 16, 0], [0, 16, 1], [0, 16, 2]],
    pulse4: [[0, 3, 0], [4, 3, 0], [8, 3, 0], [12, 3, 0], [0, 3, 1], [4, 3, 1], [8, 3, 1], [12, 3, 1]],
    pulse8: Array.from({ length: 8 }, (_, i) => [i * 2, 1.4, i % 2] as [number, number, number]),
    ballad: [[0, 16, 2], [2, 2, 1], [4, 2, 0], [6, 2, 1], [8, 2, 0], [10, 2, 1], [12, 2, 0], [14, 2, 1]],
    arpUp: Array.from({ length: 8 }, (_, i) => [i * 2, 1.6, 2 - (i % 3)] as [number, number, number]),
    arpUpDown: [[0, 2, 2], [2, 2, 1], [4, 2, 0], [6, 2, 1], [8, 2, 2], [10, 2, 1], [12, 2, 0], [14, 2, 1]],
    alberti: [[0, 2, 2], [2, 2, 0], [4, 2, 1], [6, 2, 0], [8, 2, 2], [10, 2, 0], [12, 2, 1], [14, 2, 0]],
    oompah: [[0, 3, 2], [4, 3, 0], [8, 3, 2], [12, 3, 0]],
    strum: [[0, 2, 0], [4, 2, 0], [6, 1.5, 1], [10, 1.5, 1], [12, 2, 0], [14, 1.5, 1]],
    bossa: [[0, 3, 0], [6, 3, 0], [12, 2, 0], [0, 5, 2], [8, 5, 2]],
    offbeat: [[2, 1.5, 0], [6, 1.5, 0], [10, 1.5, 0], [14, 1.5, 0], [0, 3, 2], [8, 3, 2]],
  };
  return <svg viewBox="0 0 16 12" width="40" height="30" className="cm-glyph" aria-hidden>
    {marks[id].map(([a, l, row], i) => <rect key={i} x={a} y={1 + row * 3.6} width={l - 0.3} height={2.6} rx={0.8} />)}
  </svg>;
}
