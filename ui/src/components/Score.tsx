// Score editor: a MIDI clip as notation (Cubase Score / Logic Score, simplified). Display
// quantize and staff split never change the MIDI; edits (select, drag or arrow to transpose by
// scale step, 3–7 for note values, input tool to place notes) write back with midi.set_notes.
// Loaded lazily: VexFlow + the Bravura font only download when this tab opens.
import { useEffect, useLayoutEffect, useMemo, useRef, useState } from "react";
import type { Clip, Note, Session } from "../bridge/types";
import { barAt } from "../lib/music";
import { toMusicXml } from "../lib/musicxml";
import { keyFifths, spellPitch, toScore, TICKS_PER_BEAT, type Grid, type MidiScoreNote, type Score as ScoreModel, type ScoreKey } from "../lib/notation";
import { moveSteps, pitchOfStep } from "../lib/scoreEdit";
import { renderScore, tickToX, xToTick, type MeasureBox, type ScoreLayout } from "../lib/scoreRender";
import { backend, cmd, findSceneCell, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";
import { ScoreLookPicker } from "./ScoreLook";
import { openScoreBook } from "./ScoreBook";
import { useTheme } from "../lib/theme";
import "./score.css";
import { VexFlow } from "vexflow/bravura";

const fontsReady = VexFlow.loadFonts("Bravura", "Academico").catch(() => undefined);

type Staves = "auto" | "grand" | "treble" | "bass";
type Value = "w" | "h" | "q" | "8" | "16" | "32";
const VALUES: { id: Value; ticks: number; glyph: string; label: string; key: string }[] = [
  { id: "w", ticks: 384, glyph: "", label: "全音符", key: "7" },
  { id: "h", ticks: 192, glyph: "", label: "二分音符", key: "6" },
  { id: "q", ticks: 96, glyph: "", label: "四分音符", key: "5" },
  { id: "8", ticks: 48, glyph: "", label: "八分音符", key: "4" },
  { id: "16", ticks: 24, glyph: "", label: "十六分音符", key: "3" },
  { id: "32", ticks: 12, glyph: "", label: "三十二分音符", key: "2" },
];
const GRIDS: { id: Grid; label: string }[] = [
  { id: "auto", label: "自动" }, { id: "1/4", label: "1/4" }, { id: "1/8", label: "1/8" }, { id: "1/16", label: "1/16" },
  { id: "1/32", label: "1/32" }, { id: "1/8T", label: "1/8 三连" }, { id: "1/16T", label: "1/16 三连" },
];
const PREFS = "afm.score.prefs";
type Prefs = { grid: Grid; staves: Staves; zoom: number; value: Value; dotted: boolean; interpret: boolean };
const readPrefs = (): Prefs => {
  const base: Prefs = { grid: "auto", staves: "auto", zoom: 1, value: "q", dotted: false, interpret: true };
  try { return { ...base, ...JSON.parse(localStorage.getItem(PREFS) ?? "{}") }; } catch { return base; }
};

const pitchName = (pitch: number, fifths: number) => {
  const s = spellPitch(pitch, fifths);
  return s.step + (s.alter > 0 ? "♯".repeat(s.alter) : "♭".repeat(-s.alter)) + s.octave;
};

/** Key at the clip start: chord track key, else the MIDI editor scale, else C major. */
function keyAt(session: Session, beat: number): ScoreKey {
  const keys = session.harmony?.keys ?? [];
  for (let i = keys.length - 1; i >= 0; i--) {
    const k = keys[i];
    if (k.beat <= beat + 1e-6 && k.scale !== "off") return { root: k.root, mode: /minor|dorian|phrygian|locrian/.test(k.scale) ? "minor" : "major" };
  }
  const m = session.midiEditor;
  if (m && m.mode !== "off") return { root: m.root, mode: /minor|dorian|phrygian|locrian/.test(m.mode) ? "minor" : "major" };
  return { root: 0, mode: "major" };
}

const noteKey = (n: { pitch: number; startBeat: number }) => `${n.pitch}@${n.startBeat.toFixed(4)}`;

export default function Score() {
  const session = useStore((s) => s.session);
  const selection = useStore((s) => s.selectedClipIds);
  const editClipId = useStore((s) => s.editClipId);
  const cell = selection.length === 0 ? findSceneCell(session, editClipId) : undefined;
  const all = session?.tracks.flatMap((t) => t.clips.map((c) => ({ clip: c, track: t }))) ?? [];
  const found = all.find(({ clip }) => clip.type === "midi" && (clip.id === selection[0] || (!selection.length && clip.id === editClipId)))
    ?? (cell?.clip.type === "midi" ? { clip: cell.clip, track: session?.tracks.find((t) => t.id === cell.trackId) } : undefined);
  if (!session) return null;
  if (!found?.clip || !found.track) return <div className="score-empty"><I.Note size={22} /><strong>选择一个 MIDI 片段</strong><span>乐谱会显示它的音符，可以直接在谱上修改，并导出 MusicXML。</span><button type="button" className="btn small" onClick={openScoreBook}>整工程总谱和分谱…</button></div>;
  if (found.clip.looped) return <div className="score-empty"><strong>这是一个循环片段</strong><span>请选择未循环的 MIDI 片段来显示乐谱。</span></div>;
  return <ScoreEditor key={found.clip.id} clip={found.clip} trackId={found.track.id} trackName={found.track.name} session={session} scene={!!cell} />;
}

function ScoreEditor({ clip, trackId, trackName, session, scene }: { clip: Clip; trackId: string; trackName: string; session: Session; scene: boolean }) {
  const [prefs, setPrefsState] = useState(readPrefs);
  const setPrefs = (p: Partial<Prefs>) => setPrefsState((old) => { const next = { ...old, ...p }; try { localStorage.setItem(PREFS, JSON.stringify(next)); } catch { /* convenience */ } return next; });
  const [tool, setTool] = useState<"select" | "input">("select");
  const [selected, setSelected] = useState<Set<string>>(new Set());
  const [preview, setPreview] = useState<Note[] | null>(null);
  const [ghost, setGhost] = useState<{ x: number; y: number; label: string; ledger: number[] } | null>(null);
  const [width, setWidth] = useState(800);
  const [ready, setReady] = useState(false);
  const [active, setActive] = useState(false);
  const [lookOpen, setLookOpen] = useState(false);
  const lookPop = useRef<HTMLDivElement>(null), lookButton = useRef<HTMLButtonElement>(null);
  useEffect(() => {
    if (!lookOpen) return;
    const away = (e: PointerEvent) => {
      const t = e.target as Node;
      if (!lookPop.current?.contains(t) && !lookButton.current?.contains(t)) setLookOpen(false);
    };
    const esc = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); e.stopImmediatePropagation(); setLookOpen(false); } };
    window.addEventListener("pointerdown", away, true);
    window.addEventListener("keydown", esc, true);
    return () => { window.removeEventListener("pointerdown", away, true); window.removeEventListener("keydown", esc, true); };
  }, [lookOpen]);
  const look = useTheme((s) => s.score);
  const themeBase = useTheme((s) => s.base);
  const host = useRef<HTMLDivElement>(null);
  const scroller = useRef<HTMLDivElement>(null);
  const layout = useRef<ScoreLayout | null>(null);
  const playhead = useRef<HTMLDivElement>(null);
  const linked = !!clip.harmonyPart || !!clip.drumPatternId || !!clip.player;
  const locked = linked || !!session.recording;

  useEffect(() => { void fontsReady.then(() => setReady(true)); }, []);
  useEffect(() => { if (tool !== "input") setGhost(null); }, [tool]);
  useLayoutEffect(() => {
    const el = scroller.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setWidth(el.clientWidth));
    ro.observe(el);
    setWidth(el.clientWidth);
    return () => ro.disconnect();
  }, []);

  // ---------------------------------------------------------------- model
  const notes: Note[] = preview ?? clip.notes ?? [];
  const bar = barAt(clip.startBeat, session);
  // Pad before the clip inside its first bar. Always within [0, bar length): a clip that starts
  // before beat 0 or before the first meter entry must not produce a negative pad.
  const barBeats = bar.numerator * 4 / bar.denominator;
  const rawOffset = (((clip.startBeat - bar.start) % barBeats) + barBeats) % barBeats;
  const offsetBeats = Number.isFinite(rawOffset) && rawOffset > 1e-6 && barBeats - rawOffset > 1e-6 ? rawOffset : 0;
  const key = keyAt(session, clip.startBeat);
  const fifths = keyFifths(key);
  const meter = useMemo(() => {
    const list = [{ beat: 0, numerator: bar.numerator, denominator: bar.denominator }];
    for (const c of session.timeSignatureMap ?? []) {
      if (c.beat > clip.startBeat + 1e-6 && c.beat < clip.startBeat + clip.lengthBeats) list.push({ beat: c.beat - clip.startBeat + offsetBeats, numerator: c.numerator, denominator: c.denominator });
    }
    return list;
  }, [session.timeSignatureMap, clip.startBeat, clip.lengthBeats, bar.numerator, bar.denominator, offsetBeats]);
  const ids = useMemo(() => notes.map((n, i) => (n.noteId ?? "n" + i) + "|" + noteKey(n)), [notes]);
  const { score, scoreError } = useMemo((): { score: ScoreModel; scoreError: string } => {
    const input: MidiScoreNote[] = notes.flatMap((n, i) => n.muted || n.startBeat < 0 || !(n.lengthBeats > 0) ? [] : [{ id: ids[i], pitch: n.pitch, startBeat: n.startBeat, lengthBeats: n.lengthBeats, velocity: n.velocity }]);
    // "Auto" staves: one staff when the part sits in one register, a grand staff when it spans both.
    const lo = Math.min(...input.map((n) => n.pitch)), hi = Math.max(...input.map((n) => n.pitch));
    const staves = prefs.staves !== "auto" || !input.length ? (prefs.staves === "auto" ? "treble" : prefs.staves) : lo >= 55 ? "treble" : hi < 60 ? "bass" : "grand";
    const options = { grid: prefs.grid, staves, lengthBeats: clip.lengthBeats, interpret: prefs.interpret } as const;
    // A notation failure stays inside the page (empty bars plus a notice), never crashes the panel.
    try { return { score: toScore(input, meter, key, offsetBeats, options), scoreError: "" }; }
    catch (e) {
      let empty: ScoreModel;
      try { empty = toScore([], meter, key, offsetBeats, options); } catch { empty = toScore([], [], { root: 0, mode: "major" } as ScoreKey, 0, { staves }); }
      return { score: empty, scoreError: (e as Error).message };
    }
  }, [notes, ids, meter, key.root, key.mode, offsetBeats, prefs.grid, prefs.staves, prefs.interpret, clip.lengthBeats]);
  const selectedIds = useMemo(() => new Set(ids.filter((id) => selected.has(id.split("|")[1]))), [ids, selected]);

  // ---------------------------------------------------------------- render
  useEffect(() => {
    if (!ready || !host.current) return;
    // Colours come from the theme (CSS variables set by lib/theme), so presets and the score look apply live.
    const css = getComputedStyle(host.current);
    const read = (name: string, fallback: string) => css.getPropertyValue(name).trim() || fallback;
    const accent = read("--score-accent", "#4d8dff");
    const colors = { ink: read("--score-ink", "#e6e8eb"), dim: read("--score-dim", "#7c8088"), accent, ghost: accent };
    const fail = (message: string) => {
      const p = document.createElement("p"); p.className = "score-error"; p.textContent = `乐谱有部分无法显示：${message}`;
      return p;
    };
    try {
      layout.current = renderScore(host.current, score, { width: width - 4, zoom: prefs.zoom, selected: selectedIds, colors });
    } catch (e) {
      host.current.replaceChildren(fail((e as Error).message));
      layout.current = null;
    }
  }, [ready, score, scoreError, width, prefs.zoom, selectedIds, look, themeBase]);

  // Playhead: a thin line over the bar being played.
  useEffect(() => {
    let raf = 0;
    const tick = () => {
      raf = requestAnimationFrame(tick);
      const el = playhead.current, lay = layout.current;
      if (!el || !lay) return;
      const t = transportRef.current;
      const local = t.positionBeats - clip.startBeat;
      if (local < 0 || local > clip.lengthBeats || (!t.playing && local === 0)) { el.style.display = "none"; return; }
      const abs = Math.round((local + offsetBeats) * TICKS_PER_BEAT);
      const box = lay.measures.find((m) => abs >= m.startTick && abs < m.startTick + m.durationTicks);
      if (!box) { el.style.display = "none"; return; }
      const z = prefs.zoom;
      el.style.display = "block";
      el.style.transform = `translate(${tickToX(box, abs - box.startTick) * z}px, ${box.top * z}px)`;
      el.style.height = `${(box.bottom - box.top) * z}px`;
      if (t.playing && scroller.current) {
        const sc = scroller.current, y = box.top * z;
        if (y < sc.scrollTop || y + 120 > sc.scrollTop + sc.clientHeight) sc.scrollTo({ top: Math.max(0, y - 20), behavior: "smooth" });
      }
    };
    raf = requestAnimationFrame(tick);
    return () => cancelAnimationFrame(raf);
  }, [clip.startBeat, clip.lengthBeats, offsetBeats, prefs.zoom]);

  // ---------------------------------------------------------------- editing
  const auditioning = useRef<number | null>(null);
  const audition = (pitch: number | null) => {
    if (pitch === auditioning.current) return;
    auditioning.current = pitch;
    void backend.request("note.preview", pitch === null ? { trackId, on: false } : { trackId, on: true, pitch, velocity: 96, channel: clip.midiChannel ?? 1 });
  };
  const blip = (pitch: number) => { audition(pitch); window.setTimeout(() => { if (auditioning.current === pitch) audition(null); }, 260); };
  useEffect(() => () => { if (auditioning.current !== null) void backend.request("note.preview", { trackId, on: false }); }, [trackId]);

  const guard = () => {
    if (linked) { useStore.getState().toast(clip.player ? "先转为 MIDI，再编辑演奏员音符" : "先解除联动，再在乐谱上编辑", "info"); return false; }
    if (session.recording) return false;
    return true;
  };
  const commit = async (next: Note[], select?: Note[]) => {
    if (!guard()) return;
    const clean = next
      .filter((n) => n.pitch >= 0 && n.pitch <= 127 && n.startBeat >= 0 && n.startBeat < clip.lengthBeats && n.lengthBeats > 0)
      .map((n) => ({ ...n, lengthBeats: Math.min(n.lengthBeats, clip.lengthBeats - n.startBeat), velocity: Math.round(Math.max(1, Math.min(127, n.velocity))) }));
    if (select) setSelected(new Set(select.map(noteKey)));
    await cmd("midi.set_notes", { clipId: clip.id, notes: clean });
  };
  const isSel = (n: Note) => selected.has(noteKey(n));
  const transformSelected = (f: (n: Note) => Note) => {
    const base = clip.notes ?? [];
    if (!base.some(isSel)) return;
    const moved: Note[] = [];
    const next = base.map((n) => { if (!isSel(n)) return n; const m = f(n); moved.push(m); return m; });
    void commit(next, moved);
    if (moved.length === 1) blip(moved[0].pitch);
  };
  const durTicks = VALUES.find((v) => v.id === prefs.value)!.ticks * (prefs.dotted ? 1.5 : 1);

  // Hit testing in unzoomed score coordinates.
  const point = (e: { clientX: number; clientY: number }) => {
    const r = host.current!.getBoundingClientRect();
    return { x: (e.clientX - r.left) / prefs.zoom, y: (e.clientY - r.top) / prefs.zoom };
  };
  const hitNote = (x: number, y: number) => {
    const lay = layout.current;
    if (!lay) return null;
    let best: { ids: string[]; pitch: number; d: number } | null = null;
    for (const h of lay.hits) {
      if (x < h.left || x > h.right || y < h.top - 6 || y > h.bottom + 6) continue;
      for (const k of h.keys) {
        const d = Math.abs(k.y - y) + Math.abs(h.x + 5 - x) * .3;
        if (d < 9 && (!best || d < best.d)) best = { ids: k.ids, pitch: k.pitch, d };
      }
    }
    return best;
  };
  const placeAt = (x: number, y: number) => {
    const lay = layout.current;
    if (!lay) return null;
    const box: MeasureBox | undefined = lay.measures.find((m) => x >= m.x0 && x <= m.x1 && y >= m.top - 30 && y <= m.bottom + 30);
    if (!box) return null;
    // Nearest staff, staff position in half-spaces from the top line.
    const staff = box.staves.reduce((a, b) => Math.abs(b.top + 2 * b.spacing - y) < Math.abs(a.top + 2 * a.spacing - y) ? b : a);
    const pos = Math.round((y - staff.top) / (staff.spacing / 2));
    const topStep = staff.clef === "treble" ? 5 * 7 + 3 : 3 * 7 + 5; // F5 / A3
    const step = topStep - pos;
    const pitch = pitchOfStep(step, fifths);
    const snap = Math.min(durTicks, 48);
    const tick = Math.max(0, Math.min(box.durationTicks - 1, Math.floor(xToTick(box, x) / snap + .35) * snap));
    const absTick = box.startTick + tick;
    const beat = (absTick - offsetBeats * TICKS_PER_BEAT) / TICKS_PER_BEAT;
    const ledger: number[] = [];
    for (let p = pos <= -2 ? -2 : 10; pos <= -2 ? p >= pos : p <= pos; p += pos <= -2 ? -2 : 2) ledger.push(staff.top + p * staff.spacing / 2);
    return { pitch, beat, x: tickToX(box, tick), y: staff.top + pos * staff.spacing / 2, ledger: pos <= -2 || pos >= 10 ? ledger : [], bar: box.index + 1, tick };
  };

  const onPointerDown = (e: React.PointerEvent) => {
    if (e.button !== 0 || !host.current) return;
    setActive(true);
    const { x, y } = point(e);
    const hit = hitNote(x, y);
    const base = clip.notes ?? [];
    if (hit) {
      const keys = hit.ids.map((id) => id.split("|")[1]);
      const next = e.shiftKey || e.ctrlKey ? new Set(selected) : (keys.some((k) => selected.has(k)) ? new Set(selected) : new Set<string>());
      if ((e.shiftKey || e.ctrlKey) && keys.every((k) => selected.has(k))) keys.forEach((k) => next.delete(k)); else keys.forEach((k) => next.add(k));
      setSelected(next);
      audition(hit.pitch);
      if (locked || e.shiftKey || e.ctrlKey) { const up = () => { audition(null); window.removeEventListener("pointerup", up); }; window.addEventListener("pointerup", up); return; }
      // Vertical drag: scale steps (Shift: semitones), previewed live.
      const staffSpacing = layout.current?.measures[0]?.staves[0]?.spacing ?? 10;
      const startY = e.clientY;
      let steps = 0;
      const chosen = base.filter((n) => next.has(noteKey(n)));
      const move = (ev: PointerEvent) => {
        const s = Math.round(-(ev.clientY - startY) / prefs.zoom / (staffSpacing / 2));
        if (s === steps) return;
        steps = s;
        const shifted = base.map((n) => next.has(noteKey(n)) ? { ...n, pitch: ev.shiftKey ? n.pitch + s : moveSteps(n.pitch, s, fifths) } : n);
        setPreview(shifted);
        const lead = shifted.find((n) => next.has(noteKey(n)) && n.startBeat === chosen[0]?.startBeat);
        if (lead) audition(Math.max(0, Math.min(127, lead.pitch)));
      };
      const up = (ev: PointerEvent) => {
        window.removeEventListener("pointermove", move);
        window.removeEventListener("pointerup", up);
        audition(null);
        if (steps) {
          const moved: Note[] = [];
          const final = base.map((n) => { if (!next.has(noteKey(n))) return n; const m = { ...n, pitch: ev.shiftKey ? n.pitch + steps : moveSteps(n.pitch, steps, fifths) }; moved.push(m); return m; });
          void commit(final, moved).finally(() => setPreview(null));
        } else setPreview(null);
      };
      window.addEventListener("pointermove", move);
      window.addEventListener("pointerup", up);
      return;
    }
    if (tool === "input") {
      const at = placeAt(x, y);
      if (!at || !guard()) return;
      const n: Note = { pitch: at.pitch, startBeat: at.beat, lengthBeats: durTicks / TICKS_PER_BEAT, velocity: 96 };
      blip(at.pitch);
      void commit([...base, n], [n]);
      return;
    }
    setSelected(new Set());
  };
  const onPointerMove = (e: React.PointerEvent) => {
    if (tool !== "input" || e.buttons) { if (ghost) setGhost(null); return; }
    const { x, y } = point(e);
    if (hitNote(x, y)) { setGhost(null); return; }
    const at = placeAt(x, y);
    setGhost(at ? { x: at.x, y: at.y, ledger: at.ledger, label: `${pitchName(at.pitch, fifths)} · 第 ${at.bar} 小节` } : null);
  };

  // Keyboard while the score is the active panel.
  useEffect(() => {
    if (!active) return;
    const outside = (e: PointerEvent) => { if (!scroller.current?.parentElement?.contains(e.target as Node)) setActive(false); };
    const down = (e: KeyboardEvent) => {
      const t = e.target;
      if (t instanceof HTMLElement && t.matches("input, textarea, select, [contenteditable=true]")) return;
      const handled = () => { e.preventDefault(); e.stopImmediatePropagation(); };
      const base = clip.notes ?? [];
      const has = base.some(isSel);
      if (e.key === "Escape") { if (tool === "input") setTool("select"); else setSelected(new Set()); return handled(); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === "a") { setSelected(new Set(base.map(noteKey))); return handled(); }
      if (e.ctrlKey || e.metaKey || e.altKey) {
        if ((e.ctrlKey || e.metaKey) && (e.key === "ArrowUp" || e.key === "ArrowDown") && has) { transformSelected((n) => ({ ...n, pitch: n.pitch + (e.key === "ArrowUp" ? 12 : -12) })); return handled(); }
        return;
      }
      if (e.key.toLowerCase() === "n") { setTool(tool === "input" ? "select" : "input"); return handled(); }
      const value = VALUES.find((v) => v.key === e.key);
      if (value) {
        setPrefs({ value: value.id });
        if (has) transformSelected((n) => ({ ...n, lengthBeats: value.ticks * (prefs.dotted ? 1.5 : 1) / TICKS_PER_BEAT }));
        return handled();
      }
      if (e.key === ".") {
        const dotted = !prefs.dotted;
        setPrefs({ dotted });
        if (has) transformSelected((n) => ({ ...n, lengthBeats: n.lengthBeats * (dotted ? 1.5 : 1 / 1.5) }));
        return handled();
      }
      if (!has) return;
      if (e.key === "Delete" || e.key === "Backspace") { void commit(base.filter((n) => !isSel(n)), []); return handled(); }
      if (e.key === "ArrowUp" || e.key === "ArrowDown") {
        const d = e.key === "ArrowUp" ? 1 : -1;
        transformSelected((n) => ({ ...n, pitch: e.shiftKey ? n.pitch + d : moveSteps(n.pitch, d, fifths) }));
        return handled();
      }
      if (e.key === "ArrowLeft" || e.key === "ArrowRight") {
        const d = (e.key === "ArrowRight" ? 1 : -1) * (e.shiftKey ? 1 / 16 : durTicks / TICKS_PER_BEAT);
        transformSelected((n) => ({ ...n, startBeat: Math.max(0, n.startBeat + d) }));
        return handled();
      }
    };
    window.addEventListener("keydown", down, true);
    window.addEventListener("pointerdown", outside, true);
    return () => { window.removeEventListener("keydown", down, true); window.removeEventListener("pointerdown", outside, true); };
  });

  const exportXml = async () => {
    const xml = toMusicXml(score, { title: clip.name || "乐谱", partName: trackName, tempo: Math.round(session.bpm) });
    const r = await backend.request<{ path?: string; cancelled?: boolean }>("file.save_text", { suggestedName: clip.name || "Score", extension: "musicxml", text: xml });
    if (!r.ok) useStore.getState().toast(r.error ?? "导出失败", "error");
    else if (r.result?.path) useStore.getState().toast(`已导出 MusicXML：${r.result.path}`);
  };

  const selNotes = (clip.notes ?? []).filter(isSel);
  const keyLabel = ["C", "D♭", "D", "E♭", "E", "F", "F♯", "G", "A♭", "A", "B♭", "B"][key.root] + (key.mode === "minor" ? " 小调" : " 大调");

  return <div className={"score" + (active ? " active" : "")}>
    <div className="score-bar">
      <span className="score-clip" title={`${trackName} · ${clip.name}`}><span className="score-dot" style={{ background: clip.color ?? undefined }} />{clip.name || "MIDI 片段"}</span>
      <div className="seg" role="group" aria-label="工具">
        <button type="button" className={"btn" + (tool === "select" ? " on" : "")} aria-pressed={tool === "select"} title="选择：点音符选中，上下拖动改音高" onClick={() => setTool("select")}><I.Pointer size={12} />选择</button>
        <button type="button" className={"btn" + (tool === "input" ? " on" : "")} aria-pressed={tool === "input"} disabled={locked} title="输入 (N)：在谱上点一下放入音符" onClick={() => setTool("input")}><I.Pencil size={12} />输入</button>
      </div>
      <div className="score-values" role="group" aria-label="时值">
        {VALUES.map((v) => <button key={v.id} type="button" className={prefs.value === v.id ? "on" : ""} aria-pressed={prefs.value === v.id}
          title={`${v.label}（${v.key}）${selNotes.length ? "：改选中音符的时值" : ""}`}
          onClick={() => { setPrefs({ value: v.id }); if (selNotes.length) transformSelected((n) => ({ ...n, lengthBeats: v.ticks * (prefs.dotted ? 1.5 : 1) / TICKS_PER_BEAT })); }}>
          <span className="smufl">{v.glyph}</span></button>)}
        <button type="button" className={prefs.dotted ? "on" : ""} aria-pressed={prefs.dotted} title="附点（.）" onClick={() => {
          const dotted = !prefs.dotted; setPrefs({ dotted });
          if (selNotes.length) transformSelected((n) => ({ ...n, lengthBeats: n.lengthBeats * (dotted ? 1.5 : 1 / 1.5) }));
        }}><span className="smufl">{""}</span></button>
      </div>
      <span className="score-sep" />
      <span className="score-label">显示</span>
      <Select className="input score-grid" aria-label="显示量化" value={prefs.grid} title="只影响乐谱怎么写，不改 MIDI" onChange={(e) => setPrefs({ grid: e.target.value as Grid })}>
        {GRIDS.map((g) => <option key={g.id} value={g.id}>{g.label}</option>)}
      </Select>
      <button type="button" className={"btn flat small" + (prefs.interpret ? " on" : "")} aria-pressed={prefs.interpret}
        title="诠释（像 Logic 的 Interpretation）：短音符写到下一个音为止，演奏或扒谱的 MIDI 不会变成一串小休止符。只影响乐谱怎么写，不改 MIDI"
        onClick={() => setPrefs({ interpret: !prefs.interpret })}>诠释</button>
      <Select className="input score-staves" aria-label="谱表" value={prefs.staves} onChange={(e) => setPrefs({ staves: e.target.value as Staves })}>
        <option value="auto">自动</option><option value="grand">大谱表</option><option value="treble">高音谱表</option><option value="bass">低音谱表</option>
      </Select>
      <span className="score-key" title="调号来自和弦轨或 MIDI 编辑器的调式">{keyLabel}</span>
      <span className="score-fill" />
      <div className="score-zoom" role="group" aria-label="缩放">
        <button type="button" className="btn flat icon small" aria-label="缩小" disabled={prefs.zoom <= .7} onClick={() => setPrefs({ zoom: Math.max(.7, +(prefs.zoom - .1).toFixed(2)) })}>−</button>
        <span>{Math.round(prefs.zoom * 100)}%</span>
        <button type="button" className="btn flat icon small" aria-label="放大" disabled={prefs.zoom >= 1.6} onClick={() => setPrefs({ zoom: Math.min(1.6, +(prefs.zoom + .1).toFixed(2)) })}>+</button>
      </div>
      <button type="button" ref={lookButton} className={"btn flat icon small" + (lookOpen ? " on" : "")} aria-label="乐谱配色" aria-expanded={lookOpen} title="乐谱配色：跟随主题、白纸或自定义"
        onClick={() => setLookOpen((v) => !v)}><I.Palette size={13} /></button>
      <button type="button" className="btn small" title="导出 MusicXML，可在 MuseScore、Sibelius、Dorico 等打谱软件中打开" onClick={() => void exportXml()}><I.Export size={12} />导出 MusicXML</button>
      <button type="button" className="btn small" title="把整个工程排成总谱和分谱，导出 PDF 或 MusicXML" onClick={openScoreBook}><I.Note size={12} />总谱 / 分谱</button>
    </div>
    {lookOpen && <div className="score-look-pop" ref={lookPop} role="dialog" aria-label="乐谱配色">
      <div className="score-look-title">乐谱配色<button type="button" className="btn flat icon small" aria-label="关闭" onClick={() => setLookOpen(false)}><I.X size={11} /></button></div>
      <ScoreLookPicker compact />
      <div className="score-look-foot">也可以在 设置 → 乐谱配色 里修改</div>
    </div>}
    <div className={"score-page" + (tool === "input" ? " input" : "")} ref={scroller}>
      <div className="score-canvas" onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerLeave={() => setGhost(null)}>
        <div ref={host} className="score-svg" />
        <div ref={playhead} className="score-playhead" />
        {ghost && <div className="score-ghost" style={{ transform: `translate(${ghost.x * prefs.zoom}px, ${ghost.y * prefs.zoom}px)` }}>
          <span className="score-ghost-head" style={{ width: 11 * prefs.zoom, height: 8 * prefs.zoom }} />
          <em>{ghost.label}</em>
        </div>}
        {ghost?.ledger.map((ly, i) => <span key={i} className="score-ghost-ledger" style={{ transform: `translate(${(ghost.x - 4) * prefs.zoom}px, ${ly * prefs.zoom}px)`, width: 19 * prefs.zoom }} />)}
        {!ready && <p className="score-loading">正在载入乐谱字体…</p>}
      </div>
    </div>
    <div className="score-status">
      {scoreError ? <span className="score-status-warn">这个片段有些音暂时无法记谱（{scoreError}），音符本身没有改动</span>
        : linked ?<span>这个片段由{clip.player ? "演奏员" : "和弦轨或鼓组"}生成，先转为普通 MIDI 才能在谱上编辑</span>
        : selNotes.length ? <span>已选 {selNotes.length} 个音：{selNotes.slice(0, 6).map((n) => pitchName(n.pitch, fifths)).join("  ")}{selNotes.length > 6 ? " …" : ""}</span>
        : <span>{tool === "input" ? "点击谱表放入音符 · Esc 回到选择" : "点音符选中 · 上下拖动或 ↑↓ 按音阶移动 · Shift 半音 · Ctrl 八度 · 3–7 改时值 · N 输入"}</span>}
      <span className="score-fill" />
      {scene && <span>场景片段</span>}
      <span>{score.staves[0]?.measures.length ?? 0} 小节 · {notes.length} 个音</span>
    </div>
  </div>;
}
