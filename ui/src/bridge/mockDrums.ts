// Dev-only mock data for the drum and AI player panels, so their UI can be
// designed in a normal browser. Mirrors the native drum.* / players.* shapes.
import type { Clip, DrumPad, DrumPattern, PlayerSettings, Session } from "./types";

const PADS: [number, string, number][] = [[36, "底鼓", .42], [38, "军鼓", .31], [42, "闭镲", .12], [46, "开镲", .55],
  [39, "拍手", .28], [45, "中通鼓", .6], [49, "碎音镲", 1.8], [37, "鼓边", .1]];

export function mockDrumPads(): DrumPad[] {
  return PADS.map(([note, name, seconds]) => ({ note, name, file: `Samples/${name}.wav`, missing: false, seconds,
    gainDb: 0, pan: 0, tune: 0, choke: note === 42 || note === 46 ? 1 : 0, startSeconds: 0, endSeconds: seconds, muted: false, gated: false }));
}

export function mockDrumPattern(): DrumPattern {
  const hits = (indices: number[], velocity = 100) => indices.map((index) => ({ index, velocity, repeats: 1, offset: 0, gate: .8 }));
  return { id: "pattern-1", name: "节奏 1", stepCount: 16, stepBeats: .25, swing: 0, seed: 0, lengthBeats: 4, references: 2, lanes: [
    { note: 36, cycle: 0, steps: hits([0, 6, 8, 11]) },
    { note: 38, cycle: 0, steps: hits([4, 12], 110) },
    { note: 42, cycle: 0, steps: [0, 2, 4, 6, 8, 10, 12, 14].map((index) => ({ index, velocity: index % 4 ? 70 : 100, repeats: index === 14 ? 2 : 1, offset: 0, gate: .5, probability: index === 10 ? .5 : 1 })) },
    { note: 46, cycle: 0, steps: hits([15], 85) },
    { note: 39, cycle: 8, steps: hits([4], 90) },
  ] };
}

export function mockPlayer(kind: PlayerSettings["kind"] = "drummer"): PlayerSettings {
  return { kind, style: "pop", complexity: .45, energy: .6, fill: .3, swing: .5, humanize: .12, seed: 1234,
    pieces: { kick: true, snare: true, closedHat: true, openHat: true, toms: true, crash: true, percussion: false, clap: false },
    low: 28, high: 52, followKick: true, texture: "block", grooveTrackId: "", grooveId: "", grooveAmount: 1, kickTrackId: "" };
}

export function mockDrumHandlers(get: () => Session) {
  let pattern = mockDrumPattern();
  const summary = () => { const { lanes: _lanes, ...rest } = pattern; return rest; };
  const playerClip = (clipId: string) => get().tracks.flatMap((t) => t.clips).find((c) => c.id === clipId) as Clip | undefined;
  return {
    read: {
      "drum.pattern_get": () => {
        const copy: DrumPattern = JSON.parse(JSON.stringify(pattern));
        copy.lanes = copy.lanes.map((lane) => {
          const rate = lane.stepBeats ?? copy.stepBeats;
          return { ...lane, stepBeats: rate, stepCount: Math.max(1, Math.round(copy.lengthBeats / rate)) };
        });
        return copy;
      },
      "players.list": () => ({ players: get().tracks.flatMap((t) => t.clips).filter((c) => c.player)
        .map((c) => ({ clipId: c.id, harmonySource: "chord_track", generationMs: 3.2 })) }),
    },
    write: {
      "drum.pattern_save": (p: any) => {
        pattern = { ...pattern, ...p, id: pattern.id };
        pattern.lengthBeats = pattern.stepCount * pattern.stepBeats;
        get().drumPatterns = [summary()];
        return JSON.parse(JSON.stringify(pattern));
      },
      "drum.pad_audition": () => ({}),
      "drum.pad_set": (p: any) => {
        const track = get().tracks.find((t) => t.id === p.trackId);
        const pad = track?.drumRack?.pads.find((entry) => entry.note === p.note);
        if (pad) Object.assign(pad, p);
        return {};
      },
      "players.set": (p: any) => {
        const clip = playerClip(p.clipId);
        if (clip?.player) { const { clipId: _c, gestureId: _g, phase: _p, ...fields } = p; Object.assign(clip.player, fields); }
        return {};
      },
      "players.regenerate": (p: any) => { const clip = playerClip(p.clipId); if (clip?.player) clip.player.seed += 1; return {}; },
    },
  };
}
