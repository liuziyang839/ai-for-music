// "按和弦配 MIDI": once the project's chords are set (on the chord track, or as an imported chord MIDI clip), a new
// bass, keys, arp, pad or pluck track gets a part that follows them in one click. Opens after adding an instrument
// track when there are chords, and from a track's context menu.
import { useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { Session } from "../bridge/types";
import { ARRANGE_ROLES, arrangePart, guessRole, type ArrangeRole, type TimedChord } from "../lib/arrange";
import { chordiness, detectChords } from "../lib/chordDetect";
import { chordSymbol } from "../lib/chordPads";
import { noteEvents } from "../lib/chordPerform";
import { backend, cmd, refreshSession, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";
import "./chord-pads.css";
import "./arrange.css";

const useArrange = create<{ trackId: string | null }>(() => ({ trackId: null }));
export const openArrange = (trackId: string) => useArrange.setState({ trackId });

const SAVED = "afm.arrange";
type Saved = Partial<Record<ArrangeRole, string>> & { energy?: number };
const load = (): Saved => { try { return JSON.parse(localStorage.getItem(SAVED) ?? "{}"); } catch { return {}; } };
const keep = (v: Saved) => { try { localStorage.setItem(SAVED, JSON.stringify(v)); } catch { /* storage blocked */ } };

/** Where the chords can come from: the chord track, then chord-like MIDI clips on other tracks. */
export function chordSources(session: Session, exceptTrack?: string) {
  const sources: { id: string; label: string; chords: TimedChord[] }[] = [];
  const track = (session.harmony?.chords ?? []).map((c) => ({ root: c.root, quality: c.quality, bass: c.bass ?? null, startBeat: c.startBeat, endBeat: c.endBeat }));
  if (track.length) sources.push({ id: "harmony", label: `和弦轨（${track.length} 个和弦）`, chords: track });
  for (const t of session.tracks) {
    if (t.id === exceptTrack || t.kind !== "instrument") continue;
    for (const c of t.clips) {
      if (c.type !== "midi" || !c.notes?.length || chordiness(c.notes) < .5) continue;
      const notes = c.notes.filter((n) => n.startBeat >= (c.offsetBeats ?? 0) - 1e-6 && n.startBeat < (c.offsetBeats ?? 0) + c.lengthBeats)
        .map((n) => ({ ...n, startBeat: n.startBeat - (c.offsetBeats ?? 0) }));
      const chords = detectChords(notes, c.startBeat).map((x) => ({ ...x, endBeat: Math.min(x.endBeat, c.startBeat + c.lengthBeats) }));
      if (chords.length) sources.push({ id: c.id, label: `${t.name} · ${c.name || "MIDI"}（识别出 ${chords.length} 个和弦）`, chords });
    }
  }
  return sources;
}

export function ArrangeDialog() {
  const { trackId } = useArrange();
  const session = useStore((s) => s.session);
  if (!trackId || !session) return null;
  const track = session.tracks.find((t) => t.id === trackId);
  if (!track) return null;
  return <Dialog key={trackId} session={session} trackId={trackId} trackName={track.name}
    instrument={track.plugins.find((p) => p.type === "instrument")?.name ?? ""} />;
}

function Dialog({ session, trackId, trackName, instrument }: { session: Session; trackId: string; trackName: string; instrument: string }) {
  const sources = useMemo(() => chordSources(session, trackId), [session.revision]); // eslint-disable-line react-hooks/exhaustive-deps
  const saved = useMemo(load, []);
  const [sourceId, setSourceId] = useState(sources[0]?.id ?? "");
  const [role, setRole] = useState<ArrangeRole>(() => guessRole(trackName) ?? guessRole(instrument) ?? "bass");
  const roleInfo = ARRANGE_ROLES.find((r) => r.id === role)!;
  const [styles, setStyles] = useState<Saved>(saved);
  const style = styles[role] && roleInfo.styles.some((s) => s.id === styles[role]) ? styles[role]! : roleInfo.styles[0].id;
  const [energy, setEnergy] = useState(saved.energy ?? .55);
  const [busy, setBusy] = useState(false);
  const [playing, setPlaying] = useState(false);
  const timers = useRef<number[]>([]);
  const source = sources.find((s) => s.id === sourceId) ?? sources[0];
  const chords = source?.chords ?? [];
  const notes = useMemo(() => arrangePart(chords, role, style, { energy }), [chords, role, style, energy]);
  const start = chords.length ? Math.min(...chords.map((c) => c.startBeat)) : 0;
  const end = chords.length ? Math.max(...chords.map((c) => c.endBeat)) : 0;

  const stop = () => {
    for (const t of timers.current) clearTimeout(t);
    timers.current = [];
    setPlaying(false);
    void backend.request("chordpads.audition", { trackId, stopAll: true });
  };
  const close = () => { stop(); useArrange.setState({ trackId: null }); };
  useEffect(() => () => stop(), []); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); e.stopImmediatePropagation(); close(); } };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  });
  // Changing role or style while previewing plays the new part straight away.
  useEffect(() => { if (playing) preview(true); }, [role, style]); // eslint-disable-line react-hooks/exhaustive-deps

  /** Plays the first eight bars of the part through the track's own instrument. */
  function preview(restart = false) {
    if (playing && !restart) { stop(); return; }
    if (transportRef.current.playing) { useStore.getState().toast("先停止播放，再试听", "info"); return; }
    stop();
    setPlaying(true);
    const ms = 60000 / Math.max(20, session.bpm);
    const window8 = notes.filter((n) => n.startBeat < start + 32).map((n) => ({ ...n, startBeat: n.startBeat - start }));
    noteEvents(window8).forEach((ev, k) => {
      const voice = `arr-${k % 24}`;
      const pitches = [...new Set(ev.notes.map((n) => n.pitch))];
      const velocity = Math.round(ev.notes.reduce((s, n) => s + n.velocity, 0) / ev.notes.length);
      const len = Math.max(...ev.notes.map((n) => n.lengthBeats));
      timers.current.push(window.setTimeout(() => void backend.request("chordpads.audition", { trackId, voice, on: true, pitches, velocity }), ev.at * ms));
      timers.current.push(window.setTimeout(() => void backend.request("chordpads.audition", { trackId, voice, on: false }), (ev.at + len) * ms - 4));
    });
    const length = window8.reduce((m, n) => Math.max(m, n.startBeat + n.lengthBeats), 0);
    timers.current.push(window.setTimeout(() => setPlaying(false), length * ms + 80));
  }

  const generate = async () => {
    if (busy || !notes.length) return;
    setBusy(true);
    stop();
    const name = `${roleInfo.label} · ${roleInfo.styles.find((s) => s.id === style)?.label ?? ""}`;
    const r = await cmd<{ clipId: string }>("midi.add", { trackId, name, startBeat: start, lengthBeats: end - start,
      notes: notes.map((n) => ({ pitch: n.pitch, startBeat: n.startBeat - start, lengthBeats: n.lengthBeats, velocity: n.velocity })) });
    setBusy(false);
    if (!r) return;
    keep({ ...styles, [role]: style, energy });
    await refreshSession();
    const st = useStore.getState();
    st.selectTrack(trackId);
    st.selectClips([r.clipId], r.clipId);
    st.toast(`已为「${trackName}」生成${roleInfo.label}：${chords.length} 个和弦，${notes.length} 个音符 · Ctrl+Z 撤销`);
    close();
  };

  return <div className="modal-back" onPointerDown={(e) => { if (e.target === e.currentTarget) close(); }}>
    <div className="modal arrange-dialog" role="dialog" aria-modal="true" aria-label="按和弦配 MIDI">
      <header className="cm-head">
        <span className="cm-icon"><I.Midi size={16} /></span>
        <div><h3>按和弦配 MIDI</h3><p>给「{trackName}」生成一段跟着和弦走的{roleInfo.label}</p></div>
        <span style={{ flex: 1 }} />
        <button type="button" className="btn flat icon" title="关闭 (Esc)" onClick={close}><I.X /></button>
      </header>
      <div className="arrange-body">
      {!sources.length ? <p className="arrange-empty">工程里还没有和弦：先在和弦轨写和弦，或导入一段和弦 MIDI，再来这里一键配器。</p> : <>
        <div className="arrange-row">
          <span className="arrange-label">和弦来源</span>
          <Select className="input" aria-label="和弦来源" value={source?.id ?? ""} onChange={(e) => setSourceId(e.target.value)}>
            {sources.map((s) => <option key={s.id} value={s.id}>{s.label}</option>)}
          </Select>
        </div>
        <div className="arrange-chords" aria-label="和弦">
          {chords.slice(0, 24).map((c, i) => <span key={i} className="arrange-chord" title={`${((c.endBeat - c.startBeat) / 4).toFixed(2).replace(/\.?0+$/, "")} 小节`}>
            {chordSymbol({ root: c.root, quality: c.quality, inversion: 0, bass: c.bass ?? null })}</span>)}
          {chords.length > 24 && <span className="arrange-more">… 共 {chords.length} 个</span>}
        </div>
        <div className="arrange-row">
          <span className="arrange-label">声部</span>
          <div className="dev-seg arrange-roles" role="radiogroup" aria-label="声部">
            {ARRANGE_ROLES.map((r) => <button key={r.id} type="button" role="radio" aria-checked={role === r.id} aria-pressed={role === r.id} title={r.tip}
              onClick={() => setRole(r.id)}>{r.label}</button>)}
          </div>
        </div>
        <div className="arrange-row top">
          <span className="arrange-label">风格</span>
          <div className="arrange-styles" role="radiogroup" aria-label="风格">
            {roleInfo.styles.map((s) => <button key={s.id} type="button" role="radio" aria-checked={style === s.id}
              className={"arrange-style" + (style === s.id ? " on" : "")} onClick={() => setStyles({ ...styles, [role]: s.id })}>
              <strong>{s.label}</strong><span>{s.tip}</span></button>)}
          </div>
        </div>
        <div className="arrange-row">
          <span className="arrange-label">力度</span>
          <input type="range" min={0} max={100} value={Math.round(energy * 100)} aria-label="力度" onChange={(e) => setEnergy(Number(e.target.value) / 100)} />
          <span className="arrange-note">{notes.length} 个音符 · 第 {Math.floor(start / 4) + 1}–{Math.ceil(end / 4)} 小节</span>
        </div>
      </>}
      </div>
      <footer className="cm-foot">
        <button type="button" className={"btn" + (playing ? " on" : "")} disabled={!notes.length} onClick={() => preview()}>
          {playing ? <><I.Stop size={12} />停止</> : <><I.Play size={12} />试听前 8 小节</>}</button>
        <span className="grow" />
        <button type="button" className="btn" onClick={close}>取消</button>
        <button type="button" className="btn primary" disabled={!notes.length || busy || !!session.recording} onClick={() => void generate()}>生成到轨道</button>
      </footer>
    </div>
  </div>;
}
