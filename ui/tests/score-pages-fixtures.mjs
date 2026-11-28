import { build } from "esbuild";
import { mkdtemp, rm, writeFile } from "node:fs/promises";
import { join } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

export async function loadScoreModules(mock = false) {
  const scratch = await mkdtemp(fileURLToPath(new URL("../../.runtime/score-test-", import.meta.url)));
  try {
    const result = await build({ stdin: {
      contents: mock ? 'export { createMockBackend } from "./src/bridge/mock";'
        : 'export * from "./src/lib/scorePages"; export * from "./src/lib/scoreExport";',
      resolveDir: fileURLToPath(new URL("..", import.meta.url)), loader: "ts",
    }, bundle: true, write: false, platform: "node", format: "esm", target: "es2022" });
    const path = join(scratch, "score.mjs");
    await writeFile(path, result.outputFiles[0].contents);
    return await import(pathToFileURL(path));
  } finally { await rm(scratch, { recursive: true, force: true }); }
}

export const note = (pitch, startBeat, lengthBeats = 1) => ({ pitch, startBeat, lengthBeats, velocity: 90 });
export const clip = (id, startBeat, lengthBeats, notes) => ({ id, startBeat, lengthBeats, notes, name: id, type: "midi", offsetBeats: 0, muted: false });
export const track = (id, name, clips) => ({ id, name, kind: "instrument", clips, plugins: [], muted: false, solo: false, armed: false, gainDb: 0, pan: 0, color: "#123456" });
export function session(projectName, tracks, lengthBeats = 36, opts = {}) {
  return { projectName, tracks, lengthBeats, bpm: 110, timeSig: { numerator: 4, denominator: 4 },
    score: { layout: { subtitle: "Score study", composer: "A. Composer", arranger: "B. Arranger", barsPerSystem: 4 },
      tracks: {}, order: [] }, ...opts };
}

const phrase = (id, pitch) => [
  clip(id + "-head", 0, 8, [note(pitch, 0), note(pitch + 2, 1.5, .5), note(pitch + 4, 3.5, 1), note(pitch + 7, 6, 2)]),
  clip(id + "-tail", 28, 8, [note(pitch, 0, 2), note(pitch + 2, 4)]),
];
const piano = track("pn", "Concert Piano", [
  clip("piano-a", 0, 8, [...phrase("pn", 67)[0].notes, note(71, 0, 2), note(74, 0, 2), note(48, 0, 2), note(50, 2, 2)]),
  clip("piano-b", 28, 8, [note(69, 0, 2), note(50, 0, 2), note(72, 6)]),
]);
const tempo = (beat, bpm) => ({ beat, bpm, seconds: beat * .5, transition: "step" });
const chord = (startBeat, endBeat, root, quality, symbol, bass = null) =>
  ({ id: "c" + startBeat, startBeat, endBeat, root, quality, symbol, bass, inversion: 0, pitchClasses: [] });
export const projects = {
  quartet: session("Piano & strings", [piano, track("v1", "Violin I", phrase("v1", 64)), track("v2", "Violin II", phrase("v2", 60)),
    track("va", "Viola", phrase("va", 55)), track("vc", "Cello", phrase("vc", 48))], 36, {
    markers: [{ id: "a", name: "A", startBeat: 0, endBeat: 8 }, { id: "b", name: "B", startBeat: 28, endBeat: 36 }],
    tempoMap: [tempo(0, 110), tempo(28, 126)],
    timeSignatureMap: [{ beat: 0, bar: 0, numerator: 4, denominator: 4 }, { beat: 24, bar: 6, numerator: 6, denominator: 8 }],
    harmony: { keys: [{ beat: 0, root: 0, scale: "major" }, { beat: 24, root: 7, scale: "major" }],
      chords: [chord(0, 4, 0, "major", "C"), chord(4.5, 7, 7, "dominant7", "G7", 11)] },
  }),
  winds: session("Transposing winds", [track("cl", "Clarinet", phrase("cl", 60)), track("hn", "French Horn", phrase("hn", 53)),
    track("as", "Alto Saxophone", phrase("as", 55))], 36, {
    harmony: { keys: [{ beat: 0, root: 0, scale: "major" }, { beat: 29, root: 5, scale: "minor" }],
      chords: [chord(4, 8, 0, "add9", "Cadd9")] },
  }),
  pop: session("Pop with GM drums", [track("dr", "GM Drum Kit", [
    clip("groove", 0, 8, [note(36, 0, .5), note(42, 0, .5), note(38, 1, .5), note(46, 1.5, .5), note(53, 2, .5), note(81, 3, .5), note(36, 4, .5)]),
    clip("fill", 28, 8, [note(49, 0, .5), note(36, 0, .5), note(45, 2, .5), note(38, 3, .5)]),
  ]), track("ba", "Electric Bass", phrase("ba", 40)), track("lead", "Lead", phrase("lead", 67))], 36, {
    harmony: { keys: [{ beat: 0, root: 9, scale: "minor" }], chords: [chord(0, 4, 9, "minor", "Am"), chord(28, 32, 5, "major7", "Fmaj7")] },
  }),
};
for (const id of ["v1", "v2", "va", "vc"]) projects.quartet.score.tracks[id] = { group: "Strings", groupSymbol: "bracket", connectBarlines: true };
projects.winds.score.tracks.cl = { partLayout: { paper: "letter", title: "Clarinet part" } };
projects.pop.score.tracks.dr = { drumMap: { 53: { position: 9, head: "diamond" } } };

export function benchmarkFixture() {
  return session("200 × 8", Array.from({ length: 8 }, (_, i) => track("track" + i, "Track " + (i + 1),
    Array.from({ length: 20 }, (_, c) => clip(i + "-clip-" + c, c * 40, 40, Array.from({ length: 40 }, (_, n) =>
      note(60 + (n + i) % 10, n, 1)))))), 800, { score: { layout: {}, tracks: {}, order: [] } });
}
