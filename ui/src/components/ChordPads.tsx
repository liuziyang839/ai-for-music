import { useEffect, useRef, useState } from "react";
import type { Session, Track } from "../bridge/types";
import {
  DEFAULT_SETTINGS, INVERSION_LABELS, LIMITS, MAX_PADS, QUALITIES, TONES, chordSymbol, noteLabel, romanNumeral, toneCount,
  type ChordPad, type ChordPadActivity, type ChordPadState, type SuggestStyle,
} from "../lib/chordPads";
import { barAt, snapBeat } from "../lib/music";
import { backend, cmd, transportRef, useStore } from "../store";
import { suggestNext, toPad, type Chord } from "../lib/chordSuggest";
import { AssistControls, AssistantView, NextStrip, padIndexOf, SUGGESTION_DRAG, SUGGESTION_KEYS, useAssistPrefs, useAudition, useNextIdeas, useSketch } from "./ChordAssistant";
import { ValueKnob } from "./device/kit";
import * as I from "./Icons";
import "./chord-pads.css";
import { Select } from "./Select";

const KEYS_STORAGE = "afm.chordpads.keys";
const readKeysPref = () => { try { return localStorage.getItem(KEYS_STORAGE) === "1"; } catch { return false; } };
const writeKeysPref = (on: boolean) => { try { localStorage.setItem(KEYS_STORAGE, on ? "1" : "0"); } catch { /* convenience only */ } };
const VIEW_STORAGE = "afm.chordpads.view";
type View = "play" | "ideas";
const readView = (): View => { try { return localStorage.getItem(VIEW_STORAGE) === "ideas" ? "ideas" : "play"; } catch { return "play"; } };

type Key = { root: number; scale: "major" | "minor" };

/** Key at the playhead from the chord track, else the project's MIDI key, else C major. */
function keyFor(session: Session): Key {
  const beat = transportRef.current.positionBeats;
  const keys = session.harmony?.keys ?? [];
  for (let i = keys.length - 1; i >= 0; i--) {
    const k = keys[i];
    if (k.beat <= beat + 1e-8 && k.scale !== "off") return { root: k.root, scale: /minor|dorian|phrygian|locrian/.test(k.scale) ? "minor" : "major" };
  }
  const m = session.midiEditor;
  if (m && m.mode !== "off") return { root: m.root, scale: /minor|dorian|phrygian|locrian/.test(m.mode) ? "minor" : "major" };
  return { root: 0, scale: "major" };
}

const instruments = (s: Session) => s.tracks.filter((t) => t.kind === "instrument");

export function ChordPads() {
  const session = useStore((s) => s.session);
  const selectedTrack = useStore((s) => s.selectedTrackId);
  const [loaded, setLoaded] = useState<{ value: ChordPadState; revision: number }>();
  const [error, setError] = useState("");
  const [activity, setActivity] = useState<ChordPadActivity>({ active: [], notes: [] });
  const [selected, setSelected] = useState(0);
  const [keysOn, setKeysOn] = useState(readKeysPref);
  const [key, setKey] = useState<Key | null>(null);
  const held = useRef(new Set<number>());
  const [view, setViewState] = useState<View>(readView);
  const setView = (v: View) => { setViewState(v); try { localStorage.setItem(VIEW_STORAGE, v); } catch { /* convenience only */ } };
  const [prefs, setPrefs] = useAssistPrefs();

  const list = session ? instruments(session) : [];
  const track: Track | undefined = list.find((t) => t.id === selectedTrack) ?? list[0];
  const trackId = track?.id;
  const revision = session?.revision;
  const sketch = useSketch(trackId);
  // Chords that start sounding (mouse, keys 1–9 or MIDI keyboard) go into the sketch.
  const onStarted = useRef<(pads: number[]) => void>(() => {});

  useEffect(() => {
    if (!trackId) return;
    let live = true;
    void backend.request<ChordPadState>("chordpads.get", { trackId }).then((r) => {
      if (!live) return;
      if (r.ok && r.result) { setLoaded({ value: r.result, revision: r.revision }); setError(""); }
      else setError(r.error ?? "无法读取和弦板");
    }).catch(() => { if (live) setError("无法读取和弦板"); });
    return () => { live = false; };
  }, [trackId, revision]);

  // Light the pads the host reports as sounding (mouse, keyboard or MIDI keys).
  useEffect(() => {
    if (!trackId) return;
    let live = true;
    const timer = setInterval(() => {
      void backend.request<ChordPadActivity>("chordpads.activity", { trackId }).then((r) => {
        if (!live || !r.ok || !r.result) return;
        setActivity((prev) => {
          if (sameActivity(prev, r.result!)) return prev;
          const started = r.result!.active.filter((i) => !prev.active.includes(i));
          if (started.length) onStarted.current(started);
          return r.result!;
        });
      }).catch(() => {});
    }, 50);
    return () => { live = false; clearInterval(timer); };
  }, [trackId]);

  // Release anything this panel is holding when the track changes or the panel closes.
  useEffect(() => () => {
    if (!trackId) return;
    for (const pad of held.current) void backend.request("chordpads.trigger", { trackId, pad, on: false });
    held.current.clear();
  }, [trackId]);

  const state = loaded?.value.trackId === trackId ? loaded?.value : undefined;
  const pads = state?.pads ?? [];
  const frozen = !!track?.frozen;
  const editable = !!state && !frozen && loaded?.revision === revision;
  const activeKey = key ?? (session ? keyFor(session) : { root: 0, scale: "major" as const });
  const audition = useAudition(trackId, state, session, prefs);
  onStarted.current = (started) => {
    const p = pads[started[started.length - 1]];
    if (p) sketch.capture({ chord: { root: p.root, quality: p.quality, bass: p.bass ?? null }, key: activeKey });
  };
  const recent = sketch.items.slice(-4);
  const nextKey = recent[recent.length - 1]?.key ?? activeKey;
  const ideas = useNextIdeas(recent, nextKey, prefs);
  const [heldIdea, setHeldIdea] = useState<ReadonlySet<number>>(new Set());
  const live = useRef({ ideas, audition, heldCodes: new Map<string, number>() });
  live.current.ideas = ideas; live.current.audition = audition;
  const ranked = recent.length
    ? suggestNext(recent.map((s) => s.chord), { key: nextKey, style: prefs.style, adventure: prefs.adventure }).slice(0, 3).map((s) => padIndexOf(pads, s.chord))
    : [];

  const [autoPad, setAutoPad] = useState<number | null>(null);
  useEffect(() => { if (!audition.playing && autoPad !== null) setAutoPad(null); }, [audition.playing]); // eslint-disable-line react-hooks/exhaustive-deps
  const trigger = (pad: number, on: boolean, velocity = 100) => {
    if (!trackId || frozen) return;
    if (prefs.autoPlay) {
      // Auto-play: a press starts this chord in the accompaniment pattern (latched); pressing it again stops.
      if (!on) return;
      if (autoPad === pad) { audition.stop(); setAutoPad(null); return; }
      const p = pads[pad];
      if (!p) return;
      setAutoPad(pad);
      audition.playSequence("auto", [p], pad, undefined, true);
      return;
    }
    if (on) { if (held.current.has(pad)) return; held.current.add(pad); }
    else { if (!held.current.has(pad)) return; held.current.delete(pad); }
    void backend.request("chordpads.trigger", { trackId, pad, on, ...(on ? { velocity } : {}) }).then((r) => {
      if (!r.ok && on) { held.current.delete(pad); useStore.getState().toast(r.error ?? "无法弹奏这个和弦", "error"); }
    });
  };

  // Computer keyboard while "键盘演奏" is on: 1–9 play pads, Q–Y hold suggestions (takes over those shortcuts).
  useEffect(() => {
    if (!keysOn || !trackId) return;
    const pick = (e: KeyboardEvent) => {
      const t = e.target;
      if (e.ctrlKey || e.metaKey || e.altKey || (t instanceof HTMLElement && t.matches("input, textarea, select, [contenteditable=true]"))) return -1;
      const n = /^Digit([1-9])$/.exec(e.code);
      return n ? Number(n[1]) - 1 : -1;
    };
    // Q–Y: hold to hear suggestion 1–6 without touching any pad (comparing them does not advance the suggestions).
    const idea = (e: KeyboardEvent) => {
      const t = e.target;
      if (e.ctrlKey || e.metaKey || e.altKey || (t instanceof HTMLElement && t.matches("input, textarea, select, [contenteditable=true]"))) return -1;
      return (SUGGESTION_KEYS as readonly string[]).indexOf(e.code);
    };
    const releaseIdea = (code?: string) => {
      const codes = code ? [code] : [...live.current.heldCodes.keys()];
      for (const c of codes) if (live.current.heldCodes.delete(c)) live.current.audition.release(c);
      setHeldIdea(new Set(live.current.heldCodes.values()));
    };
    const down = (e: KeyboardEvent) => {
      const s = idea(e);
      if (s >= 0) {
        e.preventDefault(); e.stopImmediatePropagation();
        const chord = live.current.ideas[s]?.chord;
        if (!e.repeat && chord && !live.current.heldCodes.has(e.code)) {
          live.current.heldCodes.set(e.code, s);
          live.current.audition.hold(chord, e.code);
          setHeldIdea(new Set(live.current.heldCodes.values()));
        }
        return;
      }
      const pad = pick(e);
      if (pad < 0 || pad >= pads.length) return;
      e.preventDefault(); e.stopImmediatePropagation();
      if (!e.repeat) { setSelected(pad); trigger(pad, true); }
    };
    const up = (e: KeyboardEvent) => {
      if (idea(e) >= 0) { e.preventDefault(); e.stopImmediatePropagation(); releaseIdea(e.code); return; }
      const pad = pick(e);
      if (pad < 0) return;
      e.preventDefault(); e.stopImmediatePropagation();
      trigger(pad, false);
    };
    const blur = () => { for (const pad of [...held.current]) trigger(pad, false); releaseIdea(); };
    window.addEventListener("keydown", down, true);
    window.addEventListener("keyup", up, true);
    window.addEventListener("blur", blur);
    return () => { window.removeEventListener("keydown", down, true); window.removeEventListener("keyup", up, true); window.removeEventListener("blur", blur); blur(); };
  }, [keysOn, trackId, pads.length, frozen]);

  if (!session) return null;
  if (!track) return <div className="cpad-empty"><strong>还没有乐器轨</strong><span>和弦板通过乐器轨的音源发声。先添加一条乐器轨。</span></div>;

  const save = (patch: Record<string, unknown>) => cmd("chordpads.set", { trackId: track.id, ...patch }, revision);
  const setPad = (index: number, patch: Partial<ChordPad>) => {
    const next = pads.map((p, i) => {
      if (i !== index) return { root: p.root, quality: p.quality, inversion: p.inversion, bass: p.bass };
      const merged = { root: p.root, quality: p.quality, inversion: p.inversion, bass: p.bass, ...patch };
      merged.inversion = Math.min(merged.inversion, toneCount(merged.quality) - 1);
      return merged;
    });
    void save({ pads: next });
  };
  const fill = async (style: SuggestStyle) => {
    const r = await cmd<{ pads: ChordPad[] }>("chordpads.suggest", { root: activeKey.root, scale: activeKey.scale, style });
    if (!r) return;
    const count = Math.max(pads.length, r.pads.length);
    const next = Array.from({ length: Math.min(count, MAX_PADS) }, (_, i) => r.pads[i] ?? pads[i]).map(({ symbol: _s, ...p }) => p);
    void save({ pads: next, ...(state?.enabled ? {} : { enabled: true }) });
  };
  const resize = (count: number) => {
    const plain = pads.map(({ symbol: _s, ...p }) => p);
    const next = count < plain.length ? plain.slice(0, count)
      : [...plain, ...Array.from({ length: count - plain.length }, (_, i) => ({ ...plain[(plain.length + i) % Math.max(1, plain.length)] ?? { root: 0, quality: "major", inversion: 0, bass: null } }))];
    void save({ pads: next });
    setSelected((s) => Math.min(s, count - 1));
  };
  const writeToChordTrack = async (pad: ChordPad) => {
    const start = Math.max(0, snapBeat(transportRef.current.positionBeats, 4, session, true));
    const end = barAt(start, session).end;
    const chords = (session.harmony?.chords ?? []).flatMap(({ symbol: _s, pitchClasses: _p, ...c }) => {
      if (c.endBeat <= start || c.startBeat >= end) return [c];
      const parts = [];
      if (c.startBeat < start) parts.push({ ...c, endBeat: start });
      if (c.endBeat > end) parts.push({ ...c, id: undefined, startBeat: end });
      return parts;
    });
    chords.push({ startBeat: start, endBeat: end, root: pad.root, quality: pad.quality, inversion: pad.inversion, bass: pad.bass } as never);
    chords.sort((a, b) => a.startBeat - b.startBeat);
    if (await cmd("harmony.replace", { chords }, session.revision)) useStore.getState().toast(`已写入和弦轨：${chordSymbol(pad)}`);
  };

  // "+" never overwrites the chord you just played: it adds a pad at the end, and only when the board is full
  // replaces the pad after the current one. Dragging a suggestion onto a pad replaces exactly that pad.
  const placeChord = (c: Chord, at?: number) => {
    const plain = pads.map(({ symbol: _s, ...p }) => p);
    const chord = { root: c.root, quality: c.quality, inversion: 0, bass: c.bass ?? null };
    const index = at ?? (plain.length < MAX_PADS ? plain.length : (selected + 1) % plain.length);
    const next = index >= plain.length ? [...plain, chord] : plain.map((p, i) => (i === index ? chord : p));
    void save({ pads: next, ...(state?.enabled ? {} : { enabled: true }) });
    useStore.getState().toast(`${chordSymbol(chord)} ${index >= plain.length ? "已加到" : "已放到"}第 ${index + 1} 格${index < 9 ? `（键 ${index + 1}）` : ""} · Ctrl+Z 撤销`);
  };
  const [dropAt, setDropAt] = useState<number | null>(null);
  const usePads = (chords: Chord[]) => {
    void save({ pads: chords.slice(0, MAX_PADS).map(toPad), ...(state?.enabled ? {} : { enabled: true }) });
    setSelected(0);
    setView("play");
    useStore.getState().toast(`和弦板已换成草稿里的 ${Math.min(MAX_PADS, chords.length)} 个和弦`);
  };
  const pad = pads[Math.min(selected, pads.length - 1)];
  const triggerLow = state?.triggerNote ?? DEFAULT_SETTINGS.triggerNote;
  const triggerRange = pads.length ? `${noteLabel(triggerLow)}–${noteLabel(triggerLow + pads.length - 1)}` : "";
  const disabledReason = frozen ? "轨道已冻结，先解冻再使用和弦板" : !state?.enabled ? "和弦板关闭时 MIDI 键盘照常发声；点格子或打开开关即可启用" : "";

  return <div className="cpad">
    <div className="cpad-bar">
      <Select className="input cpad-track" aria-label="和弦板轨道" value={track.id}
        onChange={(e) => useStore.getState().selectTrack(e.target.value)}>
        {list.map((t) => <option key={t.id} value={t.id}>{t.name}{t.frozen ? "（已冻结）" : ""}</option>)}
      </Select>
      <button className={"btn small" + (state?.enabled ? " on" : "")} disabled={!editable} aria-pressed={!!state?.enabled}
        title="启用后，MIDI 键盘触发区内的键会弹出整个和弦" onClick={() => save({ enabled: !state?.enabled })}>
        <span className={"cpad-led" + (state?.enabled ? " on" : "")} />{state?.enabled ? "已启用" : "已关闭"}
      </button>
      <div className="seg cpad-view" role="group" aria-label="视图">
        <button className={"btn" + (view === "play" ? " on" : "")} aria-pressed={view === "play"} onClick={() => setView("play")} title="弹奏和编辑格子">弹奏</button>
        <button className={"btn" + (view === "ideas" ? " on" : "")} aria-pressed={view === "ideas"} onClick={() => setView("ideas")}
          title="作曲助手：推荐下一个和弦、续写整段进行">灵感</button>
      </div>
      <span className="cpad-sep" />
      <span className="cpad-label">调性</span>
      <Select className="input cpad-key" aria-label="调性主音" value={activeKey.root} onChange={(e) => setKey({ ...activeKey, root: Number(e.target.value) })}>
        {TONES.map((t, i) => <option key={t} value={i}>{t}</option>)}
      </Select>
      <div className="seg" role="group" aria-label="大小调">
        {(["major", "minor"] as const).map((sc) => <button key={sc} className={"btn" + (activeKey.scale === sc ? " on" : "")}
          aria-pressed={activeKey.scale === sc} onClick={() => setKey({ ...activeKey, scale: sc })}>{sc === "major" ? "大调" : "小调"}</button>)}
      </div>
      <span className="cpad-sep" />
      <AssistControls prefs={prefs} setPrefs={setPrefs} />
      {view === "play" && <>
        <span className="cpad-sep" />
        <button className={"btn small" + (prefs.autoPlay ? " on" : "")} aria-pressed={prefs.autoPlay}
          title="自动演奏：点一下格子，就按伴奏型（在“试听设置”里选）循环演奏这个和弦；点另一个格子换和弦，再点一次停止。录音时也会录进去。"
          onClick={() => { if (prefs.autoPlay) { audition.stop(); setAutoPad(null); } setPrefs({ autoPlay: !prefs.autoPlay }); }}>
          <I.Play size={11} />自动演奏</button>
        <span className="cpad-sep" />
        <button className="btn small" disabled={!editable} title="按调性填入顺阶三和弦" onClick={() => fill("triads")}>填入三和弦</button>
        <button className="btn small" disabled={!editable} title="按调性填入顺阶七和弦" onClick={() => fill("sevenths")}>填入七和弦</button>
      </>}
      <span className="cpad-end">
      <span className="cpad-chip" title="MIDI 键盘上这段键弹和弦，其余键照常发声">触发键 {triggerRange}</span>
      <button className={"btn small" + (keysOn ? " on" : "")} aria-pressed={keysOn}
        title="打开后，电脑键盘 1–9 弹对应的格子，Q 到 P 这一排按住试听推荐的 10 个和弦（期间这些键不再作为快捷键）"
        onClick={() => { setKeysOn(!keysOn); writeKeysPref(!keysOn); }}><I.Keyboard size={13} />键盘演奏</button>
      </span>
    </div>

    {error && !state ? <div className="cpad-empty"><span>{error}</span></div> : view === "ideas"
      ? <AssistantView sketch={sketch} keyNow={activeKey} prefs={prefs} setPrefs={setPrefs} audition={audition} session={session}
        editable={editable} onUsePads={usePads} />
      : <div className="cpad-body">
      <div className="cpad-main">
        <div className="cpad-grid" style={{ ["--cols" as string]: Math.min(8, Math.max(1, pads.length)), ["--cols-narrow" as string]: Math.max(1, Math.ceil(Math.min(8, pads.length) / 2)) }} role="group" aria-label="和弦板">
          {pads.map((p, i) => {
            const active = activity.active.includes(i);
            const rank = ranked.indexOf(i);
            return <button key={i} type="button"
              className={"cpad-pad" + (active || autoPad === i ? " active" : "") + (autoPad === i ? " auto" : "") + (i === selected ? " selected" : "") + (rank >= 0 && !active ? " rec rec-" + (rank + 1) : "") + (dropAt === i ? " drop" : "")}
              disabled={!state || frozen}
              aria-label={`和弦 ${i + 1}：${p.symbol ?? chordSymbol(p)}`}
              onPointerDown={(e) => {
                if (e.button !== 0) return;
                e.currentTarget.setPointerCapture(e.pointerId);
                setSelected(i);
                if (!state?.enabled && editable) void save({ enabled: true });
                trigger(i, true);
              }}
              onPointerUp={() => trigger(i, false)}
              onPointerCancel={() => trigger(i, false)}
              onLostPointerCapture={() => trigger(i, false)}
              onKeyDown={(e) => { if ((e.key === " " || e.key === "Enter") && !e.repeat) { e.preventDefault(); e.stopPropagation(); trigger(i, true); } }}
              onKeyUp={(e) => { if (e.key === " " || e.key === "Enter") { e.preventDefault(); e.stopPropagation(); trigger(i, false); } }}
              onDragOver={(e) => { if (editable && e.dataTransfer.types.includes(SUGGESTION_DRAG)) { e.preventDefault(); e.dataTransfer.dropEffect = "copy"; if (dropAt !== i) setDropAt(i); } }}
              onDragLeave={() => setDropAt((d) => (d === i ? null : d))}
              onDrop={(e) => {
                setDropAt(null);
                const raw = e.dataTransfer.getData(SUGGESTION_DRAG);
                if (!raw || !editable) return;
                e.preventDefault();
                try { placeChord(JSON.parse(raw) as Chord, i); } catch { /* not a chord */ }
              }}>
              <span className="cpad-roman">{romanNumeral(p, activeKey.root, activeKey.scale)}</span>
              {rank >= 0 && !active && <span className="cpad-rec" title={rank === 0 ? "最推荐的下一个和弦" : `推荐第 ${rank + 1}`}>{rank === 0 ? "推荐" : rank + 1}</span>}
              <strong className="cpad-symbol">{p.symbol ?? chordSymbol(p)}</strong>
              <span className="cpad-foot">
                {i < 9 && <kbd className={keysOn ? "on" : ""}>{i + 1}</kbd>}
                <span>{noteLabel(triggerLow + i)}</span>
              </span>
            </button>;
          })}
        </div>
        <NextStrip after={recent} ideas={ideas} pads={pads} audition={audition} canPlace={editable && !!pad}
          onSelectPad={setSelected} onPlace={(c) => placeChord(c)} keys={keysOn} held={heldIdea} />
        <Keys notes={activity.notes} />
        {disabledReason && <p className="cpad-hint">{disabledReason}</p>}
      </div>

      {pad && <aside className="cpad-side" aria-label="编辑和弦">
        <div className="cpad-side-head">
          <strong>{pad.symbol ?? chordSymbol(pad)}</strong>
          <span>第 {selected + 1} 格 · {romanNumeral(pad, activeKey.root, activeKey.scale)}</span>
        </div>
        <div className="cpad-field">
          <span>根音</span>
          <div className="cpad-roots" role="group" aria-label="根音">
            {TONES.map((t, i) => <button key={t} type="button" className={pad.root === i ? "on" : ""} aria-pressed={pad.root === i}
              disabled={!editable} onClick={() => setPad(selected, { root: i })}>{t}</button>)}
          </div>
        </div>
        <label className="cpad-field"><span>品质</span>
          <Select className="input" aria-label="和弦品质" value={pad.quality} disabled={!editable} onChange={(e) => setPad(selected, { quality: e.target.value })}>
            {Object.entries(QUALITIES).map(([id, q]) => <option key={id} value={id}>{q.label}{q.suffix ? " · " + q.suffix : ""}</option>)}
          </Select>
        </label>
        <label className="cpad-field"><span>转位</span>
          <Select className="input" aria-label="转位" value={pad.inversion} disabled={!editable} onChange={(e) => setPad(selected, { inversion: Number(e.target.value) })}>
            {Array.from({ length: toneCount(pad.quality) }, (_, i) => <option key={i} value={i}>{INVERSION_LABELS[i]}</option>)}
          </Select>
        </label>
        <label className="cpad-field"><span>低音</span>
          <Select className="input" aria-label="斜线低音" value={pad.bass ?? -1} disabled={!editable}
            onChange={(e) => setPad(selected, { bass: Number(e.target.value) < 0 ? null : Number(e.target.value) })}>
            <option value={-1}>跟随和弦</option>
            {TONES.map((t, i) => <option key={t} value={i}>/{t}</option>)}
          </Select>
        </label>
        <button className="btn small" disabled={!editable || !!session.recording} title="在播放头所在小节写入这个和弦，覆盖这一小节原有的和弦"
          onClick={() => writeToChordTrack(pad)}>写入和弦轨（当前小节）</button>
      </aside>}

      {state && <aside className="cpad-voicing" aria-label="配位">
        <div className="cpad-voicing-row">
          <span className="cpad-label">八度</span>
          <div className="cpad-stepper">
            <button className="btn flat icon small" aria-label="降低八度" disabled={!editable || state.octave <= LIMITS.octave[0]} onClick={() => save({ octave: state.octave - 1 })}>−</button>
            <span>C{state.octave}</span>
            <button className="btn flat icon small" aria-label="升高八度" disabled={!editable || state.octave >= LIMITS.octave[1]} onClick={() => save({ octave: state.octave + 1 })}>+</button>
          </div>
        </div>
        <div className="seg" role="group" aria-label="排列">
          {(["close", "open"] as const).map((sp) => <button key={sp} className={"btn" + (state.spread === sp ? " on" : "")} aria-pressed={state.spread === sp}
            disabled={!editable} onClick={() => save({ spread: sp })}>{sp === "close" ? "密集" : "开放"}</button>)}
        </div>
        <label className="cpad-check" title="换和弦时选离上一个和弦最近的转位，声部走得最平顺">
          <input type="checkbox" checked={state.voiceLeading} disabled={!editable} onChange={(e) => save({ voiceLeading: e.target.checked })} />声部进行</label>
        <label className="cpad-check" title="在和弦下方加一个八度的根音（或斜线低音）">
          <input type="checkbox" checked={state.bass} disabled={!editable} onChange={(e) => save({ bass: e.target.checked })} />加低音</label>
        <ValueKnob label="扫弦" value={state.strumMs} min={0} max={200} defaultValue={0} size="s" disabled={!editable}
          format={(v) => v < 1 ? "同时" : Math.round(v) + " ms"} onCommit={(v) => save({ strumMs: Math.round(v) })} />
        <label className="cpad-field cpad-count"><span>格子数</span>
          <Select className="input" aria-label="格子数" value={pads.length} disabled={!editable} onChange={(e) => resize(Number(e.target.value))}>
            {[4, 6, 7, 8, 12, 16].map((n) => <option key={n} value={n}>{n}</option>)}
          </Select>
        </label>
        <label className="cpad-field cpad-count"><span>触发起点</span>
          <Select className="input" aria-label="触发起始键" value={triggerLow} disabled={!editable} onChange={(e) => save({ triggerNote: Number(e.target.value) })}>
            {Array.from({ length: 128 - Math.max(1, pads.length) + 1 }, (_, n) => n).filter((n) => n % 12 === 0 || n === triggerLow)
              .map((n) => <option key={n} value={n}>{noteLabel(n)}</option>)}
          </Select>
        </label>
      </aside>}
    </div>}
  </div>;
}

function sameActivity(a: ChordPadActivity, b: ChordPadActivity) {
  return a.active.length === b.active.length && a.notes.length === b.notes.length
    && a.active.every((x, i) => x === b.active[i]) && a.notes.every((x, i) => x === b.notes[i]);
}

const LOW = 36, HIGH = 96;
const BLACK = new Set([1, 3, 6, 8, 10]);
/** Read-only keyboard strip of the notes the chord pads are sounding right now. */
function Keys({ notes }: { notes: number[] }) {
  const sounding = new Set(notes);
  const whites: number[] = [];
  for (let n = LOW; n <= HIGH; n++) if (!BLACK.has(n % 12)) whites.push(n);
  const width = 100 / whites.length;
  return <div className="cpad-keys" aria-label={notes.length ? "正在发声：" + notes.map(noteLabel).join(" ") : "没有正在发声的音"}>
    {whites.map((n, i) => <span key={n} className={"w" + (sounding.has(n) ? " on" : "")} style={{ left: i * width + "%", width: width + "%" }}>
      {n % 12 === 0 && <em>C{n / 12 - 1}</em>}
    </span>)}
    {whites.map((n, i) => BLACK.has((n + 1) % 12) && n + 1 <= HIGH
      ? <span key={n + 1} className={"b" + (sounding.has(n + 1) ? " on" : "")} style={{ left: (i + 1) * width - width * .3 + "%", width: width * .6 + "%" }} />
      : null)}
  </div>;
}
