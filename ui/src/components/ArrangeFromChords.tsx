// "按和弦配 MIDI" / "按和弦编曲": once the project's chords are set (on the chord track, or as an imported chord MIDI
// clip), write a part for one track — bass, keys, guitar, strings, pad, pluck, arp, lead melody or drums, in a
// chosen genre — or a whole arrangement: new tracks with fitting built-in sounds, each with its part. Opens after
// adding an instrument track when there are chords, from a track's context menu and from the arranger toolbar.
import { useEffect, useMemo, useRef, useState } from "react";
import { create } from "zustand";
import type { Session, SoundPreset } from "../bridge/types";
import { ARRANGE_GENRES, ARRANGE_ROLES, arrangePart, guessRole, isLibraryStyle, isPlayerStyle, type ArrangeRole, type TimedChord } from "../lib/arrange";
import { chordiness, detectChords } from "../lib/chordDetect";
import { chordSymbol } from "../lib/chordPads";
import { noteEvents } from "../lib/chordPerform";
import { usePatternCatalog } from "../lib/patternCatalog";
import { backend, cmd, refreshSession, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { Select } from "./Select";
import "./chord-pads.css";
import "./arrange.css";

const useArrange = create<{ open: boolean; trackId: string | null }>(() => ({ open: false, trackId: null }));
/** One track's part (trackId), or the whole-song arrangement (no trackId). */
export const openArrange = (trackId?: string) => useArrange.setState({ open: true, trackId: trackId ?? null });

const SAVED = "afm.arrange";
type Saved = { genre?: string; energy?: number; styles?: Partial<Record<ArrangeRole, string>>; parts?: ArrangeRole[] };
const load = (): Saved => { try { const v = JSON.parse(localStorage.getItem(SAVED) ?? "{}"); return v && typeof v === "object" ? v : {}; } catch { return {}; } };
const keep = (v: Saved) => { try { localStorage.setItem(SAVED, JSON.stringify(v)); } catch { /* storage blocked */ } };
const roleInfo = (role: ArrangeRole) => ARRANGE_ROLES.find((r) => r.id === role)!;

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

/** Built-in sound for a new part track: a factory preset whose name fits the role, else a plain built-in instrument. */
const PRESET_HINTS: Record<Exclude<ArrangeRole, "drums">, { device: string; words: RegExp }> = {
  bass: { device: "builtin:afm_synth", words: /贝斯|bass/i }, keys: { device: "builtin:afm_epiano", words: /./ },
  guitar: { device: "builtin:afm_physmod", words: /吉他|guitar|拨弦|尼龙|钢弦/i }, strings: { device: "builtin:afm_synth", words: /弦|string|铺底/i },
  pad: { device: "builtin:afm_synth", words: /铺底|pad/i }, pluck: { device: "builtin:afm_synth", words: /拨|pluck/i },
  arp: { device: "builtin:afm_synth", words: /琶音|arp|拨/i }, lead: { device: "builtin:afm_synth", words: /主音|lead/i },
};
async function newPartTrack(role: Exclude<ArrangeRole, "drums">, presets: SoundPreset[]): Promise<string | null> {
  const hint = PRESET_HINTS[role];
  const preset = presets.find((p) => p.kind === "device" && p.devices[0]?.key === hint.device && hint.words.test(p.name))
    ?? presets.find((p) => p.kind === "device" && p.devices[0]?.instrument && hint.words.test(p.name) && role !== "keys");
  let trackId: string | null = null;
  if (preset) trackId = (await cmd<{ trackId: string }>("preset.apply", { presetId: preset.id, newTrack: true }))?.trackId ?? null;
  if (!trackId) {
    trackId = (await cmd<{ trackId: string }>("track.add", { kind: "instrument", name: roleInfo(role).label, instrument: false }))?.trackId ?? null;
    if (trackId) await cmd("plugin.builtin", { trackId, type: hint.device.slice(8) });
  }
  if (trackId) await cmd("track.rename", { trackId, name: roleInfo(role).label });
  return trackId;
}

export function ArrangeDialog() {
  const { open, trackId } = useArrange();
  const session = useStore((s) => s.session);
  if (!open || !session) return null;
  const track = trackId ? session.tracks.find((t) => t.id === trackId) : undefined;
  if (trackId && !track) return null;
  return <Dialog key={trackId ?? "song"} session={session} trackId={trackId} trackName={track?.name ?? ""}
    instrument={track?.plugins.find((p) => p.type === "instrument")?.name ?? ""} />;
}

function Dialog({ session, trackId, trackName, instrument }: { session: Session; trackId: string | null; trackName: string; instrument: string }) {
  const sources = useMemo(() => chordSources(session, trackId ?? undefined), [session.revision]); // eslint-disable-line react-hooks/exhaustive-deps
  const saved = useMemo(load, []);
  const catalog = usePatternCatalog();
  const [mode, setMode] = useState<"track" | "song">(trackId ? "track" : "song");
  const [sourceId, setSourceId] = useState(sources[0]?.id ?? "");
  const [genreId, setGenreId] = useState(saved.genre && ARRANGE_GENRES.some((g) => g.id === saved.genre) ? saved.genre : "pop");
  const genre = ARRANGE_GENRES.find((g) => g.id === genreId)!;
  const [styles, setStyles] = useState<Partial<Record<ArrangeRole, string>>>(() => ({ ...genre.picks, ...saved.styles }));
  const [role, setRole] = useState<ArrangeRole>(() => guessRole(trackName) ?? guessRole(instrument) ?? "bass");
  const [parts, setParts] = useState<ArrangeRole[]>(() => saved.parts?.length ? saved.parts : genre.parts);
  const [energy, setEnergy] = useState(saved.energy ?? .55);
  const [seed, setSeed] = useState(1);
  const [showLibrary, setShowLibrary] = useState(false);
  const [busy, setBusy] = useState<string | null>(null);
  const [playing, setPlaying] = useState(false);
  const timers = useRef<number[]>([]);
  const source = sources.find((s) => s.id === sourceId) ?? sources[0];
  const chords = source?.chords ?? [];
  const info = roleInfo(role);
  const styleOf = (r: ArrangeRole) => { const s = styles[r]; const ri = roleInfo(r); return s && (ri.styles.some((x) => x.id === s) || (ri.library && isLibraryStyle(s))) ? s : genre.picks[r] ?? ri.styles[0].id; };
  const style = styleOf(role);
  const notes = useMemo(() => arrangePart(chords, role, style, { energy, swing: genre.swing, seed }), [chords, role, style, energy, genre.swing, seed, catalog.loaded]);
  const start = chords.length ? Math.min(...chords.map((c) => c.startBeat)) : 0;
  const end = chords.length ? Math.max(...chords.map((c) => c.endBeat)) : 0;
  const player = isPlayerStyle(style) || role === "drums";

  const pickGenre = (id: string) => {
    const g = ARRANGE_GENRES.find((x) => x.id === id)!;
    setGenreId(id); setStyles({ ...g.picks }); setParts(g.parts);
  };
  const stop = () => {
    for (const t of timers.current) clearTimeout(t);
    timers.current = [];
    setPlaying(false);
    if (trackId) void backend.request("chordpads.audition", { trackId, stopAll: true });
  };
  const close = () => { stop(); useArrange.setState({ open: false, trackId: null }); };
  useEffect(() => () => stop(), []); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => { if (e.key === "Escape") { e.preventDefault(); e.stopImmediatePropagation(); close(); } };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  });
  // Changing role, style or melody while previewing plays the new part straight away.
  useEffect(() => { if (playing) preview(true); }, [role, style, seed]); // eslint-disable-line react-hooks/exhaustive-deps

  /** Plays the first eight bars of the part through the track's own instrument. */
  function preview(restart = false) {
    if (playing && !restart) { stop(); return; }
    if (!trackId || player || !notes.length) return;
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

  const styleLabel = (r: ArrangeRole, s: string) => isLibraryStyle(s)
    ? catalog.families.flatMap((f) => f.styles.flatMap((st) => st.patterns)).find((p) => p.id === s.slice(4))?.name ?? "伴奏型库"
    : roleInfo(r).styles.find((x) => x.id === s)?.label ?? s;

  /** Writes one part on a track (or, for drums with no track, on a new drum track). Returns the track id. */
  async function writePart(target: string | null, r: ArrangeRole, s: string): Promise<string | null> {
    const name = `${roleInfo(r).label} · ${styleLabel(r, s)}`;
    if (r === "drums" || isPlayerStyle(s)) {
      const kind = roleInfo(r).player!;
      const created = await cmd<{ clipId: string; trackId: string }>("players.create", { kind, style: s.slice(7), swing: genre.swing,
        startBeat: start, lengthBeats: end - start, name, ...(target ? { trackId: target } : {}) });
      if (!created) return null;
      await cmd("players.convert", { clipId: created.clipId });
      return created.trackId;
    }
    if (!target) return null;
    const part = arrangePart(chords, r, s, { energy, swing: genre.swing, seed });
    if (!part.length) return null;
    const ok = await cmd<{ clipId: string }>("midi.add", { trackId: target, name, startBeat: start, lengthBeats: end - start,
      notes: part.map((n) => ({ pitch: n.pitch, startBeat: n.startBeat - start, lengthBeats: n.lengthBeats, velocity: n.velocity })) });
    return ok ? target : null;
  }

  const generateTrack = async () => {
    if (busy || !trackId || (!player && !notes.length)) return;
    setBusy("正在生成…");
    stop();
    const done = await writePart(trackId, role, style);
    setBusy(null);
    if (!done) return;
    keep({ genre: genreId, energy, styles: { ...styles, [role]: style }, parts });
    await refreshSession();
    useStore.getState().selectTrack(trackId);
    useStore.getState().toast(`已为「${trackName}」生成${info.label}（${styleLabel(role, style)}）· Ctrl+Z 撤销`);
    close();
  };

  const generateSong = async () => {
    if (busy || !parts.length || !chords.length) return;
    stop();
    const presets = (await backend.request<{ presets: SoundPreset[] }>("preset.list", { includeFactory: true })).result?.presets ?? [];
    const made: string[] = [];
    for (const r of ARRANGE_ROLES.map((x) => x.id).filter((x) => parts.includes(x))) {
      setBusy(`正在写${roleInfo(r).label}…（${made.length + 1}/${parts.length}）`);
      const target = r === "drums" ? null : await newPartTrack(r, presets);
      if (r !== "drums" && !target) continue;
      const trackOut = await writePart(target, r, styleOf(r));
      if (trackOut) made.push(roleInfo(r).label);
    }
    setBusy(null);
    keep({ genre: genreId, energy, styles, parts });
    await refreshSession();
    useStore.getState().toast(made.length ? `已按${genre.label}风格编曲：${made.join("、")}（${chords.length} 个和弦）` : "没有生成任何声部", made.length ? "info" : "error");
    if (made.length) close();
  };

  const libraryFor = info.library && catalog.loaded ? catalog.families.flatMap((f) => f.styles) : [];
  return <div className="modal-back" onPointerDown={(e) => { if (e.target === e.currentTarget) close(); }}>
    <div className="modal arrange-dialog" role="dialog" aria-modal="true" aria-label="按和弦编曲">
      <header className="cm-head">
        <span className="cm-icon"><I.Midi size={16} /></span>
        <div><h3>{mode === "track" ? "按和弦配 MIDI" : "按和弦编曲"}</h3>
          <p>{mode === "track" ? `给「${trackName}」生成一段跟着和弦走的${info.label}` : "新建几条轨道、配好内置音色，每条都按和弦写一段"}</p></div>
        <span style={{ flex: 1 }} />
        {trackId && <div className="dev-seg" role="radiogroup" aria-label="模式">
          <button type="button" role="radio" aria-checked={mode === "track"} aria-pressed={mode === "track"} onClick={() => setMode("track")}>这条轨</button>
          <button type="button" role="radio" aria-checked={mode === "song"} aria-pressed={mode === "song"} onClick={() => setMode("song")}>整首编曲</button>
        </div>}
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
          <span className="arrange-label">曲风</span>
          <div className="arrange-genres" role="radiogroup" aria-label="曲风">
            {ARRANGE_GENRES.map((g) => <button key={g.id} type="button" role="radio" aria-checked={g.id === genreId}
              className={"arrange-genre" + (g.id === genreId ? " on" : "")} title={g.swing > .5 ? `摇摆 ${Math.round(g.swing * 100)}%` : "平直律动"}
              onClick={() => pickGenre(g.id)}>{g.label}</button>)}
          </div>
        </div>
        {mode === "track" ? <>
          <div className="arrange-row">
            <span className="arrange-label">声部</span>
            <div className="dev-seg arrange-roles" role="radiogroup" aria-label="声部">
              {ARRANGE_ROLES.map((r) => <button key={r.id} type="button" role="radio" aria-checked={role === r.id} aria-pressed={role === r.id} title={r.tip}
                onClick={() => setRole(r.id)}>{r.label}</button>)}
            </div>
          </div>
          <div className="arrange-row top">
            <span className="arrange-label">风格</span>
            <div className="arrange-styles-wrap">
              <div className="arrange-styles" role="radiogroup" aria-label="风格">
                {info.styles.map((s) => <button key={s.id} type="button" role="radio" aria-checked={style === s.id}
                  className={"arrange-style" + (style === s.id ? " on" : "")} onClick={() => setStyles({ ...styles, [role]: s.id })}>
                  <strong>{s.label}{isPlayerStyle(s.id) && <em className="arrange-ai">AI</em>}</strong><span>{s.tip}</span></button>)}
              </div>
              {info.library && <button type="button" className="btn small arrange-lib-toggle" onClick={() => setShowLibrary((v) => !v)}>
                <I.Chevron size={10} style={{ transform: showLibrary ? "rotate(90deg)" : undefined }} />伴奏型库（POP909 与乐理，{catalog.loaded ? catalog.families.reduce((n, f) => n + f.styles.reduce((m, s) => m + s.patterns.length, 0), 0) : "…"} 种）</button>}
              {info.library && showLibrary && <div className="arrange-lib">
                {libraryFor.map((st) => <div key={st.style} className="arrange-lib-style"><span>{st.label}</span>
                  <div>{st.patterns.map((p) => <button key={p.id} type="button" title={p.tip}
                    className={"arrange-chip" + (style === "lib:" + p.id ? " on" : "")} onClick={() => setStyles({ ...styles, [role]: "lib:" + p.id })}>{p.name}</button>)}</div>
                </div>)}
                {!catalog.loaded && <p className="arrange-note">正在载入伴奏型库…</p>}
              </div>}
            </div>
          </div>
          <div className="arrange-row">
            <span className="arrange-label">力度</span>
            <input type="range" min={0} max={100} value={Math.round(energy * 100)} aria-label="力度" onChange={(e) => setEnergy(Number(e.target.value) / 100)} />
            {role === "lead" && <button type="button" className="btn small" title="换一条旋律（同样的风格和和弦）" onClick={() => setSeed((s) => s + 1)}><I.Sparkle size={11} />换一条</button>}
            <span className="arrange-note">{player ? "AI 演奏员生成" : `${notes.length} 个音符`} · 第 {Math.floor(start / 4) + 1}–{Math.ceil(end / 4)} 小节</span>
          </div>
        </> : <>
          <div className="arrange-row top">
            <span className="arrange-label">声部</span>
            <div className="arrange-parts">
              {ARRANGE_ROLES.map((r) => {
                const on = parts.includes(r.id);
                return <div key={r.id} className={"arrange-part" + (on ? " on" : "")}>
                  <label><input type="checkbox" checked={on} onChange={(e) => setParts(e.target.checked ? [...parts, r.id] : parts.filter((x) => x !== r.id))} />{r.label}</label>
                  <Select className="input" aria-label={`${r.label}风格`} value={styleOf(r.id)} disabled={!on}
                    onChange={(e) => setStyles({ ...styles, [r.id]: e.target.value })}>
                    {r.styles.map((s) => <option key={s.id} value={s.id}>{s.label}</option>)}
                  </Select>
                </div>;
              })}
            </div>
          </div>
          <div className="arrange-row">
            <span className="arrange-label">力度</span>
            <input type="range" min={0} max={100} value={Math.round(energy * 100)} aria-label="力度" onChange={(e) => setEnergy(Number(e.target.value) / 100)} />
            <span className="arrange-note">{parts.length} 条新轨道 · 第 {Math.floor(start / 4) + 1}–{Math.ceil(end / 4)} 小节</span>
          </div>
        </>}
      </>}
      </div>
      <footer className="cm-foot">
        {mode === "track" && <button type="button" className={"btn" + (playing ? " on" : "")} disabled={!notes.length || player}
          title={player ? "AI 演奏员风格生成后在轨道上试听" : undefined} onClick={() => preview()}>
          {playing ? <><I.Stop size={12} />停止</> : <><I.Play size={12} />试听前 8 小节</>}</button>}
        {busy && <span className="arrange-note">{busy}</span>}
        <span className="grow" />
        <button type="button" className="btn" onClick={close}>取消</button>
        {mode === "track"
          ? <button type="button" className="btn primary" disabled={(!player && !notes.length) || !!busy || !!session.recording || !chords.length} onClick={() => void generateTrack()}>生成到轨道</button>
          : <button type="button" className="btn primary" disabled={!parts.length || !!busy || !!session.recording || !chords.length} onClick={() => void generateSong()}>生成 {parts.length} 条轨道</button>}
      </footer>
    </div>
  </div>;
}
