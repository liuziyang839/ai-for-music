// Chord assistant for the chord pads: ideas for the next chord after what you just played,
// a progression sketch, and whole continuations in several flavours (safe, borrowed colour,
// secondary dominants, modulation). Everything can be auditioned through the track's own
// instrument (voice-led, via harmony.audition) before it goes onto the pads or the chord track.
import { useEffect, useMemo, useRef, useState } from "react";
import type { Session } from "../bridge/types";
import { MAX_PADS, voicePad, type ChordPadState } from "../lib/chordPads";
import {
  CATEGORY_LABELS, STYLES, STYLE_FAMILIES, continueProgression, groupByCategory, keyName, loadChordStats, roman, suggestNext, symbol, toPad,
  type Category, type Chord, type Continuation, type Key, type Style, type Suggestion,
} from "../lib/chordSuggest";
import { barAt, snapBeat } from "../lib/music";
import { isChordStatsLoaded } from "../lib/chordModel";
import { backend, cmd, transportRef, translateError, useStore } from "../store";
import * as I from "./Icons";
import { openMenu } from "./Menu";
import { noteEvents, PATTERNS, performChords, voiceProgression } from "../lib/chordPerform";
import { BASIC_FAMILY, patternInfo, resolvePattern, usePatternCatalog } from "../lib/patternCatalog";
import { openChordMidi } from "./ChordMidi";

export type SketchItem = { chord: Chord; key: Key };
export const MAX_SKETCH = 16;

// ---------------------------------------------------------------- per-viewer state

const store = {
  get<T>(k: string, fallback: T): T { try { const v = localStorage.getItem(k); return v ? JSON.parse(v) as T : fallback; } catch { return fallback; } },
  set(k: string, v: unknown) { try { localStorage.setItem(k, JSON.stringify(v)); } catch { /* convenience only */ } },
};

/** True once the corpus statistics for this style's family have loaded; until then ideas come from the rules alone. */
export function useChordStats(style: Style) {
  const [, bump] = useState(0);
  const ready = isChordStatsLoaded(style);
  useEffect(() => {
    if (ready) return;
    let live = true;
    void loadChordStats(style).then(() => { if (live) bump((n) => n + 1); }).catch(() => {});
    return () => { live = false; };
  }, [style, ready]);
  return ready;
}

export type AssistPrefs = {
  style: Style; adventure: number; length: 4 | 8;
  /** Audition tempo; null follows the project. */ bpm: number | null;
  /** How long each auditioned chord lasts, in bars. */ chordBars: 0.5 | 1 | 2;
  /** Sustain pedal while auditioning: released chords ring until the next one. */ sustain: boolean;
  /** Accompaniment pattern for sequence audition and auto-play (built-in or style-library id). */ pattern: string;
  /** Sequence audition starts over at the end until stopped. */ loop: boolean;
  /** Pads: a click starts the chord in the accompaniment pattern, looping until another pad or a second click. */ autoPlay: boolean;
};
export const AUDITION_BARS: { bars: AssistPrefs["chordBars"]; label: string }[] = [
  { bars: 0.5, label: "半小节" }, { bars: 1, label: "1 小节" }, { bars: 2, label: "2 小节" },
];
const PREFS = "afm.chordassist.prefs";
export function useAssistPrefs() {
  const [prefs, setPrefs] = useState<AssistPrefs>(() => ({ style: "pop", adventure: .35, length: 4, bpm: null, chordBars: 1, sustain: false, pattern: "block", loop: false, autoPlay: false,
    ...store.get<Partial<AssistPrefs>>(PREFS, {}) }));
  const update = (patch: Partial<AssistPrefs>) => setPrefs((p) => { const next = { ...p, ...patch }; store.set(PREFS, next); return next; });
  return [prefs, update] as const;
}

/** A saved earlier state of the sketch, for undo and "历史版本". */
export type SketchVersion = { items: SketchItem[]; at: number; why: string };
const MAX_VERSIONS = 30;
type SketchState = { items: SketchItem[]; locked: boolean; versions: SketchVersion[] };

/**
 * The progression sketch for a track, kept per viewer and per project. An adopted progression is easy to lose
 * (playing pads appends chords, the sketch holds 16), so: adopting, or sending the sketch anywhere, locks it
 * against played chords; every change keeps the previous version for undo; and when full, played chords are
 * refused instead of pushing the oldest chords out.
 */
export function useSketch(trackId: string | undefined) {
  const project = useStore((s) => s.session?.projectPath ?? "");
  const legacy = "afm.chordassist.sketch." + (trackId ?? "");
  const k = "afm.chordassist.sketch2." + project + "|" + (trackId ?? "");
  const read = (): SketchState => {
    if (!trackId) return { items: [], locked: false, versions: [] };
    const saved = store.get<SketchState | null>(k, null);
    return saved ?? { items: store.get<SketchItem[]>(legacy, []), locked: false, versions: [] };
  };
  const [state, setState] = useState<SketchState>(read);
  const [cursor, setCursor] = useState<number | null>(null);
  useEffect(() => { setState(read()); setCursor(null); }, [k]); // eslint-disable-line react-hooks/exhaustive-deps
  const write = (next: SketchState) => { setState(next); if (trackId) store.set(k, next); };
  const { items, locked, versions } = state;
  /** Replaces the chords, keeping the current ones as a version (unless nothing changes). */
  const save = (next: SketchItem[], why: string, lock = locked) => {
    const v = next.slice(0, MAX_SKETCH);
    const same = JSON.stringify(v) === JSON.stringify(items);
    write({ items: v, locked: lock, versions: same || !items.length ? versions
      : [{ items, at: Date.now(), why }, ...versions].slice(0, MAX_VERSIONS) });
  };
  /** Where new chords go: after the chosen chip, else at the end. */
  const at = cursor == null || cursor >= items.length - 1 ? items.length : cursor + 1;
  return {
    items, cursor, setCursor, locked, versions,
    history: items.slice(0, at),
    insert(chords: SketchItem[], why = "加入和弦", lock?: boolean) {
      const next = [...items.slice(0, at), ...chords, ...items.slice(at)];
      if (next.length > MAX_SKETCH) useStore.getState().toast(`草稿最多 ${MAX_SKETCH} 个和弦，超出的部分没有加入`, "info");
      save(next, why, lock);
      setCursor(cursor == null ? null : Math.min(MAX_SKETCH - 1, at + chords.length - 1));
    },
    /** Played chords: append unless it repeats the last one. Ignored while locked or full, so nothing is pushed out. */
    capture(item: SketchItem) {
      if (locked || items.length >= MAX_SKETCH) return;
      const last = items[items.length - 1];
      if (last && last.chord.root === item.chord.root && last.chord.quality === item.chord.quality && (last.chord.bass ?? null) === (item.chord.bass ?? null)) return;
      save([...items, item], "弹奏记录");
      setCursor(null);
    },
    remove(i: number) { save(items.filter((_, j) => j !== i), "删除和弦"); setCursor(null); },
    clear() { save([], "清空草稿", false); setCursor(null); },
    setLocked(on: boolean) { write({ ...state, locked: on }); },
    /** Back to the previous version (the current one stays restorable as a version too). */
    undo() {
      const [prev, ...rest] = versions;
      if (!prev) return;
      write({ items: prev.items, locked, versions: rest });
      setCursor(null);
    },
    restore(v: SketchVersion) { save(v.items, "恢复历史版本"); setCursor(null); },
  };
}
export type Sketch = ReturnType<typeof useSketch>;

// ---------------------------------------------------------------- audition

/** Plays chords through the track instrument as guide notes, voice-led from one to the next. */
export function useAudition(trackId: string | undefined, state: ChordPadState | undefined, session: Session | null, prefs: AssistPrefs) {
  const last = useRef<{ notes: number[]; at: number }>({ notes: [], at: 0 });
  const timers = useRef<number[]>([]);
  const [playing, setPlaying] = useState<{ id: string; index: number } | null>(null);
  const clear = () => { for (const t of timers.current) clearTimeout(t); timers.current = []; };
  const opts = useRef(prefs);
  opts.current = prefs;

  const voice = (chord: Chord) => {
    const s = { octave: state?.octave ?? 4, voiceLeading: true, spread: state?.spread ?? "close", bass: state?.bass ?? true };
    const fresh = performance.now() - last.current.at > 2500;
    let notes = voicePad(toPad(chord), s, fresh ? [] : last.current.notes);
    last.current = { notes: s.bass ? notes.slice(1) : notes, at: performance.now() };
    // Keep audition notes out of the chord pads' trigger keys, or the pads would turn them into chords.
    if (state?.enabled) {
      const lo = state.triggerNote, hi = state.triggerNote + state.pads.length - 1;
      notes = notes.map((n) => { let v = n; while (v >= lo && v <= hi && v + 12 <= 127) v += 12; return v; });
    }
    return [...new Set(notes)].sort((a, b) => a - b);
  };
  const send = async (params: Record<string, unknown>) => {
    if (!trackId) return false;
    const r = await backend.request("chordpads.audition", { trackId, ...params });
    if (!r.ok && !params.stopAll && params.on !== false) useStore.getState().toast(translateError(r.error ?? "无法试听"), "error");
    return r.ok;
  };
  const on = (id: string, chord: Chord) => send({ voice: id, on: true, pitches: voice(chord), velocity: 96, sustain: opts.current.sustain });
  const off = (id: string) => send({ voice: id, on: false });
  /** Length of one auditioned chord at the audition tempo (clamped to 0.25–8 s). */
  const chordMs = () => {
    const beats = (session?.timeSig.numerator ?? 4) * 4 / (session?.timeSig.denominator ?? 4) * opts.current.chordBars;
    const bpm = opts.current.bpm ?? session?.bpm ?? 120;
    return Math.max(250, Math.min(8000, beats * 60000 / Math.max(20, bpm)));
  };
  const stop = () => { clear(); setPlaying(null); void send({ stopAll: true }); };

  /** One chord for the chosen chord length (clicks on chips and cards). Each click is its own voice, so it never cuts a held key. */
  const play = (chord: Chord) => {
    clear();
    setPlaying(null);
    void on("click", chord);
    timers.current.push(window.setTimeout(() => void off("click"), chordMs()));
  };
  /** Sound a chord until release(id): computer keys held down, like a pad. Several ids can sound together. */
  const hold = (chord: Chord, id = "key") => { void on(id, chord); };
  const release = (id = "key") => { void off(id); };

  /** Keeps audition pitches out of the pads' trigger keys, or the pads would turn them into chords. */
  const clearOfTriggers = (n: number) => {
    if (!state?.enabled) return n;
    const lo = state.triggerNote, hi = state.triggerNote + state.pads.length - 1;
    let v = n; while (v >= lo && v <= hi && v + 12 <= 127) v += 12; return v;
  };
  /**
   * A sequence at the audition tempo in the chosen accompaniment pattern, one chord per chosen length.
   * With loop on it starts over until stopped. Block chords keep the sustain pedal behaviour.
   */
  const playSequence = (id: string, chords: Chord[], from = 0, pattern?: string, loop?: boolean) => {
    // Auto-play on pads must also work while playing or recording; other auditions wait for stop.
    if (transportRef.current.playing && id !== "auto") { useStore.getState().toast("先停止播放，再试听整段", "info"); return; }
    if (!chords.length) return;
    clear();
    void send({ stopAll: true });
    last.current.at = 0;
    const p = opts.current;
    const bar = (session?.timeSig.numerator ?? 4) * 4 / (session?.timeSig.denominator ?? 4);
    const bpm = Math.max(20, p.bpm ?? session?.bpm ?? 120);
    const msPerBeat = 60000 / bpm;
    const chordBeats = Math.max(0.25, Math.min(8000 / msPerBeat, bar * p.chordBars));
    const kind = resolvePattern(pattern ?? p.pattern);
    const voiced = voiceProgression(chords, { octave: state?.octave ?? 4, spread: state?.spread ?? "close", bass: state?.bass ?? true });
    const notes = performChords(voiced, { pattern: kind, chordBeats, barBeats: bar, bpm, dynamics: 0.5, humanize: 0.25, seed: 7 });
    const block = kind === "block";
    const total = chords.length * chordBeats * msPerBeat;
    const run = () => {
      chords.forEach((_, i) => timers.current.push(window.setTimeout(() => setPlaying({ id, index: from + i }), i * chordBeats * msPerBeat)));
      noteEvents(notes).forEach((ev, k) => {
        const voice = `${id}-${k % 24}`;
        const pitches = [...new Set(ev.notes.map((n) => clearOfTriggers(n.pitch)))].sort((a, b) => a - b);
        const velocity = Math.round(ev.notes.reduce((s, n) => s + n.velocity, 0) / ev.notes.length);
        const len = Math.max(...ev.notes.map((n) => n.lengthBeats));
        timers.current.push(window.setTimeout(() => void send({ voice, on: true, pitches, velocity, ...(block ? { sustain: p.sustain } : {}) }), ev.at * msPerBeat));
        timers.current.push(window.setTimeout(() => void send({ voice, on: false }), (ev.at + len) * msPerBeat - 4));
      });
      timers.current.push(window.setTimeout(() => {
        if (loop ?? opts.current.loop) { timers.current = []; run(); return; }
        setPlaying(null);
        if (p.sustain) void send({ stopAll: true });
      }, total));
    };
    run();
  };
  useEffect(() => () => { clear(); if (trackId) void backend.request("chordpads.audition", { trackId, stopAll: true }); }, [trackId]);
  return { play, playSequence, stop, playing, hold, release };
}
export type Audition = ReturnType<typeof useAudition>;

// ---------------------------------------------------------------- shared bits

export const padIndexOf = (pads: { root: number; quality: string; bass: number | null }[], c: Chord) =>
  pads.findIndex((p) => p.root === c.root && p.quality === c.quality && (p.bass ?? null) === (c.bass ?? null));

function Strength({ value }: { value: number }) {
  const n = value > .66 ? 3 : value > .33 ? 2 : 1;
  return <span className="ca-strength" aria-label={`推荐度 ${Math.round(value * 100)}%`}>{[0, 1, 2].map((i) => <i key={i} className={i < n ? "on" : ""} />)}</span>;
}

function Tag({ category }: { category: Category }) {
  return <span className={"ca-tag cat-" + category} title={CATEGORY_LABELS[category].tip}>{CATEGORY_LABELS[category].label}</span>;
}

// ---------------------------------------------------------------- 弹奏 view: next-step strip

/** Under the pads: what to try after the chord you just played. */
/** Computer keys that play the suggestions (one row above the pads' 1–9). */
export const SUGGESTION_KEYS = ["KeyQ", "KeyW", "KeyE", "KeyR", "KeyT", "KeyY", "KeyU", "KeyI", "KeyO", "KeyP"] as const;
export const SUGGESTION_DRAG = "application/x-afm-chord";

export function useNextIdeas(after: SketchItem[], keyNow: Key, prefs: AssistPrefs) {
  const ready = useChordStats(prefs.style);
  return useMemo(() => suggestNext(after.map((s) => s.chord), { key: keyNow, style: prefs.style, adventure: prefs.adventure }).slice(0, SUGGESTION_KEYS.length),
    [after, keyNow, prefs.style, prefs.adventure, ready]);
}

export function NextStrip({ after, ideas, pads, audition, onSelectPad, onPlace, canPlace, keys, held }: {
  after: SketchItem[]; ideas: ReturnType<typeof suggestNext>; pads: { root: number; quality: string; bass: number | null }[]; audition: Audition;
  onSelectPad(i: number): void; onPlace(chord: Chord): void; canPlace: boolean;
  /** Show the Q–Y key caps (keyboard playing is on). */ keys: boolean; /** Suggestions currently held down by their keys. */ held: ReadonlySet<number>;
}) {
  const prev = after[after.length - 1];
  return <div className="ca-next" role="group" aria-label="下一步推荐">
    <span className="ca-next-head">{prev ? <>接在 <b>{symbol(prev.chord, prev.key)}</b> 后</> : "从这里开始"}</span>
    <div className="ca-next-list">
      {ideas.map((s, i) => {
        const pad = padIndexOf(pads, s.chord);
        const cap = SUGGESTION_KEYS[i]?.slice(3);
        return <span key={i} className={"ca-next-item cat-" + s.category + (i === 0 ? " best" : "") + (held.has(i) ? " held" : "")}>
          <button type="button" className="ca-next-chip" draggable={canPlace}
            title={`${s.reason}${pad >= 0 ? `（第 ${pad + 1} 格）` : ""}\n点击试听${keys && cap ? `，或按住 ${cap}` : ""}${canPlace ? " · 拖到任意格子替换它" : ""}`}
            onDragStart={(e) => { e.dataTransfer.setData(SUGGESTION_DRAG, JSON.stringify(s.chord)); e.dataTransfer.effectAllowed = "copy"; }}
            onClick={() => { audition.play(s.chord); if (pad >= 0) onSelectPad(pad); }}>
            {keys && cap && <kbd className="ca-next-key">{cap}</kbd>}
            <strong>{symbol(s.chord, s.key)}</strong><em>{roman(s.chord, s.key)}</em>
            {pad >= 0 && <span className="ca-next-pad">{pad + 1}</span>}
          </button>
          {pad < 0 && canPlace && <button type="button" className="ca-next-place" aria-label={`把 ${symbol(s.chord, s.key)} 加到和弦板`}
            title={pads.length < MAX_PADS ? "加到和弦板末尾的新格子（不会替换已有和弦）" : "和弦板已满：替换当前格子的下一格"}
            onClick={() => onPlace(s.chord)}><I.Plus size={10} /></button>}
        </span>;
      })}
    </div>
  </div>;
}

// ---------------------------------------------------------------- 灵感 view

export function AssistantView({ sketch, keyNow, prefs, setPrefs, audition, session, editable, onUsePads }: {
  sketch: Sketch; keyNow: Key; prefs: AssistPrefs; setPrefs(p: Partial<AssistPrefs>): void; audition: Audition;
  session: Session; editable: boolean; onUsePads(chords: Chord[]): void;
}) {
  const [seed, setSeed] = useState(1);
  const history = sketch.history;
  const chords = history.map((s) => s.chord);
  const key = history[history.length - 1]?.key ?? keyNow;
  const opts = { key, style: prefs.style, adventure: prefs.adventure };
  const ready = useChordStats(prefs.style);
  const ideas = useMemo(() => suggestNext(chords, opts), [JSON.stringify(chords), key.root, key.scale, prefs.style, prefs.adventure, ready]);
  const best = ideas[0];
  const groups = useMemo(() => groupByCategory(ideas.slice(1), 6), [ideas]);
  // Always write at least two chords, ending on a 4-bar boundary.
  const length = Math.max(prefs.length, Math.ceil((chords.length + 2) / 4) * 4);
  const continuations = useMemo(() => continueProgression(chords, { ...opts, length, seed }),
    [JSON.stringify(chords), key.root, key.scale, prefs.style, prefs.adventure, length, seed, ready]);

  const add = (s: { chord: Chord; key: Key }) => { sketch.insert([{ chord: s.chord, key: s.key }]); audition.play(s.chord); };
  const take = (c: Continuation) => {
    // An adopted progression is locked, so chords played on the pads afterwards do not get appended to it.
    sketch.insert(c.chords.map((x) => ({ chord: x.chord, key: x.key })), "采用续写", true);
    audition.playSequence("sketch", [...sketch.items.slice(0, history.length), ...c.chords].map((x) => x.chord));
  };
  const writeChordTrack = async () => {
    const items = sketch.items;
    if (!items.length) return;
    let start = Math.max(0, snapBeat(transportRef.current.positionBeats, 4, session, true));
    const placed: { startBeat: number; endBeat: number; root: number; quality: string; inversion: number; bass: number | null }[] = [];
    for (const it of items) {
      const end = barAt(start, session).end;
      placed.push({ startBeat: start, endBeat: end, root: it.chord.root, quality: it.chord.quality, inversion: 0, bass: it.chord.bass ?? null });
      start = end;
    }
    const from = placed[0].startBeat, to = placed[placed.length - 1].endBeat;
    const kept = (session.harmony?.chords ?? []).flatMap(({ symbol: _s, pitchClasses: _p, ...c }) => {
      if (c.endBeat <= from || c.startBeat >= to) return [c];
      const parts = [];
      if (c.startBeat < from) parts.push({ ...c, endBeat: from });
      if (c.endBeat > to) parts.push({ ...c, id: undefined, startBeat: to });
      return parts;
    });
    const all = [...kept, ...placed].sort((a, b) => a.startBeat - b.startBeat);
    if (await cmd("harmony.replace", { chords: all }, session.revision)) {
      sketch.setLocked(true);
      useStore.getState().toast(`已写入和弦轨：${items.length} 个和弦，每小节一个`);
    }
  };
  const when = (t: number) => new Date(t).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" });
  const sketchMenu = (e: React.MouseEvent) => openMenu(e, [
    { label: "放到和弦板", tip: "用草稿替换全部格子", disabled: !editable || !sketch.items.length,
      action: () => { sketch.setLocked(true); onUsePads(sketch.items.map((s) => s.chord)); } },
    { label: "写入和弦轨", tip: "从播放头所在小节起，每小节一个", disabled: !sketch.items.length || !!session.recording, action: () => void writeChordTrack() },
    { label: "生成 MIDI 片段…", tip: "按伴奏型把草稿演奏成 MIDI，放进工程", disabled: !sketch.items.length || !!session.recording,
      action: () => { sketch.setLocked(true); openChordMidi(sketch.items.map((s) => s.chord), prefs); } },
    { sep: true },
    { label: "撤销上一步", tip: "回到改动前的草稿", disabled: !sketch.versions.length, action: () => sketch.undo() },
    ...sketch.versions.slice(0, 8).map((v) => ({ label: `恢复 ${when(v.at)} · ${v.why}前`, tip: v.items.map((x) => symbol(x.chord, x.key)).join("  "),
      action: () => sketch.restore(v) })),
    { sep: true },
    { label: "清空草稿", tip: "清空后仍可从上面的历史版本恢复", disabled: !sketch.items.length, action: () => sketch.clear() },
  ]);
  const playingSketch = audition.playing?.id === "sketch" ? audition.playing.index : -1;

  return <div className="ca">
    <div className="ca-sketch" role="list" aria-label="和弦草稿">
      <span className="ca-sketch-title">草稿</span>
      <div className="ca-sketch-row">
        {sketch.items.map((s, i) => {
          const prevKey = sketch.items[i - 1]?.key;
          const turned = prevKey && (prevKey.root !== s.key.root || prevKey.scale !== s.key.scale);
          return <span key={i} role="listitem" className={"ca-sk" + (playingSketch === i ? " playing" : "") + (sketch.cursor === i ? " cursor" : "")}>
            {turned && <span className="ca-sk-key" title="从这里转调">→ {keyName(s.key)}</span>}
            <button type="button" className="ca-sk-chip" title="单击试听；再次单击在它后面接和弦"
              onClick={() => { audition.play(s.chord); sketch.setCursor(sketch.cursor === i || i === sketch.items.length - 1 ? (sketch.cursor === i ? null : i) : i); }}>
              <em>{roman(s.chord, s.key)}</em><strong>{symbol(s.chord, s.key)}</strong>
            </button>
            <button type="button" className="ca-sk-x" aria-label={`删除 ${symbol(s.chord, s.key)}`} onClick={() => sketch.remove(i)}><I.X size={9} /></button>
          </span>;
        })}
        {best && <button type="button" className="ca-sk-ghost" title={`下一个推荐：${symbol(best.chord, best.key)} · ${best.reason}`} onClick={() => add(best)}>
          <em>下一个</em><strong>{symbol(best.chord, best.key)}</strong><I.Plus size={10} />
        </button>}
        {!sketch.items.length && <span className="ca-sk-empty">弹几个和弦，或从下面的推荐开始</span>}
      </div>
      <div className="ca-sketch-tools">
        {audition.playing?.id === "sketch"
          ? <button type="button" className="btn small on" onClick={audition.stop}><I.Stop size={11} />停止</button>
          : <button type="button" className="btn small" disabled={!sketch.items.length} onClick={() => audition.playSequence("sketch", sketch.items.map((s) => s.chord))}><I.Play size={11} />试听整段</button>}
        <PatternQuick value={prefs.pattern} disabled={!sketch.items.length}
          onChange={(pattern) => { setPrefs({ pattern }); if (sketch.items.length) audition.playSequence("sketch", sketch.items.map((s) => s.chord), 0, pattern); }} />
        <button type="button" className="btn small" disabled={!sketch.items.length || !!session.recording} title="按伴奏型把草稿演奏成 MIDI 片段，放进工程"
          onClick={() => { sketch.setLocked(true); openChordMidi(sketch.items.map((s) => s.chord), prefs); }}><I.Midi size={11} />生成 MIDI</button>
        <button type="button" className={"btn small icon" + (sketch.locked ? " on" : "")} aria-pressed={sketch.locked}
          title={sketch.locked ? "草稿已锁定：弹和弦板不会再往里加和弦（点击解锁）" : "锁定草稿：弹和弦板时不再往里记录和弦"}
          onClick={() => sketch.setLocked(!sketch.locked)}>{sketch.locked ? <I.Lock size={11} /> : <I.Unlock size={11} />}</button>
        <button type="button" className="btn small icon" disabled={!sketch.versions.length} aria-label="撤销草稿改动"
          title={sketch.versions[0] ? `撤销：回到${sketch.versions[0].why}前` : "没有可撤销的改动"} onClick={() => sketch.undo()}><I.Undo size={11} /></button>
        <button type="button" className="btn small icon" aria-label="草稿操作" title="放到和弦板 / 写入和弦轨 / 清空" onClick={sketchMenu}>⋯</button>
      </div>
    </div>

    <div className="ca-body">
      <section className="ca-ideas" aria-label="下一个和弦">
        <header className="ca-h">
          <strong>{chords.length ? <>接在 {symbol(chords[chords.length - 1], key)} 后面</> : "第一个和弦"}</strong>
          <span>{keyName(key)}{sketch.cursor != null && sketch.cursor < sketch.items.length - 1 ? " · 插入到草稿中间" : ""}</span>
        </header>
        {best && <div className={"ca-hero cat-" + best.category}>
          <button type="button" className="ca-hero-main" onClick={() => audition.play(best.chord)} title="试听">
            <span className="ca-hero-label">最推荐</span>
            <strong>{symbol(best.chord, best.key)}</strong>
            <em>{roman(best.chord, best.key)}{best.key.root !== key.root || best.key.scale !== key.scale ? ` · → ${keyName(best.key)}` : ""}</em>
          </button>
          <p>{best.reason}</p>
          <div className="ca-hero-actions">
            <button type="button" className="btn small" onClick={() => audition.play(best.chord)}><I.Play size={11} />试听</button>
            <button type="button" className="btn small primary" onClick={() => add(best)}><I.Plus size={11} />加入草稿</button>
          </div>
        </div>}
        <div className="ca-groups">
          {groups.map((g) => <div key={g.category} className="ca-group">
            <Tag category={g.category} />
            <div className="ca-cards">
              {g.items.map((s, i) => <IdeaCard key={i} s={s} contextKey={key} onPlay={() => audition.play(s.chord)} onAdd={() => add(s)} />)}
            </div>
          </div>)}
        </div>
      </section>

      <section className="ca-cont" aria-label="续写">
        <header className="ca-h">
          <strong>续写</strong>
          <div className="seg" role="group" aria-label="续写长度">
            {([4, 8] as const).map((n) => <button key={n} type="button" className={"btn" + (prefs.length === n ? " on" : "")} aria-pressed={prefs.length === n}
              onClick={() => setPrefs({ length: n })}>{n} 个</button>)}
          </div>
          <button type="button" className="btn small" title="换一批续写" onClick={() => setSeed((s) => s + 1)}><I.Sparkle size={11} />换一批</button>
        </header>
        <div className="ca-cont-list">
          {continuations.map((c, ci) => {
            const id = "cont-" + c.id;
            const on = audition.playing?.id === id;
            return <div key={c.id + ci} className={"ca-row" + (ci === 0 ? " best" : "")}>
              <div className="ca-row-head">
                <span className={"ca-row-label" + (ci === 0 ? " best" : "")}>{c.label}</span>
                <span className="ca-row-desc">{c.description}</span>
              </div>
              <div className="ca-row-chords">
                {chords.slice(-2).map((h, i) => <span key={"h" + i} className="ca-mini given">{symbol(h, key)}</span>)}
                {c.chords.map((x, i) => {
                  const turned = i > 0 ? c.chords[i - 1].key.root !== x.key.root || c.chords[i - 1].key.scale !== x.key.scale
                    : x.key.root !== key.root || x.key.scale !== key.scale;
                  const idx = Math.min(2, chords.length) + i;
                  return <span key={i} className={"ca-mini cat-" + x.category + (on && audition.playing?.index === idx ? " playing" : "")}
                    title={`${roman(x.chord, x.key)} · ${CATEGORY_LABELS[x.category].label}${turned ? " · 转到 " + keyName(x.key) : ""}`}>
                    {turned && <i className="ca-mini-turn" />}{symbol(x.chord, x.key)}
                  </span>;
                })}
              </div>
              <div className="ca-row-actions">
                {on ? <button type="button" className="btn small on" onClick={audition.stop}><I.Stop size={11} />停止</button>
                  : <button type="button" className="btn small" onClick={() => audition.playSequence(id, [...chords.slice(-2), ...c.chords.map((x) => x.chord)])}>
                    <I.Play size={11} />试听</button>}
                <button type="button" className="btn small" onClick={() => take(c)}>采用</button>
              </div>
            </div>;
          })}
          {!continuations.length && <p className="ca-none">这个风格和冒险度下没有新的续写，换个风格或调高冒险度试试。</p>}
        </div>
      </section>
    </div>
  </div>;
}

/** Next to "试听整段": pick how the sketch is performed and hear it at once, without opening "生成 MIDI". */
function PatternQuick({ value, disabled, onChange }: { value: string; disabled: boolean; onChange(id: string): void }) {
  const catalog = usePatternCatalog();
  const open = (e: React.MouseEvent) => openMenu(e, [
    ...PATTERNS.map((x) => ({ label: x.label, tip: x.tip, checked: value === x.id, action: () => onChange(x.id) })),
    ...catalog.families.flatMap((f) => [{ sep: true as const }, ...f.styles.flatMap((st) => st.patterns.map((x) => ({
      label: `${st.label} · ${x.name}`, tip: x.tip, checked: value === x.id, action: () => onChange(x.id) })))]),
  ]);
  return <button type="button" className="btn small ca-pat-quick" disabled={disabled} title="换一种演奏方式并立即试听（不用打开生成 MIDI）"
    onClick={open}>{patternInfo(value).label}<I.Chevron size={10} /></button>;
}

function IdeaCard({ s, contextKey, onPlay, onAdd }: { s: Suggestion; contextKey: Key; onPlay(): void; onAdd(): void }) {
  const turned = s.key.root !== contextKey.root || s.key.scale !== contextKey.scale;
  return <span className={"ca-card cat-" + s.category}>
    <button type="button" className="ca-card-main" title={s.reason + "（单击试听，双击加入）"} onClick={onPlay} onDoubleClick={onAdd}>
      <strong>{symbol(s.chord, s.key)}</strong>
      <em>{turned ? "→ " + keyName(s.key) : roman(s.chord, s.key)}</em>
      <Strength value={s.score} />
    </button>
    <button type="button" className="ca-card-add" aria-label={`加入 ${symbol(s.chord, s.key)}`} title="加入草稿" onClick={onAdd}><I.Plus size={10} /></button>
  </span>;
}

// ---------------------------------------------------------------- bar controls

export function AssistControls({ prefs, setPrefs }: { prefs: AssistPrefs; setPrefs(p: Partial<AssistPrefs>): void }) {
  return <>
    <span className="cpad-label">风格</span>
    <StylePicker value={prefs.style} onChange={(style) => setPrefs({ style })} />
    <label className="ca-adv" title="越大胆，借用、离调、转调的和弦越多">
      <span>稳</span>
      <input type="range" min={0} max={100} step={5} value={Math.round(prefs.adventure * 100)} aria-label="冒险度"
        style={{ ["--v" as string]: Math.round(prefs.adventure * 100) + "%" }}
        onChange={(e) => setPrefs({ adventure: Number(e.target.value) / 100 })} />
      <span>大胆</span>
    </label>
    <AuditionSettings prefs={prefs} setPrefs={setPrefs} />
  </>;
}

/** Two-level style picker: families on the left, sub-styles with what they sound like on the right. */
function StylePicker({ value, onChange }: { value: Style; onChange(style: Style): void }) {
  const [open, setOpen] = useState(false);
  const [query, setQuery] = useState("");
  const familyOf = (id: Style) => STYLE_FAMILIES.find((f) => f.styles.some((s) => s.id === id)) ?? STYLE_FAMILIES[0];
  const [family, setFamily] = useState(() => familyOf(value).id);
  const pop = useRef<HTMLDivElement>(null), button = useRef<HTMLButtonElement>(null), search = useRef<HTMLInputElement>(null);
  // Hover switches family only after the pointer rests on a tab, so sweeping across the tabs does not flip the list.
  const hover = useRef(0);
  const hoverFamily = (id: typeof family) => { clearTimeout(hover.current); hover.current = window.setTimeout(() => setFamily(id), 140); };
  useEffect(() => () => clearTimeout(hover.current), []);
  const [frame] = useState(() => ({ style: {} as React.CSSProperties }));
  const current = STYLES.find((s) => s.id === value) ?? STYLES[0];
  useEffect(() => {
    if (!open) return;
    setFamily(familyOf(value).id); setQuery("");
    requestAnimationFrame(() => search.current?.focus());
    const away = (e: PointerEvent) => { const t = e.target as Node; if (!pop.current?.contains(t) && !button.current?.contains(t)) setOpen(false); };
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); e.stopImmediatePropagation(); setOpen(false); } };
    window.addEventListener("pointerdown", away, true); window.addEventListener("keydown", esc, true);
    return () => { window.removeEventListener("pointerdown", away, true); window.removeEventListener("keydown", esc, true); };
  }, [open]);
  // The toolbar scrolls sideways (and clips), so the popover is fixed to the window next to its button.
  const place = (): React.CSSProperties => {
    const r = button.current?.getBoundingClientRect();
    if (!r) return {};
    const width = Math.min(620, window.innerWidth - 16);
    const left = Math.max(8, Math.min(window.innerWidth - width - 8, r.left));
    const below = window.innerHeight - r.bottom - 12, above = r.top - 12;
    const height = Math.min(440, Math.max(below, above));
    // A fixed height (not max-height): switching family must not resize the popover, or with the popover above its
    // button the tabs would slide under a resting pointer, hover another family, resize again… and flicker.
    return below >= Math.min(440, above) ? { left, top: r.bottom + 6, width, height } : { left, bottom: window.innerHeight - r.top + 6, width, height };
  };
  const q = query.trim().toLowerCase();
  const matches = (st: (typeof STYLES)[number]) => !q || [st.label, st.tip, st.id, ...st.examples].some((t) => t.toLowerCase().includes(q));
  const list = q ? STYLES.filter(matches) : STYLE_FAMILIES.find((f) => f.id === family)?.styles ?? [];
  const pick = (id: Style) => { onChange(id); setOpen(false); };
  return <span className="ca-sty">
    <button type="button" ref={button} className={"btn small ca-sty-btn" + (open ? " on" : "")} aria-haspopup="dialog" aria-expanded={open}
      aria-label={`和声风格：${familyOf(value).label} · ${current.label}`} title={`${current.tip}${current.examples.length ? `\n像：${current.examples.join("、")}` : ""}`}
      onClick={() => { if (!open) frame.style = place(); setOpen((v) => !v); }}>
      <span className="ca-sty-fam">{familyOf(value).label}</span><span className="ca-sty-name">{current.label}</span><I.Chevron size={10} />
    </button>
    {open && <div className="ca-sty-pop" ref={pop} role="dialog" aria-label="选择和声风格" style={frame.style}>
      <div className="ca-sty-search">
        <I.Search size={12} />
        <input ref={search} className="input" placeholder="搜索风格、艺人或特点，例如 Radiohead、City pop、减七" value={query}
          onChange={(e) => setQuery(e.target.value)}
          onKeyDown={(e) => { if (e.key === "Enter" && list[0]) pick(list[0].id); }} aria-label="搜索风格" />
      </div>
      <div className="ca-sty-body">
        {!q && <div className="ca-sty-fams" role="tablist" aria-label="风格大类">
          {STYLE_FAMILIES.map((f) => <button key={f.id} type="button" role="tab" aria-selected={f.id === family}
            className={"ca-sty-famtab" + (f.id === family ? " on" : "") + (f.id === familyOf(value).id ? " has" : "")}
            onClick={() => { clearTimeout(hover.current); setFamily(f.id); }} onPointerEnter={() => hoverFamily(f.id)}
            onPointerLeave={() => clearTimeout(hover.current)}>
            <span>{f.label}</span><em>{f.styles.length}</em></button>)}
        </div>}
        <div className="ca-sty-list" role="listbox" aria-label="子风格">
          {list.map((st) => <button key={st.id} type="button" role="option" aria-selected={st.id === value}
            className={"ca-sty-item" + (st.id === value ? " on" : "")} onClick={() => pick(st.id)}>
            <span className="ca-sty-item-head"><strong>{st.label}</strong>
              {q && <span className="ca-sty-tag">{familyOf(st.id).label}</span>}
              {st.ruleOnly && <span className="ca-sty-tag rule" title="曲库里这个风格的样本较少，推荐主要来自乐理规则">规则为主</span>}</span>
            <span className="ca-sty-tip">{st.tip}</span>
            {st.examples.length > 0 && <span className="ca-sty-ex">像 {st.examples.join(" · ")}</span>}
          </button>)}
          {!list.length && <p className="ca-sty-none">没有找到“{query}”，换个关键词试试。</p>}
        </div>
      </div>
    </div>}
  </span>;
}

/** Audition tempo, chord length and sustain pedal. The pedal is one click away; the rest sits in a small popover. */
function AuditionSettings({ prefs, setPrefs }: { prefs: AssistPrefs; setPrefs(p: Partial<AssistPrefs>): void }) {
  const [open, setOpen] = useState(false);
  const bpmNow = useStore((s) => s.session?.bpm ?? 120);
  const pop = useRef<HTMLDivElement>(null), button = useRef<HTMLButtonElement>(null);
  useEffect(() => {
    if (!open) return;
    const away = (e: PointerEvent) => { const t = e.target as Node; if (!pop.current?.contains(t) && !button.current?.contains(t)) setOpen(false); };
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); e.stopImmediatePropagation(); setOpen(false); } };
    window.addEventListener("pointerdown", away, true); window.addEventListener("keydown", esc, true);
    return () => { window.removeEventListener("pointerdown", away, true); window.removeEventListener("keydown", esc, true); };
  }, [open]);
  const bars = AUDITION_BARS.find((b) => b.bars === prefs.chordBars)?.label ?? "1 小节";
  // The toolbar scrolls sideways (and clips), so the popover is fixed to the window next to its button.
  const place = (): React.CSSProperties => {
    const r = button.current?.getBoundingClientRect();
    if (!r) return {};
    const left = Math.max(8, Math.min(window.innerWidth - 348, r.right - 340));
    return r.bottom + 200 < window.innerHeight ? { left, top: r.bottom + 6 } : { left, bottom: window.innerHeight - r.top + 6 };
  };
  return <span className="ca-aud">
    <button type="button" className={"btn small ca-pedal" + (prefs.sustain ? " on" : "")} aria-pressed={prefs.sustain}
      title="延音踏板：试听时松开的和弦会一直响到下一个和弦（每换一个和弦自动换踏板）" onClick={() => setPrefs({ sustain: !prefs.sustain })}>
      <I.Pedal size={13} />踏板</button>
    <button type="button" className={"btn small" + (prefs.loop ? " on" : "")} aria-pressed={prefs.loop}
      title="循环试听：试听整段和续写时，放完自动从头再来，直到点停止" onClick={() => setPrefs({ loop: !prefs.loop })}>
      <I.Loop size={13} />循环</button>
    <button type="button" ref={button} className={"btn small" + (open ? " on" : "")} aria-expanded={open}
      title="试听的伴奏型、速度和每个和弦的时长" onClick={() => setOpen((v) => !v)}>
      {patternInfo(prefs.pattern).label} · {prefs.bpm ?? Math.round(bpmNow)} BPM · {bars}</button>
    {open && <div className="ca-aud-pop" ref={pop} role="dialog" aria-label="试听设置" style={place()}>
      <div className="ca-aud-row top">
        <span className="ca-aud-label">伴奏型</span>
        <PatternPicker value={prefs.pattern} onChange={(id) => setPrefs({ pattern: id })} />
      </div>
      <div className="ca-aud-row">
        <span className="ca-aud-label">速度</span>
        <label className="addtrack-check"><input type="checkbox" checked={prefs.bpm === null}
          onChange={(e) => setPrefs({ bpm: e.target.checked ? null : Math.round(bpmNow) })} />跟随工程（{Math.round(bpmNow)}）</label>
      </div>
      <div className="ca-aud-row">
        <span className="ca-aud-label" />
        <input type="range" min={40} max={220} step={1} disabled={prefs.bpm === null} value={prefs.bpm ?? Math.round(bpmNow)} aria-label="试听速度"
          onChange={(e) => setPrefs({ bpm: Number(e.target.value) })} />
        <input className="input ca-aud-bpm" type="number" min={40} max={220} disabled={prefs.bpm === null} value={prefs.bpm ?? Math.round(bpmNow)} aria-label="试听速度数值"
          onChange={(e) => { const v = Number(e.target.value); if (v >= 40 && v <= 220) setPrefs({ bpm: Math.round(v) }); }} />
      </div>
      <div className="ca-aud-row">
        <span className="ca-aud-label">每个和弦</span>
        <div className="seg" role="radiogroup" aria-label="每个和弦的时长">
          {AUDITION_BARS.map((b) => <button key={b.bars} type="button" role="radio" aria-checked={prefs.chordBars === b.bars}
            className={"btn small" + (prefs.chordBars === b.bars ? " on" : "")} onClick={() => setPrefs({ chordBars: b.bars })}>{b.label}</button>)}
        </div>
      </div>
      <div className="ca-aud-row">
        <span className="ca-aud-label">延音踏板</span>
        <label className="addtrack-check"><input type="checkbox" checked={prefs.sustain} onChange={(e) => setPrefs({ sustain: e.target.checked })} />
          松开后继续响，到下一个和弦再换踏板</label>
      </div>
      <p className="ca-aud-note">只影响试听，不改工程速度。试听整段和续写按伴奏型演奏；单击推荐只响一个柱式和弦。踏板只用于柱式和弦。</p>
    </div>}
  </span>;
}

/** Style family tabs + patterns of that family (basic shapes or the style library). */
function PatternPicker({ value, onChange }: { value: string; onChange: (id: string) => void }) {
  const catalog = usePatternCatalog();
  const [family, setFamily] = useState(() => patternInfo(value).family);
  const fam = catalog.families.find((f) => f.family === family);
  return <div className="ca-aud-patterns-wrap">
    <div className="ca-aud-fams">
      {[BASIC_FAMILY, ...catalog.families.map((f) => f.family)].map((f) => <button key={f} type="button" className={family === f ? "on" : ""} onClick={() => setFamily(f)}>{f}</button>)}
    </div>
    {family === BASIC_FAMILY ? <div className="ca-aud-patterns" role="radiogroup" aria-label="伴奏型">
      {PATTERNS.map((x) => <button key={x.id} type="button" role="radio" aria-checked={value === x.id} title={x.tip}
        className={"btn small" + (value === x.id ? " on" : "")} onClick={() => onChange(x.id)}>{x.label}</button>)}
    </div> : fam?.styles.map((st) => <div key={st.style} className="ca-aud-style">
      <span>{st.label}</span>
      <div className="ca-aud-patterns">{st.patterns.map((x) => <button key={x.id} type="button" role="radio" aria-checked={value === x.id} title={x.tip}
        className={"btn small" + (value === x.id ? " on" : "")} onClick={() => onChange(x.id)}>{x.name}</button>)}</div>
    </div>)}
  </div>;
}
