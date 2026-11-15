// Browser stand-in for the scene grid and follow actions, so the scene dock can be
// designed outside the desktop host. Mirrors scene.follow_set / scene.follow_seed /
// midi.note_chance_set shapes from docs/bridge-protocol.md (playback is not simulated).
import type { CellFollowAction, Clip, Scene, SceneFollowAction, Session } from "./types";
import { DEFAULT_CELL_FOLLOW, DEFAULT_SCENE_FOLLOW } from "../lib/follow";

type Handler = (p: any) => unknown;
const ACTIONS = ["none", "stop", "again", "previous", "next", "first", "last", "any", "other", "jump"];
const QUANT: Record<string, string> = { none: "none", immediate: "none", bar: "bar", beat: "beat", half: "half" };

export function mockScenes(s: Session): { scenes: Scene[]; seed: number } {
  const melodic = s.tracks.filter((t) => t.kind === "instrument").slice(0, 3);
  const colors = ["#5aa9e6", "#e8955a", "#a27cf0", "#6fcf7f"];
  const names = ["前奏", "主歌", "副歌", "间奏"];
  const scenes: Scene[] = names.map((name, row) => ({
    id: "scene-" + row, name, color: colors[row], stopEmpty: false,
    follow: row === 0 ? { ...DEFAULT_SCENE_FOLLOW, enabled: true, actionA: "next", bars: 4 } : { ...DEFAULT_SCENE_FOLLOW },
    cells: melodic.flatMap((track, col) => {
      if (row === 3 && col === 2) return [];
      const source = track.clips.find((c) => c.type === "midi");
      if (!source) return [];
      const clip: Clip = { ...structuredClone(source), id: `cell-${row}-${col}`, name: `${track.name} ${row + 1}`, startBeat: 0, lengthBeats: 8, color: track.color };
      const follow: CellFollowAction = col === 0 && row === 1 ? { ...DEFAULT_CELL_FOLLOW, enabled: true, actionA: "next", actionB: "again", chanceA: 0.7, chanceB: 0.3, linked: true, followBeats: 8, loops: 2 }
        : col === 1 && row === 0 ? { ...DEFAULT_CELL_FOLLOW, enabled: true, actionA: "jump", jumpIndexA: 2, followBeats: 8 }
        : { ...DEFAULT_CELL_FOLLOW, followBeats: 8 };
      return [{ trackId: track.id, loop: true, clip, follow }];
    }),
  }));
  return { scenes, seed: 20261115 };
}

export function mockSceneHandlers(state: () => Session): Record<string, Handler> {
  const scene = (id: string) => {
    const row = state().scenes?.find((r) => r.id === id);
    if (!row) throw new Error("Scene not found");
    return row;
  };
  const merge = <F extends CellFollowAction | SceneFollowAction>(f: F, p: any, cell: boolean): F => {
    if (p.enabled === false) { f.actionA = "none"; f.actionB = "none"; }
    const wantsOn = p.enabled === true && f.actionA === "none" && f.actionB === "none" && p.actionA === undefined && p.actionB === undefined && p.action === undefined;
    if (wantsOn) throw new Error("Choose a non-none actionA or actionB when enabling follow actions");
    if (p.action !== undefined) { f.actionA = p.action; f.actionB = "none"; f.chanceA = 1; }
    for (const k of ["actionA", "actionB"] as const) if (p[k] !== undefined) {
      if (!ACTIONS.includes(p[k])) throw new Error(k + " must be a follow action");
      f[k] = p[k];
    }
    if (p.chanceA !== undefined) {
      if (typeof p.chanceA !== "number" || p.chanceA < 0 || p.chanceA > 1) throw new Error("chanceA must be 0..1");
      f.chanceA = p.chanceA;
    }
    for (const k of ["jumpIndexA", "jumpIndexB"] as const) if (p[k] !== undefined) f[k] = p[k];
    if (p.quantize !== undefined) f.quantize = QUANT[p.quantize] as CellFollowAction["quantize"];
    if (cell) {
      const c = f as CellFollowAction;
      if (p.linked !== undefined) c.linked = !!p.linked;
      if (p.followBeats !== undefined) c.followBeats = Math.max(0.0625, Math.min(4096, p.followBeats));
      if (p.loops !== undefined) c.loops = Math.max(1, Math.min(1024, Math.round(p.loops)));
    } else if (p.bars !== undefined) (f as SceneFollowAction).bars = Math.max(1, Math.min(1024, Math.round(p.bars)));
    f.chanceB = 1 - f.chanceA;
    f.enabled = f.actionA !== "none" || f.actionB !== "none";
    return f;
  };
  return {
    "scene.follow_set": (p) => {
      const row = scene(p.sceneId);
      if (p.trackId) {
        const cell = row.cells.find((c) => c.trackId === p.trackId);
        if (!cell) throw new Error("Scene cell is empty");
        const follow = merge<CellFollowAction>(cell.follow ?? { ...DEFAULT_CELL_FOLLOW }, p, true);
        if (follow.linked) follow.followBeats = cell.clip.lengthBeats;
        cell.follow = follow;
        return { scope: "cell", sceneId: row.id, trackId: p.trackId, clipId: cell.clip.id, follow };
      }
      row.follow = merge<SceneFollowAction>(row.follow ?? { ...DEFAULT_SCENE_FOLLOW }, p, false);
      return { scope: "scene", sceneId: row.id, follow: row.follow };
    },
    "scene.follow_seed": (p) => {
      const s = state();
      s.sceneFollowSeed = p.seed ?? ((Math.random() * 0xffffffff) >>> 0 || 1);
      return { seed: s.sceneFollowSeed };
    },
    "midi.note_chance_set": (p) => {
      const clip = state().tracks.flatMap((t) => t.clips).find((c) => c.id === p.clipId);
      if (!clip?.notes) throw new Error("Clip not found");
      if (p.reroll) clip.seed = (Math.random() * 0xffffffff) >>> 0 || 1;
      return { clipId: clip.id, updatedCount: 0, seed: clip.seed ?? 0 };
    },
  };
}
