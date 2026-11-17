// Chord assistant engine (lib/chordSuggest.ts): next-chord ideas and continuations.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const out = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/chordSuggest.ts", import.meta.url))], bundle: true, write: false,
  platform: "node", format: "cjs" });
const mod = { exports: {} };
new Function("require", "module", "exports", out.outputFiles[0].text)(() => ({}), mod, mod.exports);
const S = mod.exports;

const C = { root: 0, scale: "major" };
const Am = { root: 9, scale: "minor" };
const Eb = { root: 3, scale: "major" };
const r = (list, key) => list.map((x) => S.parseRoman(x, key));
const names = (list, key) => list.map((s) => S.symbol(s.chord, key ?? s.key));
const next = (hist, key, style = "pop", adventure = .3) => S.suggestNext(r(hist, key), { key, style, adventure });

// Roman numerals parse against the key, including borrowed, sevenths and slash bass.
assert.deepEqual(S.parseRoman("V7", C), { root: 7, quality: "dominant7", bass: null });
assert.deepEqual(S.parseRoman("♭VII", C), { root: 10, quality: "major", bass: null });
assert.deepEqual(S.parseRoman("iiø7", C), { root: 2, quality: "half_diminished7", bass: null });
assert.deepEqual(S.parseRoman("V/7", C), { root: 7, quality: "major", bass: 11 });
assert.deepEqual(S.parseRoman("III", Am), { root: 0, quality: "major", bass: null });
assert.throws(() => S.parseRoman("VIII", C));

// Categories.
assert.equal(S.classify({ root: 9, quality: "minor" }, C), "diatonic");
assert.equal(S.classify({ root: 5, quality: "minor" }, C), "borrowed");
assert.equal(S.classify({ root: 2, quality: "dominant7" }, C), "secondary"); // D7 = V/V
assert.equal(S.classify({ root: 1, quality: "dominant7" }, C), "substitute"); // D♭7 → C
assert.equal(S.classify({ root: 7, quality: "dominant7" }, Am), "diatonic"); // harmonic-minor V7

// Openers: the tonic leads; scores are normalised to the best idea.
const open = S.suggestNext([], { key: C, style: "pop", adventure: .3 });
assert.equal(S.symbol(open[0].chord, C), "C");
assert.equal(open[0].score, 1);
assert.ok(open.every((s) => s.score >= 0 && s.score <= 1 && s.reason.length > 0), "every idea has a score and a reason");

// Dominant resolves home; a 2-5 goes to I in jazz with a seventh chord.
assert.equal(names(next(["V7"], C))[0], "C");
const jazz = next(["ii7", "V7"], C, "jazz", .4);
assert.equal(S.symbol(jazz[0].chord, C), "Cmaj7");
assert.match(jazz[0].reason, /2-5-1/);

// Named progressions: IV–V offers I (卡农), iii (王道 4536) and vi near the top, with the pattern named.
const fourFive = next(["IV", "V"], C).slice(0, 3);
assert.deepEqual(new Set(names(fourFive, C)), new Set(["C", "Em", "Am"]));
assert.ok(fourFive.some((s) => s.pattern === "王道进行 4536"));
// 1–5–6 continues to IV (万能进行).
assert.equal(names(next(["I", "V", "vi"], C))[0], "F");
// Minor: i–VII–VI goes on to V (安达卢西亚) in film style.
const andalusian = next(["i", "VII", "VI"], Am, "film", .3);
assert.equal(S.symbol(andalusian[0].chord, Am), "E");

// No immediate repeat at the top.
assert.notEqual(names(next(["I", "IV"], C))[0], "F");

// Adventure: off-key ideas rise with it but diatonic stays on top when cautious.
const cautious = next(["I", "vi"], C, "pop", 0);
const bold = next(["I", "vi"], C, "pop", 1);
const offKey = (list) => list.slice(0, 5).filter((s) => s.category !== "diatonic").length;
assert.equal(cautious[0].category, "diatonic");
assert.ok(offKey(bold) > offKey(cautious), "bolder settings surface more off-key ideas");

// Style colours the chords: R&B uses ninths, ballad add9 on I/IV.
assert.ok(next(["IVmaj7"], C, "rnb").slice(0, 4).some((s) => /9/.test(s.chord.quality)));
assert.ok(S.suggestNext([], { key: C, style: "ballad", adventure: .3 }).some((s) => s.chord.quality === "add9"));

// Every category reachable at full adventure, modulations carry their new key.
const all = S.suggestNext(r(["I", "IV"], C), { key: C, style: "jazz", adventure: 1 });
assert.deepEqual(new Set(all.map((s) => s.category)), new Set(["diatonic", "borrowed", "secondary", "substitute", "modulation"]));
const mods = all.filter((s) => s.category === "modulation");
assert.ok(mods.every((s) => s.key.root !== C.root || s.key.scale !== C.scale));
assert.ok(S.groupByCategory(all, 3).every((g) => g.items.length <= 3));

// Spelling follows the key: flats in E♭, sharp leading-tone diminished sevenths, flat borrowed chords in C.
assert.equal(S.symbol({ root: 10, quality: "dominant7" }, Eb), "B♭7");
assert.equal(S.symbol({ root: 8, quality: "major" }, C), "A♭");
assert.equal(S.symbol({ root: 8, quality: "diminished7" }, C), "G♯dim7");
assert.equal(S.symbol({ root: 6, quality: "major" }, { root: 7, scale: "major" }), "F♯");
assert.equal(S.keyName(Eb), "E♭ 大调");

// Smoothness: common tones beat distant chords.
assert.ok(S.smoothness({ root: 0, quality: "major" }, { root: 9, quality: "minor" }) > S.smoothness({ root: 0, quality: "major" }, { root: 6, quality: "major" }));

// Continuations: several flavours, deterministic per seed, right length, cadence at the end.
const opts = { key: C, style: "pop", adventure: .3, seed: 7 };
const conts = S.continueProgression(r(["IV", "V"], C), opts);
assert.ok(conts.length >= 3, "at least three different continuations");
assert.equal(conts[0].label, "最推荐");
assert.ok(conts.every((c) => c.chords.length === 2), "4 chords in total by default");
assert.deepEqual(JSON.stringify(conts), JSON.stringify(S.continueProgression(r(["IV", "V"], C), opts)), "same seed, same ideas");
const keys = new Set(conts.map((c) => c.chords.map((x) => S.symbol(x.chord)).join(" ")));
assert.equal(keys.size, conts.length, "no duplicate continuations");
const eight = S.continueProgression(r(["I", "vi"], C), { ...opts, length: 8 });
assert.ok(eight.every((c) => c.chords.length === 6));
const safe = eight.find((c) => c.id === "safe");
assert.ok(safe && safe.chords.every((x) => x.category === "diatonic"), "safe flavour stays in key");
for (const c of eight) assert.ok(c.description.length > 0);
assert.ok(eight.filter((c) => c.id !== "modulate").every((c) => S.symbol(c.chords[c.chords.length - 1].chord) !== "Bdim"), "never ends on vii°");
// The modulating flavour turns and lands in its new key.
const mod8 = eight.find((c) => c.id === "modulate");
assert.ok(mod8, "a modulating continuation exists");
assert.ok(mod8.keys.length === 2 && mod8.chords.some((x) => x.category === "modulation"));
const lastMod = mod8.chords[mod8.chords.length - 1];
assert.ok(lastMod.key.root !== C.root || lastMod.key.scale !== C.scale, "ends in the new key");
// Default length: at least two new chords, on a 4-chord boundary.
assert.equal(S.continueProgression(r(["I", "V", "vi"], C), { key: C, style: "pop", adventure: .3 })[0].chords.length, 5);
// Minor keys work too.
const minor = S.continueProgression(r(["i", "iv"], Am), { key: Am, style: "film", adventure: .5, seed: 2 });
assert.ok(minor.length >= 2 && minor.every((c) => c.chords.length === 2));

console.log("chord-suggest: ok");
