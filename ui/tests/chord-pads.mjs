// Chord pads: chord vocabulary, roman numerals, suggestions, reference voicing and the browser mock bridge.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const load = async (file) => {
  const out = await build({ entryPoints: [fileURLToPath(new URL(file, import.meta.url))], bundle: true, write: false, platform: "node", format: "esm" });
  return import("data:text/javascript," + encodeURIComponent(out.outputFiles[0].text));
};
const L = await load("../src/lib/chordPads.ts");
const M = await load("../src/bridge/mockChordPads.ts");

// Symbols follow the host's harmony suffixes; slash bass and inversions show the bass tone.
assert.equal(L.chordSymbol({ root: 9, quality: "minor", inversion: 0, bass: null }), "Am");
assert.equal(L.chordSymbol({ root: 0, quality: "major", inversion: 1, bass: null }), "C/E");
assert.equal(L.chordSymbol({ root: 0, quality: "major", inversion: 0, bass: 7 }), "C/G");
assert.equal(L.chordSymbol({ root: 11, quality: "half_diminished7", inversion: 0, bass: null }), "Bm7b5");

// Roman numerals relative to the key.
const rn = (root, quality, key = 0, scale = "major") => L.romanNumeral({ root, quality, inversion: 0, bass: null }, key, scale);
assert.equal(rn(9, "minor"), "vi");
assert.equal(rn(11, "diminished"), "vii°");
assert.equal(rn(7, "dominant7"), "V7");
assert.equal(rn(3, "major7", 0, "minor"), "IIImaj7");
assert.equal(rn(10, "major", 0, "major"), "♭VII");
assert.equal(rn(2, "half_diminished7", 0, "minor"), "iiø7");

// Suggestions: diatonic triads / sevenths; minor uses the harmonic-minor dominant.
const sym = (pads) => pads.map((p) => p.symbol).join(" ");
assert.equal(sym(L.suggestPads(0, "major", "triads")), "C Dm Em F G Am Bdim G7");
assert.equal(sym(L.suggestPads(9, "minor", "triads")), "Am Bdim C Dm E F G E7");
assert.equal(sym(L.suggestPads(0, "major", "sevenths")), "Cmaj7 Dm7 Em7 Fmaj7 G7 Am7 Bm7b5 C");
assert.equal(L.suggestPads(7, "major", "triads").length, 8);

// Reference voicing: close/open, bass, voice leading within range.
const base = { octave: 4, voiceLeading: false, spread: "close", bass: false };
assert.deepEqual(L.voicePad({ root: 0, quality: "major", inversion: 0, bass: null }, base), [60, 64, 67]);
assert.deepEqual(L.voicePad({ root: 0, quality: "major", inversion: 1, bass: null }, base), [64, 67, 72]);
assert.deepEqual(L.voicePad({ root: 0, quality: "major7", inversion: 0, bass: null }, { ...base, spread: "open" }), [55, 60, 64, 71], "drop-2");
assert.deepEqual(L.voicePad({ root: 0, quality: "major", inversion: 0, bass: 4 }, { ...base, bass: true }), [52, 60, 64, 67], "slash bass an octave under");
const led = L.voicePad({ root: 5, quality: "major", inversion: 0, bass: null }, { ...base, voiceLeading: true }, [60, 64, 67]);
assert.deepEqual(led, [60, 65, 69], "C → F moves to the nearest inversion");
for (const n of led) assert.ok(n >= 48 && n <= 84);

// Mock bridge: defaults, validation, trigger/activity and atomic set.
const state = { tracks: [{ id: "t1", kind: "instrument" }, { id: "a1", kind: "audio" }, { id: "f1", kind: "instrument", frozen: true }] };
const H = M.mockChordPadHandlers({ state: () => state });
const got = H.read["chordpads.get"]({ trackId: "t1" });
assert.equal(got.enabled, false); assert.equal(got.pads.length, 8); assert.equal(got.triggerNote, 36);
assert.throws(() => H.edit["chordpads.set"]({ trackId: "a1", enabled: true }), /instrument track/);
assert.throws(() => H.edit["chordpads.set"]({ trackId: "f1", enabled: true }), /Unfreeze/);
assert.throws(() => H.edit["chordpads.set"]({ trackId: "t1", pads: [] }), /between 1 and 16 pads/);
assert.throws(() => H.edit["chordpads.set"]({ trackId: "t1", pads: [{ root: 0, quality: "nope" }] }), /Unknown chord quality/);
assert.throws(() => H.edit["chordpads.set"]({ trackId: "t1", pads: [{ root: 0, quality: "major", inversion: 3 }] }), /inversion/);
assert.throws(() => H.edit["chordpads.set"]({ trackId: "t1", triggerNote: 125 }), /127/);
assert.throws(() => H.edit["chordpads.set"]({ trackId: "t1", strumMs: 500 }), /strumMs/);
assert.equal(state.tracks[0].chordPads, undefined, "failed sets leave the track unchanged");
const set = H.edit["chordpads.set"]({ trackId: "t1", enabled: true, octave: 3, spread: "open" });
assert.equal(set.octave, 3); assert.equal(set.spread, "open"); assert.equal(set.pads.length, 8);
const hit = H.live["chordpads.trigger"]({ trackId: "t1", pad: 5, on: true });
assert.ok(hit.notes.length >= 3);
assert.deepEqual(H.read["chordpads.activity"]({ trackId: "t1" }).active, [5]);
H.live["chordpads.trigger"]({ trackId: "t1", pad: 5, on: false });
assert.deepEqual(H.read["chordpads.activity"]({ trackId: "t1" }), { active: [], notes: [] });
assert.throws(() => H.live["chordpads.trigger"]({ trackId: "t1", pad: 8, on: true }), /out of range/);
assert.equal(sym(H.read["chordpads.suggest"]({ root: 2, scale: "major", style: "triads" }).pads), "D Em F♯m G A Bm C♯dim A7");

console.log("chord-pads: ok");
