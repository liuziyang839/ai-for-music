import { sliceMidiPoints } from "./mockMidiExport";
import type { AutomationLane, AutomationPoint, Clip, ClipGainPoint, EditRange, Session, Track } from "./types";

const epsilon = 1e-8;
const clone = <T,>(value: T): T => structuredClone(value);
const endOf = (clip: Clip) => clip.startBeat + clip.lengthBeats;

export function editNumber(value: unknown, name: string, min: number, max: number): number {
  if (typeof value !== "number" || !Number.isFinite(value)) throw new Error("Missing number: " + name);
  if (value < min || value > max) throw new Error("Out of range: " + name);
  return value;
}

function gainAt(points: ClipGainPoint[], beat: number): number {
  const i = points.findIndex((point) => point.beatInClip >= beat);
  if (i < 0) return points.at(-1)!.gainDb;
  if (i === 0) return points[i].gainDb;
  const a = points[i - 1], b = points[i];
  return a.gainDb + (b.gainDb - a.gainDb) * (beat - a.beatInClip) / (b.beatInClip - a.beatInClip);
}

export function setMockClipGain(clip: Clip, points: ClipGainPoint[]) {
  if (clip.type !== "audio") throw new Error("Audio clip required");
  if (!Array.isArray(points) || points.length > 10000)
    throw new Error("Clip gain points must be an array of at most 10000 points");
  const result = points.map((point) => ({
    beatInClip: editNumber(point?.beatInClip, "beatInClip", 0, clip.lengthBeats),
    gainDb: editNumber(point?.gainDb, "gainDb", -120, 48),
  })).sort((a, b) => a.beatInClip - b.beatInClip);
  if (result.some((point, i) => i > 0 && point.beatInClip === result[i - 1].beatInClip))
    throw new Error("Clip gain point beats must be unique");
  if (result.length) clip.gainEnvelope = result;
  else delete clip.gainEnvelope;
  return true;
}

export function setMockCurves(track: Track, param: string, changes: { index: number; curve: number }[]) {
  const lane = track.automation?.find((item) => item.param === param);
  if (!Array.isArray(changes) || changes.length < 1 || changes.length > 10000)
    throw new Error("Curve updates require 1 to 10000 points");
  const seen = new Set<number>();
  const values = changes.map((point) => {
    const index = editNumber(point?.index, "index", 0, (lane?.points.length ?? 0) - 2);
    if (!Number.isInteger(index)) throw new Error("index must be an integer");
    if (seen.has(index)) throw new Error("Automation point indices must be unique");
    seen.add(index);
    return { index, curve: editNumber(point?.curve, "curve", -1, 1) };
  });
  for (const { index, curve } of values) {
    const point = lane!.points[index];
    point.curve = curve;
    delete point.curveWindow;
  }
  return true;
}

export function mockClipSlice(clip: Clip, start: number, end: number, id: string,
                              timeAt: (beat: number) => number, beatAt: (seconds: number) => number): Clip {
  const from = start - clip.startBeat, to = end - clip.startBeat;
  const piece: Clip = { ...clone(clip), id, startBeat: start, lengthBeats: end - start, offsetBeats: clip.offsetBeats + from };
  if (clip.controllers) piece.controllers = sliceMidiPoints(clip.controllers, from, to);
  if (clip.notes) piece.notes = clip.notes.flatMap((note) => {
    const first = Math.max(note.startBeat, from);
    const last = Math.min(note.startBeat + note.lengthBeats, to);
    if (first >= last) return [];
    const result = { ...note, startBeat: first - from, lengthBeats: last - first };
    if (note.startBeat < from) delete result.startsBeforeClip;
    return [result];
  });
  if (clip.gainEnvelope?.length) {
    const points = clip.gainEnvelope;
    piece.gainEnvelope = [
      { beatInClip: 0, gainDb: gainAt(points, from) },
      ...points.filter((point) => point.beatInClip > from && point.beatInClip < to)
        .map((point) => ({ ...point, beatInClip: point.beatInClip - from })),
      { beatInClip: end - start, gainDb: gainAt(points, to) },
    ];
  }
  if (clip.type === "audio") {
    const first = timeAt(start), last = timeAt(end), clipStart = timeAt(clip.startBeat), clipEnd = timeAt(endOf(clip));
    const fadeIn = clip.fadeInRange ?? { startBeat: clip.startBeat, endBeat: beatAt(clipStart + (clip.fadeInMs ?? 0) / 1000) };
    const fadeOut = clip.fadeOutRange ?? { startBeat: beatAt(clipEnd - (clip.fadeOutMs ?? 0) / 1000), endBeat: endOf(clip) };
    piece.fadeInMs = 1000 * Math.max(0, Math.min(last, timeAt(fadeIn.endBeat)) - Math.max(first, timeAt(fadeIn.startBeat)));
    piece.fadeOutMs = 1000 * Math.max(0, Math.min(last, timeAt(fadeOut.endBeat)) - Math.max(first, timeAt(fadeOut.startBeat)));
    piece.fadeInRange = piece.fadeInMs ? fadeIn : undefined;
    piece.fadeOutRange = piece.fadeOutMs ? fadeOut : undefined;
  }
  return piece;
}

type ClipTiming = { duration: number; fades: Partial<Record<"fadeInRange" | "fadeOutRange", [number, number]>> };

function clipTiming(clip: Clip, timeAt: (beat: number) => number): ClipTiming | undefined {
  if (clip.type !== "audio" || clip.warp) return undefined;
  const origin = timeAt(clip.startBeat);
  const fades: ClipTiming["fades"] = {};
  for (const field of ["fadeInRange", "fadeOutRange"] as const) {
    const range = clip[field];
    if (range) fades[field] = [timeAt(range.startBeat) - origin, timeAt(range.endBeat) - origin];
  }
  return { duration: timeAt(endOf(clip)) - origin, fades };
}

export function relocateMockClip(clip: Clip, start: number, timeAt: (beat: number) => number, beatAt: (seconds: number) => number,
                                timing = clipTiming(clip, timeAt)) {
  const delta = start - clip.startBeat;
  if (timing) {
    const seconds = timeAt(start);
    clip.lengthBeats = beatAt(seconds + timing.duration) - start;
    for (const field of ["fadeInRange", "fadeOutRange"] as const) {
      const range = timing.fades[field];
      if (range) clip[field] = {
        startBeat: beatAt(seconds + range[0]), endBeat: beatAt(seconds + range[1]),
      };
    }
  } else {
    for (const field of ["fadeInRange", "fadeOutRange"] as const) {
      const range = clip[field];
      if (range) clip[field] = { startBeat: range.startBeat + delta, endBeat: range.endBeat + delta };
    }
  }
  clip.startBeat = start;
}

function curveValue(first: AutomationPoint, last: AutomationPoint, alpha: number) {
  const { start = 0, end = 1, from = first.value, to = last.value } = first.curveWindow ?? {};
  const x = start + (end - start) * alpha;
  const c = first.curve ?? 0;
  if (x <= 0 || from === to) return from;
  if (x >= 1) return to;
  if (c === 0) return from + (to - from) * x;
  const bend = Math.max(0, 2 * Math.abs(c) - 1);
  const x1 = c > 0 ? bend : 0, x2 = c < 0 ? 1 - bend : 1;
  if (x <= x1) return from;
  if (x >= x2) return to;
  const y1 = c < 0 ? from + bend * (to - from) : from;
  const y2 = c > 0 ? to + bend * (from - to) : to;
  const xb = (1 + c) / 2, yb = from + (to - from) * (1 - c) / 2;
  const a = x1 - 2 * xb + x2, b = 2 * (xb - x1);
  const t = 2 * (x - x1) / (b + Math.sqrt(b * b + 4 * a * (x - x1)));
  return (1 - t) ** 2 * y1 + 2 * t * (1 - t) * yb + t ** 2 * y2;
}

function append(points: AutomationPoint[], point: AutomationPoint) {
  const previous = points.at(-1);
  if (previous?.beat === point.beat && previous.value === point.value) points[points.length - 1] = point;
  else points.push(point);
}

function sliceLane(points: AutomationPoint[], start: number, end: number, timeAt: (beat: number) => number) {
  if (!points.length || end <= start) return [];
  const last = Number.isFinite(end) ? end : Math.max(start, points.at(-1)!.beat);
  let index = points.findIndex((point) => point.beat > start);
  if (index === -1) index = points.length;
  const alphaAt = (beat: number, a: AutomationPoint, b: AutomationPoint) =>
    (timeAt(beat) - timeAt(a.beat)) / (timeAt(b.beat) - timeAt(a.beat));
  const valueAt = (beat: number) => {
    const a = points[index - 1], b = points[index];
    if (!a) return b.value;
    if (!b || a.beat === beat) return a.value;
    return curveValue(a, b, alphaAt(beat, a, b));
  };
  const out: AutomationPoint[] = [{ beat: start, value: valueAt(start), curve: 0 }];
  for (let at = start; at < last;) {
    const a = points[index - 1], b = points[index];
    const next = Math.min(last, b?.beat ?? last);
    let value = valueAt(next);
    if (a && b && a.curve) {
      const outgoing = out.at(-1)!;
      outgoing.curve = a.curve;
      const first = alphaAt(at, a, b), stop = alphaAt(next, a, b);
      if (a.curveWindow || first !== 0 || stop !== 1) {
        const { start = 0, end = 1, from = a.value, to = b.value } = a.curveWindow ?? {};
        outgoing.curveWindow = { start: start + (end - start) * first, end: start + (end - start) * stop, from, to };
      }
      if (next === b.beat && a.curve === 1) value = curveValue(a, b, 1 - Number.EPSILON);
    }
    append(out, { beat: next, value, curve: 0 });
    at = next;
    while (at < end && points[index]?.beat === at) append(out, { beat: at, value: points[index++].value, curve: 0 });
  }
  return out;
}

export interface MockRangeClipboard {
  sourceStart: number;
  duration: number;
  slots: { id: string; offset: number; clips: { clip: Clip; timing?: ClipTiming }[]; lanes: AutomationLane[] }[];
}

export function mockRange(session: Session, method: string,
                          p: { range?: EditRange; atBeat?: number; trackId?: string; insert?: boolean; close?: boolean },
                          clipboard: MockRangeClipboard | undefined, uid: () => string,
                          timeAt: (beat: number) => number, beatAt: (seconds: number) => number,
                          hasParameter: (trackId: string, param: string) => boolean, isMixer: (kind: Track["kind"]) => boolean) {
  if (session.recording) throw new Error("Stop recording before range editing");
  const order = clone(session.tracks);
  const paste = method === "range.paste", copy = method === "range.copy", cut = method === "range.cut";
  const remove = cut || method === "range.delete", insert = method === "range.insert_silence";
  const split = method === "range.split", duplicate = method === "range.duplicate";
  const placing = paste || duplicate;
  const trackIndex = (id: unknown) => {
    const index = order.findIndex((track) => track.id === id);
    if (index < 0) throw new Error("Track not found");
    return index;
  };
  const flag = (key: "insert" | "close") => {
    if (p[key] === undefined) return false;
    if (typeof p[key] !== "boolean") throw new Error(key + " must be boolean");
    return p[key];
  };
  const right = insert || (paste && flag("insert"));
  const left = method === "range.delete" && flag("close");
  const assertClip = (clip: Clip) => {
    if ("patternId" in clip || "patternInstanceId" in clip) throw new Error("Detach the pattern instance before editing its range");
  };
  const crop = (clip: Clip, first: number, last: number, id: string) => {
    assertClip(clip);
    if (first === clip.startBeat && last === endOf(clip)) return { ...clone(clip), id };
    if ((first > clip.startBeat && timeAt(first) - timeAt(clip.startBeat) < 0.001)
        || (last < endOf(clip) && timeAt(endOf(clip)) - timeAt(last) < 0.001) || timeAt(last) - timeAt(first) < 0.001)
      throw new Error("Cannot split clip (split is too close to an edge)");
    return mockClipSlice(clip, first, last, id, timeAt, beatAt);
  };
  let tracks: Track[];
  let start: number, end: number;
  let data = clipboard;
  if (paste) {
    if (!data) throw new Error("Range clipboard is empty");
    start = editNumber(p.atBeat, "atBeat", 0, 1000000);
    end = start + data.duration;
    const base = p.trackId === undefined ? -1 : trackIndex(p.trackId);
    tracks = data.slots.map((slot) => {
      const track = order[base < 0 ? trackIndex(slot.id) : base + slot.offset];
      if (!track) throw new Error("Not enough destination tracks for the range");
      return track;
    });
  } else {
    const range = p.range;
    start = editNumber(range?.startBeat, "startBeat", 0, 1000000);
    end = editNumber(range?.endBeat, "endBeat", 0, 1000000);
    if (end - start <= epsilon) throw new Error("Range must have positive length");
    const ids = range?.trackIds;
    let selected: number[] = [];
    if (ids !== undefined && ids !== "*") {
      if (!Array.isArray(ids) || ids.length > 512) throw new Error("Range trackIds must be an array or '*'");
      if (!ids.every((id) => typeof id === "string")) throw new Error("Range trackIds must contain track IDs");
      selected = ids.map(trackIndex);
      if (new Set(selected).size !== selected.length) throw new Error("Range track IDs must be unique");
    }
    tracks = order.filter((_, i) => !selected.length || selected.includes(i));
    if (!tracks.length) throw new Error("No tracks in range");
  }
  if (copy || cut || duplicate) {
    const base = order.indexOf(tracks[0]);
    data = { sourceStart: start, duration: end - start, slots: tracks.map((track) => ({
      id: track.id, offset: order.indexOf(track) - base,
      clips: track.clips.flatMap((clip) => {
        const first = Math.max(start, clip.startBeat), last = Math.min(end, endOf(clip));
        if (last - first <= epsilon) return [];
        const piece = crop(clip, first, last, clip.id);
        return [{ clip: piece, timing: clipTiming(piece, timeAt) }];
      }),
      lanes: (track.automation ?? []).flatMap((lane) => {
        const points = sliceLane(lane.points, start, end, timeAt);
        return points.length ? [{ ...lane, points: points.map((point) => ({ ...point, beat: point.beat - start })) }] : [];
      }),
    })) };
    if (copy) return data;
    if (duplicate) {
      start = end;
      end += data.duration;
    }
  }
  const width = end - start;
  for (const [index, track] of tracks.entries()) {
    if (track.frozen) throw new Error("Unfreeze the track to edit clips");
    const slot = placing ? data!.slots[index] : undefined;
    if (slot?.clips.length && isMixer(track.kind)) throw new Error("Mixer channels do not contain clips");
    for (const lane of slot?.lanes ?? [])
      if (!hasParameter(track.id, lane.param)) throw new Error("Destination track has no matching automation parameter: " + lane.param);
    if (remove || split || right) track.clips = track.clips.flatMap((clip) => {
      const first = clip.startBeat, last = endOf(clip);
      if (last <= start + epsilon || (!left && !right && first >= end - epsilon)) return [clip];
      if (split && first >= start - epsilon && last <= end + epsilon) return [clip];
      const boundaries = (right ? [start] : [start, end]).filter((beat) => beat > first + epsilon && beat < last - epsilon);
      const ends = [...boundaries, last];
      return ends.flatMap((stop, i) => {
        const from = i === 0 ? first : boundaries[i - 1];
        if (remove && from >= start - epsilon && from < end - epsilon) return [];
        const piece = crop(clip, from, stop, i === 0 ? clip.id : uid());
        if (right && from >= start - epsilon) relocateMockClip(piece, from + width, timeAt, beatAt);
        if (left && from >= end - epsilon) relocateMockClip(piece, from - width, timeAt, beatAt);
        return [piece];
      });
    });
    for (const { clip, timing } of slot?.clips ?? []) {
      const placed = { ...clone(clip), id: uid() };
      relocateMockClip(placed, start + clip.startBeat - data!.sourceStart, timeAt, beatAt, timing);
      track.clips.push(placed);
    }
    if (split) continue;
    const lanes = new Map((track.automation ?? []).map((lane) => [lane.param, lane]));
    for (const lane of slot?.lanes ?? [])
      if (!lanes.has(lane.param)) lanes.set(lane.param, { ...lane, points: [] });
    for (const [id, lane] of lanes) {
      const incoming = slot?.lanes.find((item) => item.param === id);
      if (!incoming && (lane.points.length === 0 || (placing && !right))) continue;
      const old = lane.points.length ? lane.points : [{
        beat: start, value: id === "pan" ? (track.pan + 1) / 2 : track.gainDb <= -100 ? 0 : Math.min(1, Math.exp((track.gainDb - 6) / 20)),
      }];
      const points = sliceLane(old, 0, start, timeAt);
      if (incoming) {
        for (const point of incoming.points) append(points, { ...point, beat: start + point.beat });
      } else if (!left) {
        const boundary = sliceLane(old, start, Infinity, timeAt)[0].value;
        append(points, { beat: start, value: boundary, curve: 0 });
        append(points, { beat: end, value: boundary, curve: 0 });
      }
      for (const point of sliceLane(old, right ? start : end, Infinity, timeAt))
        append(points, { ...point, beat: point.beat + (right ? width : left ? -width : 0) });
      lanes.set(id, { ...lane, points });
    }
    if (lanes.size) track.automation = Array.from(lanes.values());
  }
  session.tracks = order;
  return cut ? data : clipboard;
}
