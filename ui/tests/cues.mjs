// Cue mix helpers and the mock bridge used to design the cue dock (mirrors src/CueMix.cpp rules).
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const load = async (file) => {
  const out = await build({ entryPoints: [fileURLToPath(new URL(file, import.meta.url))], bundle: true, write: false, platform: "node", format: "esm" });
  return import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));
};
const L = await load("../src/lib/cues.ts");
const M = await load("../src/bridge/mockCues.ts");

const track = (id, extra = {}) => ({ id, name: id, kind: "audio", color: "#fff", gainDb: 0, pan: 0, muted: false, solo: false, clips: [], plugins: [], ...extra });
const s = {
  revision: 1, recording: false,
  tracks: [track("vox", { gainDb: -3, pan: 0.25 }), track("kit", { kind: "instrument", muted: true }), track("bus", { kind: "group" }),
    track("v", { kind: "vca" }), track("f", { kind: "folder", folderType: "organizational" }), track("sf", { kind: "folder", folderType: "summing" })],
};
assert.deepEqual(L.cueSourceTracks(s).map((t) => t.id), ["vox", "kit", "bus", "sf"], "VCAs and organisational folders have no audio");

let deleted = null, duplicated = null;
const base = {
  "track.delete": (p) => { deleted = p.trackId; s.tracks = s.tracks.filter((t) => t.id !== p.trackId); },
  "track.duplicate": (p) => { duplicated = p.trackId; s.tracks.push(track("vox2")); return { trackId: "vox2" }; },
};
const { read, write } = M.mockCueHandlers(() => s, base, () => ["1", "2", "3", "4", "5", "6"]);

const a = write["cue.add"]({});
assert.equal(a.name, "Cue 1");
assert.equal(a.color, "#38bdf8");
assert.deepEqual([a.gainDb, a.muted, a.output, a.clickDb, a.sends.length], [0, false, null, null, 0]);
const b = write["cue.add"]({ name: "  鼓手 ", color: "#A78BFA" });
assert.equal(b.name, "鼓手");
assert.equal(b.color, "#a78bfa");
assert.throws(() => write["cue.add"]({ name: "a\nb" }), /one line/);
write["cue.add"]({}); write["cue.add"]({});
assert.throws(() => write["cue.add"]({}), /maximum 4 cues/);

// Output pairs: 1/2 is main, a used pair is marked, the device decides what exists.
const pairs = L.outputPairs(["1", "2", "3", "4", "5", "6"], s.cues, b.id);
assert.deepEqual(pairs.map((p) => p.label), ["3/4", "5/6"]);
assert.deepEqual(L.outputPairs(["L", "R"], []), [], "stereo devices offer no cue pair");
assert.equal(L.outputPairs(["Main L", "Main R", "Phones L", "Phones R"], [])[0].label, "3/4 · Phones L / Phones R");
write["cue.set"]({ cueId: a.id, output: { channels: [3, 4] } });
assert.equal(L.outputPairs(["1", "2", "3", "4"], s.cues, b.id)[0].takenBy, "Cue 1");
assert.throws(() => write["cue.set"]({ cueId: b.id, output: { channels: [4, 5] } }), /conflict with another cue/);
assert.throws(() => write["cue.set"]({ cueId: b.id, output: { channels: [1, 2] } }), /main output channels 1\/2/);
assert.throws(() => write["cue.set"]({ cueId: b.id, output: { channels: [7, 8] } }), /not available on the current audio device/);
assert.throws(() => write["cue.set"]({ cueId: b.id, output: { channels: [5, 5] } }), /two distinct positive/);
assert.throws(() => write["cue.set"]({ cueId: b.id }), /at least one cue setting/);
assert.throws(() => write["cue.set"]({ cueId: b.id, gainDb: 13 }), /Out of range: gainDb/);
assert.equal(L.outputText(s.cues[0]), "3/4");

// Sends: create with defaults, then patch only what is passed.
const sx = write["cue.send_set"]({ cueId: a.id, trackId: "kit", db: -6 });
assert.deepEqual([sx.db, sx.pan, sx.preFader, sx.enabled], [-6, 0, true, true]);
write["cue.send_set"]({ cueId: a.id, trackId: "vox", pan: 0.004 });
assert.deepEqual(s.cues[0].sends.map((x) => x.trackId), ["vox", "kit"], "sends follow track order");
assert.equal(L.sendFor(s.cues[0], "vox").pan, 0, "tiny pans snap to centre");
write["cue.send_set"]({ cueId: a.id, trackId: "kit", preFader: false });
assert.equal(L.sendFor(s.cues[0], "kit").db, -6);
assert.throws(() => write["cue.send_set"]({ cueId: a.id, trackId: "v" }), /VCA tracks cannot send/);
assert.throws(() => write["cue.send_set"]({ cueId: a.id, trackId: "f" }), /Organizational folders/);
assert.equal(L.cueSummary(s.cues[0], s), "2 条轨");
assert.equal(L.formatSendDb(-100), "-∞");
assert.equal(L.formatSendDb(3), "+3.0");

// copy_main: direct content tracks only, main mute/solo decide enabled, all pre-fader.
const copied = write["cue.copy_main"]({ cueId: b.id });
assert.deepEqual(copied.sends.map((x) => [x.trackId, x.db, x.pan, x.enabled, x.preFader]), [["vox", -3, 0.25, true, true], ["kit", 0, 0, false, true]]);

// Listen is runtime only; removing the listened cue drops back to the main mix.
assert.deepEqual(write["cue.listen"]({ cueId: b.id }), { cueListen: b.id });
assert.throws(() => write["cue.listen"]({ cueId: "nope" }), /Cue not found/);
write["cue.remove"]({ cueId: b.id });
assert.equal(s.cueListen, null);
assert.deepEqual(read["cue.get"]({}).outputChannelNames.length, 6);

// Track lifecycle carries sends.
write["track.duplicate"]({ trackId: "vox" });
assert.equal(duplicated, "vox");
assert.ok(L.sendFor(s.cues[0], "vox2"), "duplicated track keeps its cue send");
write["track.delete"]({ trackId: "kit" });
assert.equal(deleted, "kit");
assert.equal(L.sendFor(s.cues[0], "kit"), undefined);

// Metronome target and track enable.
assert.throws(() => write["transport.metronome_target"]({ target: "left" }), /main, cues or both/);
write["transport.metronome_target"]({ target: "cues" });
assert.equal(L.metronomeTargetText(s.metronomeTarget), "只在耳返");
assert.throws(() => write["track.enable"]({ trackId: "v", enabled: false }), /cannot be disabled/);

// Recording: levels yes, structure no.
s.recording = true;
write["cue.send_set"]({ cueId: a.id, trackId: "vox", db: 2 });
write["cue.set"]({ cueId: a.id, gainDb: -2, clickDb: -10 });
assert.throws(() => write["cue.add"]({}), /Stop recording before adding or removing cues/);
assert.throws(() => write["cue.set"]({ cueId: a.id, output: null }), /Stop recording before changing cue output routing/);
assert.throws(() => write["cue.copy_main"]({ cueId: a.id }), /Stop recording before copying/);
assert.throws(() => write["cue.send_remove"]({ cueId: a.id, trackId: "vox" }), /Stop recording before removing cue sends/);
assert.throws(() => write["track.enable"]({ trackId: "vox", enabled: false }), /Stop recording before enabling/);

// Mock meters: muted cue is silent, pre-fader sends ignore the track fader.
const meters = M.mockCueMeters({ ...s, cues: [{ ...s.cues[0], muted: true }, s.cues[1]] }, { vox: [0.5, 0.5] });
assert.deepEqual(meters[s.cues[0].id], [0, 0]);
console.log("Cue mix helpers and mock bridge passed");
