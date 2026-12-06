import { memo, useEffect, useMemo, useRef, useState } from "react";
import { createPortal } from "react-dom";
import type { Clip, Note, Track } from "../bridge/types";
import { dragPointer, roundRect, useCanvas } from "../lib/canvas";
import { CC_LANES, ccLabel, EXPR_KINDS, laneRange, stepPoints, type ExprKind } from "../lib/ccLanes";
import type { MidiPoint } from "../bridge/types";
import { barAt, barsBetween, beatsPerBar, hexToRgba, isBlackKey, mix, noteName, snapBeat, snapFloor, snapTo } from "../lib/music";
import { rgba } from "../lib/color";
import { T } from "../lib/theme";

import { clipPlayedNotes, effectiveScale, inScale, movePitch, pitchRows, referenceNotes, snapPitch, SCALES, type PlacedNote } from "../lib/midiTools";
export { SCALES } from "../lib/midiTools";
import { backend, cmd, findSceneCell, openDrums, openPattern, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { openMenu, type MenuItem } from "./Menu";
import { openHarmony } from "./Harmony";
import { openGroove } from "./Groove";
import { ArticulationLane } from "./Articulations";
import { applyMidiTool, MidiScaleControls, MidiToolsButton, midiToolItems, openMidiTools } from "./MidiTools";
import { openLogicalEditor } from "./LogicalEditor";
import { Select } from "./Select";
import { copyNotes, noteClipboard, pasteNotes, pianoRollFocused, takePendingSelection } from "./EditClipboard";
import { copyNotes as notesToClipboard, copyOrigin, placeNotes } from "../lib/clipboard";

const key = (n: Note) => `${n.pitch}@${n.startBeat.toFixed(4)}`;

/** View handed from one clip's editor to the next when you click into a neighbouring clip, so nothing jumps. */
let carriedView: { trackId: string; ppb: number; rowH: number; absX: number; scrollY: number } | null = null;
const SIBLINGS_KEY = "afm.roll.siblings";
const readSiblings = () => { try { return localStorage.getItem(SIBLINGS_KEY) !== "0"; } catch { return true; } };

/** Another MIDI clip on the same track, placed in the open clip's local beats. */
interface Sibling { clip: Clip; start: number; end: number; notes: PlacedNote[]; locked: boolean }

type Gesture =
  | { kind: "move"; dBeat: number; dPitch: number; copy: boolean }
  | { kind: "resize"; side: "l" | "r"; dBeat: number }
  | { kind: "rubber"; x0: number; y0: number; x1: number; y1: number }
  | { kind: "draw"; note: Note }
  | null;

export function PianoRoll({ toolbar }: { toolbar: HTMLElement | null }) {
  const session = useStore((s) => s.session);
  const editClipId = useStore((s) => s.editClipId);
  const found = useMemo(() => {
    for (const t of session?.tracks ?? []) for (const c of t.clips)
      if (c.id === editClipId && c.type === "midi") return { t, c, scene: false };
    const cell = findSceneCell(session, editClipId);
    const track = cell && session?.tracks.find((t) => t.id === cell.trackId);
    if (track && cell.clip.type === "midi") return { t: track, c: cell.clip, scene: true };
    return null;
  }, [session, editClipId]);
  if (!found) {
    return (
      <div className="roll-empty">
        <div>
          <I.Piano size={28} style={{ color: "var(--text-3)", marginBottom: 8 }} />
          <div style={{ color: "var(--text-2)" }}>双击编曲区里的 MIDI 片段，在这里编辑音符</div>
          <div style={{ fontSize: 11.5 }}>在乐器轨的空白处双击可以新建片段</div>
        </div>
      </div>
    );
  }
  return <Editor key={found.c.id} track={found.t} clip={found.c} toolbar={toolbar} scene={found.scene} />;
}

const Editor = memo(function Editor({ track, clip, toolbar, scene }: { track: Track; clip: Clip; toolbar: HTMLElement | null; scene: boolean }) {
  const session = useStore(s => s.session);
  const openedClipIds = useStore(s => s.selectedClipIds);
  const scale = effectiveScale(session, clip);
  const rows = useMemo(() => pitchRows(scale), [scale.root, scale.mode, scale.fold]);
  // Cubase-style: every MIDI clip on this track is shown in place; clicking one makes it the clip being edited.
  const [showSiblings, setShowSiblings] = useState(readSiblings);
  const siblings = useMemo((): Sibling[] => scene || !showSiblings ? [] : track.clips
    .filter((c) => c.type === "midi" && c.id !== clip.id)
    .map((c) => {
      const start = c.startBeat - clip.startBeat;
      return { clip: c, start, end: start + c.lengthBeats, locked: !!c.harmonyPart || !!c.drumPatternId || !!c.player,
        notes: clipPlayedNotes(c).map((n) => ({ ...n, startBeat: n.startBeat + start })) };
    }), [scene, showSiblings, track.clips, clip.id, clip.startBeat]);
  const references = useMemo(() => {
    const all = scene ? [] : referenceNotes(session, clip, track.id, openedClipIds);
    return showSiblings ? all.filter((n) => n.trackId !== track.id) : all;
  }, [session, clip, track.id, openedClipIds, scene, showSiblings]);
  const [carried] = useState(() => { const c = carriedView && carriedView.trackId === track.id ? carriedView : null; carriedView = null; return c; });
  const minScrollX = scene ? 0 : -clip.startBeat;
  const clampX = (sx: number) => Math.max(minScrollX, sx);
  const playhead = () => scene
    ? transportRef.current.scenePlayback?.cells[clip.id]?.phaseBeat ?? -1
    : transportRef.current.positionBeats - clip.startBeat;
  const snap = useStore((s) => s.snap);
  const grid = snap || 0.0625;
  const globalTool = useStore((s) => s.tool);
  const tool: "draw" | "select" | "erase" = globalTool === "draw" ? "draw" : globalTool === "erase" ? "erase" : "select";
  const [ppb, setPpb] = useState(() => carried?.ppb ?? Math.max(40, Math.min(160, 900 / Math.max(4, clip.lengthBeats))));
  const [rowH, setRowH] = useState(() => carried?.rowH ?? 14);
  const [scrollX, setScrollX] = useState(() => carried ? Math.max(-clip.startBeat, carried.absX - clip.startBeat) : 0);
  const [scrollY, setScrollY] = useState(() => {
    if (carried) return carried.scrollY;
    const ps = clip.notes?.map((n) => n.pitch) ?? [];
    const center = ps.length ? (Math.max(...ps) + Math.min(...ps)) / 2 : 62;
    return Math.max(0, (127 - center) * 14 - 120);
  });
  const [selected, setSelected] = useState<Set<string>>(new Set());
  const toolSelection = useStore(s => s.midiNoteSelection);
  const [lastLen, setLastLen] = useState<number | null>(null);
  const [hover, setHover] = useState("default");
  const [articulationsOpen, showArticulations] = useState(!!clip.articulations);
  const [laneMode, setLaneMode] = useState<LaneMode>("velocity");
  const laneRef = useRef<LaneMode>(laneMode);
  laneRef.current = laneMode;
  const [ccLane, setCcLane] = useState<string>("cc1");
  const [exprKind, setExprKind] = useState<ExprKind>("pitchbend");
  const ccRef = useRef({ lane: ccLane, kind: exprKind });
  ccRef.current = { lane: ccLane, kind: exprKind };
  /** Points being drawn in the controller / expression lane before the host stores them. */
  const ccDraft = useRef<MidiPoint[] | null>(null);
  const gesture = useRef<Gesture>(null);
  const gridRef = useRef<HTMLDivElement>(null);
  const notes = clip.notes ?? [];
  useEffect(() => {
    if (toolSelection?.clipId !== clip.id) return;
    const ids = new Set(toolSelection.noteIds);
    const at = new Set(toolSelection.indices ?? []);
    setSelected(new Set(notes.filter((n, i) => (n.noteId && ids.has(n.noteId)) || at.has(i)).map(key)));
    useStore.setState({ midiNoteSelection: null });
  }, [toolSelection, clip.id, notes]);
  const linked = !!clip.harmonyPart || !!clip.drumPatternId || !!clip.player;
  const [stamp, setStamp] = useState("off");
  const harmonyGuide = useStore((s) => s.harmonyGuide);
  const harmony = session?.harmony;
  const guide = useMemo(() => {
    if (scene || !harmony) return [];
    const from = clip.startBeat, end = from + clip.lengthBeats;
    const bounds = new Set([from, end]);
    for (const chord of harmony.chords) {
      if (chord.startBeat > from && chord.startBeat < end) bounds.add(chord.startBeat);
      if (chord.endBeat > from && chord.endBeat < end) bounds.add(chord.endBeat);
    }
    for (const key of harmony.keys) if (key.beat > from && key.beat < end) bounds.add(key.beat);
    const edges = [...bounds].sort((a, b) => a - b);
    let chordIndex = 0, keyIndex = -1;
    return edges.slice(0, -1).map((beat, i) => {
      while (harmony.chords[chordIndex] && harmony.chords[chordIndex].endBeat <= beat + 1e-8) chordIndex++;
      while ((harmony.keys[keyIndex + 1]?.beat ?? Infinity) <= beat + 1e-8) keyIndex++;
      const chord = harmony.chords[chordIndex];
      return { start: beat - from, end: edges[i + 1] - from,
        chord: chord && chord.startBeat <= beat + 1e-8 ? chord : undefined,
        key: harmony.keys[keyIndex] };
    });
  }, [scene, harmony, clip.startBeat, clip.lengthBeats]);
  const guideAvailable = guide.some(({ chord, key }) => chord || key?.pitchClasses.length);
  const v = useRef({ ppb, rowH, scrollX, scrollY, notes, selected, grid });
  v.current = { ppb, rowH, scrollX, scrollY, notes, selected, grid };
  const color = track.color;

  const x2b = (x: number) => x / v.current.ppb + v.current.scrollX;
  const b2x = (b: number) => (b - v.current.scrollX) * v.current.ppb;
  const y2p = (y: number) => rows[Math.max(0, Math.min(rows.length - 1, Math.floor((y + v.current.scrollY) / v.current.rowH)))] ?? 0;
  const drawPitch = (pitch: number) => scale.fold ? snapPitch(pitch, scale) : pitch;
  const inputPitch = (pitch: number) => scale.snap ? snapPitch(pitch, scale) : pitch;
  const keepCarriedY = useRef(!!carried);
  useEffect(() => {
    if (keepCarriedY.current) { keepCarriedY.current = false; return; }
    const ps = clip.notes?.map(n => n.pitch) ?? [];
    const center = ps.length ? ps.reduce((a, b) => a + b, 0) / ps.length : 62;
    const row = rows.indexOf(drawPitch(Math.round(center)));
    setScrollY(Math.max(0, row * rowH - (gridRef.current?.clientHeight ?? 240) / 2));
  }, [scale.root, scale.mode, scale.fold]);

  /** Live audition through the track instrument (keys, drawing, dragging). null releases. */
  const auditioning = useRef<number | null>(null);
  const audition = (pitch: number | null, velocity = 100) => {
    if (pitch !== null && (pitch < 0 || pitch > 127)) return;
    if (pitch === auditioning.current) return;
    auditioning.current = pitch;
    void backend.request("note.preview", pitch === null
      ? { trackId: track.id, on: false }
      : { trackId: track.id, on: true, pitch, velocity: Math.round(Math.max(1, Math.min(127, velocity))), channel: clip.midiChannel ?? 1 });
  };
  useEffect(() => () => { if (auditioning.current !== null) void backend.request("note.preview", { trackId: track.id, on: false }); }, [track.id]);

  const onKeysDown = (e: React.PointerEvent) => {
    if (e.button === 1) return startPan(e);
    if (e.button !== 0) return;
    const rect = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const at = (cy: number) => Math.max(0, Math.min(127, y2p(cy - rect.top)));
    // Like a real keyboard: pressing nearer the front of the key plays louder.
    const vel = (cx: number) => 45 + 82 * Math.max(0, Math.min(1, (cx - rect.left) / rect.width));
    if (e.ctrlKey) {
      const pitch = at(e.clientY);
      setSelected(new Set(v.current.notes.filter((n) => n.pitch === pitch).map(key)));
    }
    audition(at(e.clientY), vel(e.clientX));
    dragPointer(e, (_dx, _dy, ev) => audition(at(ev.clientY), vel(ev.clientX)), () => audition(null), () => audition(null));
  };
  const p2y = (p: number) => rows.indexOf(drawPitch(p)) * v.current.rowH - v.current.scrollY;
  const localSnap = (beat: number, step: number, floor = false) => step === 4
    ? Math.max(0, snapBeat(clip.startBeat + beat, step, session, floor) - clip.startBeat)
    : (floor ? snapFloor(beat, step) : snapTo(beat, step));
  const noteLength = (beat: number) => grid === 4 ? barAt(clip.startBeat + beat, session).end - clip.startBeat - beat : grid;

  const commit = async (next: Note[], select?: Note[]) => {
    if (linked) return useStore.getState().toast(clip.player ? "先转为 MIDI，再编辑演奏员音符" : "先解除和弦联动，再编辑音符");
    const clean = next
      .filter((n) => n.pitch >= 0 && n.pitch <= 127 && n.startBeat >= 0 && n.startBeat < clip.lengthBeats && n.lengthBeats > 0)
      .map((n) => ({ ...n, lengthBeats: Math.min(n.lengthBeats, clip.lengthBeats - n.startBeat), velocity: Math.round(Math.max(1, Math.min(127, n.velocity))) }));
    if (select) setSelected(new Set(select.map(key)));
    await cmd("midi.set_notes", { clipId: clip.id, notes: clean });
  };

  /** Notes as they should be drawn, including any in-progress gesture. */
  const preview = (): { list: Note[]; sel: Set<number>; ghosts: Note[] } => {
    const g = gesture.current;
    const { notes: ns, selected: sk } = v.current;
    const sel = new Set<number>();
    ns.forEach((n, i) => sk.has(key(n)) && sel.add(i));
    if (!g || g.kind === "rubber") return { list: ns, sel, ghosts: [] };
    if (g.kind === "draw") return { list: [...ns, g.note], sel: new Set([ns.length]), ghosts: [] };
    const list = ns.map((n, i) => {
      if (!sel.has(i)) return n;
      if (g.kind === "move") return { ...n, startBeat: n.startBeat + g.dBeat, pitch: inputPitch(n.pitch + g.dPitch) };
      if (g.side === "r") return { ...n, lengthBeats: Math.max(v.current.grid === 4 ? 0.0625 : v.current.grid / 4, n.lengthBeats + g.dBeat) };
      const start = Math.min(n.startBeat + n.lengthBeats - 0.01, n.startBeat + g.dBeat);
      return { ...n, startBeat: start, lengthBeats: n.startBeat + n.lengthBeats - start };
    });
    const ghosts = g.kind === "move" && g.copy ? ns.filter((_, i) => sel.has(i)) : [];
    return { list, sel, ghosts };
  };

  const hitNote = (x: number, y: number) => {
    const p = y2p(y), b = x2b(x);
    for (let i = notes.length - 1; i >= 0; i--) {
      const n = notes[i];
      if (drawPitch(n.pitch) === p && b >= n.startBeat && b <= n.startBeat + n.lengthBeats) {
        const x0 = b2x(n.startBeat), x1 = b2x(n.startBeat + n.lengthBeats);
        const edge: "l" | "r" | null = x1 - x < 6 ? "r" : x - x0 < 4 && x1 - x0 > 14 ? "l" : null;
        return { n, i, edge };
      }
    }
    return null;
  };

  // ---------- drawing ----------
  const gridCanvas = useCanvas((ctx, w, h) => {
    const { ppb: p, rowH: rh, scrollX: sx } = v.current;
    const s = useStore.getState().session;
    const bars = barsBetween(clip.startBeat + sx, clip.startBeat + sx + w / p, s);
    // rows: white-key rows lighter than black-key rows, octave seams at B|C
    const sc = scale;
    const guided = guideAvailable && useStore.getState().harmonyGuide;
    const spans = guided ? guide.filter((span) => span.end > sx && span.start < sx + w / p) : [];
    const steps = guided ? [] : SCALES[sc.mode]?.[1] ?? [];
    for (const pitch of rows) {
      const y = p2y(pitch);
      if (y > h || y + rh < 0) continue;
      const deg = (pitch - sc.root + 120) % 12;
      const inScale = !steps.length || steps.includes(deg);
      ctx.fillStyle = steps.length ? (inScale ? T.rowWhite : T.rowBlack) : isBlackKey(pitch) ? T.rowBlack : T.rowWhite;
      ctx.fillRect(0, y, w, rh);
      if (steps.length && deg === 0) { ctx.fillStyle = rgba(T.accent, 0.1); ctx.fillRect(0, y, w, rh); }
      for (const span of spans) {
        const x = b2x(span.start), width = (span.end - span.start) * p;
        const pitchClass = pitch % 12;
        if (span.key?.pitchClasses.length) {
          ctx.fillStyle = span.key.pitchClasses.includes(pitchClass) ? T.rowWhite : T.rowBlack;
          ctx.fillRect(x, y, width, rh);
        }
        if (span.chord?.pitchClasses.includes(pitchClass)) {
          ctx.fillStyle = rgba(T.accent, pitchClass === span.chord.root ? 0.24 : 0.11);
          ctx.fillRect(x, y, width, rh);
        }
      }
      ctx.fillStyle = pitch % 12 === 0 ? T.gridBar : T.seam;
      ctx.fillRect(0, y + rh - 1, w, 1);
    }
    // alternate bar tint
    for (const bar of bars) if (bar.number % 2 === 0) {
      ctx.fillStyle = rgba("#000000", T.dark ? 0.1 : 0.04);
      ctx.fillRect(b2x(bar.start - clip.startBeat), 0, (bar.end - bar.start) * p, h);
    }
    // Outside the open clip: neighbouring clips lightly dimmed, empty timeline dimmed more.
    const shadeRange = (from: number, to: number, alpha: number) => {
      const a = Math.max(0, b2x(from)), b = Math.min(w, b2x(to));
      if (b > a) { ctx.fillStyle = rgba(T.laneEnd, alpha); ctx.fillRect(a, 0, b - a, h); }
    };
    const viewFrom = sx, viewTo = sx + w / p;
    shadeRange(viewFrom, 0, 0.42); shadeRange(clip.lengthBeats, viewTo, 0.42);
    let cursor = viewFrom;
    for (const span of [{ start: 0, end: clip.lengthBeats }, ...siblings].sort((a, b) => a.start - b.start)) {
      if (span.start > cursor) shadeRange(cursor, span.start, 0.5);
      cursor = Math.max(cursor, span.end);
    }
    if (cursor < viewTo) shadeRange(cursor, viewTo, 0.5);
    for (const sb of siblings) {
      const a = b2x(sb.start), b = b2x(sb.end);
      if (b < 0 || a > w) continue;
      ctx.fillStyle = hexToRgba(sb.clip.color ?? color, 0.045); ctx.fillRect(a, 0, b - a, h);
    }
    // vertical grid
    const g = v.current.grid;
    const step = g * p < 6 ? Math.ceil(6 / (g * p)) * g : g;
    if (g !== 4) for (let b = Math.floor(sx / step) * step; b <= sx + w / p; b += step) {
      ctx.fillStyle = T.gridSub;
      ctx.fillRect(Math.round(b2x(b)), 0, 1, h);
    }
    for (const bar of bars) {
      if (bar.meterBeat * p >= 8) for (let b = bar.start + bar.meterBeat; b < bar.end - 1e-8; b += bar.meterBeat) {
        ctx.fillStyle = T.gridBeat;
        ctx.fillRect(Math.round(b2x(b - clip.startBeat)), 0, 1, h);
      }
      ctx.fillStyle = T.gridBar;
      ctx.fillRect(Math.round(b2x(bar.start - clip.startBeat)), 0, 1, h);
    }
    // notes — FL-style beveled bars with names
    const { list, sel, ghosts } = preview();
    let dim = 1;
    const drawNote = (n: Note, isSel: boolean, ghost: boolean, referenceColor?: string) => {
      const x = Math.round(b2x(n.startBeat)) + 0.5, y = Math.round(p2y(n.pitch)) + 0.5, nw = Math.max(3, Math.round(n.lengthBeats * p) - 1);
      if (x > w || x + nw < 0 || y > h || y + rh < 0) return;
      const base = isSel ? T.accent : color;
      const vel = n.velocity / 127;
      roundRect(ctx, x, y + 0.5, nw, rh - 2, 2);
      if (ghost) { ctx.fillStyle = hexToRgba(referenceColor ?? color, n.muted ? 0.12 : 0.25); ctx.fill(); return; }
      const chance = n.chance ?? 1;
      const grad = ctx.createLinearGradient(0, y, 0, y + rh);
      grad.addColorStop(0, mix(base, "#ffffff", 0.18));
      grad.addColorStop(1, mix(base, "#000000", 0.12 + 0.2 * (1 - vel)));
      ctx.fillStyle = grad;
      // Notes that may not play are drawn fainter with a dashed outline.
      ctx.globalAlpha = dim * (chance < 1 ? 0.4 + 0.5 * chance : 1);
      ctx.fill();
      ctx.globalAlpha = dim;
      ctx.strokeStyle = isSel ? T.text : chance < 1 ? mix(base, "#ffffff", 0.35) : "rgba(0,0,0,.55)";
      ctx.lineWidth = 1;
      if (chance < 1) ctx.setLineDash([3, 2]);
      ctx.stroke();
      ctx.setLineDash([]);
      if (!inScale(n.pitch, scale)) {
        ctx.fillStyle = T.text;
        ctx.font = "bold 10px sans-serif";
        ctx.fillText("!", x + 1, y + Math.min(rh - 2, 10));
      }
      if (nw > 24 && rh >= 11) {
        ctx.fillStyle = "rgba(10,11,12,.85)";
        ctx.font = "600 9.5px 'Segoe UI', sans-serif";
        ctx.textBaseline = "middle";
        ctx.fillStyle = chance < 1 ? T.text : "rgba(10,11,12,.85)";
        ctx.fillText(chance < 1 && nw > 44 ? `${noteName(n.pitch)} ${Math.round(chance * 100)}%` : noteName(n.pitch), x + 4, y + rh / 2, nw - 6);
      }
    };
    references.forEach(n => drawNote(n, false, true, n.color));
    // Neighbouring clips' notes: real notes, drawn quieter. Click one to edit that clip.
    if (siblings.length) {
      dim = 0.5; ctx.globalAlpha = dim;
      for (const sb of siblings) {
        if (b2x(sb.end) < 0 || b2x(sb.start) > w) continue;
        for (const n of sb.notes) drawNote(n, false, false);
      }
      dim = 1; ctx.globalAlpha = 1;
      // Clip edges and names, so you can tell where one clip ends and the next begins.
      ctx.font = "600 10px 'Segoe UI', sans-serif"; ctx.textBaseline = "top";
      const edge = (beat: number, colour: string, width: number) => {
        const x = Math.round(b2x(beat));
        if (x >= -2 && x <= w + 2) { ctx.fillStyle = colour; ctx.fillRect(x - (width > 1 ? 1 : 0), 0, width, h); }
      };
      for (const sb of siblings) {
        const c = hexToRgba(sb.clip.color ?? color, 0.55);
        edge(sb.start, c, 1); edge(sb.end, c, 1);
        const a = Math.max(b2x(sb.start), 0) + 6, room = b2x(sb.end) - a - 6;
        if (room > 30) { ctx.fillStyle = T.text3; ctx.fillText(sb.clip.name || "MIDI", a, 5, room); }
      }
      edge(0, color, 2); edge(clip.lengthBeats, color, 2);
      const a = Math.max(b2x(0), 0) + 6, room = b2x(clip.lengthBeats) - a - 6;
      if (room > 30) { ctx.fillStyle = T.text; ctx.fillText(clip.name || "MIDI", a, 5, room); }
    }
    ghosts.forEach((n) => drawNote(n, false, true));
    // Logical Editor preview: matched notes outlined, the rest dimmed, results drawn as dashed outlines.
    const lp = !gesture.current ? useStore.getState().logicalPreview?.[clip.id] : undefined;
    if (lp && list === v.current.notes) {
      const hit = new Set(lp.matched);
      list.forEach((n, i) => { dim = hit.has(i) ? 1 : 0.3; ctx.globalAlpha = dim; drawNote(n, sel.has(i), false); });
      dim = 1; ctx.globalAlpha = 1;
      const outline = (n: Note, colour: string, dash: number[]) => {
        const x = Math.round(b2x(n.startBeat)) + 0.5, y = Math.round(p2y(n.pitch)) + 0.5, nw = Math.max(3, Math.round(n.lengthBeats * p) - 1);
        if (x > w || x + nw < 0 || y > h || y + rh < 0) return;
        roundRect(ctx, x - 1, y - 0.5, nw + 2, rh, 3);
        ctx.strokeStyle = colour; ctx.lineWidth = 1.5; ctx.setLineDash(dash); ctx.stroke(); ctx.setLineDash([]); ctx.lineWidth = 1;
      };
      const moved = (a: Note, b: Note) => a.pitch !== b.pitch || Math.abs(a.startBeat - b.startBeat) > 1e-6 || Math.abs(a.lengthBeats - b.lengthBeats) > 1e-6;
      for (const i of lp.matched) if (list[i]) outline(list[i], lp.mode === "delete" ? T.record : T.cycle, []);
      if (lp.mode === "transform" && lp.notes) for (const i of lp.matched) { const r = lp.notes[i]; if (r && list[i] && moved(list[i], r)) outline(r, T.cycle, [3, 2]); }
      if (lp.mode === "copy" && lp.notes) lp.notes.slice(list.length).forEach((r) => outline(r, T.cycle, [3, 2]));
    } else list.forEach((n, i) => drawNote(n, sel.has(i), false));
    // rubber band
    const gst = gesture.current;
    if (gst?.kind === "rubber") {
      ctx.fillStyle = rgba(T.accent, 0.1); ctx.strokeStyle = T.accent;
      const rx = Math.min(gst.x0, gst.x1), ry = Math.min(gst.y0, gst.y1);
      ctx.fillRect(rx, ry, Math.abs(gst.x1 - gst.x0), Math.abs(gst.y1 - gst.y0));
      ctx.strokeRect(rx + 0.5, ry + 0.5, Math.abs(gst.x1 - gst.x0), Math.abs(gst.y1 - gst.y0));
    }
    // playhead
    const pos = playhead();
    if (scene ? pos >= 0 && pos <= clip.lengthBeats : pos >= -clip.startBeat) {
      const x = Math.round(b2x(pos)) + 0.5;
      ctx.fillStyle = T.playhead;
      ctx.fillRect(x - 0.5, 0, 1, h);
    }
  });

  const keysCanvas = useCanvas((ctx, w, h) => {
    const { rowH: rh } = v.current;
    const { list, sel } = preview();
    const active = new Set<number>();
    list.forEach((n, i) => sel.has(i) && active.add(n.pitch));
    const pos = playhead();
    const sounding = new Set(transportRef.current.playing ? list.filter((n) => pos >= n.startBeat && pos < n.startBeat + n.lengthBeats).map((n) => n.pitch) : []);
    if (auditioning.current !== null) sounding.add(auditioning.current);
    // white keys first (full width), then black keys on top
    ctx.fillStyle = T.seam; ctx.fillRect(0, 0, w, h);
    for (const pitch of rows) {
      if (isBlackKey(pitch)) continue;
      const y = p2y(pitch);
      // a white key visually spans half of each neighbouring black key
      const top = !scale.fold && isBlackKey(pitch + 1) ? y - rh / 2 : y;
      const bot = !scale.fold && isBlackKey(pitch - 1) ? y + rh * 1.5 : y + rh;
      if (bot < 0 || top > h) continue;
      const on = sounding.has(pitch) ? color : active.has(pitch) ? mix(color, "#ffffff", 0.45) : null;
      const g2 = ctx.createLinearGradient(0, 0, w, 0);
      g2.addColorStop(0, on ?? mix(T.keyWhite, "#000000", 0.14)); g2.addColorStop(0.12, on ?? T.keyWhite); g2.addColorStop(1, on ?? mix(T.keyWhite, "#000000", 0.04));
      ctx.fillStyle = g2;
      ctx.fillRect(0, top + 0.5, w - 1, bot - top - 1);
    }
    for (const pitch of rows) {
      if (!isBlackKey(pitch)) continue;
      const y = p2y(pitch);
      if (y > h || y + rh < 0) continue;
      const on = sounding.has(pitch) ? color : active.has(pitch) ? mix(color, "#000000", 0.2) : null;
      const g3 = ctx.createLinearGradient(0, 0, w * 0.62, 0);
      g3.addColorStop(0, on ?? mix(T.keyBlack, "#000000", 0.4)); g3.addColorStop(0.85, on ?? mix(T.keyBlack, "#ffffff", 0.08)); g3.addColorStop(1, on ?? T.keyBlack);
      ctx.fillStyle = g3;
      ctx.fillRect(0, y, w * 0.62, rh);
    }
    for (const pitch of rows) {
      const y = p2y(pitch);
      if (y > h || y + rh < 0) continue;
      if (pitch % 12 === 0 && rh >= 9) {
        ctx.fillStyle = "#5b6067";
        ctx.font = "600 9.5px 'Segoe UI', sans-serif";
        ctx.textBaseline = "middle";
        ctx.textAlign = "right";
        ctx.fillText(noteName(pitch), w - 5, y + rh / 2);
        ctx.textAlign = "left";
      }
    }
  });

  const rulerCanvas = useCanvas((ctx, w, h) => {
    const { ppb: p, scrollX: sx } = v.current;
    const rg = ctx.createLinearGradient(0, 0, 0, h);
    rg.addColorStop(0, T.ruler); rg.addColorStop(1, T.ruler);
    ctx.fillStyle = rg; ctx.fillRect(0, 0, w, h);
    ctx.font = "600 10px 'JetBrains Mono', Consolas, monospace";
    ctx.textBaseline = "middle";
    let lastLabel = -Infinity;
    for (const bar of barsBetween(clip.startBeat + sx, clip.startBeat + sx + w / p, useStore.getState().session)) {
      const rel = bar.start - clip.startBeat;
      const x = Math.round(b2x(rel)) + 0.5;
      ctx.fillStyle = T.rulerTick; ctx.fillRect(x - 0.5, 4, 1, h - 4);
      if (x >= -2 && x - lastLabel >= 34) { ctx.fillStyle = T.rulerText; ctx.fillText(String(bar.number), x + 4, h / 2 + 1); lastLabel = x; }
      if (p * bar.meterBeat >= 10) for (let b = bar.start + bar.meterBeat; b < bar.end - 1e-8; b += bar.meterBeat) {
        ctx.fillStyle = rgba(T.rulerTick, 0.6);
        ctx.fillRect(Math.round(b2x(b - clip.startBeat)), h - 5, 1, 5);
      }
    }
    const dimRuler = (from: number, to: number) => {
      const a = Math.max(0, b2x(from)), b = Math.min(w, b2x(to));
      if (b > a) { ctx.fillStyle = rgba(T.laneEnd, 0.6); ctx.fillRect(a, 0, b - a, h); }
    };
    dimRuler(sx, 0); dimRuler(clip.lengthBeats, sx + w / p);
    // Clip strip along the bottom: the open clip solid, neighbours faint.
    for (const sb of siblings) {
      const a = b2x(sb.start), b = b2x(sb.end);
      if (b > 0 && a < w) { ctx.fillStyle = hexToRgba(sb.clip.color ?? color, 0.45); ctx.fillRect(a + 1, h - 3, b - a - 2, 3); }
    }
    if (siblings.length) { const a = b2x(0), b = b2x(clip.lengthBeats); ctx.fillStyle = color; ctx.fillRect(a + 1, h - 3, b - a - 2, 3); }
    const pos = playhead();
    if (scene ? pos >= 0 && pos <= clip.lengthBeats : pos >= -clip.startBeat) {
      const x = Math.round(b2x(pos));
      ctx.fillStyle = T.playhead;
      ctx.beginPath(); ctx.moveTo(x - 5, 0); ctx.lineTo(x + 5, 0); ctx.lineTo(x, 7); ctx.closePath(); ctx.fill();
    }
  });
  const onRulerDown = (e: React.PointerEvent) => {
    if (scene) return;
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const seek = (cx: number) => cmd("transport.seek", { beat: Math.max(0, clip.startBeat + localSnap(x2b(cx - r.left), v.current.grid)) });
    seek(e.clientX);
    dragPointer(e, (_dx, _dy, ev) => seek(ev.clientX));
  };

  // Lane below the grid: velocity, velocity range (random spread, Ableton/Bitwig) or chance.
  const velCanvas = useCanvas((ctx, w, h) => {
    const { list, sel } = preview();
    const mode = laneRef.current;
    ctx.fillStyle = T.lane; ctx.fillRect(0, 0, w, h);
    for (const f of [0.25, 0.5, 0.75]) { ctx.fillStyle = T.gridSub; ctx.fillRect(0, Math.round(h * f), w, 1); }
    const yOf = (v: number) => h - 4 - (v / 127) * (h - 8);
    if (mode === "cc" || mode === "expr") {
      const lane = ccRef.current.lane, kind = ccRef.current.kind;
      const sole = mode === "expr" ? soleSelected() : null;
      const [lo, hi] = mode === "cc" ? laneRange(lane) : EXPR_KINDS.find((k) => k.id === kind)!.range;
      const yv = (val: number) => h - 4 - ((val - lo) / (hi - lo)) * (h - 8);
      if (lo < 0) { ctx.fillStyle = hexToRgba(color, 0.35); ctx.fillRect(0, Math.round(yv(0)), w, 1); }
      const offset = sole ? sole.note.startBeat : 0;
      if (mode === "expr") {
        if (!sole) { ctx.fillStyle = T.text3; ctx.font = "500 10.5px 'Segoe UI', sans-serif"; ctx.textBaseline = "middle"; ctx.fillText("选中一个音符，编辑它自己的弯音、压力或音色（MPE）", 10, h / 2); return; }
        const a = b2x(sole.note.startBeat), b = b2x(sole.note.startBeat + sole.note.lengthBeats);
        ctx.fillStyle = hexToRgba(color, 0.12); ctx.fillRect(a, 0, b - a, h);
      }
      const pts = ccDraft.current ?? (mode === "cc" ? clip.controllers?.[lane as keyof typeof clip.controllers] : sole?.note.expression?.[kind]) ?? [];
      if (!pts.length) {
        ctx.fillStyle = T.text3; ctx.font = "500 10.5px 'Segoe UI', sans-serif"; ctx.textBaseline = "middle";
        ctx.fillText(mode === "cc" ? `${ccLabel(lane)}：用鼠标在这里画 · Alt+点击删除点 · 右键清除` : "在音符范围内画出变化", 10, h / 2);
        return;
      }
      const steps = mode === "cc" ? stepPoints(pts, clip.lengthBeats) : pts.map((p) => ({ ...p }));
      ctx.beginPath();
      steps.forEach((p, i) => { const x = b2x(p.beat + offset), y = yv(p.value); if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y); });
      ctx.strokeStyle = color; ctx.lineWidth = 1.5; ctx.stroke();
      ctx.lineTo(b2x(steps[steps.length - 1].beat + offset), yv(lo < 0 ? 0 : lo)); ctx.lineTo(b2x(steps[0].beat + offset), yv(lo < 0 ? 0 : lo)); ctx.closePath();
      ctx.fillStyle = hexToRgba(color, 0.14); ctx.fill();
      if (pts.length < 400) for (const p of pts) {
        const x = b2x(p.beat + offset);
        if (x < -4 || x > w + 4) continue;
        ctx.beginPath(); ctx.arc(x, yv(p.value), 2.5, 0, Math.PI * 2); ctx.fillStyle = color; ctx.fill();
      }
      return;
    }
    list.forEach((n, i) => {
      const x = Math.round(b2x(n.startBeat));
      if (x < -4 || x > w) return;
      const tint = sel.has(i) ? T.accent : color;
      if (mode === "chance") {
        const chance = n.chance ?? 1;
        const y = h - 4 - chance * (h - 8);
        ctx.fillStyle = hexToRgba(tint, chance < 1 ? 0.95 : 0.35);
        ctx.fillRect(x, y, 2, h - y);
        ctx.beginPath(); ctx.arc(x + 1, y, 3, 0, Math.PI * 2); ctx.fill();
        const nw = n.lengthBeats * v.current.ppb;
        if (chance < 1 && nw > 26) {
          ctx.fillStyle = T.text; ctx.font = "600 9.5px 'Segoe UI', sans-serif"; ctx.textBaseline = "middle";
          ctx.fillText(Math.round(chance * 100) + "%", x + 6, Math.max(8, y + 1));
        }
        return;
      }
      const range = n.velocityRange ?? 0;
      const y = yOf(n.velocity);
      if (range) {
        const y2 = yOf(Math.max(1, Math.min(127, n.velocity + range)));
        ctx.fillStyle = hexToRgba(tint, mode === "range" ? 0.38 : 0.22);
        ctx.fillRect(x - 3, Math.min(y, y2), 8, Math.abs(y2 - y));
        if (mode === "range") { ctx.fillStyle = tint; ctx.fillRect(x - 3, Math.round(y2), 8, 2); }
      }
      ctx.fillStyle = mode === "range" ? hexToRgba(tint, 0.55) : tint;
      ctx.fillRect(x, y, 2, h - y);
      ctx.beginPath(); ctx.arc(x + 1, y, 3, 0, Math.PI * 2); ctx.fill();
    });
  });

  // ---------- interaction ----------
  const local = (e: { clientX: number; clientY: number }) => {
    const r = gridRef.current!.getBoundingClientRect();
    return [e.clientX - r.left, e.clientY - r.top] as const;
  };

  const startMove = (e: React.PointerEvent, anchor: Note, sel: Set<string>) => {
    let moved = false;
    audition(anchor.pitch, anchor.velocity);
    dragPointer(e, (dx, dy, ev) => {
      if (!moved && Math.abs(dx) < 3 && Math.abs(dy) < 3) return;
      moved = true;
      const g = ev.shiftKey ? 0 : v.current.grid;
      const sNotes = v.current.notes.filter((n) => sel.has(key(n)));
      const minStart = Math.min(...sNotes.map((n) => n.startBeat));
      let dBeat = localSnap(anchor.startBeat + dx / v.current.ppb, g) - anchor.startBeat;
      dBeat = Math.max(-minStart, dBeat);
      const hiP = Math.max(...sNotes.map((n) => n.pitch)), loP = Math.min(...sNotes.map((n) => n.pitch));
      const delta = scale.fold ? y2p(p2y(anchor.pitch) + dy + v.current.rowH / 2) - drawPitch(anchor.pitch) : -Math.round(dy / v.current.rowH);
      const dPitch = Math.max(-loP, Math.min(127 - hiP, delta));
      gesture.current = { kind: "move", dBeat, dPitch, copy: ev.altKey };
      audition(inputPitch(anchor.pitch + dPitch), anchor.velocity);
    }, () => {
      audition(null);
      const g = gesture.current;
      gesture.current = null;
      if (!moved || g?.kind !== "move" || (!g.dBeat && !g.dPitch)) return;
      const ns = v.current.notes;
      const movedNotes = ns.filter((n) => sel.has(key(n))).map((n) => ({ ...n, startBeat: n.startBeat + g.dBeat, pitch: inputPitch(n.pitch + g.dPitch) }));
      const rest = g.copy ? ns : ns.filter((n) => !sel.has(key(n)));
      commit([...rest, ...movedNotes], movedNotes);
    });
  };

  const startPan = (e: React.PointerEvent) => {
    e.preventDefault();
    const sx0 = v.current.scrollX, sy0 = v.current.scrollY;
    const maxY = () => Math.max(0, rows.length * v.current.rowH - (gridRef.current?.clientHeight ?? 300));
    setHover("grabbing");
    dragPointer(e, (dx, dy) => {
      setScrollX(clampX(sx0 - dx / v.current.ppb));
      setScrollY(Math.max(0, Math.min(maxY(), sy0 - dy)));
    }, () => setHover("default"));
  };

  /** Neighbouring clip under the pointer, and the note in it if one was hit. Notes of the open clip win. */
  const siblingAt = (x: number, y: number) => {
    if (!siblings.length) return null;
    const b = x2b(x), p = y2p(y);
    for (const sb of siblings) for (let i = sb.notes.length - 1; i >= 0; i--) {
      const n = sb.notes[i];
      if (drawPitch(n.pitch) === p && b >= n.startBeat && b <= n.startBeat + n.lengthBeats) return { sb, note: n };
    }
    if (b >= 0 && b < clip.lengthBeats) return null;
    const sb = siblings.find((c) => b >= c.start && b < c.end);
    return sb ? { sb, note: null } : null;
  };
  /** Make a neighbouring clip the one being edited, keeping the view exactly where it is. */
  const switchTo = (target: Clip, select?: PlacedNote | null) => {
    carriedView = { trackId: track.id, ppb: v.current.ppb, rowH: v.current.rowH, absX: clip.startBeat + v.current.scrollX, scrollY: v.current.scrollY };
    useStore.setState({ editClipId: target.id, selectedClipIds: [target.id],
      midiNoteSelection: select && select.index >= 0 ? { clipId: target.id, noteIds: select.noteId ? [select.noteId] : [], indices: [select.index] } : null });
  };
  const blip = (pitch: number, velocity = 100) => { audition(pitch, velocity); window.setTimeout(() => audition(null), 180); };
  const onSiblingDown = (e: React.PointerEvent, x: number, y: number) => {
    const hit = siblingAt(x, y);
    if (!hit) return false;
    const { sb, note } = hit;
    const notesOf = sb.clip.notes ?? [];
    const editable = !sb.locked && !sb.clip.looped && !session?.recording;
    if (e.button === 2 || tool === "erase") {
      // Right click / eraser deletes straight in the neighbouring clip, same as in the open one.
      if (!note) return e.button === 0;
      if (editable && note.index >= 0) void cmd("midi.set_notes", { clipId: sb.clip.id, notes: notesOf.filter((_, i) => i !== note.index) });
      return true;
    }
    if (e.button !== 0) return false;
    if (!note && tool === "draw" && editable) {
      // The pencil in a neighbouring clip writes the note there right away, and that clip becomes the open one.
      const at = localSnap(x2b(x), grid, true) - sb.start;
      const pitch = inputPitch(y2p(y));
      if (at >= 0 && at < sb.clip.lengthBeats && pitch >= 0 && pitch <= 127) {
        const n: Note = { pitch, startBeat: at, lengthBeats: Math.min(lastLen ?? noteLength(at + sb.start), sb.clip.lengthBeats - at), velocity: 100 };
        blip(pitch);
        void cmd("midi.set_notes", { clipId: sb.clip.id, notes: [...notesOf, n] });
      }
    } else if (note) blip(note.pitch, note.velocity);
    switchTo(sb.clip, note);
    return true;
  };

  const onPointerDown = (e: React.PointerEvent) => {
    if (e.button === 1 || (e.button === 2 && e.altKey)) return startPan(e);
    const [x, y] = local(e);
    if (stamp === "off" && !e.ctrlKey && !hitNote(x, y) && onSiblingDown(e, x, y)) return;
    if (linked) return;
    if (e.button === 0 && stamp !== "off") {
      const at = Math.max(0, localSnap(x2b(x), e.shiftKey ? 0 : grid, true));
      const pitch = inputPitch(y2p(y));
      const lengthBeats = Math.min(noteLength(at), clip.lengthBeats - at);
      if (pitch >= 0 && pitch <= 127 && lengthBeats >= 0.001) void cmd("harmony.stamp", {
        clipId: clip.id, pitch, startBeat: at, lengthBeats, ...(stamp === "track" ? {} : { quality: stamp }),
      });
      return;
    }
    const h = hitNote(x, y);
    if (e.button === 2) {
      if (e.ctrlKey) {
        if (h && !v.current.selected.has(key(h.n))) {
          v.current.selected = new Set([key(h.n)]);
          setSelected(v.current.selected);
        }
        openMenu(e, [...clipboardItems(h ? undefined : Math.max(0, localSnap(x2b(x), grid, true))),
          ...midiToolItems(clip, openedClipIds.length ? openedClipIds : [clip.id], selectedIndices())]);
        return;
      }
      // FL-style: right click deletes the note under the cursor.
      if (h) {
        const sel = v.current.selected.has(key(h.n)) ? v.current.selected : new Set([key(h.n)]);
        commit(notes.filter((n) => !sel.has(key(n))), []);
      }
      if (!h) openMenu(e, [...clipboardItems(Math.max(0, localSnap(x2b(x), grid, true))),
        ...midiToolItems(clip, openedClipIds.length ? openedClipIds : [clip.id], selectedIndices())]);
      return;
    }
    if (tool === "erase") {
      const doomed = new Set<string>();
      if (h) doomed.add(key(h.n));
      dragPointer(e, (dx, dy) => { const hh = hitNote(x + dx, y + dy); if (hh) doomed.add(key(hh.n)); }, () => {
        if (doomed.size) commit(v.current.notes.filter((n) => !doomed.has(key(n))), []);
      });
      return;
    }
    if (h) {
      let sel = v.current.selected;
      if (e.ctrlKey) { sel = new Set(sel); sel.has(key(h.n)) ? sel.delete(key(h.n)) : sel.add(key(h.n)); }
      else if (!sel.has(key(h.n))) sel = new Set([key(h.n)]);
      setSelected(sel);
      v.current.selected = sel;
      if (h.edge) {
        dragPointer(e, (dx, _dy, ev) => {
          const g = ev.shiftKey ? 0 : v.current.grid;
          const edgeBeat = h.edge === "r" ? h.n.startBeat + h.n.lengthBeats : h.n.startBeat;
          const dBeat = localSnap(edgeBeat + dx / v.current.ppb, g) - edgeBeat;
          gesture.current = { kind: "resize", side: h.edge!, dBeat };
        }, () => {
          const g = gesture.current;
          gesture.current = null;
          if (g?.kind !== "resize" || !g.dBeat) return;
          const before = v.current.notes;
          const changed = preview_apply(before, sel, g);
          setLastLen(changed[h.i]?.lengthBeats ?? null);
          commit(changed, changed.filter((_, i) => sel.has(key(before[i]))));
        });
        return;
      }
      startMove(e, h.n, sel);
      return;
    }
    // empty space
    if (tool === "draw" && !e.ctrlKey) {
      const pitch = inputPitch(y2p(y));
      const start = localSnap(x2b(x), grid, true);
      if (start < 0 || start >= clip.lengthBeats || pitch < 0 || pitch > 127) return;
      const len = lastLen ?? noteLength(start);
      const note: Note = { pitch, startBeat: start, lengthBeats: Math.min(len, clip.lengthBeats - start), velocity: 100 };
      gesture.current = { kind: "draw", note };
      audition(pitch, note.velocity);
      dragPointer(e, (dx, dy, ev) => {
        // drag right to set length, drag vertically before horizontal to change pitch
        const g = ev.shiftKey ? 0.0625 : grid;
        const end = Math.max(start + (g === 4 ? 0.0625 : g), localSnap(start + (x + dx - b2x(start)) / v.current.ppb, g));
        const lenNow = Math.abs(dx) > 4 ? end - start : note.lengthBeats;
        gesture.current = { kind: "draw", note: { ...note, pitch: inputPitch(y2p(y + dy)), lengthBeats: Math.min(lenNow, clip.lengthBeats - start) } };
        audition(inputPitch(y2p(y + dy)), note.velocity);
      }, (dx) => {
        audition(null);
        const g = gesture.current;
        gesture.current = null;
        if (g?.kind !== "draw") return;
        if (Math.abs(dx) > 4) setLastLen(g.note.lengthBeats);
        commit([...v.current.notes, g.note], [g.note]);
      });
      return;
    }
    if (!e.ctrlKey && !e.shiftKey) setSelected(new Set());
    const base = e.ctrlKey || e.shiftKey ? new Set(v.current.selected) : new Set<string>();
    gesture.current = { kind: "rubber", x0: x, y0: y, x1: x, y1: y };
    dragPointer(e, (dx, dy) => {
      const g = { kind: "rubber" as const, x0: x, y0: y, x1: x + dx, y1: y + dy };
      gesture.current = g;
      const b0 = x2b(Math.min(g.x0, g.x1)), b1 = x2b(Math.max(g.x0, g.x1));
      const p0 = y2p(Math.max(g.y0, g.y1)), p1 = y2p(Math.min(g.y0, g.y1));
      const next = new Set(base);
      for (const n of v.current.notes) if (n.pitch >= p0 && n.pitch <= p1 && n.startBeat < b1 && n.startBeat + n.lengthBeats > b0) next.add(key(n));
      setSelected(next);
    }, () => { gesture.current = null; });
  };

  const onDoubleClick = (e: React.MouseEvent) => {
    if (linked || stamp !== "off") return;
    if (tool !== "select") return;
    const [x, y] = local(e);
    if (hitNote(x, y)) return;
    const start = localSnap(x2b(x), grid, true);
    if (start < 0 || start >= clip.lengthBeats) return;
    const n: Note = { pitch: inputPitch(y2p(y)), startBeat: start, lengthBeats: Math.min(lastLen ?? noteLength(start), clip.lengthBeats - start), velocity: 100 };
    commit([...notes, n], [n]);
  };

  const onMouseMove = (e: React.MouseEvent) => {
    if (gesture.current) return;
    const [x, y] = local(e);
    const h = hitNote(x, y);
    const sib = !h && siblingAt(x, y);
    setHover(h?.edge ? "ew-resize" : h ? "grab" : sib && (sib.note || tool !== "draw") ? "pointer" : tool === "draw" ? "crosshair" : "default");
  };

  const onWheel = (e: React.WheelEvent) => {
    const [x] = local(e);
    if (e.ctrlKey) {
      const b = x2b(x);
      const np = Math.max(8, Math.min(600, ppb * Math.pow(1.0015, -e.deltaY)));
      setPpb(np); setScrollX(clampX(b - x / np));
    } else if (e.altKey) {
      setRowH((r) => Math.max(5, Math.min(32, r - Math.sign(e.deltaY))));
    } else if (e.shiftKey || Math.abs(e.deltaX) > Math.abs(e.deltaY)) {
      setScrollX((s) => clampX(s + (e.deltaX || e.deltaY) / ppb));
    } else {
      const h = gridRef.current?.clientHeight ?? 300;
      setScrollY((s) => Math.max(0, Math.min(rows.length * rowH - h, s + e.deltaY)));
    }
  };

  /** The one selected note and its snapshot index (per-note expression needs exactly one). */
  function soleSelected(): { note: Note; index: number } | null {
    const sel = v.current.selected;
    if (sel.size !== 1) return null;
    const index = notes.findIndex((n) => sel.has(key(n)));
    return index >= 0 ? { note: notes[index], index } : null;
  }
  const onCcDown = (e: React.PointerEvent, r: DOMRect) => {
    const mode = laneMode as "cc" | "expr";
    const lane = ccLane, kind = exprKind;
    const sole = mode === "expr" ? soleSelected() : null;
    if (mode === "expr" && !sole) { useStore.getState().toast("先在上面选中一个音符"); return; }
    const [lo, hi] = mode === "cc" ? laneRange(lane) : EXPR_KINDS.find((k) => k.id === kind)!.range;
    const offset = sole?.note.startBeat ?? 0;
    const span = sole ? sole.note.lengthBeats : clip.lengthBeats;
    const existing: MidiPoint[] = [...((mode === "cc" ? clip.controllers?.[lane as keyof typeof clip.controllers] : sole?.note.expression?.[kind]) ?? [])];
    const valueAt = (cy: number) => {
      const t = Math.max(0, Math.min(1, 1 - (cy - r.top - 4) / (r.height - 8)));
      const raw = lo + t * (hi - lo);
      return mode === "cc" && lane !== "pitchbend" || (mode === "expr" && kind !== "pitchbend") ? Math.round(raw) : Math.round(raw * 100) / 100;
    };
    const beatAt = (cx: number, free: boolean) => {
      const b = x2b(cx - r.left) - offset;
      const g = free ? 0 : Math.min(0.0625, grid || 0.0625);
      return Math.max(0, Math.min(span, g ? Math.round(b / g) * g : b));
    };
    const save = (points: MidiPoint[]) => {
      ccDraft.current = points;
      const done = mode === "cc"
        ? (points.length ? cmd("midi.cc_set", { clipId: clip.id, lane, points }) : cmd("midi.cc_clear", { clipId: clip.id, lane }))
        : cmd("midi.note_expression_set", { clipId: clip.id, noteIndex: sole!.index, kind, points });
      void done.finally(() => { ccDraft.current = null; });
    };
    if (e.altKey) {
      const x = e.clientX - r.left;
      const near = existing.findIndex((p) => Math.abs(b2x(p.beat + offset) - x) < 6);
      if (near >= 0) save(existing.filter((_, i) => i !== near));
      return;
    }
    // Pencil: the drag writes a point per grid step and replaces what was there in the dragged span.
    const drawn = new Map<number, number>();
    const put = (cx: number, cy: number, free: boolean) => drawn.set(beatAt(cx, free), valueAt(cy));
    put(e.clientX, e.clientY, e.shiftKey);
    const merged = () => {
      const keys = [...drawn.keys()];
      const a = Math.min(...keys), b = Math.max(...keys);
      const kept = existing.filter((p) => p.beat < a - 1e-9 || p.beat > b + 1e-9);
      return [...kept, ...[...drawn].map(([beat, value]) => ({ beat, value }))].sort((x, y) => x.beat - y.beat);
    };
    ccDraft.current = merged();
    dragPointer(e, (_dx, _dy, ev) => { put(ev.clientX, ev.clientY, ev.shiftKey); ccDraft.current = merged(); }, () => save(merged()), () => { ccDraft.current = null; });
  };

  const onVelDown = (e: React.PointerEvent) => {
    if (e.button !== 0) return;
    const el = e.currentTarget as HTMLElement;
    const r = el.getBoundingClientRect();
    if (laneMode === "cc" || laneMode === "expr") { onCcDown(e, r); return; }
    // Alt-drag in the velocity view edits the range, like Ableton's Cmd-drag.
    const mode = e.altKey && laneMode === "velocity" ? "range" : laneMode;
    const apply = (cx: number, cy: number) => {
      const b = x2b(cx - r.left);
      const level = Math.max(0, Math.min(1, 1 - (cy - r.top - 4) / (r.height - 8)));
      const vel = Math.round(Math.max(1, Math.min(127, level * 127)));
      const sel = v.current.selected;
      const tol = 6 / v.current.ppb;
      let target = v.current.notes.filter((n) => Math.abs(n.startBeat - b) < tol);
      if (sel.size && target.some((n) => sel.has(key(n)))) target = v.current.notes.filter((n) => sel.has(key(n)));
      return { target: new Set(target.map(key)), vel, chance: Math.round(level * 100) / 100 };
    };
    const change = (n: Note): Note => {
      if (mode === "chance") return withChance(n, last.chance);
      if (mode === "range") return withRange(n, last.vel - n.velocity);
      return { ...n, velocity: last.vel };
    };
    let last = apply(e.clientX, e.clientY);
    const working = () => v.current.notes.map((n) => (last.target.has(key(n)) ? change(n) : n));
    v.current.notes = working();
    dragPointer(e, (_dx, _dy, ev) => { last = apply(ev.clientX, ev.clientY); v.current.notes = working(); }, () => {
      if (last.target.size) commit(working());
    });
  };

  // keyboard
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const state = useStore.getState();
      if (state.songMapView || state.grooveView || state.midiToolsView || (e.target as HTMLElement).closest("input, select, .articulation-dialog, .roll-articulation")) return;
      if (e.ctrlKey && e.altKey) {
        const k = e.key.toLowerCase();
        const pages: Record<string, string> = { q: "quantize", k: "scale", h: "humanize", l: "legato", v: "velocity", u: "strum", a: "arp", x: "split" };
        if (k === "e" && !linked) {
          e.preventDefault(); e.stopImmediatePropagation();
          openLogicalEditor(clip.id, openedClipIds.length ? openedClipIds : [clip.id], selectedIndices());
          return;
        }
        if (pages[k] || ["r", "f", "n", "g", "j"].includes(k)) {
          e.preventDefault(); e.stopImmediatePropagation();
          if (pages[k]) openMidiTools(clip.id, pages[k], selectedIndices());
          if (k === "r") void applyMidiTool("midi.restore_timing", { clipId: clip.id, ...(selectedIndices().length ? { noteIndices: selectedIndices() } : {}) });
          if (k === "f" || k === "n") void cmd("project.key", { ...(clip.scale && !clip.scale.inherited ? { clipId: clip.id } : {}), [k === "f" ? "fold" : "snap"]: !(k === "f" ? scale.fold : scale.snap) });
          if (k === "g") openMidiTools(clip.id, "scale");
          if (k === "j" && openedClipIds.length > 1) void cmd<{clipId: string}>("clip.merge", { clipIds: openedClipIds }).then(result => { if (result) state.selectClips([result.clipId], result.clipId); });
          return;
        }
      }
      const sel = v.current.selected;
      const ns = v.current.notes;
      const selNotes = ns.filter((n) => sel.has(key(n)));
      // Ctrl+C / X / V act on notes once the last click was in the roll; otherwise the arrangement takes them.
      const mod = e.ctrlKey || e.metaKey, ck = e.key.toLowerCase();
      if (mod && !e.altKey && pianoRollFocused() && ((ck === "c" || ck === "x") && !e.shiftKey && selNotes.length || ck === "v" && noteClipboard())) {
        e.preventDefault(); e.stopImmediatePropagation();
        if (ck === "v") pasteHere();
        else copySelection(ck === "x");
        return;
      }
      if ((e.key === "Delete" || e.key === "Backspace") && selNotes.length) {
        e.preventDefault(); e.stopImmediatePropagation();
        commit(ns.filter((n) => !sel.has(key(n))), []);
      } else if (e.ctrlKey && e.key.toLowerCase() === "a") {
        e.preventDefault(); e.stopImmediatePropagation();
        setSelected(new Set(ns.map(key)));
      } else if (e.ctrlKey && e.key.toLowerCase() === "d" && selNotes.length) {
        e.preventDefault(); e.stopImmediatePropagation();
        const s0 = Math.min(...selNotes.map((n) => n.startBeat)), s1 = Math.max(...selNotes.map((n) => n.startBeat + n.lengthBeats));
        const unit = v.current.grid === 4 ? beatsPerBar(session, clip.startBeat + s0) : v.current.grid;
        const span = snapTo(s1 - s0, unit) || unit;
        const copies = selNotes.map((n) => ({ ...n, startBeat: n.startBeat + span }));
        commit([...ns, ...copies], copies);
      } else if (["ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight"].includes(e.key) && selNotes.length) {
        e.preventDefault(); e.stopImmediatePropagation();
        const dp = e.key === "ArrowUp" ? (e.shiftKey ? 12 : 1) : e.key === "ArrowDown" ? (e.shiftKey ? -12 : -1) : 0;
        const anchor = clip.startBeat + Math.min(...selNotes.map((n) => n.startBeat));
        const bar = barAt(anchor, session);
        const db = e.key === "ArrowRight" ? (v.current.grid === 4 ? bar.end - bar.start : v.current.grid)
          : e.key === "ArrowLeft" ? (v.current.grid === 4 ? barAt(bar.start - 1e-6, session).start - bar.start : -v.current.grid) : 0;
        const moved = selNotes.map((n) => ({ ...n, pitch: movePitch(n.pitch, dp, scale), startBeat: Math.max(0, n.startBeat + db) }));
        commit([...ns.filter((n) => !sel.has(key(n))), ...moved], moved);
      } else if (e.key.toLowerCase() === "q" && !e.ctrlKey) {
        e.preventDefault(); e.stopImmediatePropagation();
        quantize();
      }
    };
    window.addEventListener("keydown", onKey, true);
    return () => window.removeEventListener("keydown", onKey, true);
  });

  const quantize = () => {
    const indices = selectedIndices();
    void applyMidiTool("midi.quantize", { clipId: clip.id, grid: v.current.grid, ...(v.current.grid === 4 ? { gridType: "bar" } : {}), ...(indices.length ? { noteIndices: indices } : {}) });
  };
  const selectedIndices = () => v.current.notes.flatMap((n, i) => v.current.selected.has(key(n)) ? [i] : []);

  // clipboard: copies keep timing relative to the selection start floored to the grid; pastes go to the playhead
  // inside this clip (or the clicked beat from the menu, or the clip start), growing the clip to a bar end if needed
  const clipUnit = () => v.current.grid === 4 ? beatsPerBar(session, clip.startBeat) : v.current.grid;
  const copySelection = (cut: boolean) => {
    const chosen = v.current.notes.filter((n) => v.current.selected.has(key(n)));
    if (!chosen.length) return;
    copyNotes(notesToClipboard(chosen, copyOrigin(chosen, clipUnit()), clipUnit(), clip.id), cut);
    if (cut) commit(v.current.notes.filter((n) => !v.current.selected.has(key(n))), []);
  };
  const pasteHere = (beat?: number) => {
    const board = noteClipboard();
    if (!board) return;
    if (linked) return void commit(v.current.notes);
    if (scene) {
      const head = playhead();
      const at = beat ?? (head >= 0 && head < clip.lengthBeats ? localSnap(head, grid) : 0);
      const placed = placeNotes(v.current.notes, board, at);
      return void commit(placed.notes, placed.pasted);
    }
    void pasteNotes({ into: clip, ...(beat !== undefined ? { trackId: track.id, beat: clip.startBeat + beat } : {}) });
  };
  const clipboardItems = (beat?: number): MenuItem[] => {
    const board = noteClipboard();
    const count = v.current.selected.size;
    return [
      { label: count ? `复制 ${count} 个音符` : "复制", kbd: "Ctrl+C", disabled: !count, action: () => copySelection(false) },
      { label: count ? `剪切 ${count} 个音符` : "剪切", kbd: "Ctrl+X", disabled: !count || linked, action: () => copySelection(true) },
      { label: board ? `粘贴 ${board.notes.length} 个音符${beat !== undefined ? "到这里" : ""}` : "粘贴", kbd: beat !== undefined ? undefined : "Ctrl+V",
        disabled: !board || linked, note: board ? undefined : "先在任意 MIDI 片段里复制音符", action: () => pasteHere(beat) },
      { sep: true },
    ];
  };
  useEffect(() => {
    const keys = takePendingSelection(clip.id, notes);
    if (keys) setSelected(keys);
  }, [clip.id, notes]);

  const grooveMenu = (e: React.MouseEvent) => {
    const indices = notes.flatMap((note, i) => selected.has(key(note)) ? [i] : []);
    const target = { clipId: clip.id, ...(indices.length ? { noteIndices: indices } : {}) };
    const rect = e.currentTarget.getBoundingClientRect();
    openMenu({ clientX: rect.left, clientY: rect.bottom }, [
      { header: indices.length ? `所选 ${indices.length} 个音符` : "片段内全部音符" },
      { label: "提取律动…", action: () => openGroove({ mode: "capture", source: target }) },
      { label: "应用律动…", disabled: linked, action: () => openGroove({ mode: "apply", targets: [target] }) },
    ]);
  };

  const randomized = notes.some((n) => (n.chance ?? 1) < 1 || (n.velocityRange ?? 0) !== 0);
  const ccMenu = (e: { clientX: number; clientY: number; preventDefault?: () => void }) => openMenu(e, [
    { header: "控制器" },
    ...CC_LANES.map((l) => ({ label: l.label, note: l.lane.startsWith("cc") ? l.lane.toUpperCase() : undefined, checked: laneMode === "cc" && ccLane === l.lane,
      color: clip.controllers?.[l.lane as keyof typeof clip.controllers]?.length ? color : undefined,
      action: () => { setCcLane(l.lane); setLaneMode("cc"); } })),
    ...Object.keys(clip.controllers ?? {}).filter((l) => !CC_LANES.some((c) => c.lane === l)).map((l) => ({ label: ccLabel(l), checked: ccLane === l, color, action: () => { setCcLane(l); setLaneMode("cc"); } })),
    { sep: true },
    { label: "其他 CC 编号…", action: () => {
      const n = Number(window.prompt("CC 编号（0–127）", "74"));
      if (Number.isInteger(n) && n >= 0 && n <= 127) { setCcLane(`cc${n}`); setLaneMode("cc"); }
    } },
    ...(laneMode === "cc" && clip.controllers?.[ccLane as keyof typeof clip.controllers]?.length
      ? [{ sep: true } as MenuItem, { label: `清除「${ccLabel(ccLane)}」`, danger: true, action: () => void cmd("midi.cc_clear", { clipId: clip.id, lane: ccLane }) }] : []),
  ]);
  const exprMenu = (e: { clientX: number; clientY: number; preventDefault?: () => void }) => openMenu(e, [
    { header: "逐音表情（MPE）" },
    ...EXPR_KINDS.map((k) => ({ label: k.label, note: k.note, checked: laneMode === "expr" && exprKind === k.id, action: () => { setExprKind(k.id); setLaneMode("expr"); } })),
    { sep: true },
    { label: track.mpe?.enabled ? "这条轨道已启用 MPE · 关闭" : "在这条轨道启用 MPE", note: "每个音符走独立通道（2–16），需要支持 MPE 的音源",
      action: () => void cmd("track.mpe", { trackId: track.id, enabled: !track.mpe?.enabled }) },
  ]);
  const velMenu = (e: React.MouseEvent) => {
    e.preventDefault();
    if (laneMode === "cc") { ccMenu(e); return; }
    if (laneMode === "expr") { exprMenu(e); return; }
    const sel = v.current.selected;
    const scope = sel.size ? `所选 ${sel.size} 个音符` : "全部音符";
    const each = (fn: (n: Note) => Note) => () => commit(notes.map((n) => (!sel.size || sel.has(key(n)) ? fn(n) : n)));
    const reroll: MenuItem[] = [{ sep: true }, {
      label: "重新抽取随机结果", note: "种子 " + (clip.seed ?? 0), disabled: linked || !randomized,
      action: () => void cmd("midi.note_chance_set", { clipId: clip.id, reroll: true }),
    }];
    if (laneMode === "chance") return openMenu(e, [{ header: "几率 · " + scope },
      ...[100, 90, 75, 50, 25].map((pct) => ({ label: `设为 ${pct}%`, action: each((n) => withChance(n, pct / 100)) })), ...reroll]);
    if (laneMode === "range") return openMenu(e, [{ header: "随机范围 · " + scope },
      ...[0, -10, -20, -40, 20].map((range) => ({ label: range === 0 ? "不随机" : `${range > 0 ? "+" : ""}${range}`,
        note: range < 0 ? "更轻" : range > 0 ? "更响" : undefined, action: each((n) => withRange(n, range)) })), ...reroll]);
    return openMenu(e, [{ header: "力度 · " + scope },
      ...[127, 110, 100, 80, 64, 40].map((vel) => ({ label: `设为 ${vel}`, action: each((n) => ({ ...n, velocity: vel })) })), ...reroll]);
  };

  const hz = Math.log(ppb / 8) / Math.log(600 / 8);
  const bar = toolbar && createPortal(
    <>
      {scene && <button className="btn small" onClick={() => useStore.setState({ dock: "scenes" })}>返回场景</button>}
      <span className="clip-tag"><i style={{ background: color }} />{track.name} · {clip.name}</span>
      <MidiToolsButton clip={clip} noteIndices={selectedIndices()} />
      {!scene && <button className="btn small" disabled={linked} onClick={() => openLogicalEditor(clip.id, openedClipIds.length ? openedClipIds : [clip.id], selectedIndices())}
        title="逻辑编辑器：按条件查找音符并批量修改 (Ctrl+Alt+E)">逻辑</button>}
      {!scene && <button className="btn small" onClick={() => openMidiTools(clip.id, "scale")} title="选择只读参考轨道 (Ctrl+Alt+G)">参考 {references.length}</button>}
      {openedClipIds.length > 1 && <Select className="input" aria-label="当前可编辑片段" value={clip.id} onChange={e => {
        const owner = session?.tracks.find(t => t.clips.some(c => c.id === e.target.value));
        useStore.setState({ editClipId: e.target.value, selectedTrackId: owner?.id ?? track.id });
      }}>{session?.tracks.flatMap(t => t.clips.filter(c => c.type === "midi" && (openedClipIds.includes(c.id) || c.id === clip.id)).map(c => <option key={c.id} value={c.id}>{t.name} · {c.name}</option>))}</Select>}
      {!scene && track.clips.some((c) => c.type === "midi" && c.id !== clip.id) && <button className={"btn small" + (showSiblings ? " on" : "")}
        aria-pressed={showSiblings} title="同时显示这条轨上的其他 MIDI 片段；点它们的音符或区域就切换过去编辑（类似 Cubase）"
        onClick={() => { const next = !showSiblings; setShowSiblings(next); try { localStorage.setItem(SIBLINGS_KEY, next ? "1" : "0"); } catch { /* storage unavailable */ } }}>
        同轨片段</button>}
      <span className="label">{notes.length} 音符</span>
      {clip.patternId && <button className="btn on small" onClick={() => openPattern(clip.patternId)}
        title="这是跨轨 Pattern 的一处放置：在这里改音符，所有放置处一起变">
        Pattern · 同步 {session?.patterns?.find((p) => p.id === clip.patternId)?.instanceCount ?? 1} 处</button>}
      {clip.player ? <>
        <button className="btn on small" onClick={() => useStore.getState().set({ dock: "players" })}>演奏员</button>
        <button className="btn small" onClick={() => cmd("players.convert", { clipId: clip.id })}>转为 MIDI</button>
      </> : clip.drumPatternId ? <>
        <button className="btn on small" onClick={() => openDrums(track.id, clip, scene)} title="编辑这段引用的共享节奏">节奏引用</button>
        <button className="btn small" onClick={() => cmd("drum.pattern_detach", { clipId: clip.id })} title="保留音符，改为普通 MIDI">解除</button>
      </> : linked ? <>
        <button className="btn on small" onClick={() => openHarmony({ tab: "parts", clipId: clip.id })} title="编辑联动声部设置">和弦联动</button>
        <button className="btn small" onClick={() => cmd("harmony.detach", { clipId: clip.id })} title="保留当前音符并解除联动">解除</button>
      </> : <Select className="input roll-stamp" aria-label="和弦印章" title="选好类型后点击空白钢琴卷帘印入和弦" value={stamp}
        onChange={(e) => setStamp(e.target.value)}>
        <option value="off">印章关闭</option>
        {!scene && <option value="track">印和弦轨</option>}
        <option value="major">印大三</option><option value="minor">印小三</option><option value="dominant7">印属七</option>
        <option value="major7">印大七</option><option value="minor7">印小七</option><option value="sus4">印挂四</option>
      </Select>}
      {guideAvailable && <button className={"btn small" + (harmonyGuide ? " on" : "")} aria-pressed={harmonyGuide}
        onClick={() => useStore.setState({ harmonyGuide: !harmonyGuide })} title="按编曲位置高亮调内音与当前和弦音">和弦高亮</button>}
      <div style={{ flex: 1 }} />
      <span className="label roll-tool-hint">{tool === "draw" ? "画笔：点击画音符，拖动定长度，右键删除" : tool === "erase" ? "橡皮：点击或划过删除音符" : "选择：框选，拖动移动，双击添加"}</span>
      <MidiScaleControls clip={clip} />
      <button className="btn small" disabled={linked} onClick={quantize} title="把所选音符（未选则全部）量化到当前网格 (Q)">量化</button>
      <label className="zoom" title="水平缩放 (Ctrl+滚轮)"><I.ZoomH size={14} />
        <input type="range" min={0} max={1} step={0.001} value={hz} onChange={(e) => setPpb(8 * Math.pow(600 / 8, parseFloat(e.target.value)))} /></label>
      <label className="zoom" title="垂直缩放 (Alt+滚轮)"><I.ZoomV size={14} />
        <input type="range" min={5} max={32} step={1} value={rowH} onChange={(e) => setRowH(parseInt(e.target.value))} /></label>
    </>,
    toolbar,
  );

  return (
    <div className="roll">
      {bar}
      <div className="roll-ruler">
        <div className="pad">
          <button className="btn flat small" disabled={!notes.length} onClick={grooveMenu} title="提取或应用所选音符的律动">律动</button>
          <button className={"btn flat small" + (articulationsOpen ? " on" : "")} aria-pressed={articulationsOpen}
            title="编辑随片段播放的奏法" onClick={() => showArticulations(!articulationsOpen)}>奏法</button>
        </div>
        <div className="area" onPointerDown={onRulerDown} onWheel={onWheel}><canvas ref={rulerCanvas} /></div>
      </div>
      {articulationsOpen && <ArticulationLane track={track} clip={clip} ppb={ppb} scrollX={scrollX} onWheel={onWheel}
        snap={(beat) => Math.max(0, localSnap(beat, grid, true))} />}
      <div className="roll-main">
        <div className="roll-keys" onWheel={onWheel} onPointerDown={onKeysDown} style={{ cursor: "pointer" }}
          title="点击或划过琴键试听（越靠右越响）· Ctrl+点击选中这个音高的所有音符"><canvas ref={keysCanvas} /></div>
        <div className="roll-grid" ref={gridRef} style={{ cursor: hover }}
          onPointerDown={onPointerDown} onDoubleClick={onDoubleClick} onMouseMove={onMouseMove}
          onMouseDown={(e) => { if (e.button === 1) e.preventDefault(); }}
          onContextMenu={(e) => e.preventDefault()} onWheel={onWheel} title="中键拖动平移 · Ctrl+滚轮水平缩放 · Alt+滚轮垂直缩放">
          <canvas ref={gridCanvas} />
        </div>
      </div>
      <div className="roll-vel">
        <div className="lbl roll-lanes" role="tablist" aria-label="音符参数" onContextMenu={velMenu}>
          {LANES.map((lane) => <button type="button" key={lane.mode} role="tab" aria-selected={laneMode === lane.mode}
            title={lane.title} onClick={() => setLaneMode(lane.mode)}>{lane.label}</button>)}
          <button type="button" role="tab" aria-selected={laneMode === "expr"} title="逐音表情：选中一个音符，画它自己的弯音、压力或音色（MPE）"
            onClick={(e) => { const r = (e.currentTarget as HTMLElement).getBoundingClientRect(); exprMenu({ clientX: r.left, clientY: r.bottom + 2 }); }}>
            {laneMode === "expr" ? EXPR_KINDS.find((k) => k.id === exprKind)!.short : "逐音"}{track.mpe?.enabled ? " MPE" : ""}</button>
          <button type="button" className="wide" role="tab" aria-selected={laneMode === "cc"} title="控制器：调制轮、表情、延音踏板、弯音、触后、任意 CC（点击选择）"
            onClick={(e) => { const r = (e.currentTarget as HTMLElement).getBoundingClientRect(); ccMenu({ clientX: r.left, clientY: r.bottom + 2 }); }}>
            {laneMode === "cc" ? ccLabel(ccLane) : "控制器"}{Object.keys(clip.controllers ?? {}).length ? " •" : ""}</button>
        </div>
        <div className="area" onPointerDown={onVelDown} onWheel={onWheel} onContextMenu={velMenu}><canvas ref={velCanvas} /></div>
      </div>
    </div>
  );
});

type LaneMode = "velocity" | "range" | "chance" | "cc" | "expr";
const LANES: { mode: LaneMode; label: string; title: string }[] = [
  { mode: "velocity", label: "力度", title: "拖动设置力度 · Alt+拖动设置随机范围 · 右键批量设置" },
  { mode: "range", label: "随机", title: "力度随机范围：每次播放在原力度和这里之间随机取值（拖向上或向下）" },
  { mode: "chance", label: "几率", title: "音符几率：每次播放按这个几率决定是否发声，100% 总是发声" },
];
// Default values are left out so untouched notes stay byte-identical to old projects.
function withChance(n: Note, chance: number): Note {
  const { chance: _old, ...rest } = n;
  const value = Math.max(0, Math.min(1, Math.round(chance * 100) / 100));
  return value >= 1 ? rest : { ...rest, chance: value };
}
function withRange(n: Note, range: number): Note {
  const { velocityRange: _old, ...rest } = n;
  const value = Math.max(-127, Math.min(127, Math.round(range)));
  return Math.abs(value) < 2 ? rest : { ...rest, velocityRange: value };
}

function preview_apply(ns: Note[], sel: Set<string>, g: Extract<Gesture, { kind: "resize" }>): Note[] {
  return ns.map((n) => {
    if (!sel.has(key(n))) return n;
    if (g.side === "r") return { ...n, lengthBeats: Math.max(0.03125, n.lengthBeats + g.dBeat) };
    const start = Math.max(0, Math.min(n.startBeat + n.lengthBeats - 0.03125, n.startBeat + g.dBeat));
    return { ...n, startBeat: start, lengthBeats: n.startBeat + n.lengthBeats - start };
  });
}
