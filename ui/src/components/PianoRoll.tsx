import { memo, useEffect, useMemo, useRef, useState } from "react";
import { createPortal } from "react-dom";
import type { Clip, Note, Track } from "../bridge/types";
import { dragPointer, roundRect, useCanvas } from "../lib/canvas";
import { barAt, barsBetween, beatsPerBar, hexToRgba, isBlackKey, mix, noteName, snapBeat, snapFloor, snapTo } from "../lib/music";
import { rgba } from "../lib/color";
import { T } from "../lib/theme";

export const SCALES: Record<string, [string, number[]]> = {
  off: ["无音阶", []],
  major: ["大调", [0, 2, 4, 5, 7, 9, 11]],
  minor: ["自然小调", [0, 2, 3, 5, 7, 8, 10]],
  dorian: ["多利亚", [0, 2, 3, 5, 7, 9, 10]],
  mixolydian: ["混合利底亚", [0, 2, 4, 5, 7, 9, 10]],
  harmonic: ["和声小调", [0, 2, 3, 5, 7, 8, 11]],
  pentaMajor: ["大调五声", [0, 2, 4, 7, 9]],
  pentaMinor: ["小调五声", [0, 3, 5, 7, 10]],
  blues: ["布鲁斯", [0, 3, 5, 6, 7, 10]],
};
const ROOTS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
import { backend, cmd, findSceneCell, openDrums, transportRef, useStore } from "../store";
import * as I from "./Icons";
import { openMenu } from "./Menu";
import { openHarmony } from "./Harmony";
import { openGroove } from "./Groove";
import { ArticulationLane } from "./Articulations";

const key = (n: Note) => `${n.pitch}@${n.startBeat.toFixed(4)}`;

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
  const signatures = useStore((s) => s.session?.timeSignatureMap);
  const harmonyMap = useStore((s) => s.session?.harmony);
  const session = useMemo(() => useStore.getState().session, [signatures, harmonyMap]);
  const playhead = () => scene
    ? transportRef.current.scenePlayback?.cells[clip.id]?.phaseBeat ?? -1
    : transportRef.current.positionBeats - clip.startBeat;
  const snap = useStore((s) => s.snap);
  const grid = snap || 0.0625;
  const globalTool = useStore((s) => s.tool);
  const tool: "draw" | "select" | "erase" = globalTool === "draw" ? "draw" : globalTool === "erase" ? "erase" : "select";
  const [ppb, setPpb] = useState(() => Math.max(40, Math.min(160, 900 / Math.max(4, clip.lengthBeats))));
  const [rowH, setRowH] = useState(14);
  const [scrollX, setScrollX] = useState(0);
  const [scrollY, setScrollY] = useState(() => {
    const ps = clip.notes?.map((n) => n.pitch) ?? [];
    const center = ps.length ? (Math.max(...ps) + Math.min(...ps)) / 2 : 62;
    return Math.max(0, (127 - center) * 14 - 120);
  });
  const [selected, setSelected] = useState<Set<string>>(new Set());
  const [lastLen, setLastLen] = useState<number | null>(null);
  const [hover, setHover] = useState("default");
  const [articulationsOpen, showArticulations] = useState(!!clip.articulations);
  const gesture = useRef<Gesture>(null);
  const gridRef = useRef<HTMLDivElement>(null);
  const notes = clip.notes ?? [];
  const linked = !!clip.harmonyPart || !!clip.drumPatternId;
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
  const y2p = (y: number) => 127 - Math.floor((y + v.current.scrollY) / v.current.rowH);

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
  const p2y = (p: number) => (127 - p) * v.current.rowH - v.current.scrollY;
  const localSnap = (beat: number, step: number, floor = false) => step === 4
    ? Math.max(0, snapBeat(clip.startBeat + beat, step, session, floor) - clip.startBeat)
    : (floor ? snapFloor(beat, step) : snapTo(beat, step));
  const noteLength = (beat: number) => grid === 4 ? barAt(clip.startBeat + beat, session).end - clip.startBeat - beat : grid;

  const commit = async (next: Note[], select?: Note[]) => {
    if (linked) return useStore.getState().toast("先解除和弦联动，再编辑音符");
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
      if (g.kind === "move") return { ...n, startBeat: n.startBeat + g.dBeat, pitch: n.pitch + g.dPitch };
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
      if (n.pitch === p && b >= n.startBeat && b <= n.startBeat + n.lengthBeats) {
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
    const sc = useStore.getState().scale;
    const guided = guideAvailable && useStore.getState().harmonyGuide;
    const spans = guided ? guide.filter((span) => span.end > sx && span.start < sx + w / p) : [];
    const steps = guided ? [] : SCALES[sc.mode]?.[1] ?? [];
    for (let pitch = 127; pitch >= 0; pitch--) {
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
    // beyond clip end
    const endX = b2x(clip.lengthBeats);
    if (endX < w) { ctx.fillStyle = rgba(T.laneEnd, 0.75); ctx.fillRect(Math.max(0, endX), 0, w, h); }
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
    const drawNote = (n: Note, isSel: boolean, ghost: boolean) => {
      const x = Math.round(b2x(n.startBeat)) + 0.5, y = Math.round(p2y(n.pitch)) + 0.5, nw = Math.max(3, Math.round(n.lengthBeats * p) - 1);
      if (x > w || x + nw < 0 || y > h || y + rh < 0) return;
      const base = isSel ? T.accent : color;
      const vel = n.velocity / 127;
      roundRect(ctx, x, y + 0.5, nw, rh - 2, 2);
      if (ghost) { ctx.fillStyle = hexToRgba(color, 0.25); ctx.fill(); return; }
      const grad = ctx.createLinearGradient(0, y, 0, y + rh);
      grad.addColorStop(0, mix(base, "#ffffff", 0.18));
      grad.addColorStop(1, mix(base, "#000000", 0.12 + 0.2 * (1 - vel)));
      ctx.fillStyle = grad;
      ctx.fill();
      ctx.strokeStyle = isSel ? T.text : "rgba(0,0,0,.55)";
      ctx.lineWidth = 1;
      ctx.stroke();
      if (nw > 24 && rh >= 11) {
        ctx.fillStyle = "rgba(10,11,12,.85)";
        ctx.font = "600 9.5px 'Segoe UI', sans-serif";
        ctx.textBaseline = "middle";
        ctx.fillText(noteName(n.pitch), x + 4, y + rh / 2, nw - 6);
      }
    };
    ghosts.forEach((n) => drawNote(n, false, true));
    list.forEach((n, i) => drawNote(n, sel.has(i), false));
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
    if (pos >= 0 && pos <= clip.lengthBeats) {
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
    for (let pitch = 127; pitch >= 0; pitch--) {
      if (isBlackKey(pitch)) continue;
      const y = p2y(pitch);
      // a white key visually spans half of each neighbouring black key
      const top = isBlackKey(pitch + 1) ? y - rh / 2 : y;
      const bot = isBlackKey(pitch - 1) ? y + rh * 1.5 : y + rh;
      if (bot < 0 || top > h) continue;
      const on = sounding.has(pitch) ? color : active.has(pitch) ? mix(color, "#ffffff", 0.45) : null;
      const g2 = ctx.createLinearGradient(0, 0, w, 0);
      g2.addColorStop(0, on ?? mix(T.keyWhite, "#000000", 0.14)); g2.addColorStop(0.12, on ?? T.keyWhite); g2.addColorStop(1, on ?? mix(T.keyWhite, "#000000", 0.04));
      ctx.fillStyle = g2;
      ctx.fillRect(0, top + 0.5, w - 1, bot - top - 1);
    }
    for (let pitch = 127; pitch >= 0; pitch--) {
      if (!isBlackKey(pitch)) continue;
      const y = p2y(pitch);
      if (y > h || y + rh < 0) continue;
      const on = sounding.has(pitch) ? color : active.has(pitch) ? mix(color, "#000000", 0.2) : null;
      const g3 = ctx.createLinearGradient(0, 0, w * 0.62, 0);
      g3.addColorStop(0, on ?? mix(T.keyBlack, "#000000", 0.4)); g3.addColorStop(0.85, on ?? mix(T.keyBlack, "#ffffff", 0.08)); g3.addColorStop(1, on ?? T.keyBlack);
      ctx.fillStyle = g3;
      ctx.fillRect(0, y, w * 0.62, rh);
    }
    for (let pitch = 127; pitch >= 0; pitch--) {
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
    const endX = b2x(clip.lengthBeats);
    if (endX < w) { ctx.fillStyle = rgba(T.laneEnd, 0.75); ctx.fillRect(Math.max(0, endX), 0, w, h); }
    const pos = playhead();
    if (pos >= 0 && pos <= clip.lengthBeats) {
      const x = Math.round(b2x(pos));
      ctx.fillStyle = T.playhead;
      ctx.beginPath(); ctx.moveTo(x - 5, 0); ctx.lineTo(x + 5, 0); ctx.lineTo(x, 7); ctx.closePath(); ctx.fill();
    }
  });
  const onRulerDown = (e: React.PointerEvent) => {
    if (scene) return;
    const r = (e.currentTarget as HTMLElement).getBoundingClientRect();
    const seek = (cx: number) => cmd("transport.seek", { beat: clip.startBeat + Math.max(0, localSnap(x2b(cx - r.left), v.current.grid)) });
    seek(e.clientX);
    dragPointer(e, (_dx, _dy, ev) => seek(ev.clientX));
  };

  const velCanvas = useCanvas((ctx, w, h) => {
    const { list, sel } = preview();
    ctx.fillStyle = T.lane; ctx.fillRect(0, 0, w, h);
    for (const f of [0.25, 0.5, 0.75]) { ctx.fillStyle = T.gridSub; ctx.fillRect(0, Math.round(h * f), w, 1); }
    list.forEach((n, i) => {
      const x = b2x(n.startBeat);
      if (x < -4 || x > w) return;
      const vh = (n.velocity / 127) * (h - 8);
      ctx.fillStyle = sel.has(i) ? T.accent : color;
      ctx.fillRect(Math.round(x), h - vh, 2, vh);
      ctx.beginPath(); ctx.arc(Math.round(x) + 1, h - vh, 3, 0, Math.PI * 2); ctx.fill();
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
      const dPitch = Math.max(-loP, Math.min(127 - hiP, -Math.round(dy / v.current.rowH)));
      gesture.current = { kind: "move", dBeat, dPitch, copy: ev.altKey };
      audition(anchor.pitch + dPitch, anchor.velocity);
    }, () => {
      audition(null);
      const g = gesture.current;
      gesture.current = null;
      if (!moved || g?.kind !== "move" || (!g.dBeat && !g.dPitch)) return;
      const ns = v.current.notes;
      const movedNotes = ns.filter((n) => sel.has(key(n))).map((n) => ({ ...n, startBeat: n.startBeat + g.dBeat, pitch: n.pitch + g.dPitch }));
      const rest = g.copy ? ns : ns.filter((n) => !sel.has(key(n)));
      commit([...rest, ...movedNotes], movedNotes);
    });
  };

  const startPan = (e: React.PointerEvent) => {
    e.preventDefault();
    const sx0 = v.current.scrollX, sy0 = v.current.scrollY;
    const maxY = () => Math.max(0, 128 * v.current.rowH - (gridRef.current?.clientHeight ?? 300));
    setHover("grabbing");
    dragPointer(e, (dx, dy) => {
      setScrollX(Math.max(0, sx0 - dx / v.current.ppb));
      setScrollY(Math.max(0, Math.min(maxY(), sy0 - dy)));
    }, () => setHover("default"));
  };

  const onPointerDown = (e: React.PointerEvent) => {
    if (e.button === 1 || (e.button === 2 && e.altKey)) return startPan(e);
    const [x, y] = local(e);
    if (linked) return;
    if (e.button === 0 && stamp !== "off") {
      const at = Math.max(0, localSnap(x2b(x), e.shiftKey ? 0 : grid, true));
      const pitch = y2p(y);
      const lengthBeats = Math.min(noteLength(at), clip.lengthBeats - at);
      if (pitch >= 0 && pitch <= 127 && lengthBeats >= 0.001) void cmd("harmony.stamp", {
        clipId: clip.id, pitch, startBeat: at, lengthBeats, ...(stamp === "track" ? {} : { quality: stamp }),
      });
      return;
    }
    const h = hitNote(x, y);
    if (e.button === 2) {
      // FL-style: right click deletes the note under the cursor.
      if (h) {
        const sel = v.current.selected.has(key(h.n)) ? v.current.selected : new Set([key(h.n)]);
        commit(notes.filter((n) => !sel.has(key(n))), []);
      }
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
      const pitch = y2p(y);
      const start = localSnap(x2b(x), grid, true);
      if (start >= clip.lengthBeats || pitch < 0 || pitch > 127) return;
      const len = lastLen ?? noteLength(start);
      const note: Note = { pitch, startBeat: start, lengthBeats: Math.min(len, clip.lengthBeats - start), velocity: 100 };
      gesture.current = { kind: "draw", note };
      audition(pitch, note.velocity);
      dragPointer(e, (dx, dy, ev) => {
        // drag right to set length, drag vertically before horizontal to change pitch
        const g = ev.shiftKey ? 0.0625 : grid;
        const end = Math.max(start + (g === 4 ? 0.0625 : g), localSnap(start + (x + dx - b2x(start)) / v.current.ppb, g));
        const lenNow = Math.abs(dx) > 4 ? end - start : note.lengthBeats;
        gesture.current = { kind: "draw", note: { ...note, pitch: Math.max(0, Math.min(127, y2p(y + dy))), lengthBeats: Math.min(lenNow, clip.lengthBeats - start) } };
        audition(Math.max(0, Math.min(127, y2p(y + dy))), note.velocity);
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
    if (start >= clip.lengthBeats) return;
    const n: Note = { pitch: y2p(y), startBeat: start, lengthBeats: Math.min(lastLen ?? noteLength(start), clip.lengthBeats - start), velocity: 100 };
    commit([...notes, n], [n]);
  };

  const onMouseMove = (e: React.MouseEvent) => {
    if (gesture.current) return;
    const [x, y] = local(e);
    const h = hitNote(x, y);
    setHover(h?.edge ? "ew-resize" : h ? "grab" : tool === "draw" ? "crosshair" : "default");
  };

  const onWheel = (e: React.WheelEvent) => {
    const [x] = local(e);
    if (e.ctrlKey) {
      const b = x2b(x);
      const np = Math.max(8, Math.min(600, ppb * Math.pow(1.0015, -e.deltaY)));
      setPpb(np); setScrollX(Math.max(0, b - x / np));
    } else if (e.altKey) {
      setRowH((r) => Math.max(5, Math.min(32, r - Math.sign(e.deltaY))));
    } else if (e.shiftKey || Math.abs(e.deltaX) > Math.abs(e.deltaY)) {
      setScrollX((s) => Math.max(0, s + (e.deltaX || e.deltaY) / ppb));
    } else {
      const h = gridRef.current?.clientHeight ?? 300;
      setScrollY((s) => Math.max(0, Math.min(128 * rowH - h, s + e.deltaY)));
    }
  };

  const onVelDown = (e: React.PointerEvent) => {
    const el = e.currentTarget as HTMLElement;
    const r = el.getBoundingClientRect();
    const apply = (cx: number, cy: number) => {
      const b = x2b(cx - r.left);
      const vel = Math.round(Math.max(1, Math.min(127, (1 - (cy - r.top - 4) / (r.height - 8)) * 127)));
      const sel = v.current.selected;
      const tol = 6 / v.current.ppb;
      let target = v.current.notes.filter((n) => Math.abs(n.startBeat - b) < tol);
      if (sel.size && target.some((n) => sel.has(key(n)))) target = v.current.notes.filter((n) => sel.has(key(n)));
      return { target: new Set(target.map(key)), vel };
    };
    let last = apply(e.clientX, e.clientY);
    const working = () => v.current.notes.map((n) => (last.target.has(key(n)) ? { ...n, velocity: last.vel } : n));
    v.current.notes = working();
    dragPointer(e, (_dx, _dy, ev) => { last = apply(ev.clientX, ev.clientY); v.current.notes = working(); }, () => {
      if (last.target.size) commit(working());
    });
  };

  // keyboard
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const state = useStore.getState();
      if (state.songMapView || state.grooveView || (e.target as HTMLElement).closest("input, select, .articulation-dialog, .roll-articulation")) return;
      const sel = v.current.selected;
      const ns = v.current.notes;
      const selNotes = ns.filter((n) => sel.has(key(n)));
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
        const moved = selNotes.map((n) => ({ ...n, pitch: n.pitch + dp, startBeat: Math.max(0, n.startBeat + db) }));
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
    const sel = v.current.selected;
    const ns = v.current.notes;
    const g = v.current.grid;
    const target = sel.size ? (n: Note) => sel.has(key(n)) : () => true;
    const out = ns.map((n) => (target(n) ? { ...n, startBeat: localSnap(n.startBeat, g) } : n));
    commit(out, out.filter(target));
  };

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

  const velMenu = (e: React.MouseEvent) => openMenu(e, [
    { header: "力度" },
    ...[127, 110, 100, 80, 64, 40].map((vel) => ({
      label: `全部设为 ${vel}`, action: () => {
        const sel = v.current.selected;
        commit(notes.map((n) => (!sel.size || sel.has(key(n)) ? { ...n, velocity: vel } : n)));
      },
    })),
  ]);

  const scale = useStore((s) => s.scale);
  const setScale = (p: Partial<typeof scale>) => useStore.setState({ scale: { ...scale, ...p }, harmonyGuide: false });
  const hz = Math.log(ppb / 8) / Math.log(600 / 8);
  const bar = toolbar && createPortal(
    <>
      {scene && <button className="btn small" onClick={() => useStore.setState({ dock: "scenes" })}>返回场景</button>}
      <span className="clip-tag"><i style={{ background: color }} />{track.name} · {clip.name}</span>
      <span className="label">{notes.length} 音符</span>
      {clip.drumPatternId ? <>
        <button className="btn on small" onClick={() => openDrums(track.id, clip, scene)} title="编辑这段引用的共享节奏">节奏引用</button>
        <button className="btn small" onClick={() => cmd("drum.pattern_detach", { clipId: clip.id })} title="保留音符，改为普通 MIDI">解除</button>
      </> : linked ? <>
        <button className="btn on small" onClick={() => openHarmony({ tab: "parts", clipId: clip.id })} title="编辑联动声部设置">和弦联动</button>
        <button className="btn small" onClick={() => cmd("harmony.detach", { clipId: clip.id })} title="保留当前音符并解除联动">解除</button>
      </> : <select className="input roll-stamp" aria-label="和弦印章" title="选好类型后点击空白钢琴卷帘印入和弦" value={stamp}
        onChange={(e) => setStamp(e.target.value)}>
        <option value="off">印章关闭</option>
        {!scene && <option value="track">印和弦轨</option>}
        <option value="major">印大三</option><option value="minor">印小三</option><option value="dominant7">印属七</option>
        <option value="major7">印大七</option><option value="minor7">印小七</option><option value="sus4">印挂四</option>
      </select>}
      {guideAvailable && <button className={"btn small" + (harmonyGuide ? " on" : "")} aria-pressed={harmonyGuide}
        onClick={() => useStore.setState({ harmonyGuide: !harmonyGuide })} title="按编曲位置高亮调内音与当前和弦音">和弦高亮</button>}
      <div style={{ flex: 1 }} />
      <span className="label roll-tool-hint">{tool === "draw" ? "画笔：点击画音符，拖动定长度，右键删除" : tool === "erase" ? "橡皮：点击或划过删除音符" : "选择：框选，拖动移动，双击添加"}</span>
      <select className="input" style={{ height: 22, width: 54 }} value={scale.root} title="音阶主音" onChange={(e) => setScale({ root: parseInt(e.target.value) })}>
        {ROOTS.map((r, i) => <option key={r} value={i}>{r}</option>)}
      </select>
      <select className="input" style={{ height: 22, width: 96 }} value={scale.mode} title="音阶高亮：不在音阶内的行会变暗" onChange={(e) => setScale({ mode: e.target.value })}>
        {Object.entries(SCALES).map(([k, [n]]) => <option key={k} value={k}>{n}</option>)}
      </select>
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
        <div className="lbl label" onContextMenu={velMenu} title="右键批量设置">力度</div>
        <div className="area" onPointerDown={onVelDown} onWheel={onWheel} onContextMenu={velMenu}><canvas ref={velCanvas} /></div>
      </div>
    </div>
  );
});

function preview_apply(ns: Note[], sel: Set<string>, g: Extract<Gesture, { kind: "resize" }>): Note[] {
  return ns.map((n) => {
    if (!sel.has(key(n))) return n;
    if (g.side === "r") return { ...n, lengthBeats: Math.max(0.03125, n.lengthBeats + g.dBeat) };
    const start = Math.max(0, Math.min(n.startBeat + n.lengthBeats - 0.03125, n.startBeat + g.dBeat));
    return { ...n, startBeat: start, lengthBeats: n.startBeat + n.lengthBeats - start };
  });
}
