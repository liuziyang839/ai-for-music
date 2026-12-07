import type { Session, SessionInput, TrackKind } from "../bridge/types";

export const trackKindNames: Record<TrackKind, string> = { instrument: "乐器", audio: "音频", group: "分组", return: "返回", instrument_output: "音源输出", folder: "文件夹", vca: "VCA" };
export const isMixTrack = (kind: TrackKind) => kind === "group" || kind === "return" || kind === "instrument_output" || kind === "folder" || kind === "vca";

export function inputLabel(input: SessionInput) {
  const channels = input.channels;
  if (input.type !== "audio" || !channels?.length) return input.name;
  const format = channels.length === 1 ? "单声道" : channels.length === 2 ? "立体声" : "多声道";
  // The interface's own jack names when the driver gives them and they say more than the number ("IN 1 Hi-Z").
  const names = (input.channelNames ?? []).map((name) => name.trim()).filter((name) => name && !/^(input|in|输入)\s*\d+$/i.test(name));
  return `输入 ${channels.join(" + ")}${names.length ? " · " + names.join(" + ") : ""}（${format}）`;
}

const NAMES = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"];
export const noteName = (pitch: number) => NAMES[pitch % 12] + (Math.floor(pitch / 12) - 1);
export const isBlackKey = (pitch: number) => [1, 3, 6, 8, 10].includes(pitch % 12);

const tolerance = 1e-8;

export function barAt(position: number, s: Session | null) {
  const beat = Number.isFinite(position) ? Math.max(0, position) : 0;
  const map = s?.timeSignatureMap;
  let low = 0;
  let high = (map?.length ?? 1) - 1;
  while (low < high) {
    const mid = Math.ceil((low + high) / 2);
    if (map![mid].beat <= beat) low = mid;
    else high = mid - 1;
  }
  const change = map?.[low] ?? { beat: 0, bar: 1, ...(s?.timeSig ?? { numerator: 4, denominator: 4 }) };
  const meterBeat = 4 / change.denominator;
  const length = change.numerator * meterBeat;
  const offset = Math.floor((beat - change.beat + tolerance) / length);
  const start = change.beat + offset * length;
  return {
    number: change.bar + offset, start, end: Math.min(start + length, map?.[low + 1]?.beat ?? Infinity),
    meterBeat, numerator: change.numerator, denominator: change.denominator,
  };
}

export function barsBetween(start: number, end: number, s: Session | null) {
  const bars = [];
  for (let bar = barAt(start, s); bar.start <= end; bar = barAt(bar.end, s)) bars.push(bar);
  return bars;
}

/** Beats per full bar in quarter notes. */
export function beatsPerBar(s: Session | null, at = 0) {
  const bar = barAt(at, s);
  return bar.numerator * bar.meterBeat;
}

export function snapBeat(beat: number, grid: number, s: Session | null, floor = false) {
  if (grid === 0 || beat < 0) return beat;
  const bar = barAt(beat, s);
  if (grid === 4) return floor || beat - bar.start < bar.end - beat ? bar.start : bar.end;
  const local = beat - bar.start;
  return Math.min(bar.end, bar.start + (floor ? snapFloor(local, grid) : snapTo(local, grid)));
}

/** "BAR.BEAT.SIXTEENTH" — 1-based like Cubase. */
export function formatBBT(beats: number, s: Session | null) {
  const bar = barAt(beats, s);
  const offset = Math.max(0, beats - bar.start);
  const meterBeat = Math.floor(offset / bar.meterBeat + tolerance);
  const six = Math.floor(Math.max(0, offset - meterBeat * bar.meterBeat) * 4 + tolerance) + 1;
  return `${bar.number}.${meterBeat + 1}.${six}`;
}

export function formatTime(seconds: number) {
  const m = Math.floor(seconds / 60);
  const s = seconds - m * 60;
  return `${String(m).padStart(2, "0")}:${s.toFixed(3).padStart(6, "0")}`;
}

export const snapTo = (beat: number, grid: number) => (grid > 0 ? Math.round(beat / grid) * grid : beat);
export const snapFloor = (beat: number, grid: number) => (grid > 0 ? Math.floor(beat / grid + 1e-9) * grid : beat);

export const dbToGain = (db: number) => Math.pow(10, db / 20);
export const gainToDb = (g: number) => (g <= 0 ? -Infinity : 20 * Math.log10(g));

/** Fader law: position 0..1 ↔ dB (-60..+6), roughly like hardware consoles. */
export function faderPosToDb(p: number, maximumDb = 6) {
  if (p <= 0) return -100;
  if (p >= 0.75) return (p - 0.75) / 0.25 * maximumDb;
  return -60 * Math.pow(1 - p / 0.75, 1.6);
}
export function dbToFaderPos(db: number, maximumDb = 6) {
  if (db <= -100) return 0;
  if (db >= 0) return 0.75 + Math.min(db, maximumDb) / maximumDb * 0.25;
  return Math.max(0, 0.75 * (1 - Math.pow(Math.min(1, -db / 60), 1 / 1.6)));
}
export const formatDb = (db: number) => (db <= -99 ? "-∞" : (db > 0 ? "+" : "") + db.toFixed(1));
export const formatPan = (p: number) => (Math.abs(p) < 0.005 ? "C" : (p < 0 ? "L" : "R") + Math.round(Math.abs(p) * 100));

import { T } from "./theme";
export { mix } from "./color";
/** Current theme's track palette. */
export const trackColors = () => T.trackColors;
export { rgba as hexToRgba } from "./color";
