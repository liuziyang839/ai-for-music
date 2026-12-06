// Which drums an instrument plays, for the drum page's rows: read from the instrument itself where it says
// (a drum rack / drum machine / sampler's pads, the drum synthesiser's drums, a drum-kit SFZ/SF2's mapped keys),
// otherwise the General MIDI drum map (third-party plugins and melodic instruments).
import { useEffect, useState } from "react";
import type { BuiltinTelemetry, Track } from "../bridge/types";
import { backend } from "../store";
import { noteName } from "./music";

export type DrumMapEntry = { note: number; name: string };
export type DrumMap = { source: "rack" | "drumsynth" | "multisample" | "gm"; label: string; entries: DrumMapEntry[] };

/** General MIDI percussion names (35..81). */
export const GM_DRUMS: Record<number, string> = {
  35: "底鼓 2", 36: "底鼓", 37: "鼓边", 38: "军鼓", 39: "拍手", 40: "电子军鼓", 41: "低通鼓", 42: "闭镲", 43: "落地通鼓", 44: "脚踏镲",
  45: "中通鼓", 46: "开镲", 47: "中高通鼓", 48: "高通鼓", 49: "碎音镲", 50: "高通鼓 2", 51: "叮叮镲", 52: "中国镲", 53: "镲帽",
  54: "铃鼓", 55: "溅镲", 56: "牛铃", 57: "碎音镲 2", 58: "颤音器", 59: "叮叮镲 2", 60: "高邦戈", 61: "低邦戈", 62: "康加闷音",
  63: "高康加", 64: "低康加", 65: "高廷巴尔", 66: "低廷巴尔", 67: "高阿哥哥", 68: "低阿哥哥", 69: "卡巴萨", 70: "沙锤", 71: "短口哨",
  72: "长口哨", 73: "短刮葫", 74: "长刮葫", 75: "响棒", 76: "高木块", 77: "低木块", 78: "闷音奎卡", 79: "开音奎卡", 80: "闷音三角铁", 81: "开音三角铁",
};
/** The rows a General MIDI kit starts with: the kit pieces of a drum set, in the order drummers read them. */
export const GM_KIT = [36, 38, 37, 39, 42, 44, 46, 41, 45, 48, 49, 51, 57, 55, 54, 56];
export const MAX_ROWS = 32;

const gm = (label: string): DrumMap => ({ source: "gm", label, entries: GM_KIT.map((note) => ({ note, name: GM_DRUMS[note] })) });
/** The instrument plugin that plays the track's MIDI (the first instrument in its chain). */
export const instrumentOf = (track?: Track) => track?.plugins.find((p) => p.type === "instrument");

/** Reads the drum map of a track's instrument (async: the drum synth and multisample are asked through the bridge). */
export async function readDrumMap(track?: Track): Promise<DrumMap> {
  if (!track) return gm("通用 MIDI 鼓");
  const pads = track.drumRack?.pads.filter((pad) => !pad.missing) ?? [];
  if (pads.length) return { source: "rack", label: "鼓垫", entries: pads.map((pad) => ({ note: pad.note, name: pad.name || GM_DRUMS[pad.note] || noteName(pad.note) })) };
  const plugin = instrumentOf(track);
  if (plugin?.builtinType === "afm_drumsynth") {
    const response = await backend.request<BuiltinTelemetry>("plugin.telemetry", { instanceId: plugin.id });
    const drums = response.ok ? response.result?.drums ?? [] : [];
    if (drums.length) return { source: "drumsynth", label: plugin.name, entries: drums.map((d) => ({ note: d.note, name: d.name })) };
  }
  if (plugin?.builtinType === "afm_multisample") {
    const response = await backend.request<{ keyMap?: number[][]; keyswitches?: { key: number }[] }>("multisample.get", { instanceId: plugin.id });
    const keyMap = response.ok ? response.result?.keyMap ?? [] : [];
    const switches = new Set((response.result?.keyswitches ?? []).map((s) => s.key));
    const mapped = keyMap.flatMap((row, note) => (row?.[1] ?? 0) > 0 && !switches.has(note) ? [note] : []);
    // A drum kit maps a handful of separate keys; a melodic instrument covers a range (then GM rows are the honest guess).
    if (mapped.length && mapped.length <= MAX_ROWS && mapped.every((note) => note >= 24 && note <= 96))
      return { source: "multisample", label: plugin.name, entries: mapped.map((note) => ({ note, name: GM_DRUMS[note] ?? noteName(note) })) };
  }
  return gm(plugin ? `${plugin.name} · 通用 MIDI 鼓` : "通用 MIDI 鼓");
}

/** What identifies a track's drum map: the instrument and, for racks, its pads. A change means the rows should follow. */
export const drumMapKey = (track?: Track) => {
  const plugin = instrumentOf(track);
  const pads = track?.drumRack?.pads.filter((pad) => !pad.missing).map((pad) => `${pad.note}:${pad.name}`).join(",") ?? "";
  return `${track?.id ?? ""}|${plugin?.id ?? ""}|${plugin?.builtinType ?? plugin?.name ?? ""}|${pads}|${plugin?.multisample?.path ?? ""}`;
};

export function useDrumMap(track?: Track) {
  const key = drumMapKey(track);
  const [map, setMap] = useState<{ key: string; map: DrumMap } | null>(null);
  useEffect(() => {
    let live = true;
    void readDrumMap(track).then((result) => { if (live) setMap({ key, map: result }); }).catch(() => { if (live) setMap({ key, map: gm("通用 MIDI 鼓") }); });
    return () => { live = false; };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [key]);
  return map?.key === key ? map.map : null;
}

/**
 * The rows a pattern should have for a drum map: every drum of the map (in its order) plus the pattern's rows that
 * hold hits but are not in the map (kept, at the end). Empty rows outside the map go. At most 32 rows: rows with hits
 * always stay; empty map rows are the ones left out when there is no room.
 */
export function rowsFor<T extends { note: number; steps: unknown[] }>(lanes: T[], map: DrumMap, make: (note: number) => T): T[] {
  const byNote = new Map(lanes.map((lane) => [lane.note, lane]));
  const inMap = new Set(map.entries.map((entry) => entry.note));
  const extra = lanes.filter((lane) => !inMap.has(lane.note) && lane.steps.length);
  const used = map.entries.filter((entry) => (byNote.get(entry.note)?.steps.length ?? 0) > 0).length;
  let room = MAX_ROWS - extra.length - used;
  const result: T[] = [];
  for (const entry of map.entries) {
    const existing = byNote.get(entry.note);
    if (existing?.steps.length) result.push(existing);
    else if (room > 0) { result.push(existing ?? make(entry.note)); room -= 1; }
  }
  return [...result, ...extra];
}
export const sameRows = (a: { note: number }[], b: { note: number }[]) => a.length === b.length && a.every((lane, i) => lane.note === b[i].note);
