import { memo, useEffect, useMemo, useRef, useState } from "react";
import type { AutomationParam, Clip, FadeCurve, Track, TrackKind } from "../bridge/types";
import { AutomationMode } from "./AutomationMode";
import { visibleFolderTracks, folderDropAction, TRACK_DRAG_TYPE } from "../lib/folders";
import { FolderToggle, folderMenuItems, createFolder } from "./FolderControls";
import { moveTracks, pointerSelect, type TrackDrop } from "../lib/trackDrag";
import { beginWaveformFrame, getWaveform, waveformVersion } from "../lib/arrangerWaveforms";
import { dragPointer, roundRect, useCanvas } from "../lib/canvas";
import { rgba } from "../lib/color";
import { midiThumbnail } from "../lib/midiThumbnail";
import { fadeBoundary, fadeGain, type FadeSide } from "../lib/fades";
import { barAt, barsBetween, isMixTrack, snapBeat, trackColors, trackKindNames } from "../lib/music";
import { T } from "../lib/theme";
import { automaticTrackColors } from "../lib/trackRoles";
import { arrangerApi, backend, cmd, getMeters, openDrums, openPattern, transportRef, useStore, selectionFor, type Snap } from "../store";
import { addPlugin, editorLabel, leafPlugins, openPluginEditor, showDeviceChain, type PluginChoice } from "../plugins";
import { PluginFault, pluginFaultLabel } from "./PluginIsolation";
import { EditableText } from "./Controls";
import * as I from "./Icons";
import { openAddTrack } from "./AddTrack";
import * as batchEdit from "../lib/batchEdit";
import { canPaste, clipboardKind, copySelectedClips, paste, pasteLabel } from "./EditClipboard";
import { inputLevel, liveTake, peakDb, resetInputClip, type LiveTake } from "../lib/liveTake";
import { effectiveGrid, eventBeats, snapMove, snapPoint } from "../lib/snap";
import { askText } from "./ProjectHub";
import { expandGroups, onePerGroup, synthesizeBlocker } from "../lib/patterns";
import { openGroove } from "./Groove";
import { midiToolItems } from "./MidiTools";
import { openMidiRecall } from "./MidiRecall";
import { openTrackVersions } from "./TrackVersions";
import { canBounceTrack, openTrackRender } from "./TrackRender";
import { importTake, openTakes } from "./Takes";
import { openWarp } from "./Warp";
import { openSampleEditor } from "./SampleEditor";
import { openAudioAnalysis } from "./AudioAnalysis";
import { openSmartTempo, SmartTempoClipBeats } from "./SmartTempo";
import { openStemSeparation } from "./StemSeparation";
import { openSongAnalysis } from "./SongAnalysis";
import { openPlayer } from "./AiPlayers";
import { openArrange } from "./ArrangeFromChords";
import { drawPlayerClip, PLAYER_NAMES } from "../lib/aiPlayers";
import { openPitch } from "./PitchEditor";
import { openAra } from "./AraEditor";
import { openMenu, type MenuItem } from "./Menu";
import { MARKER_BAND, SIGNATURE_BAND, TEMPO_BAND, SongMapBands, openSongMap, rulerSongMapItems } from "./SongMap";
import { harmonyBandHeight, openHarmony } from "./Harmony";
import { TrackListHeader, type Band } from "./TrackListHeader";
import { crossfadePair, openCrossfade } from "./Crossfade";
import { openRepeat, openStripSilence } from "./AudioEditDialogs";
import { dropMidiFile } from "./FileExchange";
import { dropSamplerFile, isAudioSampleFile, withUploadedSample } from "../lib/sampleImport";
import { audioProcessItems } from "./AudioProcess";
import { Select } from "./Select";
import { MonitorButton, monitorMenuItems } from "./MonitorButton";
import { dropSample, SAMPLE_DRAG } from "./SampleLibrary";
import { rangeMenuItems } from "./RangeTool";
import { curveValue, dragCurve, segmentValue, type CurveWindow } from "../lib/autoCurve";
import { dbToY, gainAt, placePoint, yToDb, type GainPoint } from "../lib/clipGain";
import type { LibraryItem } from "../bridge/types";
import { create } from "zustand";

/** Send one batch-edit request (a multi-target command or a batch.apply list = one undo step). */
async function runBatch(request: batchEdit.BatchRequest) {
  if (request) await cmd(request.method, request.params);
}

const BASE_RULER = 28;
const LOOP_BAND = 10;
const EDGE = 7;
export const LANE_H = 64;
const PPB_MIN = 2, PPB_MAX = 400, TH_MIN = 36, TH_MAX = 220;

type Drag =
  | { kind: "move"; ids: string[]; dBeat: number; dTrack: number; copy: boolean }
  | { kind: "resize"; id: string; start: number; length: number; stretch?: boolean }
  | { kind: "slip"; id: string; dBeat: number }
  | { kind: "fade"; id: string; side: FadeSide; beat: number }
  | { kind: "gain"; id: string; db: number }
  | { kind: "genv"; id: string; points: GainPoint[] }
  | { kind: "range"; start: number; end: number }
  | { kind: "rubber"; x0: number; y0: number; x1: number; y1: number }
  | { kind: "draw"; trackIndex: number; start: number; length: number }
  | { kind: "auto"; trackId: string; points: { beat: number; value: number; curve?: number }[] }
  | null;

interface Row { t: Track; i: number; y: number; h: number; th: number; lane: string | null }

/** Automatable parameter lists per track, fetched on demand. */
const paramCache = new Map<string, AutomationParam[]>();
export async function loadParams(trackId: string, force = false) {
  if (!force && paramCache.has(trackId)) return paramCache.get(trackId)!;
  const r = await backend.request<AutomationParam[]>("automation.params", { trackId });
  const list = r.ok && Array.isArray(r.result) ? r.result : [{ param: "volume", name: "音量", value: 0.77 }, { param: "pan", name: "声像", value: 0.5 }];
  paramCache.set(trackId, list);
  return list;
}

/** Live track-height drag (Cubase: drag a track's lower edge), shown before the host stores it. */
export const useTrackResize = create<Record<string, number>>(() => ({}));

function layout(tracks: Track[], th: number, lanes: Record<string, string>, live: Record<string, number> = {}): Row[] {
  let y = 0;
  return tracks.map((t, i) => {
    const lane = lanes[t.id] ?? null;
    const own = live[t.id] ?? (t.height ? Math.max(28, Math.min(400, t.height)) : th);
    const h = own + (lane ? LANE_H : 0);
    const r = { t, i, y, h, th: own, lane };
    y += h;
    return r;
  });
}

export function Arranger() {
  const session = useStore((s) => s.session);
  const tempoKey = useMemo(() => JSON.stringify(session?.tempoMap ?? []), [session?.tempoMap]);
  const ppb = useStore((s) => s.pxPerBeat);
  const th = useStore((s) => s.trackHeight);
  const snapSetting = useStore((s) => s.snap);
  const snapAuto = useStore((s) => s.snapAuto);
  // The grid every arranger edit uses: the chosen value, or under "auto" the finest readable grid at this zoom.
  const snap = effectiveGrid(snapSetting, snapAuto, ppb);
  const tool = useStore((s) => s.tool);
  const follow = useStore((s) => s.follow);
  const lanes = useStore((s) => s.autoLanes);
  const selectedTrackIds = useStore((s) => s.selectedTrackIds);
  const selClips = useStore((s) => s.selectedClipIds);
  const set = useStore((s) => s.set);
  const [scrollX, setScrollX] = useState(0);
  // Track header column width: drag its right edge (Logic / Cubase), double-click for the default; kept per viewer.
  const [headerWidth, setHeaderWidth] = useState(() => {
    try { const v = Number(localStorage.getItem(HEADER_WIDTH_KEY)); return v >= HEADER_W_MIN && v <= HEADER_W_MAX ? v : HEADER_W_DEFAULT; } catch { return HEADER_W_DEFAULT; }
  });
  const saveHeaderWidth = (w: number) => { setHeaderWidth(w); try { localStorage.setItem(HEADER_WIDTH_KEY, String(w)); } catch { /* convenience only */ } };
  const [scrollY, setScrollY] = useState(0);
  const [cursor, setCursor] = useState("default");
  const [dropTrack, setDropTrack] = useState<string | null>(null);
  const [applyingColors, setApplyingColors] = useState(false);
  const hoverX = useRef<number | null>(null);
  const drag = useRef<Drag>(null);
  const lanesRef = useRef<HTMLDivElement>(null);
  const playheadRef = useRef<HTMLDivElement>(null);
  const liveRef = useRef<HTMLCanvasElement>(null);
  const tracks = useMemo(() => visibleFolderTracks(session?.tracks ?? []).filter((t) => t.kind !== "vca"), [session?.tracks]);
  const liveHeights = useTrackResize();
  const rows = useMemo(() => layout(tracks, th, lanes, liveHeights), [tracks, th, lanes, liveHeights]);
  const totalH = rows.length ? rows[rows.length - 1].y + rows[rows.length - 1].h : 0;
  const view = useRef({ scrollX, scrollY, ppb, th, rows });
  view.current = { scrollX, scrollY, ppb, th, rows };

  const markerHeight = session?.markers?.length ? MARKER_BAND : 0;
  const signatureHeight = (session?.timeSignatureMap?.length ?? 0) > 1 ? SIGNATURE_BAND : 0;
  const tempoHeight = (session?.tempoMap?.length ?? 0) > 1 ? TEMPO_BAND : 0;
  const mapHeight = markerHeight + signatureHeight + tempoHeight + harmonyBandHeight(session);
  const rulerHeight = BASE_RULER + mapHeight;
  const rulerRef = useRef(rulerHeight);
  rulerRef.current = rulerHeight;
  const barTop = LOOP_BAND + mapHeight;
  const endBeat = Math.max(session?.lengthBeats ?? 0, ...(session?.markers ?? []).map((m) => m.endBeat ?? m.startBeat),
    session?.timeSignatureMap?.at(-1)?.beat ?? 0, session?.tempoMap?.at(-1)?.beat ?? 0,
    session?.harmony?.chords.at(-1)?.endBeat ?? 0, session?.harmony?.keys.at(-1)?.beat ?? 0);
  const contentBeats = Math.max(endBeat + 64, 256);
  const laneW = () => lanesRef.current?.clientWidth ?? 800;
  const laneH = () => (lanesRef.current?.clientHeight ?? 400) - rulerHeight;

  const x2b = (x: number) => x / view.current.ppb + view.current.scrollX;
  const b2x = (b: number) => (b - view.current.scrollX) * view.current.ppb;
  const fadeBeat = (c: Clip, side: FadeSide) => {
    const d = drag.current;
    return d?.kind === "fade" && d.id === c.id && d.side === side ? d.beat : fadeBoundary(c, side);
  };
  const clipGain = (c: Clip) => {
    const d = drag.current;
    return d?.kind === "gain" && d.id === c.id ? d.db : c.gainDb ?? 0;
  };
  /** Cubase-style clip gain handle: top centre of an audio clip, drag vertically. */
  const gainHandle = (clip: Clip, row: Row) => {
    if (clip.type !== "audio" || row.t.frozen) return null;
    const left = b2x(clip.startBeat), right = b2x(clip.startBeat + clip.lengthBeats);
    if (right - left < 64) return null;
    return { x: (left + right) / 2, y: rulerHeight + row.y - view.current.scrollY + 23 };
  };
  const fadeHandles = (clip: Clip, row: Row) => {
    if (clip.type !== "audio" || row.t.frozen) return [];
    const left = b2x(clip.startBeat), right = b2x(clip.startBeat + clip.lengthBeats);
    if (right - left < 22) return [];
    const inner = (side: FadeSide) => Math.min(right - 6, Math.max(left + 6, b2x(fadeBeat(clip, side))));
    const xIn = inner("in"), xOut = inner("out");
    const top = rulerHeight + row.y - view.current.scrollY + 23;
    return [
      ...(clip.fadeInEditable === false ? [] : [{ side: "in" as const, x: xIn, y: top }]),
      ...(clip.fadeOutEditable === false ? [] : [{ side: "out" as const, x: xOut, y: top + (Math.abs(xIn - xOut) < 12 ? 9 : 0) }]),
    ];
  };
  const rowAt = (y: number): { row: Row; inLane: boolean } | null => {
    const cy = y - rulerHeight + view.current.scrollY;
    for (const r of view.current.rows) if (cy >= r.y && cy < r.y + r.h) return { row: r, inLane: cy - r.y >= r.th };
    return null;
  };
  const rowIndexAt = (y: number) => {
    const cy = y - rulerHeight + view.current.scrollY;
    const rs = view.current.rows;
    if (!rs.length) return -1;
    if (cy < 0) return 0;
    for (const r of rs) if (cy < r.y + r.h) return r.i;
    return rs.length; // below last track
  };

  const clampScrollY = (v: number) => Math.max(0, Math.min(Math.max(0, totalH + 80 - laneH()), v));

  // Zoom helpers (anchor = x pixel inside the lanes, default centre).
  const zoomTo = (np: number, anchorX = laneW() / 2) => {
    np = Math.max(PPB_MIN, Math.min(PPB_MAX, np));
    const b = x2b(anchorX);
    set({ pxPerBeat: np });
    setScrollX(Math.max(0, b - anchorX / np));
  };
  const zoomV = (nh: number) => set({ trackHeight: Math.max(TH_MIN, Math.min(TH_MAX, Math.round(nh))) });
  const zoomToFit = () => {
    const st = useStore.getState();
    const clips = tracks.flatMap((t) => t.clips).filter((c) => st.selectedClipIds.includes(c.id));
    const list = clips.length ? clips : tracks.flatMap((t) => t.clips);
    if (!list.length) { zoomTo(24); setScrollX(0); return; }
    const a = Math.min(...list.map((c) => c.startBeat)), b = Math.max(...list.map((c) => c.startBeat + c.lengthBeats));
    const np = Math.max(PPB_MIN, Math.min(PPB_MAX, (laneW() - 60) / Math.max(1, b - a)));
    set({ pxPerBeat: np });
    setScrollX(Math.max(0, a - 30 / np));
    if (!clips.length && tracks.length) zoomV(Math.max(TH_MIN, Math.min(96, laneH() / tracks.length - 2)));
  };
  arrangerApi.zoomToFit = zoomToFit;
  arrangerApi.zoomH = (f) => zoomTo(view.current.ppb * f);
  arrangerApi.zoomV = (f) => zoomV(view.current.th * f);
  arrangerApi.revealBeat = (beat) => {
    const { ppb: pixels, scrollX: scroll } = view.current;
    const w = laneW();
    const x = (beat - scroll) * pixels;
    if (x < 0 || x > w - 32) setScrollX(Math.max(0, beat - w * 0.12 / pixels));
  };

  useEffect(() => {
    const lanes = lanesRef.current!;
    const playhead = playheadRef.current!;
    let width = lanes.clientWidth;
    let raf = 0;
    let lastPixel: number | undefined;
    let lastVisible: boolean | undefined;
    const resize = typeof ResizeObserver !== "undefined"
      ? new ResizeObserver(() => { width = lanes.clientWidth; }) : null;
    resize?.observe(lanes);
    // Auto-scroll steps aside while the user looks elsewhere during playback (Cubase/Logic): any scroll that is not
    // ours suspends it, and it resumes once the playhead is back in view, on a locate jump, or when playback restarts.
    let ownScroll: number | undefined;
    let seenScroll = view.current.scrollX;
    let suspended = false;
    let wasPlaying = false;
    let lastPosition = transportRef.current.positionBeats;
    // The take being recorded, drawn as it grows (Logic / Cubase): a red region from the capture start to the
    // playhead on each recording track, the input peaks as a waveform, notes as they are played.
    let liveShown = false;
    const drawLiveTake = (take: LiveTake | null): boolean => {
      const canvas = liveRef.current;
      if (!canvas) return false;
      const dpr = window.devicePixelRatio || 1;
      const cw = lanes.clientWidth, ch = lanes.clientHeight;
      if (canvas.width !== Math.round(cw * dpr) || canvas.height !== Math.round(ch * dpr)) {
        canvas.width = Math.round(cw * dpr); canvas.height = Math.round(ch * dpr);
        canvas.style.width = cw + "px"; canvas.style.height = ch + "px";
      }
      const ctx = canvas.getContext("2d");
      if (!ctx) return false;
      ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
      ctx.clearRect(0, 0, cw, ch);
      if (!take) return false;
      const { scrollX: sx, scrollY: sy, ppb: p, rows: R } = view.current;
      const top0 = rulerRef.current;
      const end = Math.max(take.endBeat, transportRef.current.positionBeats);
      const x0 = (take.startBeat - sx) * p, x1 = (end - sx) * p;
      ctx.save();
      ctx.beginPath(); ctx.rect(0, top0, cw, ch - top0); ctx.clip();
      for (const r of R) {
        const peaks = take.peaks.get(r.t.id), notes = take.notes[r.t.id];
        if (!peaks && !notes) continue;
        const y = top0 + r.y - sy + 1.5, rh = r.th - 3;
        if (y > ch || y + rh < top0 || x1 < 0 || x0 > cw) continue;
        ctx.fillStyle = rgba(T.record, .14);
        ctx.fillRect(x0, y, x1 - x0, rh);
        ctx.strokeStyle = rgba(T.record, .8); ctx.lineWidth = 1;
        ctx.strokeRect(Math.round(x0) + .5, y + .5, Math.max(1, x1 - x0 - 1), rh - 1);
        ctx.fillStyle = rgba(T.record, .85);
        ctx.fillRect(x0, y, Math.max(0, Math.min(x1 - x0, 64)), 14);
        ctx.fillStyle = "#fff8ee"; ctx.font = "600 10px var(--font), 'Segoe UI', sans-serif"; ctx.textBaseline = "middle";
        if (x1 - x0 > 40) ctx.fillText("● 录音中", x0 + 5, y + 7.5);
        const body = y + 16, bh = Math.max(4, rh - 18), mid = body + bh / 2;
        if (peaks && peaks.length >= 2) {
          ctx.fillStyle = rgba(T.record, .7);
          for (let i = 0; i < peaks.length; i += 2) {
            const bx = (peaks[i] - sx) * p, nx = i + 2 < peaks.length ? (peaks[i + 2] - sx) * p : (end - sx) * p;
            if (nx < 0 || bx > cw) continue;
            const amp = Math.max(.5, Math.min(1, peaks[i + 1]) * bh / 2);
            ctx.fillRect(bx, mid - amp, Math.max(1, nx - bx), amp * 2);
          }
        }
        if (notes?.length) {
          let low = 127, high = 0;
          for (const n of notes) { low = Math.min(low, n[0]); high = Math.max(high, n[0]); }
          low -= 2; high += 2;
          const step = bh / Math.max(1, high - low + 1);
          ctx.fillStyle = rgba(T.record, .85);
          for (const [pitch, start, stop] of notes) {
            const nx = (start - sx) * p, ex = ((stop ?? end) - sx) * p;
            if (ex < 0 || nx > cw) continue;
            ctx.fillRect(nx, body + (high - pitch) * step, Math.max(2, ex - nx), Math.max(1.5, Math.min(4, step)));
          }
        }
      }
      ctx.restore();
      return true;
    };
    const tick = () => {
      if (!resize) width = lanes.clientWidth;
      const t = transportRef.current;
      const { scrollX: sx, ppb: p } = view.current;
      const x = (t.positionBeats - sx) * p;
      if (sx !== seenScroll) {
        if (ownScroll === undefined || Math.abs(sx - ownScroll) > 1e-6) suspended = t.playing;
        ownScroll = undefined;
        seenScroll = sx;
      }
      const jumped = t.positionBeats < lastPosition - 1e-3 || t.positionBeats > lastPosition + 4;
      if (!t.playing || !wasPlaying || jumped || (x >= 0 && x <= width * 0.9)) suspended = false;
      wasPlaying = t.playing;
      lastPosition = t.positionBeats;
      if (follow && t.playing && !suspended && width > 0 && !drag.current && (x > width * 0.9 || x < 0)) {
        ownScroll = Math.max(0, t.positionBeats - (width * 0.08) / p);
        setScrollX(ownScroll);
      }
      const pixel = Math.round(x);
      const visible = pixel >= -6 && pixel <= width + 6;
      if (visible !== lastVisible) {
        playhead.style.visibility = visible ? "visible" : "hidden";
        lastVisible = visible;
      }
      if (visible && pixel !== lastPixel) {
        playhead.style.transform = "translate3d(" + pixel + "px, 0, 0)";
        lastPixel = pixel;
      }
      const take = liveTake();
      if (take || liveShown) liveShown = drawLiveTake(take);
      raf = requestAnimationFrame(tick);
    };
    raf = requestAnimationFrame(tick);
    return () => { cancelAnimationFrame(raf); resize?.disconnect(); };
  }, [follow]);

  // Fetch parameter lists for open lanes.
  const [, forceRender] = useState(0);
  useEffect(() => {
    for (const id of Object.keys(lanes)) if (!paramCache.has(id)) loadParams(id).then(() => forceRender((n) => n + 1));
  }, [lanes]);

  const canvas = useCanvas((ctx, w, h) => {
    const s = useStore.getState().session;
    const st = useStore.getState();
    const { scrollX: sx, scrollY: sy, ppb: p, rows: R } = view.current;
    const sel = new Set(st.selectedClipIds);
    const d = drag.current;
    const punch = !!s?.punch?.enabled;
    const markers = punch ? s?.punch : s?.loop;
    const markerStart = d?.kind === "range" ? Math.min(d.start, d.end) : markers?.startBeat ?? 0;
    const markerEnd = d?.kind === "range" ? Math.max(d.start, d.end) : markers?.endBeat ?? 0;
    const markerActive = markers?.enabled || d?.kind === "range";
    const markerColor = punch ? T.record : T.cycle;
    const lastBeat = sx + w / p;
    const bars = barsBetween(sx, lastBeat, s);
    const endY = rulerHeight + (R.length ? R[R.length - 1].y + R[R.length - 1].h : 0) - sy;
    beginWaveformFrame(s?.projectPath);

    // lanes + alternating bars
    ctx.fillStyle = T.lane;
    ctx.fillRect(0, rulerHeight, w, h - rulerHeight);
    for (const bar of bars) if (bar.number % 2 === 0 && (bar.end - bar.start) * p >= 3) {
      ctx.fillStyle = T.laneAlt;
      ctx.fillRect(b2x(bar.start), rulerHeight, (bar.end - bar.start) * p, Math.max(0, endY - rulerHeight));
    }
    if (endY < h) { ctx.fillStyle = T.laneEnd; ctx.fillRect(0, Math.max(rulerHeight, endY), w, h); }
    for (const r of R) {
      const y = rulerHeight + r.y - sy;
      if (y > h || y + r.h < rulerHeight) continue;
      if (r.t.id === st.selectedTrackId) { ctx.fillStyle = rgba(T.text, 0.03); ctx.fillRect(0, y, w, r.th); }
      if (r.t.id === dropTrack) { ctx.fillStyle = rgba(T.accent, 0.12); ctx.fillRect(0, y, w, r.th); }
      if (r.t.kind === "folder" && r.t.folderCollapsed) {
        ctx.fillStyle = rgba(r.t.color, .35);
        for (const clip of r.t.folderOverview ?? []) ctx.fillRect(b2x(clip.startBeat), y + 10, Math.max(2, clip.lengthBeats * p), Math.max(4, r.th - 20));
      }
      if (r.lane) { ctx.fillStyle = rgba(T.panel, 0.55); ctx.fillRect(0, y + r.th, w, LANE_H); ctx.fillStyle = T.seam; ctx.fillRect(0, y + r.th, w, 1); }
      ctx.fillStyle = T.seam;
      ctx.fillRect(0, y + r.h - 1, w, 1);
    }

    // grid
    const sub = p >= 64 ? 0.25 : p >= 28 ? 0.5 : 1;
    const gridHeight = Math.max(0, Math.min(h, endY) - rulerHeight);
    for (const bar of bars) {
      ctx.fillStyle = T.gridBar;
      ctx.fillRect(Math.round(b2x(bar.start)), rulerHeight, 1, gridHeight);
      const step = bar.meterBeat * p >= 6 ? Math.min(sub, bar.meterBeat) : sub;
      if (p >= 8) for (let offset = step; bar.start + offset < bar.end - 1e-8; offset += step) {
        const beat = offset / bar.meterBeat;
        ctx.fillStyle = Math.abs(beat - Math.round(beat)) < 1e-8 ? T.gridBeat : T.gridSub;
        ctx.fillRect(Math.round(b2x(bar.start + offset)), rulerHeight, 1, gridHeight);
      }
    }

    if (markerActive) {
      ctx.fillStyle = rgba(markerColor, 0.08);
      ctx.fillRect(b2x(markerStart), rulerHeight, (markerEnd - markerStart) * p, h - rulerHeight);
    }

    ctx.save();
    ctx.beginPath(); ctx.rect(0, rulerHeight, w, h - rulerHeight); ctx.clip();
    // regions
    for (const r of R) {
      const top = rulerHeight + r.y - sy;
      if (d?.kind !== "move" && (top > h || top + r.th < rulerHeight)) continue;
      for (const c of r.t.clips) {
        let start = c.startBeat, len = c.lengthBeats, row = r.i;
        if (d?.kind === "move" && d.ids.includes(c.id)) {
          if (d.copy) drawRegion(c, r.t, c.startBeat, c.lengthBeats, r.i, false, 0.45);
          start = Math.max(0, c.startBeat + d.dBeat);
          row = Math.max(0, Math.min(R.length - 1, r.i + d.dTrack));
        }
        if (d?.kind === "resize" && d.id === c.id) { start = d.start; len = d.length; }
        drawRegion(c, R[row]?.t ?? r.t, start, len, row, sel.has(c.id), 1);
      }
    }
    if (d?.kind === "draw" && R[d.trackIndex]) {
      const t = R[d.trackIndex].t;
      drawRegion({ id: "_", type: "midi", name: t.name, startBeat: d.start, lengthBeats: d.length, offsetBeats: 0, muted: false, notes: [] }, t, d.start, d.length, d.trackIndex, true, 0.8);
    }
    if (!d || d.kind === "fade" || d.kind === "gain") for (const r of R) {
      const top = rulerHeight + r.y - sy;
      if (top > h || top + r.th < rulerHeight) continue;
      let left: Clip | undefined;
      for (const clip of r.t.clips) {
        if (clip.type !== "audio") continue;
        const end = left && left.startBeat + left.lengthBeats;
        if (left && end !== undefined && end > clip.startBeat && end < clip.startBeat + clip.lengthBeats
          && left.startBeat < clip.startBeat && !left.muted && !clip.muted
          && (left.fadeOutMs ?? 0) > 0 && (clip.fadeInMs ?? 0) > 0 && left.fadeOutCurve === clip.fadeInCurve
          && Math.abs(fadeBeat(left, "out") - clip.startBeat) < 1e-6 && Math.abs(fadeBeat(clip, "in") - end) < 1e-6) {
          const a = b2x(clip.startBeat), b = b2x(end);
          if (b > 0 && a < w && b - a >= 1) {
            ctx.fillStyle = rgba(T.inset, .24); ctx.fillRect(a, top + 17, b - a, r.th - 20);
            drawEnvelope(a, b, top + 19, top + r.th - 3, "out", left.fadeOutCurve, T.text);
            drawEnvelope(a, b, top + 19, top + r.th - 3, "in", clip.fadeInCurve, T.accent);
          }
        }
        left = clip;
      }
      if (st.tool === "pointer") for (const clip of r.t.clips) {
        const gh = gainHandle(clip, r);
        if (gh && gh.x > -20 && gh.x < w + 20) {
          const dragging = d?.kind === "gain" && d.id === clip.id;
          const db = clipGain(clip);
          ctx.fillStyle = T.inset;
          ctx.fillRect(gh.x - 7, gh.y - 3, 14, 6);
          ctx.fillStyle = dragging || sel.has(clip.id) ? T.accent : T.text;
          ctx.fillRect(gh.x - 6, gh.y - 2, 12, 4);
          if (dragging || Math.abs(db) >= 0.05) {
            const label = Math.abs(db) < 0.05 ? "0.0 dB" : `${db > 0 ? "+" : ""}${db <= -59.95 ? "-∞" : db.toFixed(1)} dB`;
            ctx.font = "600 10px 'JetBrains Mono', Consolas, monospace"; ctx.textBaseline = "middle";
            const tw = ctx.measureText(label).width;
            ctx.fillStyle = T.inset;
            ctx.fillRect(gh.x + 10, gh.y - 7, tw + 8, 14);
            ctx.fillStyle = dragging ? T.accent : T.text;
            ctx.fillText(label, gh.x + 14, gh.y);
          }
        }
        for (const handle of fadeHandles(clip, r)) {
          if (handle.x < -5 || handle.x > w + 5) continue;
          ctx.fillStyle = T.inset;
          ctx.fillRect(handle.x - 4, handle.y - 4, 8, 8);
          ctx.fillStyle = sel.has(clip.id) ? T.accent : T.text;
          ctx.fillRect(handle.x - 3, handle.y - 3, 6, 6);
        }
      }
    }
    // automation lanes
    for (const r of R) if (r.lane) drawLane(r);
    // range tool selection
    const tr = st.timeRange;
    if (tr) {
      const xa = b2x(tr.startBeat), xb = b2x(tr.endBeat);
      for (const r of R) {
        if (!tr.trackIds.includes(r.t.id)) continue;
        const top = rulerHeight + r.y - sy;
        if (top > h || top + r.h < rulerHeight) continue;
        ctx.fillStyle = rgba(T.accent, 0.2); ctx.fillRect(xa, top, xb - xa, r.th);
        ctx.fillStyle = rgba(T.accent, 0.9); ctx.fillRect(Math.round(xa), top, 1, r.th); ctx.fillRect(Math.round(xb) - 1, top, 1, r.th);
      }
      ctx.fillStyle = rgba(T.accent, 0.35); ctx.fillRect(xa, rulerHeight - 3, xb - xa, 3);
    }
    ctx.restore();

    function drawRegion(c: Clip, t: Track, start: number, len: number, rowIndex: number, selected: boolean, alpha: number) {
      const row = R[rowIndex];
      if (!row) return;
      const x = Math.round(b2x(start)) + 0.5, cw = Math.max(3, Math.round(len * p) - 1);
      const y = rulerHeight + row.y - sy + 1.5, ch = row.th - 3;
      if (x > w || x + cw < 0 || y > h || y + ch < rulerHeight) return;
      const base = c.muted ? T.text3 : t.color;
      ctx.globalAlpha = alpha;
      roundRect(ctx, x, y, cw, ch, 4);
      ctx.fillStyle = T.regionBody(base, selected);
      ctx.fill();
      ctx.save();
      roundRect(ctx, x, y, cw, ch, 4); ctx.clip();
      ctx.fillStyle = T.regionHead(base, selected);
      ctx.fillRect(x, y, cw, 15);
      if (c.player) drawPlayerClip(ctx, x, y, cw, ch, c.player.kind, T.regionInk);
      const linked = !!c.patternId && !c.player;
      if (linked) {
        // Cross-track pattern: 2×2 block glyph in the header and a pattern-colour rail along the bottom.
        ctx.fillStyle = "rgba(10,11,12,.78)";
        for (const [gx, gy] of [[0, 0], [4, 0], [0, 4], [4, 4]]) ctx.fillRect(x + 6 + gx, y + 4 + gy, 3, 3);
        ctx.fillStyle = c.color ?? base;
        ctx.fillRect(x, y + ch - 3, cw, 3);
      }
      if (cw > 22) {
        ctx.fillStyle = "rgba(10,11,12,.88)";
        ctx.font = "600 10.5px 'Inter Variable', 'Segoe UI', 'Microsoft YaHei UI', sans-serif";
        ctx.textBaseline = "middle";
        const takes = c.takeStack ?? c.midiTakeStack;
        ctx.fillText(c.player ? `${PLAYER_NAMES[c.player.kind]} · ${c.name}` : takes ? `${c.name} · ${takes.takes.length} 遍` : c.warp ? `${c.name} · Warp` : c.name,
          x + (c.player ? 22 : linked ? 18 : 6), y + 8, cw - (c.player ? 26 : linked ? 22 : 10));
      }
      const cy = y + 17, chh = ch - 19;
      ctx.fillStyle = c.muted ? "rgba(20,22,24,.4)" : T.regionInk;
      const thumbnail = c.type === "midi" ? midiThumbnail(c) : [];
      if (thumbnail.length && chh > 4) {
        // Like Logic, Cubase, Live and Bitwig: notes live only in the body under the name bar and the used
        // pitch range is scaled to fit it. Rows shrink (down to hairlines) instead of spilling over the header.
        let lo = 127, hi = 0;
        for (const n of thumbnail) { lo = Math.min(lo, n.pitch); hi = Math.max(hi, n.pitch); }
        const bodyTop = cy, bodyH = chh - (linked ? 4 : 1);
        const rows = hi - lo + 1;
        const rowH = Math.min(4, bodyH / rows);
        const noteH = rowH >= 2 ? rowH - 0.5 : Math.max(1, rowH);
        const top = bodyTop + (bodyH - rows * rowH) / 2;
        const firstBeat = -x / p, lastBeat = (w - x) / p; // only notes inside the visible canvas
        ctx.save();
        ctx.beginPath(); ctx.rect(x, bodyTop, cw, bodyH); ctx.clip();
        for (const n of thumbnail) {
          if (n.startBeat >= len || n.startBeat > lastBeat || n.startBeat + n.lengthBeats < firstBeat) continue;
          const ny = top + (hi - n.pitch) * rowH + (rowH - noteH) / 2;
          ctx.fillRect(x + n.startBeat * p, ny, Math.max(1.5, Math.min(n.lengthBeats, len - n.startBeat) * p - 1), noteH);
        }
        ctx.restore();
      } else if (c.type === "audio" && chh > 4) {
        const peaks = getWaveform(c, tempoKey, cw);
        const mid = cy + chh / 2;
        if (peaks) {
          const scale = peaks.length / 2 / Math.max(1, cw);
          const first = Math.max(0, Math.floor(-x));
          const last = Math.min(cw, Math.ceil(w - x));
          // Draw what will be heard: clip gain and the fade curves (live while a handle is dragged), like Cubase.
          const level = Math.pow(10, clipGain(c) / 20);
          const clipEndBeat = c.startBeat + c.lengthBeats;
          const inStart = c.fadeInRange?.startBeat ?? c.startBeat, inEnd = c.fadeInRange?.endBeat ?? fadeBeat(c, "in");
          const outStart = c.fadeOutRange?.startBeat ?? fadeBeat(c, "out"), outEnd = c.fadeOutRange?.endBeat ?? clipEndBeat;
          const envelope = (px: number) => {
            const beat = c.startBeat + (px / Math.max(1, cw)) * c.lengthBeats;
            let g = level;
            if (inEnd - inStart > 1e-9 && beat < inEnd) g *= fadeGain(c.fadeInCurve, Math.max(0, Math.min(1, (beat - inStart) / (inEnd - inStart))));
            if (outEnd - outStart > 1e-9 && beat > outStart) g *= fadeGain(c.fadeOutCurve, Math.max(0, Math.min(1, (outEnd - beat) / (outEnd - outStart))));
            return g;
          };
          // Slip (Ctrl+Alt drag): the audio slides inside the still clip; what slides in is drawn after release.
          const slipPx = d?.kind === "slip" && d.id === c.id ? d.dBeat * p : 0;
          for (let px = first; px < last; px++) {
            if (slipPx && (px - slipPx < 0 || px - slipPx >= cw)) continue;
            const i = Math.floor((px - slipPx) * scale);
            const g = envelope(px);
            const lo = Math.max(-1, Math.min(1, (peaks[i * 2] ?? 0) * g)), hi2 = Math.max(-1, Math.min(1, (peaks[i * 2 + 1] ?? 0) * g));
            const y0 = mid - (hi2 * chh) / 2, y1 = mid - (lo * chh) / 2;
            ctx.fillRect(x + px, y0, 1, Math.max(1, y1 - y0));
          }
        } else ctx.fillRect(x, mid, cw, 1);
        const fadeX = (beat: number) => x + cw * (beat - c.startBeat) / c.lengthBeats;
        const clipEnd = c.startBeat + c.lengthBeats;
        for (const side of ["in", "out"] as const) {
          const incoming = side === "in";
          const editing = d?.kind === "fade" && d.id === c.id && d.side === side;
          const range = !editing && (incoming ? c.fadeInRange : c.fadeOutRange);
          const first = range ? range.startBeat : incoming ? c.startBeat : fadeBeat(c, side);
          const last = range ? range.endBeat : incoming ? fadeBeat(c, side) : clipEnd;
          drawEnvelope(fadeX(first), fadeX(last), cy, y + ch, side, incoming ? c.fadeInCurve : c.fadeOutCurve, T.regionInk, x, x + cw);
        }
      }
      if (c.type === "audio") {
        const env: GainPoint[] = d?.kind === "genv" && d.id === c.id ? d.points : ((c as { gainEnvelope?: GainPoint[] }).gainEnvelope ?? []);
        if (env.length || (st.tool === "draw" && ch >= 30)) {
          const et = y + 17, eh = ch - 20;
          const ex = (beat: number) => x + (beat / Math.max(c.lengthBeats, 1e-6)) * cw;
          ctx.strokeStyle = "rgba(255,214,90,.95)"; ctx.lineWidth = 1.4;
          if (!env.length) ctx.setLineDash([3, 3]);
          ctx.beginPath(); ctx.moveTo(x, dbToY(gainAt(env, 0), et, eh));
          for (const pt of env) ctx.lineTo(ex(pt.beatInClip), dbToY(pt.gainDb, et, eh));
          ctx.lineTo(x + cw, dbToY(gainAt(env, c.lengthBeats), et, eh)); ctx.stroke(); ctx.setLineDash([]);
          for (const pt of env) {
            ctx.beginPath(); ctx.arc(ex(pt.beatInClip), dbToY(pt.gainDb, et, eh), 3, 0, Math.PI * 2);
            ctx.fillStyle = "rgba(255,214,90,1)"; ctx.fill(); ctx.strokeStyle = "rgba(0,0,0,.5)"; ctx.lineWidth = 1; ctx.stroke();
          }
        }
      }
      ctx.restore();
      if (selected) {
        roundRect(ctx, x, y, cw, ch, 4);
        ctx.lineWidth = 1.5; ctx.strokeStyle = T.text; ctx.stroke();
      }
      ctx.globalAlpha = 1;
    }

    function drawEnvelope(start: number, end: number, top: number, bottom: number, side: FadeSide,
                          curve: FadeCurve | undefined, color: string, clipStart = start, clipEnd = end) {
      const first = Math.max(start, clipStart), last = Math.min(end, clipEnd);
      if (last - first < 0.5) return;
      const steps = Math.min(32, Math.max(1, Math.ceil((last - first) / 3)));
      ctx.beginPath();
      for (let i = 0; i <= steps; i++) {
        const x = first + (i / steps) * (last - first);
        const phase = (x - start) / (end - start);
        const y = bottom - fadeGain(curve, side === "in" ? phase : 1 - phase) * (bottom - top);
        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
      }
      ctx.strokeStyle = color; ctx.lineWidth = 1; ctx.stroke();
    }

    function drawLane(r: Row) {
      const top = rulerHeight + r.y - sy + r.th + 4, hh = LANE_H - 9;
      if (top > h || top + hh < rulerHeight) return;
      const pts = d?.kind === "auto" && d.trackId === r.t.id ? d.points : r.t.automation?.find((a) => a.param === r.lane)?.points ?? [];
      const vy = (v: number) => top + (1 - v) * hh;
      ctx.strokeStyle = rgba(T.text, 0.08); ctx.lineWidth = 1;
      ctx.beginPath(); ctx.moveTo(0, vy(0.5) + 0.5); ctx.lineTo(w, vy(0.5) + 0.5); ctx.stroke();
      const col = r.t.automationWriting ? "#ed5b62" : r.t.color;
      if (!pts.length) {
        const cur = paramCache.get(r.t.id)?.find((p2) => p2.param === r.lane)?.value ?? 0.5;
        ctx.setLineDash([4, 4]); ctx.strokeStyle = rgba(col, 0.6);
        ctx.beginPath(); ctx.moveTo(0, vy(cur)); ctx.lineTo(w, vy(cur)); ctx.stroke(); ctx.setLineDash([]);
        ctx.fillStyle = T.text3; ctx.font = "500 10.5px 'Inter Variable', sans-serif"; ctx.textBaseline = "middle";
        ctx.fillText("点击添加自动化点 · 画笔工具拖动可连续绘制", 10, top + hh / 2);
        return;
      }
      // fill + line (curved segments are sampled with the engine's curve shape)
      ctx.beginPath();
      ctx.moveTo(-1, vy(pts[0].value));
      pts.forEach((pt, i) => {
        const prev = pts[i - 1] as typeof pt & { curve?: number; curveWindow?: CurveWindow } | undefined;
        const c = prev?.curve ?? 0;
        if (prev && c) {
          const xa = b2x(prev.beat), xb = b2x(pt.beat);
          const steps = Math.max(4, Math.min(48, Math.round((xb - xa) / 4)));
          for (let k = 1; k < steps; k++) ctx.lineTo(xa + (xb - xa) * k / steps, vy(segmentValue(k / steps, prev.value, pt.value, c, prev.curveWindow)));
        }
        ctx.lineTo(b2x(pt.beat), vy(pt.value));
      });
      ctx.lineTo(w + 1, vy(pts[pts.length - 1].value));
      ctx.strokeStyle = col; ctx.lineWidth = 1.5; ctx.stroke();
      ctx.lineTo(w + 1, top + hh); ctx.lineTo(-1, top + hh); ctx.closePath();
      ctx.fillStyle = rgba(col, 0.12); ctx.fill();
      // curve handles at segment midpoints (drag up/down to bend, double-click to straighten)
      for (let i = 0; i + 1 < pts.length; i++) {
        const a = pts[i] as { beat: number; value: number; curve?: number; curveWindow?: CurveWindow }, b = pts[i + 1];
        if (a.value === b.value) continue;
        const xa = b2x(a.beat), xb = b2x(b.beat);
        if (xb - xa < 18 || xb < 0 || xa > w) continue;
        const mx = (xa + xb) / 2, my = vy(segmentValue(0.5, a.value, b.value, a.curve ?? 0, a.curveWindow));
        ctx.beginPath(); ctx.moveTo(mx, my - 3.5); ctx.lineTo(mx + 3.5, my); ctx.lineTo(mx, my + 3.5); ctx.lineTo(mx - 3.5, my); ctx.closePath();
        ctx.fillStyle = a.curve ? col : rgba(col, 0.45); ctx.fill();
      }
      for (const pt of pts) {
        const x = b2x(pt.beat);
        if (x < -6 || x > w + 6) continue;
        ctx.beginPath(); ctx.arc(x, vy(pt.value), 3.5, 0, Math.PI * 2);
        ctx.fillStyle = T.panel; ctx.fill(); ctx.strokeStyle = col; ctx.lineWidth = 1.5; ctx.stroke();
      }
    }

    // rubber band
    if (d?.kind === "rubber") {
      const rx = Math.min(d.x0, d.x1), ry = Math.min(d.y0, d.y1);
      ctx.fillStyle = rgba(T.accent, 0.1);
      ctx.fillRect(rx, ry, Math.abs(d.x1 - d.x0), Math.abs(d.y1 - d.y0));
      ctx.strokeStyle = T.accent; ctx.lineWidth = 1;
      ctx.strokeRect(rx + 0.5, ry + 0.5, Math.abs(d.x1 - d.x0), Math.abs(d.y1 - d.y0));
    }
    if (st.tool === "split" && hoverX.current !== null && !d) {
      const events = st.snapEvents ? eventBeats(s, [], transportRef.current.positionBeats) : undefined;
      const xx = Math.round(b2x(snapPoint(x2b(hoverX.current), { grid: snap, session: s, pixelsPerBeat: view.current.ppb, events }))) + 0.5;
      ctx.strokeStyle = rgba(T.text, 0.7); ctx.setLineDash([3, 3]);
      ctx.beginPath(); ctx.moveTo(xx, rulerHeight); ctx.lineTo(xx, h); ctx.stroke(); ctx.setLineDash([]);
    }
    if (punch && markerEnd > markerStart) {
      ctx.strokeStyle = rgba(markerColor, 0.55);
      ctx.setLineDash([3, 4]);
      ctx.beginPath();
      for (const beat of [markerStart, markerEnd]) {
        const x = Math.round(b2x(beat)) + 0.5;
        ctx.moveTo(x, rulerHeight); ctx.lineTo(x, h);
      }
      ctx.stroke(); ctx.setLineDash([]);
    }

    // ruler
    ctx.fillStyle = T.ruler; ctx.fillRect(0, 0, w, rulerHeight);
    ctx.fillStyle = T.seam; ctx.fillRect(0, rulerHeight - 1, w, 1);
    ctx.fillStyle = T.inset; ctx.fillRect(0, 0, w, LOOP_BAND);
    if (markerEnd > markerStart) {
      roundRect(ctx, b2x(markerStart), 1.5, (markerEnd - markerStart) * p, LOOP_BAND - 3, 2);
      ctx.fillStyle = markerActive ? markerColor : rgba(T.text3, 0.5); ctx.fill();
    }
    ctx.font = "600 10px 'JetBrains Mono', Consolas, monospace";
    ctx.textBaseline = "middle";
    let lastLabel = -Infinity;
    for (const bar of bars) {
      const x = Math.round(b2x(bar.start)) + 0.5;
      const labeled = x >= -2 && x - lastLabel >= 34;
      ctx.fillStyle = T.rulerTick;
      ctx.fillRect(x - 0.5, labeled ? barTop + 2 : rulerHeight - 6, 1, labeled ? rulerHeight - barTop - 2 : 6);
      if (labeled) { ctx.fillStyle = T.rulerText; ctx.fillText(String(bar.number), x + 4, barTop + 9); lastLabel = x; }
      if (p * bar.meterBeat >= 10) for (let b = bar.start + bar.meterBeat; b < bar.end - 1e-8; b += bar.meterBeat) {
        ctx.fillStyle = rgba(T.rulerTick, 0.6);
        ctx.fillRect(Math.round(b2x(b)), rulerHeight - 4, 1, 4);
      }
    }

  }, {
    signature: () => {
      if (drag.current) return null;
      const st = useStore.getState();
      return [st.session, st.selectedTrackId, st.selectedClipIds, st.tool, st.snap, st.timeRange,
        st.tool === "split" ? hoverX.current : null, T, waveformVersion];
    },
  });

  // ---------- pointer handling ----------
  const local = (e: { clientX: number; clientY: number }) => {
    const r = lanesRef.current!.getBoundingClientRect();
    return [e.clientX - r.left, e.clientY - r.top] as const;
  };

  const hit = (x: number, y: number): { clip: Clip; track: Track; ti: number; edge: "l" | "r" | null } | null => {
    const at = rowAt(y);
    if (!at || at.inLane || y < rulerHeight) return null;
    const t = at.row.t;
    for (let i = t.clips.length - 1; i >= 0; i--) {
      const c = t.clips[i];
      const x0 = b2x(c.startBeat), x1 = b2x(c.startBeat + c.lengthBeats);
      if (x >= x0 && x <= x1) return { clip: c, track: t, ti: at.row.i, edge: x - x0 < EDGE && x1 - x0 > EDGE * 3 ? "l" : x1 - x < EDGE ? "r" : null };
    }
    return null;
  };

  const hitGain = (x: number, y: number) => {
    const at = rowAt(y);
    if (!at || at.inLane || at.row.t.frozen) return null;
    for (let i = at.row.t.clips.length - 1; i >= 0; i--) {
      const clip = at.row.t.clips[i];
      const gh = gainHandle(clip, at.row);
      if (gh && Math.abs(x - gh.x) <= 8 && Math.abs(y - gh.y) <= 5) return { clip, track: at.row.t };
    }
    return null;
  };
  const lastGainClick = useRef({ id: "", at: 0 });
  const hitFade = (x: number, y: number) => {
    const at = rowAt(y);
    if (!at || at.inLane || at.row.t.frozen) return null;
    const track = at.row.t;
    for (let i = track.clips.length - 1; i >= 0; i--) {
      const clip = track.clips[i];
      for (const handle of fadeHandles(clip, at.row))
        if (Math.abs(x - handle.x) <= 5 && Math.abs(y - handle.y) <= 5) return { clip, track, side: handle.side };
    }
    return null;
  };

  /** Middle mouse (or Alt+right) drag pans the view in both directions. */
  const startPan = (e: React.PointerEvent) => {
    e.preventDefault();
    const sx0 = view.current.scrollX, sy0 = view.current.scrollY;
    setCursor("grabbing");
    dragPointer(e, (dx, dy) => {
      setScrollX(Math.max(0, sx0 - dx / view.current.ppb));
      setScrollY(clampScrollY(sy0 - dy));
    }, () => setCursor("default"));
  };

  const lastCurveClick = useRef({ key: "", at: 0 });
  const laneEdit = (e: React.PointerEvent, row: Row, x: number, y: number) => {
    const param = row.lane!;
    const top = rulerHeight + row.y - view.current.scrollY + row.th + 4, hh = LANE_H - 9;
    const val = (yy: number) => Math.max(0, Math.min(1, 1 - (yy - top) / hh));
    const existing = [...(row.t.automation?.find((a) => a.param === param)?.points ?? [])].sort((a, b) => a.beat - b.beat);
    const g = snap || 0.25;
    const nearest = existing.findIndex((pt) => Math.abs(b2x(pt.beat) - x) < 7 && Math.abs(top + (1 - pt.value) * hh - y) < 7);
    // Segment curve handle: drag vertically to bend, double-click to straighten (Cubase / Logic curved automation).
    const handle = nearest < 0 && tool !== "draw" && e.button === 0 ? existing.findIndex((a, i) => {
      const b = existing[i + 1];
      if (!b || a.value === b.value) return false;
      const xa = b2x(a.beat), xb = b2x(b.beat);
      if (xb - xa < 18) return false;
      const c = (a as { curve?: number }).curve ?? 0;
      return Math.abs((xa + xb) / 2 - x) < 7 && Math.abs(top + (1 - curveValue(0.5, a.value, b.value, c)) * hh - y) < 7;
    }) : -1;
    if (handle >= 0) {
      const a = existing[handle] as { beat: number; value: number; curve?: number }, b = existing[handle + 1];
      const c0 = a.curve ?? 0;
      const now = performance.now();
      if (lastCurveClick.current.key === `${row.t.id}:${handle}` && now - lastCurveClick.current.at < 350) {
        lastCurveClick.current = { key: "", at: 0 };
        if (c0) void cmd("automation.point_curve", { trackId: row.t.id, param, index: handle, curve: 0 });
        return;
      }
      lastCurveClick.current = { key: `${row.t.id}:${handle}`, at: now };
      e.preventDefault();
      let c = c0;
      dragPointer(e, (_dx, dy) => {
        c = dragCurve(c0, a.value, b.value, dy);
        drag.current = { kind: "auto", trackId: row.t.id, points: existing.map((p, i) => (i === handle ? { ...p, curve: c } : p)) };
      }, () => {
        drag.current = null;
        if (c !== c0) void cmd("automation.point_curve", { trackId: row.t.id, param, index: handle, curve: c });
      }, () => { drag.current = null; });
      return;
    }
    const commit = (pts: { beat: number; value: number }[]) => {
      const sorted = [...pts].sort((a, b) => a.beat - b.beat);
      drag.current = { kind: "auto", trackId: row.t.id, points: sorted };
      cmd("automation.set", { trackId: row.t.id, param, points: sorted }).finally(() => { drag.current = null; });
    };
    if (e.button === 2 || tool === "erase") {
      if (nearest >= 0) commit(existing.filter((_, i) => i !== nearest));
      return;
    }
    if (tool === "draw") {
      // freehand: write one point per grid step along the drag
      const pts = new Map<number, number>();
      existing.forEach((pt) => pts.set(pt.beat, pt.value));
      const put = (xx: number, yy: number) => { const b = Math.max(0, snapBeat(x2b(xx), g, session, true)); pts.set(b, val(yy)); };
      put(x, y);
      const show = () => { drag.current = { kind: "auto", trackId: row.t.id, points: [...pts].map(([beat, value]) => ({ beat, value })).sort((a, b) => a.beat - b.beat) }; };
      show();
      dragPointer(e, (dx, dy) => { put(x + dx, y + dy); show(); }, () => commit((drag.current as Extract<Drag, { kind: "auto" }>).points));
      return;
    }
    let pts = existing.map((p) => ({ ...p }));
    let idx = nearest;
    if (idx < 0) {
      const point = { beat: Math.max(0, snapBeat(x2b(x), g, session)), value: val(y) };
      pts.push(point);
      pts.sort((a, b) => a.beat - b.beat);
      idx = pts.indexOf(point);
    }
    drag.current = { kind: "auto", trackId: row.t.id, points: pts };
    const b0 = pts[idx].beat;
    dragPointer(e, (dx, dy, ev) => {
      pts = pts.map((p, i) => (i === idx ? { beat: Math.max(0, snapBeat(b0 + dx / view.current.ppb, ev.shiftKey ? 0 : g, session)), value: val(y + dy) } : p));
      drag.current = { kind: "auto", trackId: row.t.id, points: [...pts].sort((a, b) => a.beat - b.beat) };
    }, () => commit(pts));
  };

  const onPointerDown = (e: React.PointerEvent) => {
    if (!session) return;
    if (e.button === 1 || (e.button === 2 && e.altKey)) return startPan(e);
    const [x, y] = local(e);
    const st = useStore.getState();

    if (y < rulerHeight) {
      if (e.button !== 0) return;
      if (y < LOOP_BAND) {
        if (session.recording) return;
        e.preventDefault();
        e.currentTarget.setPointerCapture(e.pointerId);
        const punch = session.punch?.enabled;
        const range = punch ? session.punch : session.loop;
        const locate = (pixel: number, free: boolean) => Math.max(0, snapBeat(x2b(pixel), free ? 0 : snap, session));
        const begin = locate(x, e.shiftKey);
        let anchor = begin;
        if (range.enabled && !e.altKey && Math.abs(x - b2x(range.startBeat)) <= 5) anchor = range.endBeat;
        else if (range.enabled && !e.altKey && Math.abs(x - b2x(range.endBeat)) <= 5) anchor = range.startBeat;
        let moved = false;
        dragPointer(e, (dx, _, event) => {
          if (!moved && Math.abs(dx) < 3) return;
          moved = true;
          drag.current = { kind: "range", start: anchor, end: locate(x + dx, event.shiftKey) };
        }, (dx, _, event) => {
          const end = Math.abs(dx) >= 3 ? locate(x + dx, event.shiftKey)
            : drag.current?.kind === "range" ? drag.current.end : begin;
          drag.current = null;
          if ((moved || Math.abs(dx) >= 3) && end !== anchor) cmd(punch ? "transport.punch" : "transport.loop", {
            enabled: true, startBeat: Math.min(anchor, end), endBeat: Math.max(anchor, end),
          });
          else if (!moved && Math.abs(dx) < 3 && !punch) cmd("transport.loop", { enabled: !session.loop.enabled });
        });
        return;
      }
      // Ableton-style: drag vertically in the ruler to zoom around the click, horizontally to scrub.
      const ppb0 = view.current.ppb;
      const anchorBeat = x2b(x);
      let mode: "seek" | "zoom" | null = null;
      dragPointer(e, (dx, dy) => {
        if (!mode && (Math.abs(dx) > 3 || Math.abs(dy) > 3)) mode = Math.abs(dy) > Math.abs(dx) ? "zoom" : "seek";
        if (mode === "zoom") {
          const np = Math.max(PPB_MIN, Math.min(PPB_MAX, ppb0 * Math.pow(1.012, dy)));
          set({ pxPerBeat: np });
          setScrollX(Math.max(0, anchorBeat - x / np));
        } else if (mode === "seek") cmd("transport.seek", { beat: Math.max(0, snapBeat(x2b(x + dx), snap, session)) });
      }, () => { if (!mode) cmd("transport.seek", { beat: Math.max(0, snapBeat(x2b(x), e.altKey ? 0 : snap, session)) }); });
      return;
    }

    const at = rowAt(y);
    if (at?.inLane) { st.selectTrack(at.row.t.id); return laneEdit(e, at.row, x, y); }
    if (e.button === 2) return;

    const handle = tool === "pointer" && e.button === 0 && !e.ctrlKey ? hitFade(x, y) : null;
    const gainHit = !handle && tool === "pointer" && e.button === 0 && !e.ctrlKey ? hitGain(x, y) : null;
    if (gainHit) {
      // Drag up/down: 0.1 dB per pixel, Shift 0.02 dB; double-click resets to 0 dB. One undo step on release.
      const { clip, track } = gainHit;
      st.selectTrack(track.id);
      st.selectClips([clip.id]);
      e.preventDefault();
      const now = performance.now();
      if (lastGainClick.current.id === clip.id && now - lastGainClick.current.at < 350) {
        lastGainClick.current = { id: "", at: 0 };
        if (Math.abs(clip.gainDb ?? 0) > 1e-6) void cmd("clip.audio_set", { clipId: clip.id, gainDb: 0 }, session.revision);
        return;
      }
      lastGainClick.current = { id: clip.id, at: now };
      const startDb = clip.gainDb ?? 0;
      const value = (dy: number, ev: PointerEvent) => Math.round(Math.max(-60, Math.min(12, startDb - dy * (ev.shiftKey ? 0.02 : 0.1))) * 100) / 100;
      e.currentTarget.setPointerCapture(e.pointerId);
      dragPointer(e, (_dx, dy, ev) => {
        if (Math.abs(dy) >= 1 || drag.current) drag.current = { kind: "gain", id: clip.id, db: value(dy, ev) };
      }, (_dx, dy, ev) => {
        const db = value(dy, ev);
        if (Math.abs(dy) < 1 || Math.abs(db - startDb) < 1e-6) { drag.current = null; return; }
        drag.current = { kind: "gain", id: clip.id, db };
        void cmd("clip.audio_set", { clipId: clip.id, gainDb: db }, session.revision).finally(() => { drag.current = null; });
      }, () => { drag.current = null; });
      return;
    }
    if (handle) {
      const { clip, track, side } = handle;
      st.selectTrack(track.id);
      st.selectClips([clip.id]);
      const other = fadeBoundary(clip, side === "in" ? "out" : "in");
      const min = side === "in" ? clip.startBeat : other;
      const max = side === "in" ? other : clip.startBeat + clip.lengthBeats;
      const anchor = fadeBoundary(clip, side);
      const boundary = (dx: number, ev: PointerEvent) => Math.max(min, Math.min(max,
        snapBeat(anchor + dx / view.current.ppb, ev.shiftKey ? snap : 0, session)));
      e.preventDefault();
      e.currentTarget.setPointerCapture(e.pointerId);
      dragPointer(e, (dx, _, ev) => {
        if (Math.abs(dx) >= 2 || drag.current) drag.current = { kind: "fade", id: clip.id, side, beat: boundary(dx, ev) };
      }, (dx, _, ev) => {
        const beat = boundary(dx, ev);
        if (Math.abs(dx) < 2 || Math.abs(beat - anchor) < 1e-8) { drag.current = null; return; }
        drag.current = { kind: "fade", id: clip.id, side, beat };
        const key = side === "in" ? "fadeInEndBeat" : "fadeOutStartBeat";
        void cmd("clip.audio_set", { clipId: clip.id, [key]: beat }, session.revision).finally(() => { drag.current = null; });
      }, () => { drag.current = null; });
      return;
    }

    const h = hit(x, y);
    const ti = rowIndexAt(y);
    if (tracks[ti]?.frozen) {
      st.selectTrack(tracks[ti].id);
      st.selectClips(h ? [h.clip.id] : [], null);
      if (tool !== "pointer") st.toast("解冻后可以编辑轨道片段");
      return;
    }

    if (tool === "split" && h) {
      const events = useStore.getState().snapEvents && !e.shiftKey ? eventBeats(session, [h.clip.id], transportRef.current.positionBeats) : undefined;
      const b = snapPoint(x2b(x), { grid: e.shiftKey ? 0 : snap, session, pixelsPerBeat: view.current.ppb, events });
      if (b > h.clip.startBeat && b < h.clip.startBeat + h.clip.lengthBeats) cmd("clip.split", { clipId: h.clip.id, beat: b });
      return;
    }
    if (tool === "mute" && h) { cmd("clip.mute", { clipId: h.clip.id, enabled: !h.clip.muted }); return; }
    if (h && h.clip.type === "audio" && (tool === "draw" || tool === "erase")) {
      // Clip gain envelope: pencil adds / drags points (Shift: no snap), right-click or eraser removes a point.
      const clip = h.clip;
      const row = rows.find((r) => r.t.id === h.track.id);
      if (row) {
        const top = rulerHeight + row.y - view.current.scrollY + 1.5 + 17, eh = row.th - 3 - 20;
        const env = [...((clip as { gainEnvelope?: GainPoint[] }).gainEnvelope ?? [])];
        const cx = (b: number) => b2x(clip.startBeat + b);
        const near = env.findIndex((pt) => Math.abs(cx(pt.beatInClip) - x) < 7 && Math.abs(dbToY(pt.gainDb, top, eh) - y) < 7);
        const save = (points: GainPoint[]) => cmd("clip.gain_envelope_set", { clipId: clip.id, points }).finally(() => { drag.current = null; });
        if (tool === "erase" || e.button === 2) {
          if (near >= 0) { e.preventDefault(); void save(env.filter((_, i) => i !== near)); return; }
          if (tool === "draw") return;
        } else {
          e.preventDefault();
          st.selectClips([clip.id]);
          const g = snap || 0.25;
          const beatAt = (px: number, free: boolean) => {
            const b = x2b(px) - clip.startBeat;
            return free ? b : snapBeat(clip.startBeat + b, g, session) - clip.startBeat;
          };
          let state = near >= 0 ? { points: env, index: near } : placePoint(env, -1, beatAt(x, e.shiftKey), yToDb(y, top, eh), clip.lengthBeats);
          drag.current = { kind: "genv", id: clip.id, points: state.points };
          dragPointer(e, (dx, dy, ev) => {
            state = placePoint(state.points, state.index, beatAt(x + dx, ev.shiftKey), yToDb(y + dy, top, eh), clip.lengthBeats);
            drag.current = { kind: "genv", id: clip.id, points: state.points };
          }, () => void save(state.points), () => { drag.current = null; });
          return;
        }
      }
    }
    if (tool === "erase") {
      const doomed = new Set<string>();
      if (h) doomed.add(h.clip.id);
      dragPointer(e, (dx, dy) => { const hh = hit(x + dx, y + dy); if (hh && !hh.track.frozen) doomed.add(hh.clip.id); }, () => { if (doomed.size) cmd("clip.delete", { clipIds: [...doomed] }); });
      return;
    }
    if (tool === "range" && tracks[ti]) {
      // Range tool: drag across time and tracks; a click without dragging clears the range.
      e.preventDefault();
      e.currentTarget.setPointerCapture(e.pointerId);
      const g = e.altKey ? 0 : snap;
      const anchor = Math.max(0, snapBeat(x2b(x), g, session));
      const order = tracks.map((t) => t.id);
      const pick = (yy: number) => Math.max(0, Math.min(tracks.length - 1, rowIndexAt(yy)));
      const extend = e.shiftKey && st.timeRange;
      let moved = false;
      dragPointer(e, (dx, dy, ev) => {
        if (!moved && Math.abs(dx) < 3 && Math.abs(dy) < 3) return;
        moved = true;
        const b = Math.max(0, snapBeat(x2b(x + dx), ev.altKey ? 0 : snap, session));
        const a0 = ti, a1 = pick(y + dy);
        const ids = order.slice(Math.min(a0, a1), Math.max(a0, a1) + 1);
        if (Math.abs(b - anchor) > 1e-9) st.set({ timeRange: { startBeat: Math.min(anchor, b), endBeat: Math.max(anchor, b), trackIds: ids } });
      }, () => {
        if (moved) return;
        if (extend && st.timeRange) {
          const r = st.timeRange;
          const ids = new Set([...r.trackIds, order[ti]]);
          st.set({ timeRange: { startBeat: Math.min(r.startBeat, anchor), endBeat: Math.max(r.endBeat, anchor), trackIds: order.filter((id) => ids.has(id)) } });
        } else st.set({ timeRange: null });
      });
      return;
    }
    if (tool === "draw" && !h && tracks[ti]) {
      const t = tracks[ti];
      if (t.kind !== "instrument") { st.toast("音频轨不能画 MIDI 片段，请在乐器轨上画"); return; }
      const g = snap || 1;
      const start = snapBeat(x2b(x), g, session, true);
      const length = Math.max(0.0625, barAt(start, session).end - start);
      drag.current = { kind: "draw", trackIndex: ti, start, length };
      dragPointer(e, (dx) => {
        const end = Math.max(start + 0.0625, snapBeat(x2b(x + dx), g, session));
        drag.current = { kind: "draw", trackIndex: ti, start, length: Math.abs(dx) > 4 ? end - start : length };
      }, async () => {
        const d = drag.current as Extract<Drag, { kind: "draw" }>;
        const r = await cmd<{ clipId: string }>("midi.add", { trackId: t.id, name: t.name, startBeat: d.start, lengthBeats: d.length, notes: [] });
        drag.current = null;
        if (r) useStore.setState({ selectedClipIds: [r.clipId], editClipId: r.clipId });
      });
      return;
    }

    if (!h) {
      if (tracks[ti]) st.selectTrack(tracks[ti].id);
      if (!e.ctrlKey && !e.shiftKey) st.selectClips([]);
      const base = e.ctrlKey || e.shiftKey ? st.selectedClipIds : [];
      drag.current = { kind: "rubber", x0: x, y0: y, x1: x, y1: y };
      dragPointer(e, (dx, dy) => {
        const d = { kind: "rubber" as const, x0: x, y0: y, x1: x + dx, y1: y + dy };
        drag.current = d;
        const b0 = x2b(Math.min(d.x0, d.x1)), b1 = x2b(Math.max(d.x0, d.x1));
        const t0 = rowIndexAt(Math.min(d.y0, d.y1)), t1 = rowIndexAt(Math.max(d.y0, d.y1));
        const ids = tracks.slice(Math.max(0, t0), t1 + 1).flatMap((t) => t.clips.filter((c) => c.startBeat < b1 && c.startBeat + c.lengthBeats > b0).map((c) => c.id));
        st.selectClips([...new Set([...base, ...ids])]);
      }, (dx, dy) => {
        drag.current = null;
        if (Math.abs(dx) < 3 && Math.abs(dy) < 3) cmd("transport.seek", { beat: Math.max(0, snapBeat(x2b(x), snap, session)) });
      });
      return;
    }

    const { clip, track, ti: clipTrack, edge } = h;
    st.selectTrack(track.id);
    let ids = st.selectedClipIds;
    if (e.ctrlKey) ids = ids.includes(clip.id) ? ids.filter((i) => i !== clip.id) : [...ids, clip.id];
    else if (!ids.includes(clip.id)) ids = [clip.id];
    if (clip.patternInstanceId) ids = e.ctrlKey && !ids.includes(clip.id)
      ? ids.filter((i) => !expandGroups(session, [clip.id]).includes(i)) : expandGroups(session, ids);
    st.selectClips(ids, clip.type === "midi" ? clip.id : st.editClipId);

    if (edge) {
      const end0 = clip.startBeat + clip.lengthBeats;
      drag.current = { kind: "resize", id: clip.id, start: clip.startBeat, length: clip.lengthBeats };
      const resizeEvents = st.snapEvents ? eventBeats(session, [clip.id], transportRef.current.positionBeats) : undefined;
      dragPointer(e, (dx, _dy, ev) => {
        const b = x2b(x + dx);
        const g = ev.shiftKey ? 0 : snap;
        const minLen = g && g !== 4 ? g : 0.0625;
        const at = (raw: number) => snapPoint(raw, { grid: g, session, pixelsPerBeat: view.current.ppb, events: ev.shiftKey ? undefined : resizeEvents });
        // Alt (Option) while dragging an audio clip's edge time-stretches it instead of trimming (Logic's Option-drag).
        const stretch = ev.altKey && clip.type === "audio";
        if (edge === "r") {
          const end = Math.max(clip.startBeat + minLen, at(b));
          drag.current = { kind: "resize", id: clip.id, start: clip.startBeat, length: end - clip.startBeat, stretch };
        } else {
          const start = Math.max(0, Math.min(end0 - minLen, at(b)));
          drag.current = { kind: "resize", id: clip.id, start, length: end0 - start, stretch };
        }
      }, () => {
        const d = drag.current as Extract<Drag, { kind: "resize" }>;
        if (d.start !== clip.startBeat || d.length !== clip.lengthBeats)
          cmd(d.stretch ? "clip.stretch" : "clip.resize", { clipId: clip.id, startBeat: d.start, lengthBeats: d.length }).finally(() => { drag.current = null; });
        else drag.current = null;
      });
      return;
    }

    // Ctrl+Alt drag inside an audio clip slips its content: the clip stays, the audio moves (Cubase's Ctrl+Alt drag,
    // Logic's Option+Command drag).
    if (clip.type === "audio" && e.ctrlKey && e.altKey && !track.frozen) {
      st.selectClips([clip.id], st.editClipId);
      drag.current = { kind: "slip", id: clip.id, dBeat: 0 };
      dragPointer(e, (dx, _dy, ev) => {
        const raw = dx / view.current.ppb, g = ev.shiftKey ? 0 : snap;
        drag.current = { kind: "slip", id: clip.id, dBeat: g && g !== 4 ? Math.round(raw / g) * g : raw };
      }, () => {
        const d = drag.current as Extract<Drag, { kind: "slip" }>;
        if (Math.abs(d.dBeat) > 1e-9)
          void cmd<{ clamped?: boolean }>("clip.slip", { clipId: clip.id, deltaBeats: d.dBeat }).then((r) => {
            if (r?.clamped) useStore.getState().toast("已滑到素材的尽头");
          }).finally(() => { drag.current = null; });
        else drag.current = null;
      }, () => { drag.current = null; });
      return;
    }

    const sel = ids.includes(clip.id) ? ids : [clip.id];
    if (tracks.some((t) => t.frozen && t.clips.some((c) => sel.includes(c.id)))) return;
    const clipsSel = tracks.flatMap((t) => t.clips).filter((c) => sel.includes(c.id));
    const minStart = Math.min(...clipsSel.map((c) => c.startBeat));
    const moveSnap = useStore.getState();
    const moveEvents = moveSnap.snapEvents ? eventBeats(session, sel, transportRef.current.positionBeats) : undefined;
    let moved = false;
    dragPointer(e, (dx, dy, ev) => {
      if (!moved && Math.abs(dx) < 3 && Math.abs(dy) < 3) return;
      moved = true;
      const g = ev.shiftKey ? 0 : snap;
      // The grabbed clip leads: its start or end may meet an event, else the grid (absolute or relative).
      const start = snapMove(clip.startBeat + dx / view.current.ppb, clip.startBeat, clip.lengthBeats,
        { grid: g, session, pixelsPerBeat: view.current.ppb, events: ev.shiftKey ? undefined : moveEvents, relative: moveSnap.snapRelative });
      const dBeat = Math.max(-minStart, start - clip.startBeat);
      const targetRow = Math.max(0, Math.min(tracks.length - 1, rowIndexAt(y + dy)));
      drag.current = { kind: "move", ids: sel, dBeat, dTrack: targetRow - clipTrack, copy: ev.altKey || ev.ctrlKey };
    }, async () => {
      const d = drag.current;
      if (!moved || d?.kind !== "move" || (d.dBeat === 0 && d.dTrack === 0 && !d.copy)) { drag.current = null; return; }
      if (d.dTrack !== 0 && clipsSel.some((c) => c.patternInstanceId)) {
        useStore.getState().toast("Pattern 片段固定在各自的轨道上，只能左右移动", "error");
        drag.current = null;
        return;
      }
      const destinations = onePerGroup(clipsSel).map((c) => {
        const owner = tracks.findIndex((t) => t.clips.some((x) => x.id === c.id));
        return { clip: c, target: tracks[Math.max(0, Math.min(tracks.length - 1, owner + d.dTrack))] };
      });
      if (destinations.some(({ target }) => isMixTrack(target.kind) || target.frozen)) {
        useStore.getState().toast("请把片段放在可编辑的音频轨或乐器轨。", "error");
        drag.current = null;
        return;
      }
      const newIds: string[] = [];
      for (const { clip: c, target } of destinations) {
        if (d.copy) {
          const r = await cmd<{ clipId: string; clipIds?: string[] }>("clip.duplicate", { clipId: c.id, startBeat: c.startBeat + d.dBeat, trackId: target.id });
          if (r) newIds.push(...(r.clipIds ?? [r.clipId]));
        } else await cmd("clip.move", { clipId: c.id, startBeat: c.startBeat + d.dBeat, trackId: target.id });
      }
      if (d.copy && newIds.length) useStore.getState().selectClips(newIds);
      drag.current = null;
    });
  };

  const onDoubleClick = (e: React.MouseEvent) => {
    const [x, y] = local(e);
    if (y < rulerHeight || tool !== "pointer") return;
    if (rowAt(y)?.inLane || hitFade(x, y) || hitGain(x, y)) return;
    const h = hit(x, y);
    if (h) {
      if (h.clip.player) openPlayer(h.clip.id, h.track.id);
      else if (h.clip.drumPatternId) openDrums(h.track.id, h.clip);
      else if (h.clip.midiTakeStack) openTakes(h.clip.id, h.track.id);
      else if (h.clip.type === "midi") set({ editClipId: h.clip.id, dock: "editor", dockOpen: true });
      else if (h.clip.takeStack) openTakes(h.clip.id, h.track.id);
      else openSampleEditor(h.clip.id, h.track.id);
      return;
    }
    const t = tracks[rowIndexAt(y)];
    if (t && t.kind === "instrument" && !t.frozen) createClipAt(t, barAt(x2b(x), session).start);
  };

  const onMouseMove = (e: React.MouseEvent) => {
    const [x, y] = local(e);
    hoverX.current = x;
    if (drag.current || cursor === "grabbing") return;
    if (y < LOOP_BAND) return setCursor("col-resize");
    if (y < rulerHeight) return setCursor("zoom-in");
    if (rowAt(y)?.inLane) return setCursor(tool === "erase" ? "pointer" : "crosshair");
    const h = hit(x, y);
    if (tracks[rowIndexAt(y)]?.frozen) return setCursor("default");
    if (tool === "draw") return setCursor(h ? "grab" : "crosshair");
    if (tool === "split") return setCursor(h ? "col-resize" : "default");
    if (tool === "erase" || tool === "mute") return setCursor(h ? "pointer" : "default");
    if (hitFade(x, y)) return setCursor("col-resize");
    if (hitGain(x, y)) return setCursor("ns-resize");
    setCursor(h?.edge ? "ew-resize" : h ? "grab" : "default");
  };

  const onContextMenu = (e: React.MouseEvent) => {
    e.preventDefault();
    if (e.altKey) return;
    const [x, y] = local(e);
    if (y < rulerHeight) {
      if (session) openMenu(e, rulerSongMapItems(Math.max(0, snapBeat(x2b(x), snap, session)), session));
      return;
    }
    if (rowAt(y)?.inLane) return;
    const h = hit(x, y);
    const st = useStore.getState();
    const beat = x2b(x);
    const rangeHere = st.timeRange && beat >= st.timeRange.startBeat && beat <= st.timeRange.endBeat
      && st.timeRange.trackIds.includes(tracks[rowIndexAt(y)]?.id ?? "");
    if (rangeHere) { openMenu(e, rangeMenuItems()); return; }
    if (h) {
      st.selectTrack(h.track.id);
      const ids = st.selectedClipIds.includes(h.clip.id) ? st.selectedClipIds : [h.clip.id];
      const midiTargets = st.session?.tracks.flatMap((track) => track.clips.filter((clip) => clip.type === "midi" && ids.includes(clip.id))
        .map((clip) => ({ clipId: clip.id }))) ?? [];
      if (!st.selectedClipIds.includes(h.clip.id)) st.selectClips(ids);
      if (h.track.frozen) {
        openMenu(e, [
          { label: "解冻轨道", icon: <I.Freeze />, action: () => cmd("track.unfreeze", { trackId: h.track.id }) },
          { label: "转为音频轨…", icon: <I.Wave />, action: () => openTrackRender(h.track.id, "bounce", [h.clip.id]) },
          { label: "缩放到所选", kbd: "Z", action: zoomToFit },
        ]);
        return;
      }
      openMenu(e, [
        ...(h.clip.type === "midi" ? [
          ...(h.clip.player ? [
            { label: "编辑演奏员", action: () => openPlayer(h.clip.id, h.track.id) },
            { label: "重新生成演奏", action: () => cmd("players.regenerate", { clipId: h.clip.id }) },
            { label: "转为 MIDI", action: () => cmd("players.convert", { clipId: h.clip.id }) },
          ] : [{ label: "AI 生成到所选片段…", action: () => openPlayer(h.clip.id, h.track.id) }]),
          ...(h.clip.midiTakeStack ? [{ label: "打开 MIDI 录次", icon: <I.Piano />, kbd: "双击", action: () => openTakes(h.clip.id, h.track.id) }] : []),
          { label: h.clip.drumPatternId ? "查看 MIDI 音符" : "在钢琴卷帘中编辑", icon: <I.Piano />,
            kbd: h.clip.drumPatternId || h.clip.midiTakeStack ? undefined : "双击",
            action: () => set({ editClipId: h.clip.id, dock: "editor", dockOpen: true }) },
          { label: h.clip.drumPatternId ? "编辑共享节奏" : "在步进格中编辑", icon: <I.Midi />, kbd: h.clip.drumPatternId ? "双击" : undefined,
            action: () => h.clip.drumPatternId ? openDrums(h.track.id, h.clip) : set({ selectedClipIds: [h.clip.id], editClipId: h.clip.id, dock: "steps", dockOpen: true }) },
          ...(h.clip.patternId ? [
            { header: "Pattern" },
            { label: "编辑 Pattern", icon: <I.Grid />, note: "改动会同步到所有放置处", action: () => openPattern(h.clip.patternId) },
            { label: "独立为变奏", action: () => cmd<{ patternId: string }>("pattern.make_unique", { instanceId: h.clip.patternInstanceId })
              .then((r) => r && useStore.setState({ patternEditId: r.patternId })) },
            { label: "解除为普通 MIDI", note: "音符保留，不再跟随 Pattern", action: () => cmd("pattern.detach", { instanceId: h.clip.patternInstanceId }) },
            { sep: true as const },
          ] : (() => {
            const blocker = synthesizeBlocker(st.session, ids);
            return ids.length > 1 || !blocker ? [{ label: "合成 Pattern", icon: <I.Grid />, disabled: !!blocker, note: blocker ?? "所选片段变成一个跨轨 Pattern",
              action: () => cmd<{ patternId: string; clipIds: string[] }>("pattern.from_clips", { clipIds: ids })
                .then((r) => { if (r) { useStore.getState().selectClips(r.clipIds); openPattern(r.patternId); } }) }] : [];
          })()),
          { label: "从 MIDI 提取律动…", icon: <I.Note />, action: () => openGroove({ mode: "capture", source: { clipId: h.clip.id } }) },
          { label: "对所选 MIDI 应用律动…", icon: <I.Magnet />, action: () => openGroove({ mode: "apply", targets: midiTargets }) },
            ...(!h.clip.player ? midiToolItems(h.clip, ids) : []),
        ] : [
          ...(h.clip.takeStack ? [{ label: "打开录次", icon: <I.Wave />, kbd: "双击", action: () => openTakes(h.clip.id, h.track.id) }] : []),
          ...(!h.clip.takeStack ? [{ label: "采样编辑", icon: <I.Wave />, kbd: "双击", action: () => openSampleEditor(h.clip.id, h.track.id) }] : []),
          ...(!h.clip.takeStack ? [{ label: "在 Warp 中对齐音频", icon: <I.Wave />, action: () => openWarp(h.clip.id, h.track.id) }] : []),
          ...(!h.clip.takeStack ? [{ label: "检测音频起音…", icon: <I.Scissors />, action: () => openWarp(h.clip.id, h.track.id, "transients") }] : []),
          ...(!h.clip.takeStack && !h.clip.warp ? [{ label: "剥离静音…", icon: <I.Scissors />, note: "按电平把静音切掉，留下有声音的部分",
            action: () => openStripSilence(h.clip.id) }] : []),
          ...(["in", "out"] as const).map((side) => {
            // Fade curve right on the clip, like Logic / Cubase (the inspector keeps the numbers).
            const current = side === "in" ? h.clip.fadeInCurve : h.clip.fadeOutCurve;
            const names: [string, string][] = [["linear", "线性"], ["equal_power", "等功率"], ["slow", "慢起"], ["smooth", "平滑 S 形"]];
            return { label: `${side === "in" ? "淡入" : "淡出"}曲线：${names.find(([k]) => k === (current ?? "linear"))?.[1] ?? "线性"}…`, icon: <I.Wave />,
              action: () => openMenu({ clientX: e.clientX, clientY: e.clientY }, [{ header: side === "in" ? "淡入曲线" : "淡出曲线" },
                ...names.map(([curve, name]) => ({ label: name, checked: (current ?? "linear") === curve,
                  action: () => void cmd("clip.audio_set", { clipId: h.clip.id, [side === "in" ? "fadeInCurve" : "fadeOutCurve"]: curve }) }))]) };
          }),
          ...audioProcessItems(h.clip, !!session?.recording),
          { label: "分析音频 / 转为 MIDI…", icon: <I.Note />, action: () => openAudioAnalysis(h.clip.id) },
          { label: "分析歌曲（拍点 / 速度 / 和弦）…", icon: <I.Sparkle />, action: () => openSongAnalysis(h.clip.id) },
          { label: "分离音轨…", icon: <I.Wave />, action: () => openStemSeparation(h.clip.id) },
          { label: "编辑人声音高", icon: <I.Note />, action: () => openPitch(h.clip.id, h.track.id) },
          { label: "ARA 插件…", icon: <I.Chain />, action: () => openAra(h.clip.id, h.track.id) },
          ...(!h.clip.warp ? [{ label: "添加音频录次…", icon: <I.Plus />, action: () => importTake(h.clip.id) }] : []),
          ...(crossfadePair(st.session, ids) ? [{ label: "交叉淡变…", icon: <I.Wave />, kbd: "X", action: () => openCrossfade(ids) }] : []),
          { label: "片段增益和淡入淡出", icon: <I.Wave />, action: () => set({ selectedClipIds: [h.clip.id], inspectorOpen: true }) },
        ]),
        { label: "智能速度…", icon: <I.Wave />, action: () => openSmartTempo(h.clip.id) },
        { label: "转为音频轨…", icon: <I.Wave />, action: () => openTrackRender(h.track.id, "bounce", ids) },
        { label: "复制一份", kbd: "Ctrl+D", action: () => duplicateClips(ids) },
        { label: ids.length > 1 ? `重复 ${ids.length} 个片段…` : "重复…", note: "接在后面复制多份", action: () => openRepeat(ids) },
        { label: ids.length > 1 ? `复制 ${ids.length} 个片段` : "复制", kbd: "Ctrl+C", action: () => void copySelectedClips(false) },
        { label: "剪切", kbd: "Ctrl+X", action: () => void copySelectedClips(true) },
        { label: `${pasteLabel()}到这里`, disabled: !canPaste(), note: canPaste() ? undefined : "剪贴板是空的",
          action: () => void paste({ trackId: h.track.id, beat: snapBeat(beat, snap, session) }) },
        ...(ids.length > 1 ? (() => {
          // Cross-track batch: every action is one host request and one undo step.
          const located = batchEdit.selectedClips(st.session, ids);
          const at = snapBeat(beat, snap, session);
          const split = batchEdit.splitAt(located, at);
          const audio = located.filter((c) => c.clip.type === "audio").length;
          return [
            { label: `在此处拆分所选片段（${split ? (split.params.clipIds as string[]).length : 0} 个）`, icon: <I.Scissors />, disabled: !split,
              note: split ? undefined : "所选片段都不跨过这个位置", action: () => runBatch(split) },
            { label: h.clip.muted ? `取消静音（${ids.length} 个）` : `静音（${ids.length} 个）`, icon: <I.MuteTool />, action: () => runBatch(batchEdit.setMuted(located, !h.clip.muted)) },
            { label: "所选整体升高半音", note: "音频移调，MIDI 移动音符；一次撤销", action: () => runBatch(batchEdit.transpose(located, 1)) },
            { label: "所选整体降低半音", action: () => runBatch(batchEdit.transpose(located, -1)) },
            ...(audio ? [
              { label: `音频增益 +1 dB（${audio} 个）`, action: () => runBatch(batchEdit.offsetGain(located, 1)) },
              { label: `音频增益 −1 dB（${audio} 个）`, action: () => runBatch(batchEdit.offsetGain(located, -1)) },
              { label: `标准化到 −1 dB（${audio} 个）`, action: () => runBatch(batchEdit.normalize(located, -1)) },
            ] : []),
            { label: "按序号重命名…", action: async () => {
              const base = await askText({ title: "按序号重命名所选片段", label: "名称（会依次加上 1、2、3…）", value: h.clip.name, ok: "重命名",
                hint: "顺序：从上面的轨道到下面的轨道，同一轨道从左到右。" });
              if (base) await runBatch(batchEdit.renameSeries(located, base));
            } },
            { label: "批量设置增益和淡入淡出…", icon: <I.Wave />, note: "在检查器里同时编辑所选片段", action: () => set({ inspectorOpen: true }) },
          ];
        })() : [
          { label: "在此处拆分", icon: <I.Scissors />, disabled: !!h.clip.patternId, note: h.clip.patternId ? "先解除 Pattern 才能拆分" : undefined, action: () => cmd("clip.split", { clipId: h.clip.id, beat: snapBeat(beat, snap, session) }) },
          { label: h.clip.muted ? "取消静音" : "静音", icon: <I.MuteTool />, action: () => cmd("clip.mute", { clipId: h.clip.id, enabled: !h.clip.muted }) },
        ]),
        ...(h.clip.type === "midi" && !h.clip.player ? [{ label: "量化到 1/16", action: () => cmd("midi.quantize", { clipIds: midiTargets.map(target => target.clipId), grid: 0.25 }) }] : []),
        { label: "缩放到所选", kbd: "Z", action: zoomToFit },
        { sep: true },
        { label: "删除", icon: <I.Trash />, kbd: "Del", danger: true, action: () => cmd("clip.delete", { clipIds: ids }) },
      ]);
      return;
    }
    const t = tracks[rowIndexAt(y)];
    openMenu(e, [
      ...(t && !isMixTrack(t.kind) && !t.frozen ? [
        ...(canPaste() && (clipboardKind() !== "notes" || t.kind === "instrument") ? [{ label: `${pasteLabel()}到这里`, kbd: "Ctrl+V", note: clipboardKind() === "notes" ? "会新建一个 MIDI 片段" : undefined,
          action: () => void paste({ trackId: t.id, beat: snapBeat(beat, snap, session) }) }] : []),
        ...(t.kind === "instrument" ? [{ label: "新建 MIDI 片段", icon: <I.Midi />, action: () => createClipAt(t, barAt(beat, session).start) }] : []),
        { label: "导入音频到这里…", icon: <I.Wave />, action: () => importAudio(t.id, snapBeat(beat, snap || 1, session, true)) },
        { sep: true } as MenuItem,
      ] : []),
      ...trackCreationItems,
      { sep: true },
      { label: "缩放到全部", kbd: "Z", action: zoomToFit },
    ]);
  };

  const onWheel = (e: React.WheelEvent) => {
    const [x] = local(e);
    if (e.ctrlKey && e.shiftKey) zoomV(th * Math.pow(1.0015, -e.deltaY));
    else if (e.ctrlKey) zoomTo(ppb * Math.pow(1.0018, -e.deltaY), x);
    else if (e.altKey) zoomV(th * Math.pow(1.0015, -e.deltaY));
    else if (e.shiftKey || Math.abs(e.deltaX) > Math.abs(e.deltaY)) setScrollX((v) => Math.max(0, v + (e.deltaX || e.deltaY) / ppb));
    else setScrollY((v) => clampScrollY(v + e.deltaY));
  };

  // ----- track list: drag headers to reorder / into folders, rubber-band selection -----
  const listRef = useRef<HTMLDivElement>(null);
  const [headerDrag, setHeaderDrag] = useState<{ line?: number; into?: string } | null>(null);
  const [marquee, setMarquee] = useState<{ y0: number; y1: number } | null>(null);
  const onListPointerDown = (e: React.PointerEvent) => {
    const target = e.target as HTMLElement;
    if (target.closest("button, input, select, textarea, .knob, .vmeter, [role=button]")) return;
    const list = listRef.current; if (!list) return;
    const yAt = (clientY: number) => clientY - list.getBoundingClientRect().top + view.current.scrollY;
    const head = target.closest<HTMLElement>(".track-head");
    const all = view.current.rows;
    if (!head) {
      // Empty space: draw a box to select several tracks (Ctrl adds to the selection).
      const y0 = yAt(e.clientY), base = e.ctrlKey || e.metaKey ? useStore.getState().selectedTrackIds : [];
      setMarquee({ y0, y1: y0 });
      dragPointer(e, (_dx, _dy, ev) => {
        const y1 = yAt(ev.clientY);
        setMarquee({ y0, y1 });
        const lo = Math.min(y0, y1), hi = Math.max(y0, y1);
        const hit = all.filter((r) => r.y + r.h > lo && r.y < hi).map((r) => r.t.id);
        useStore.getState().selectTracks([...base, ...hit], hit.at(-1) ?? base.at(-1) ?? null);
      }, () => setMarquee(null), () => setMarquee(null));
      return;
    }
    const id = head.dataset.trackId!;
    const startY = e.clientY;
    let drop: TrackDrop | null = null, moved = false;
    const plainClick = !(e.ctrlKey || e.metaKey || e.shiftKey);
    dragPointer(e, (_dx, _dy, ev) => {
      if (!moved && Math.abs(ev.clientY - startY) < 5) return;
      moved = true;
      document.body.classList.add("dragging-tracks");
      const y = yAt(ev.clientY);
      const row = all.find((r) => y >= r.y && y < r.y + r.h);
      if (!row) { drop = { before: null, folderId: null }; setHeaderDrag({ line: (all.at(-1)?.y ?? 0) + (all.at(-1)?.h ?? 0) }); return; }
      const rel = (y - row.y) / row.h;
      if (row.t.kind === "folder" && rel > .3 && rel < .7 && row.t.id !== id) { drop = { into: row.t.id }; setHeaderDrag({ into: row.t.id }); return; }
      const after = rel >= .5;
      const index = all.indexOf(row);
      const next = after ? all[index + 1] : row;
      // Below an expanded folder header means "first inside the folder".
      const folderId = after && row.t.kind === "folder" && next?.t.folderId === row.t.id ? row.t.id : (next ?? row).t.folderId ?? null;
      drop = { before: next ? next.t.id : null, folderId: next ? folderId : null };
      setHeaderDrag({ line: after ? row.y + row.h : row.y });
    }, () => {
      document.body.classList.remove("dragging-tracks");
      setHeaderDrag(null);
      const st = useStore.getState();
      if (!moved) { if (plainClick && st.selectedTrackIds.length > 1) st.selectTrack(id); return; }
      const order = st.session?.tracks.map((t) => t.id) ?? [];
      const ids = (st.selectedTrackIds.includes(id) ? st.selectedTrackIds : [id]).slice().sort((a, b) => order.indexOf(a) - order.indexOf(b));
      if (drop) void moveTracks(ids, drop);
    }, () => { document.body.classList.remove("dragging-tracks"); setHeaderDrag(null); });
  };

  const onDragOver = (e: React.DragEvent) => {
    if (e.dataTransfer.types.includes(TRACK_DRAG_TYPE)) { e.preventDefault(); return; }
    if (!e.dataTransfer.types.includes("application/x-afm-plugin") && !e.dataTransfer.types.includes("Files") && !e.dataTransfer.types.includes(SAMPLE_DRAG)) return;
    e.preventDefault();
    const [, y] = local(e);
    setDropTrack(tracks[rowIndexAt(y)]?.id ?? "new");
  };
  const onDrop = async (e: React.DragEvent) => {
    const draggedTrack = e.dataTransfer.getData(TRACK_DRAG_TYPE);
    if (draggedTrack) {
      e.preventDefault(); const [,y] = local(e);
      const action = folderDropAction(session?.tracks ?? [], draggedTrack, tracks[rowIndexAt(y)] ?? null);
      if (action) await cmd(action.method, action.params);
      return;
    }
    const sample = e.dataTransfer.getData(SAMPLE_DRAG);
    if (sample) {
      e.preventDefault(); setDropTrack(null);
      const [x, y] = local(e);
      const target = tracks[rowIndexAt(y)];
      const item = JSON.parse(sample) as LibraryItem;
      await dropSample(item, { trackId: target && !isMixTrack(target.kind) && !target.frozen ? target.id : null,
        kind: target?.kind, startBeat: snapBeat(Math.max(0, x2b(x)), snap || 1, session) });
      return;
    }
    const data = e.dataTransfer.getData("application/x-afm-plugin");
    setDropTrack(null);
    const files = Array.from(e.dataTransfer.files);
    if (files.length) {
      e.preventDefault();
      const [x, y] = local(e);
      if (files.length !== 1) { useStore.getState().toast("每次请拖入一个音频或 MIDI 文件", "error"); return; }
      if (isAudioSampleFile(files[0])) {
        const target = tracks[rowIndexAt(y)];
        try {
          if (target?.kind === "audio") await withUploadedSample(files[0], ({ path }) => cmd("audio.import", {
            trackId: target.id, path, startBeat: snapBeat(Math.max(0, x2b(x)), snap || 1, session),
          }));
          else await dropSamplerFile(files[0], target?.kind === "instrument" ? { trackId: target.id } : {});
        } catch (error) { useStore.getState().toast(error instanceof Error ? error.message : String(error), "error"); }
        return;
      }
      await dropMidiFile(files[0], snapBeat(Math.max(0, x2b(x)), snap || 1, session, true));
      return;
    }
    if (!data) return;
    e.preventDefault();
    const p = JSON.parse(data) as PluginChoice;
    const [, y] = local(e);
    await addPlugin(p, tracks[rowIndexAt(y)]?.id ?? null);
  };

  const maxScrollX = Math.max(0, contentBeats - laneW() / ppb);
  const thumbW = Math.min(100, Math.max(6, (laneW() / (contentBeats * ppb)) * 100));
  const hSlider = Math.log(ppb / PPB_MIN) / Math.log(PPB_MAX / PPB_MIN);

  const autoColorTracks = async () => {
    const { session, toast } = useStore.getState();
    if (!session || session.recording || applyingColors) return;
    const colors = automaticTrackColors(session.tracks);
    if (colors.length === 0) { toast("轨道已按用途配色"); return; }
    setApplyingColors(true);
    try {
      const result = await cmd<{ changed: number }>("track.color_batch", { tracks: colors }, session.revision);
      if (result) toast(`已按用途为 ${result.changed} 条轨道配色 · 可撤销`);
    } finally {
      setApplyingColors(false);
    }
  };

  return (
    <div className="arranger">
      <div className="arr-toolbar">
        <button className="btn small" onClick={() => openAddTrack("instrument")} title="添加乐器轨：选择音源和设置 (Ctrl+T)"><I.Plus size={13} />乐器轨</button>
        <button className="btn small" onClick={() => openAddTrack("audio")} title="添加音频轨：选择输入和设置 (Ctrl+Shift+T)"><I.Plus size={13} />音频轨</button>
        <button className="btn small" onClick={() => openPlayer()} title="创建跟随和弦与段落的鼓手、贝斯或键盘"><I.Note size={13} />AI 演奏员</button>
        <button className="btn small" onClick={() => openArrange()} title="按工程里的和弦一键编曲：新建贝斯、键盘、鼓、Pad、主旋律等轨道并写好 MIDI"><I.Midi size={13} />按和弦编曲</button>
        <button className="btn small" onClick={createFolder} title="将所选轨道放入新文件夹，可拖入或移出">文件夹</button>
        <button className="btn small" onClick={() => openSongMap()} title="管理段落标记和拍号"><I.Flag size={13} />歌曲结构</button>
        <button className="btn small" onClick={autoColorTracks}
          disabled={!tracks.length || !!session?.recording || applyingColors}
          title="按用途给所有轨道配色，可一次撤销"><I.Palette size={13} />自动配色</button>
        <span className="vsep" />
        <span className="label">网格</span>
        <SnapPicker />
        <button className={"btn icon small" + (follow ? " on" : "")} title="播放时自动翻页" onClick={() => set({ follow: !follow })}><I.Follow size={14} /></button>
        <div style={{ flex: 1 }} />
        <label className="zoom" title="水平缩放：Ctrl+滚轮，或在标尺上上下拖动；快捷键 G / H">
          <I.ZoomH size={14} />
          <input type="range" min={0} max={1} step={0.001} value={hSlider}
            onChange={(e) => zoomTo(PPB_MIN * Math.pow(PPB_MAX / PPB_MIN, parseFloat(e.target.value)))} />
        </label>
        <label className="zoom" title="垂直缩放（轨道高度）：Alt+滚轮；快捷键 Shift+G / Shift+H">
          <I.ZoomV size={14} />
          <input type="range" min={TH_MIN} max={TH_MAX} step={1} value={th} onChange={(e) => zoomV(parseFloat(e.target.value))} />
        </label>
        <button className="btn small" title="缩放到所选片段，未选时显示全部 (Z)" onClick={zoomToFit}>适应</button>
      </div>
      <div className="arr-body">
        <div className="headers" style={{ width: headerWidth }}>
          <div className="headers-resize" title="拖动调整轨道名称栏宽度 · 双击恢复默认"
            onPointerDown={(e) => {
              if (e.button !== 0) return;
              e.preventDefault(); e.stopPropagation();
              const w0 = headerWidth;
              let last = w0;
              document.body.classList.add("resizing-cols");
              dragPointer(e, (dx) => { last = Math.round(Math.max(HEADER_W_MIN, Math.min(HEADER_W_MAX, w0 + dx))); setHeaderWidth(last); },
                () => { document.body.classList.remove("resizing-cols"); saveHeaderWidth(last); });
            }}
            onDoubleClick={() => saveHeaderWidth(HEADER_W_DEFAULT)} />
          <div className="ruler-pad" style={{ height: rulerHeight }}>
            <TrackListHeader session={session} height={rulerHeight} trackHeight={th} setTrackHeight={zoomV}
              reveal={(trackId) => { const row = rows.find((r) => r.t.id === trackId); if (row) setScrollY(clampScrollY(row.y - th)); }}
              bands={(() => {
                const bands: Band[] = []; let top = LOOP_BAND;
                const add = (label: string, height: number, open?: () => void) => { if (height) { bands.push({ label, top, height, open }); top += height; } };
                add("标记", markerHeight, () => openSongMap({ page: "markers" }));
                add("拍号", signatureHeight, () => openSongMap({ page: "meter" }));
                add("速度", tempoHeight, () => openSongMap({ page: "tempo" }));
                add("和弦", session?.harmony?.chords.length ? 22 : 0, () => openHarmony());
                add("调式", session?.harmony?.keys.length ? 18 : 0, () => openHarmony());
                return bands;
              })()} />
            {session?.punch?.enabled && <span className="label tl-punch" title="在时间标尺顶边拖动补录区间，Shift 可精确定位">补录</span>}
          </div>
          <div className="list" ref={listRef} onWheel={onWheel} onPointerDown={(e) => { if (e.button === 1) startPan(e); else if (e.button === 0) onListPointerDown(e); }}>
            {headerDrag?.line !== undefined && <div className="track-drop-line" style={{ top: headerDrag.line - scrollY }} />}
            {marquee && <div className="track-marquee" style={{ top: Math.min(marquee.y0, marquee.y1) - scrollY, height: Math.abs(marquee.y1 - marquee.y0) }} />}
            {rows.map((r) => (
              <TrackHeader key={r.t.id} track={r.t} index={r.i} top={r.y - scrollY} height={r.th} lane={r.lane} selected={selectedTrackIds.includes(r.t.id)} count={tracks.length} dropInto={headerDrag?.into === r.t.id} />
            ))}
            <div className="add-track-row" style={{ top: totalH - scrollY }}>
              <button className="btn small" style={{ flex: 1 }} onClick={(e) => openMenu(e, trackCreationItems)}><I.Plus size={13} />添加轨道</button>
            </div>
          </div>
        </div>
        <div className="lanes" ref={lanesRef} style={{ cursor }}
          onPointerDown={onPointerDown} onDoubleClick={onDoubleClick} onMouseMove={onMouseMove} onMouseLeave={() => { hoverX.current = null; }}
          onMouseDown={(e) => { if (e.button === 1) e.preventDefault(); }}
          onContextMenu={onContextMenu} onWheel={onWheel}
          onDragOver={onDragOver} onDragLeave={() => setDropTrack(null)} onDrop={onDrop}
          title={tool === "pointer" ? "中键拖动平移视图 · Ctrl+滚轮水平缩放 · Alt+滚轮垂直缩放 · 双击空白处新建片段" : undefined}>
          <canvas ref={canvas} />
          {session && rows.flatMap((row) => row.t.clips.filter((clip) => selClips.includes(clip.id)).map((clip) =>
            <SmartTempoClipBeats key={clip.id} clip={clip} session={session} top={row.y + rulerHeight - scrollY + row.th - 18} ppb={ppb} scroll={scrollX} />))}
          <canvas ref={liveRef} className="arr-live-take" aria-hidden="true" />
          <div ref={playheadRef} className="arr-playhead" style={{ top: barTop }} aria-hidden="true" />
          {session && <SongMapBands session={session} scroll={scrollX} ppb={ppb} top={LOOP_BAND} />}
          {tracks.length === 0 && (
            <div className="roll-empty" style={{ top: rulerHeight }}>
              <div>
                <div style={{ fontSize: 14, color: "var(--text-2)", marginBottom: 6 }}>空工程</div>
                <div>点「乐器轨」添加第一条轨道，或把左边的音源拖到这里</div>
              </div>
            </div>
          )}
          {thumbW < 100 && (
            <div className="hscroll" onPointerDown={(e) => {
              e.stopPropagation();
              const w = laneW();
              const v0 = maxScrollX ? scrollX / maxScrollX : 0;
              dragPointer(e, (dx) => setScrollX(Math.max(0, Math.min(1, v0 + dx / (w * (1 - thumbW / 100)))) * maxScrollX));
            }}>
              <div className="thumb" style={{ left: `${(maxScrollX ? scrollX / maxScrollX : 0) * (100 - thumbW)}%`, width: `${thumbW}%` }} />
            </div>
          )}
        </div>
      </div>
    </div>
  );
}

function SnapPicker() {
  const snap = useStore((s) => s.snap);
  const auto = useStore((s) => s.snapAuto);
  const events = useStore((s) => s.snapEvents);
  const relative = useStore((s) => s.snapRelative);
  const ppb = useStore((s) => s.pxPerBeat);
  const set = useStore((s) => s.set);
  const opts: [Snap, string, string?][] = [[4, "小节"], [1, "1/4"], [0.5, "1/8"], [0.25, "1/16"], [0.125, "1/32"],
    [2 / 3, "1/4T", "四分音符三连音"], [1 / 3, "1/8T", "八分音符三连音"], [1 / 6, "1/16T", "十六分音符三连音"], [0, "关"]];
  const shown = effectiveGrid(snap, auto, ppb);
  const label = opts.find(([v]) => Math.abs(v - shown) < 1e-9)?.[1] ?? (shown === 2 ? "1/2" : shown === 0.0625 ? "1/64" : "");
  return (
    <div className="seg" title="吸附网格（拖动时按住 Shift 临时关闭吸附）">
      <button className={"btn" + (auto ? " on" : "")} title={`自动：按缩放选择网格${auto ? `，当前 ${label}` : ""}`} onClick={() => set({ snapAuto: !auto })}>自动</button>
      {opts.map(([v, l, tip]) => <button key={l} className={"btn" + (!auto && Math.abs(snap - v) < 1e-9 ? " on" : "")} title={tip}
        onClick={() => set({ snap: v, snapAuto: false })}>{l}</button>)}
      <button className={"btn" + (events ? " on" : "")} title="吸附到事件：片段边缘、标记、循环区间和播放头（8 像素内）" onClick={() => set({ snapEvents: !events })}>事件</button>
      <button className={"btn" + (relative ? " on" : "")} title="相对网格：移动片段时按整格移动，保留它与网格的原有偏移" onClick={() => set({ snapRelative: !relative })}>相对</button>
    </div>
  );
}

export function toggleLane(t: Track, param?: string) {
  const st = useStore.getState();
  const lanes = { ...st.autoLanes };
  if (lanes[t.id] && !param) delete lanes[t.id];
  else lanes[t.id] = param ?? t.automation?.[0]?.param ?? "volume";
  st.set({ autoLanes: lanes });
}

const LaneHeader = memo(function LaneHeader({ track }: { track: Track }) {
  const lane = useStore((s) => s.autoLanes[track.id]);
  const [params, setParams] = useState<AutomationParam[]>(paramCache.get(track.id) ?? []);
  useEffect(() => { loadParams(track.id, true).then(setParams); }, [track.id, track.plugins.length, track.sends?.length, lane]);
  const has = new Set(track.automation?.map((a) => a.param));
  const cur = track.automation?.find((a) => a.param === lane);
  return (
    <div className="autolane" style={{ ["--lane-h" as any]: LANE_H + "px" }}>
      <Select className="input" value={lane} onChange={(e) => toggleLane(track, e.target.value)} title="选择要自动化的参数">
        {!params.some((p) => p.param === lane) && <option value={lane}>{cur?.name ?? lane}</option>}
        {params.map((p) => <option key={p.param} value={p.param} title={p.restriction}>{has.has(p.param) ? "● " : ""}{p.name}{p.writable === false ? "（受限）" : ""}</option>)}
      </Select>
      {cur && <button className="btn flat icon small" disabled={params.find((p) => p.param === lane)?.writable === false}
        title={params.find((p) => p.param === lane)?.restriction || "清除这条自动化曲线"} onClick={() => cmd("automation.set", { trackId: track.id, param: lane, points: [] })}><I.Trash size={12} /></button>}
      <button className="btn flat icon small" title="收起自动化" onClick={() => toggleLane(track)}><I.X size={12} /></button>
    </div>
  );
});

/** Lower-edge handle: drag to resize this track (and the other selected ones); Ctrl+drag resizes all tracks; double-click resets. */
const HEADER_WIDTH_KEY = "afm.trackHeaderWidth";
const HEADER_W_DEFAULT = 236, HEADER_W_MIN = 170, HEADER_W_MAX = 520;

function TrackResizeHandle({ track, height }: { track: Track; height: number }) {
  const ids = (all: boolean) => all ? (useStore.getState().session?.tracks.map((x) => x.id) ?? []) : selectionFor(track.id);
  return <div className="track-resize" title="拖动调整轨道高度 · Ctrl+拖动调整全部轨道 · 双击恢复默认"
    onPointerDown={(e) => {
      if (e.button !== 0) return;
      e.stopPropagation(); e.preventDefault();
      const all = e.ctrlKey || e.metaKey;
      const targets = ids(all);
      const h0 = height;
      let last = h0;
      document.body.classList.add("resizing-rows");
      dragPointer(e, (_dx, dy) => {
        last = Math.round(Math.max(28, Math.min(400, h0 + dy)));
        useTrackResize.setState(Object.fromEntries(targets.map((id) => [id, last])), true);
      }, async () => {
        document.body.classList.remove("resizing-rows");
        if (last !== h0) await cmd("track.view", { trackIds: targets, height: last });
        useTrackResize.setState({}, true);
      });
    }}
    onDoubleClick={(e) => { e.stopPropagation(); void cmd("track.view", { trackIds: ids(e.ctrlKey || e.metaKey), height: null }); }}
    onClick={(e) => e.stopPropagation()} />;
}

const TrackHeader = memo(function TrackHeader({ track: t, index, top, height, lane, selected, count, dropInto }: { track: Track; index: number; top: number; height: number; lane: string | null; selected: boolean; count: number; dropInto?: boolean }) {
  // An armed track's meter shows its input alone (also while stopped), with the peak of the last 1.5 s held as a
  // tick and a clip light at the top that stays lit after an over until clicked, as in Logic / Cubase.
  const level = () => {
    const input = t.armed ? inputLevel(t.id) : null;
    if (input) return { g: input.peak, hold: input.hold, clip: input.clip };
    const v = getMeters().tracks[t.id] ?? [0, 0];
    return { g: Math.max(v[0], v[1]), hold: 0, clip: false };
  };
  const meterRef = useCanvas((ctx, w, h) => {
    const { g, hold, clip } = level();
    const led = t.armed ? 4 : 0, body = h - led;
    const toY = (gain: number) => Math.max(0, Math.min(1, ((gain > 0 ? 20 * Math.log10(gain) : -100) + 60) / 66)) * body;
    const lit = toY(g);
    const grad = ctx.createLinearGradient(0, h, 0, led);
    grad.addColorStop(0, "#2fbf6a"); grad.addColorStop(0.75, "#9be15d"); grad.addColorStop(0.88, "#f2c94c"); grad.addColorStop(0.95, "#ff4d4f");
    ctx.fillStyle = grad;
    ctx.fillRect(0, h - lit, w, lit);
    if (hold > 0) { ctx.fillStyle = "#2f3a3f"; ctx.fillRect(0, Math.round(h - toY(hold)), w, 1.5); }
    if (led) { ctx.fillStyle = clip ? "#ff4d4f" : "rgba(127,127,127,.25)"; ctx.fillRect(0, 0, w, led - 1); }
  }, {
    pauseOffscreen: true,
    signature: () => { const { g, hold, clip } = level(); return [g, hold, clip ? 1 : 0, t.armed ? 1 : 0]; },
  });
  const inputTitle = () => {
    const input = t.armed ? inputLevel(t.id) : null;
    return input ? `输入电平 峰值 ${peakDb(input.hold)} dBFS${input.clip ? " · 削波过（点击清除红灯）" : ""}` : undefined;
  };
  const instruments = leafPlugins(t.plugins).filter((p) => p.type === "instrument");
  const instrument = instruments[0];
  const failedPlugin = leafPlugins(t.plugins).find((p) => pluginFaultLabel(p));
  const showDevices = () => showDeviceChain(t.id);
  const hasAuto = (t.automation?.length ?? 0) > 0;
  const canBounce = canBounceTrack(t, useStore.getState().session);
  const unfreeze = () => cmd("track.unfreeze", { trackId: t.id });
  const menu = (e: React.MouseEvent) => openMenu(e, [
    { header: t.name },
    ...folderMenuItems(t),
    ...instruments.map((p) => ({ label: `打开 ${p.name} 界面`, icon: <I.Window />,
      disabled: !p.hasEditor || !p.ready || !!p.error, action: () => openPluginEditor(p) })),
    { label: "显示设备链", icon: <I.Chain />, action: showDevices },
    ...(!isMixTrack(t.kind) ? [{ label: "轨道版本…", icon: <I.Layers />, action: () => openTrackVersions(t.id) }] : []),
    ...(t.kind === "instrument" ? [{ label: "MIDI 回溯录音…", icon: <I.Note />, kbd: "Shift+R", action: () => openMidiRecall(t.id) }] : []),
    ...(t.kind === "instrument" && !t.frozen ? [{ label: "按和弦配 MIDI…", icon: <I.Midi />, action: () => openArrange(t.id) }] : []),
    ...(t.frozen ? [{ label: "解冻轨道", icon: <I.Freeze />, action: unfreeze }] : !isMixTrack(t.kind) ? [{
      label: "冻结轨道…", icon: <I.Freeze />, disabled: !canBounce || t.canFreeze === false, action: () => openTrackRender(t.id, "freeze"),
    }] : []),
    ...(canBounce ? [{ label: "转为音频轨…", icon: <I.Wave />, action: () => openTrackRender(t.id, "bounce") }] : []),
    ...(() => {
      // Several tracks selected: duplicate and rename them together (one undo step each).
      const picked = batchEdit.selectedTracks(useStore.getState().session, selectionFor(t.id)).filter((x) => x.kind !== "folder");
      if (picked.length < 2) return [{ label: "复制轨道", icon: <I.Plus />, action: () => cmd("track.duplicate", { trackId: t.id }) }];
      return [
        { label: `复制所选 ${picked.length} 条轨道`, icon: <I.Plus />, action: () => runBatch(batchEdit.duplicateTracks(picked)) },
        { label: `按序号重命名 ${picked.length} 条轨道…`, action: async () => {
          const base = await askText({ title: "按序号重命名所选轨道", label: "名称（会依次加上 1、2、3…）", value: t.name, ok: "重命名" });
          if (base) await runBatch(batchEdit.renameTracks(picked, base));
        } },
      ];
    })(),
    ...(t.kind !== "vca" ? [{ label: t.enabled === false ? "启用轨道" : "禁用轨道", icon: <I.Power />,
      note: t.enabled === false ? undefined : "停止处理这条轨，主输出和耳返里都没有它", action: () => cmd("track.enable", { trackId: t.id, enabled: t.enabled === false }) }] : []),
    { label: lane ? "收起自动化" : "显示自动化", kbd: "A", action: () => toggleLane(t) },
    ...(!isMixTrack(t.kind) && !t.frozen ? [{ sep: true } as const, ...monitorMenuItems(t, () => selectionFor(t.id))] : []),
    { sep: true },
    { label: "上移", disabled: index === 0, action: () => cmd("track.move", { trackId: t.id, index: index - 1 }) },
    { label: "下移", disabled: index === count - 1, action: () => cmd("track.move", { trackId: t.id, index: index + 1 }) },
    { sep: true },
    ...(t.kind !== "folder" ? [(() => {
      const ids = selectionFor(t.id).filter((id) => useStore.getState().session?.tracks.find((x) => x.id === id)?.kind !== "folder");
      return { label: ids.length > 1 ? `删除所选 ${ids.length} 条轨道` : "删除轨道", danger: true, icon: <I.Trash />,
        note: ids.length > 1 ? "一次撤销即可全部恢复" : undefined,
        action: async () => ids.length > 1
          ? runBatch(batchEdit.deleteTracks(batchEdit.selectedTracks(useStore.getState().session, ids)))
          : void await cmd("track.delete", { trackId: t.id }) };
    })()] : []),
  ]);
  return (
    <div data-track-id={t.id} className={"track-head" + (selected ? " selected" : "") + (dropInto ? " drop-into" : "") + (t.automationWriting ? " automation-writing" : "") + (t.enabled === false ? " track-disabled" : "")} style={{ top, height: height + (lane ? LANE_H : 0), paddingLeft: (t.folderDepth ?? 0) * 8 }}
      onPointerDown={(e) => { if (e.button === 0 || e.button === 2) pointerSelect(t, e, useStore.getState().session?.tracks.map((x) => x.id) ?? []); }} onContextMenu={menu}>
      <div className="main" style={{ height, flex: "none" }}>
        <TrackResizeHandle track={t} height={height} />
        <div className="num">{index + 1}</div>
          <FolderToggle track={t} />
        <div className="color" style={{ background: t.color }} />
        {(() => {
          // Logic / Cubase layout: the name owns the first row; the buttons get their own row once the track is tall
          // enough, and the instrument (or device chain) a third. A short track keeps the name and M/S/R only.
          const layout = height < 40 ? "compact" : height < 66 ? "two" : "three";
          const toggles = <>
            {layout !== "compact" && <AutomationMode track={t} />}
            <button className={"toggle m" + (t.muted ? " on" : "")} title="静音 (M)" onClick={(e) => { e.stopPropagation(); const enabled = !t.muted; for (const id of selectionFor(t.id)) void cmd("track.mute", { trackId: id, enabled }); }}>M</button>
            {t.kind !== "return" && <button className={"toggle s" + (t.solo ? " on" : "")} title="独奏" onClick={(e) => { e.stopPropagation(); const enabled = !t.solo; for (const id of selectionFor(t.id)) void cmd("track.solo", { trackId: id, enabled }); }}>S</button>}
            {(!isMixTrack(t.kind) || t.kind === "folder") && !t.frozen && <button className={"toggle r" + (t.armed ? " on" : "")} title="录音准备" onClick={(e) => { e.stopPropagation(); const enabled = !t.armed; for (const id of selectionFor(t.id)) void cmd("track.arm", { trackId: id, enabled }); }}>R</button>}
            {!isMixTrack(t.kind) && !t.frozen && (t.armed || (t.monitor ?? "auto") !== "auto") && <MonitorButton track={t} ids={() => selectionFor(t.id)} />}
            {layout !== "compact" && <button className={"toggle a" + (lane ? " on" : "")} title={"自动化 (A)" + (hasAuto ? " · 这条轨道已有自动化" : "")} onClick={(e) => { e.stopPropagation(); toggleLane(t); }}
              style={hasAuto && !lane ? { color: "var(--accent)" } : undefined}>A</button>}
          </>;
          const editorButton = failedPlugin ? <PluginFault plugin={failedPlugin} compact /> : t.frozen
            ? <button className="toggle frozen-indicator" title="已冻结 · 点击解冻" onClick={unfreeze}><I.Freeze size={12} /></button>
            : instrument && <button className="toggle" title={editorLabel(instrument)} disabled={!instrument.hasEditor || !instrument.ready || !!instrument.error}
              onClick={() => openPluginEditor(instrument)}><I.Window size={12} /></button>;
          const gain = <span className="gain">{t.gainDb <= -99 ? "-∞" : t.gainDb.toFixed(1)} dB</span>;
          return <div className={"body " + layout}>
            <div className="row name-row">
              <span className="kind" title={`${trackKindNames[t.kind]}轨`}>{t.kind === "instrument" ? <I.Note size={13} />
                : t.kind === "group" ? <I.Folder size={13} /> : t.kind === "return" ? <I.Chain size={13} /> : <I.Wave size={13} />}</span>
              <div className="tname" title={t.name}><EditableText value={t.name} onCommit={(name) => cmd("track.rename", { trackId: t.id, name })} /></div>
              {layout === "compact" ? toggles : layout === "two" && editorButton}
            </div>
            {layout !== "compact" && <div className="row controls-row">{toggles}<span className="grow" />{gain}</div>}
            {layout === "three" && <div className="row">
              {t.frozen ? <button className="track-plugin frozen-indicator" title="已冻结 · 点击解冻" onClick={unfreeze}>
                <I.Freeze size={12} /><span>已冻结</span>
              </button> : failedPlugin ? <PluginFault plugin={failedPlugin} compact /> : instrument ? <button className="track-plugin" title={editorLabel(instrument)} aria-label={editorLabel(instrument)}
                disabled={!instrument.hasEditor || !instrument.ready || !!instrument.error} onClick={() => openPluginEditor(instrument)}>
                <I.Window size={12} /><span>{instrument.name}</span>
              </button> : t.plugins.length > 0
                ? <button className="track-plugin" title="显示设备链" onClick={showDevices}><I.Chain size={12} /><span>设备</span></button>
                : <span className="sub">{t.kind === "instrument" ? "无音源 · 从浏览器拖入" : trackKindNames[t.kind]}</span>}
            </div>}
          </div>;
        })()}
        <div className="vmeter" onPointerEnter={(e) => { e.currentTarget.title = inputTitle() ?? ""; }} onClick={t.armed ? (e) => { e.stopPropagation(); resetInputClip(t.id); } : undefined}><canvas ref={meterRef} /></div>
      </div>
      {lane && <LaneHeader track={t} />}
    </div>
  );
});

// ---------- shared actions ----------
export const trackCreationItems: MenuItem[] = [
  { label: "新建乐器轨…", icon: <I.Piano />, kbd: "Ctrl+T", action: () => openAddTrack("instrument") },
  { label: "新建音频轨…", icon: <I.Wave />, kbd: "Ctrl+Shift+T", action: () => openAddTrack("audio") },
  { label: "新建分组轨…", icon: <I.Folder />, action: () => openAddTrack("group") },
  { label: "新建返回轨…", icon: <I.Chain />, action: () => openAddTrack("return") },
];

export async function addTrack(kind: TrackKind) {
  const s = useStore.getState().session;
  const n = (s?.tracks.filter((t) => t.kind === kind).length ?? 0) + 1;
  const pal = trackColors();
  const r = await cmd<{ trackId: string }>("track.add", { name: `${trackKindNames[kind]} ${n}`, kind, color: pal[(s?.tracks.length ?? 0) % pal.length] });
  if (r) useStore.getState().selectTrack(r.trackId);
}

export async function createClipAt(t: Track, beat: number, dock: "editor" | "steps" = "editor") {
  const s = useStore.getState().session;
  const firstEnd = barAt(beat, s).end;
  const end = dock === "steps" ? firstEnd : barAt(firstEnd, s).end;
  const r = await cmd<{ clipId: string }>("midi.add", { trackId: t.id, name: t.name, startBeat: beat,
    lengthBeats: Math.max(0.0625, end - beat), notes: [] });
  if (r) useStore.setState({ selectedClipIds: [r.clipId], editClipId: r.clipId, dock, dockOpen: true });
}

export async function duplicateClips(ids: string[]) {
  const s = useStore.getState().session;
  if (!s) return;
  if (s.tracks.some((t) => t.frozen && t.clips.some((c) => ids.includes(c.id)))) {
    useStore.getState().toast("解冻后可以复制片段", "error");
    return;
  }
  const clips = s.tracks.flatMap((t) => t.clips).filter((c) => ids.includes(c.id));
  if (!clips.length) return;
  const start = Math.min(...clips.map((c) => c.startBeat));
  const end = Math.max(...clips.map((c) => c.startBeat + c.lengthBeats));
  const out: string[] = [];
  for (const c of onePerGroup(clips)) {
    const r = await cmd<{ clipId: string; clipIds?: string[] }>("clip.duplicate", { clipId: c.id, startBeat: c.startBeat + (end - start) });
    if (r) out.push(...(r.clipIds ?? [r.clipId]));
  }
  useStore.getState().selectClips(out);
}

export async function importAudio(trackId?: string, beat = 0) {
  const path = await backend.dialog("import_audio", "导入音频");
  if (!path) return;
  let id = trackId;
  const t = useStore.getState().session?.tracks.find((x) => x.id === id);
  if (!id || t?.kind !== "audio") {
    const r = await cmd<{ trackId: string }>("track.add", { name: path.split(/[\\/]/).pop()!.replace(/\.[^.]+$/, ""), kind: "audio" });
    id = r?.trackId;
  }
  if (id) cmd("audio.import", { trackId: id, path, startBeat: beat });
}

export function useSelectedTrack() {
  return useStore((st) => st.session?.tracks.find((t) => t.id === st.selectedTrackId) ?? null);
}
