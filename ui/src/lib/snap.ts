// Arranger snapping beyond a fixed grid: an adaptive ("auto") grid that follows the zoom, magnetic
// snapping to events (clip edges, markers, loop, playhead) and Cubase-style relative grid moves.
// Pure functions, unit-tested in ui/tests/snap.mjs.
import type { Session } from "../bridge/types";
import { barAt, snapBeat, snapTo } from "./music";

/** Musical grids the auto mode chooses from (beats = quarter notes), coarse to fine. */
export const AUTO_GRIDS = [4, 2, 1, 0.5, 0.25, 0.125, 0.0625];
/** Smallest on-screen grid spacing the auto mode allows. */
export const AUTO_MIN_PIXELS = 12;
/** How close (pixels) the pointer must be to an event for magnetic snapping. */
export const EVENT_PIXELS = 8;

/** The grid actually used: the chosen value, or under auto the finest grid at least AUTO_MIN_PIXELS wide. */
export function effectiveGrid(snap: number, auto: boolean, pixelsPerBeat: number): number {
  if (!auto) return snap;
  for (let i = AUTO_GRIDS.length - 1; i >= 0; i--) if (AUTO_GRIDS[i] * pixelsPerBeat >= AUTO_MIN_PIXELS) return AUTO_GRIDS[i];
  return AUTO_GRIDS[0];
}

/** Every beat position worth snapping to, except the clips being dragged. Sorted, de-duplicated. */
export function eventBeats(session: Session | null, exclude: Iterable<string> = [], playhead?: number): number[] {
  if (!session) return [];
  const skip = new Set(exclude);
  const out: number[] = [];
  for (const track of session.tracks)
    for (const clip of track.clips) if (!skip.has(clip.id)) out.push(clip.startBeat, clip.startBeat + clip.lengthBeats);
  for (const marker of session.markers ?? []) { out.push(marker.startBeat); if (marker.endBeat != null) out.push(marker.endBeat); }
  if (session.loop?.enabled) out.push(session.loop.startBeat, session.loop.endBeat);
  if (playhead !== undefined && Number.isFinite(playhead)) out.push(playhead);
  return [...new Set(out.filter((b) => Number.isFinite(b) && b >= 0).map((b) => Math.round(b * 1e6) / 1e6))].sort((a, b) => a - b);
}

/** The event nearest to `beat` if it lies within EVENT_PIXELS on screen. */
export function nearestEvent(beat: number, events: number[], pixelsPerBeat: number): number | undefined {
  let best: number | undefined, distance = EVENT_PIXELS / Math.max(1e-9, pixelsPerBeat);
  for (const event of events) {
    const d = Math.abs(event - beat);
    if (d <= distance) { best = event; distance = d; }
  }
  return best;
}

export type SnapContext = {
  grid: number;               // effective grid (beats), 0 = off
  session: Session | null;
  pixelsPerBeat: number;
  events?: number[];          // magnetic targets (empty / undefined = off)
};

/** Snap one position (a resize edge, a split point, a range end): an event within reach wins, else the grid. */
export function snapPoint(raw: number, ctx: SnapContext): number {
  const hit = ctx.events?.length ? nearestEvent(raw, ctx.events, ctx.pixelsPerBeat) : undefined;
  return hit ?? snapBeat(raw, ctx.grid, ctx.session);
}

/**
 * New start for a clip being moved from `original` towards `raw`. Either edge may meet an event (the closer
 * one wins); otherwise the grid applies — to the start position, or with `relative` to the distance moved,
 * so a clip that starts off the grid keeps its offset.
 */
export function snapMove(raw: number, original: number, length: number, ctx: SnapContext & { relative?: boolean }): number {
  if (ctx.events?.length) {
    const startHit = nearestEvent(raw, ctx.events, ctx.pixelsPerBeat);
    const endHit = nearestEvent(raw + length, ctx.events, ctx.pixelsPerBeat);
    const viaStart = startHit !== undefined ? startHit : undefined;
    const viaEnd = endHit !== undefined ? endHit - length : undefined;
    if (viaStart !== undefined && (viaEnd === undefined || Math.abs(viaStart - raw) <= Math.abs(viaEnd - raw))) return viaStart;
    if (viaEnd !== undefined) return viaEnd;
  }
  if (!ctx.grid) return raw;
  if (ctx.relative) {
    // Bar grid: move by whole bars of the clip's own meter (4 beats when the meter is unknown).
    const step = ctx.grid === 4 ? barLengthAt(original, ctx.session) : ctx.grid;
    return original + snapTo(raw - original, step);
  }
  return snapBeat(raw, ctx.grid, ctx.session);
}

function barLengthAt(beat: number, session: Session | null): number {
  const bar = barAt(beat, session);
  return Math.max(1e-6, bar.end - bar.start);
}
