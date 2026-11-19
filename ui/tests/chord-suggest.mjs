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

// Empty history and its continuation can render on the first screen without requesting a family.
const readyBeforeOpening = S.loadChordStats();
S.suggestNext([], { key: C, style: "pop", adventure: .3 });
S.continueProgression([], { key: C, style: "pop", adventure: .3, length: 8 });
assert.strictEqual(S.loadChordStats(), readyBeforeOpening);
assert.equal(S.isChordStatsLoaded("pop"), false);

// Existing synchronous callers can render immediately; data-backed callers can await readiness.
const cold = next(["ii7"], C, "swing");
assert.ok(cold.length >= 16 && cold.every((s) => s.corpusProbability === undefined));
const loading = S.loadChordStats();
assert.strictEqual(loading, S.loadChordStats());
assert.strictEqual(loading, S.loadChordStats("jazz"));
assert.equal(S.isChordStatsLoaded("swing"), false);
await loading;
assert.equal(S.isChordStatsLoaded("waltz"), true);
assert.equal(S.isChordStatsLoaded("pop"), false);
assert.equal(S.isChordStatsLoaded("bossa"), false);
assert.ok(next(["ii7"], C, "swing").some((s) => s.corpusProbability > 0));

// A restored sketch may ask for chords before the browser's load event.
let dispatchLoad;
const fakeWindow = { addEventListener(event, listener) {
  assert.equal(event, "load");
  dispatchLoad = listener;
} };
const browser = { exports: {} };
new Function("require", "module", "exports", "window", "document", out.outputFiles[0].text)(
  () => ({}), browser, browser.exports, fakeWindow, { readyState: "loading" });
const restored = browser.exports;
const firstFamily = restored.loadChordStats();
restored.suggestNext(r(["ii7"], C), { key: C, style: "swing", adventure: .3 });
await new Promise((resolve) => setImmediate(resolve));
assert.equal(restored.isChordStatsLoaded("swing"), false);
dispatchLoad();
await firstFamily;
assert.equal(restored.isChordStatsLoaded("swing"), true);

// Check the production-style browser split, in addition to CJS runtime semantics.
const split = await build({
  entryPoints: [fileURLToPath(new URL("../src/lib/chordSuggest.ts", import.meta.url))],
  bundle: true, write: false, outdir: "out", platform: "browser", format: "esm",
  splitting: true, metafile: true,
});
const modules = Object.entries(split.metafile.outputs);
const entry = modules.find(([, data]) => data.entryPoint?.endsWith("/chordSuggest.ts"))[1];
const corpusChunks = modules.filter(([, data]) => data.entryPoint?.match(/\/chordStats\.(?!coverage)[a-z]+\.ts$/));
assert.equal(corpusChunks.length, S.STYLE_FAMILIES.length);
assert.ok(corpusChunks.every(([file]) => entry.imports.some((dep) => dep.path === file && dep.kind === "dynamic-import")));
assert.ok(corpusChunks.every(([, value]) => value.bytes < 400_000));
assert.ok(!Object.keys(entry.inputs).some((file) => file.match(/chordStats\.(?!coverage)[a-z]+\.ts$/)));

assert.ok(S.STYLES.length >= 45);
assert.equal(S.STYLE_FAMILIES.flatMap(({ styles }) => styles).length, new Set(S.STYLES.map(({ id }) => id)).size);
for (const { styles } of S.STYLE_FAMILIES) {
  assert.ok(styles.length >= 4 && styles.length <= 8);
  assert.ok(S.PATTERNS.filter((p) => p.styles.some((id) => styles.some((style) => style.id === id))).length >= 4);
  assert.ok(styles.every(({ label, tip, examples }) => label && tip && examples.length >= 2 && examples.length <= 3));
}
await Promise.all(S.STYLES.map(({ id }) => S.loadChordStats(id)));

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

const qualityBundle = await build({
  entryPoints: [fileURLToPath(new URL("../src/lib/chordPads.ts", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "esm",
});
const { QUALITIES } = await import("data:text/javascript," + encodeURIComponent(qualityBundle.outputFiles[0].text));
const chordId = (chord) => JSON.stringify([chord.root, chord.quality, chord.bass ?? null]);
const legalChord = ({ root, quality, bass }) => Number.isInteger(root) && root >= 0 && root < 12 &&
  Object.hasOwn(QUALITIES, quality) && (bass == null || (Number.isInteger(bass) && bass >= 0 && bass < 12));
const pc = (n) => (n + 12) % 12;
const cycle = (chords) => [...chords.keys()].map((i) => {
  const rotated = chords.slice(i).concat(chords.slice(0, i));
  return rotated.map((c) => pc(c.root - rotated[0].root) + S.chordClass(c.quality)).join(" ");
}).sort()[0];
const patterns = S.PATTERNS.map((p) => r(p.chords, { root: 0, scale: p.mode }));
const fixed = new Set(patterns.map(cycle));
const four = new Set(patterns.filter((p) => p.length === 4).map(cycle));

function verifyPhrases(history, options) {
  const continuations = S.continueProgression(history, options);
  assert.ok(continuations.length >= 6, options.style);
  assert.equal(new Set(continuations.map((p) => p.chords.map(({ chord }) => chordId(chord)).join(" "))).size,
    continuations.length);
  assert.deepEqual(continuations, S.continueProgression(history, options));
  const signatures = new Set();
  for (const phrase of continuations) {
    const chords = phrase.chords.map(({ chord }) => chord);
    assert.equal(chords.length, options.length - history.length);
    assert.ok(chords.every(legalChord));
    assert.match(phrase.description, /[\u3400-\u9fff]/u);
    const all = history.concat(chords);
    const loop = new Set([cycle(all), cycle(chords)].filter((shape) => fixed.has(shape)));
    for (const signature of loop) {
      assert.ok(!signatures.has(signature), "a named progression is unique across rotations and keys");
      signatures.add(signature);
    }
    for (let i = 0; i <= all.length - 8; i++) {
      const signature = cycle(all.slice(i, i + 4));
      if (!four.has(signature)) continue;
      for (let j = i + 4; j <= all.length - 4; j++) {
        assert.notEqual(cycle(all.slice(j, j + 4)), signature, "a four-chord pattern appears only once");
      }
    }
  }
  return continuations;
}

let rankings = 0;
let batches = 0;
for (const { id: style } of S.STYLES) {
  for (const key of [C, Am]) {
    const history = r(key.scale === "major" ? ["I", "V", "vi", "IV"] : ["i", "VII", "VI", "V"], key);
    for (const adventure of [0, 1]) {
      for (const chords of [[], history]) {
        const ranked = S.suggestNext(chords, { key, style, adventure });
        assert.ok(ranked.length >= 16, style);
        assert.equal(ranked.length, new Set(ranked.map(({ chord }) => chordId(chord))).size, style);
        assert.equal(new Set(ranked.map(({ category }) => category)).size, 5, style);
        assert.ok(ranked.every(({ chord, reason, score }, i) => legalChord(chord) && reason &&
          score >= 0 && score <= 1 && (i === 0 || score <= ranked[i - 1].score)));
        rankings++;
      }
      for (const chords of [[], history]) {
        verifyPhrases(chords, { key, style, adventure, length: 8, seed: adventure ? 19 : 4 });
        batches++;
      }
    }
  }
}

const art = next(["I"], C, "art_rock", .5).slice(0, 10);
assert.ok(art.some(({ chord, category }) => chord.root === 4 && chord.quality === "major" || category === "borrowed"));
assert.ok(next(["I", "III", "IV"], C, "art_rock", .55).slice(0, 5)
  .some(({ chord }) => chord.root === 5 && chord.quality === "minor"));
assert.ok(next(["i", "VII"], Am, "art_rock", .55).slice(0, 5)
  .some(({ chord }) => chord.root === 2 && chord.quality === "major"));
assert.ok(next(["I5"], C, "punk", .5).slice(0, 10)
  .filter(({ chord }) => ["power", "major", "minor"].includes(chord.quality)).length >= 7);
assert.ok(S.PATTERNS.filter((p) => p.styles.includes("ballad"))
  .some((p) => p.name === "50 年代进行 1645"));
assert.ok(next(["I", "vi", "IV"], C, "ballad").slice(0, 5)
  .some(({ chord }) => chord.root === 7));
assert.ok(next(["I", "V", "vi", "iii"], C, "ballad").slice(0, 8)
  .some(({ pattern }) => pattern === "卡农进行"));
assert.ok(next(["IV", "V"], C, "ballad").slice(0, 8).some(({ pattern }) => pattern === "王道进行 4536"));
assert.ok(next(["I", "V/7", "vi", "I/5", "IV"], C, "ballad").slice(0, 8)
  .some(({ chord }) => chord.root === 0 && chord.bass === 4));
assert.ok(next(["Iadd9", "IIadd9"], C, "impressionism", .55).slice(0, 8)
  .some(({ chord, pattern }) => chord.quality === "add9" && pattern === "印象派加九平移"));
assert.ok(next(["I"], C, "impressionism", .55)
  .some(({ chord, corpusProbability }) => chord.root === 7 && chord.quality === "add9" && corpusProbability > 0));
assert.ok(next(["i7", "♭ii7"], Am, "modal_jazz", .55).slice(0, 8)
  .some(({ chord }) => (chord.root === 9 && chord.quality === "minor7") ||
    (chord.root === 2 && ["major", "dominant7"].includes(chord.quality))));
assert.ok(next(["Imaj9", "ii9", "V9"], C, "city_pop", .55).slice(0, 8)
  .some(({ chord }) => chord.root === 0 && chord.quality === "major9"));
assert.ok(next(["vi9"], C, "city_pop", .55)
  .some(({ chord, corpusProbability }) => chord.root === 0 && chord.quality === "major9" && corpusProbability > 0));
assert.ok(next(["ii7"], C, "city_pop", .55)
  .some(({ chord, corpusProbability }) => chord.root === 7 && chord.quality === "dominant7" && corpusProbability > 0));
assert.ok(next(["I/5", "V7"], C, "classicism").slice(0, 4)
  .some(({ chord, pattern }) => chord.root === 0 && pattern?.includes("终止")));
assert.ok(next(["i7", "IV9"], Am, "house", .5).some(({ chord }) => chord.quality === "dominant9"));
assert.ok(next(["I", "IV", "I", "II7"], C, "bluegrass").slice(0, 5)
  .some(({ chord, pattern }) => chord.root === 7 && pattern === "蓝草双属转回"));

const swing = next(["ii7"], C, "swing");
assert.equal(S.symbol(swing[0].chord, C), "G7");
assert.ok(swing[0].corpusProbability > .5);
const swingMoves = (adventure) => {
  const ranked = next(["ii7"], C, "swing", adventure);
  const frequent = ranked.find((s) => S.symbol(s.chord, C) === "G7");
  const rare = ranked.find((s) => S.symbol(s.chord, C) === "Gsus4");
  assert.ok(rare.corpusProbability > 0 && rare.corpusProbability < frequent.corpusProbability);
  return rare.score / frequent.score;
};
assert.ok(swingMoves(1) > swingMoves(0), "higher adventure lifts an observed rare move relative to a frequent one");
assert.equal(names(next(["ii7", "V7"], C, "bossa"))[0], "Cmaj7");
assert.ok(next(["iv7", "♭VII7"], C, "ballad_jazz").slice(0, 3).some((s) => s.pattern === "后门终止"));
assert.ok(next(["iv7", "iiø7", "V7"], Am, "waltz").slice(0, 5).some((s) => s.chord.quality === "minor6"));
assert.equal(names(next(["I7"], C, "gospel", .5))[0], "F");
assert.ok(next(["I", "I7", "IV"], C, "gospel", .5).slice(0, 5).some((s) => s.chord.root === 6 && s.chord.quality === "diminished7"));
assert.ok(next(["Imaj9", "ii9"], C, "neosoul", .5).slice(0, 4).some((s) => s.chord.quality === "sus4" && s.pattern?.includes("Neo-soul")));
assert.ok(!S.STYLES.find(({ id }) => id === "classical").ruleOnly);
assert.ok(next(["V7"], C, "classical").some(({ chord, corpusProbability }) =>
  chord.root === 0 && chord.quality === "major" && corpusProbability > 0));

// Transposition and consecutive repeated harmonies leave corpus probabilities invariant.
const bossa = next(["Imaj7", "ii7", "V7"], C, "bossa");
const tonicCorpus = (suggestions, key) => suggestions.find((s) => s.chord.root === key.root &&
  s.chord.quality === "major7" && s.chord.bass == null).corpusProbability;
assert.equal(tonicCorpus(bossa, C), tonicCorpus(next(["Imaj7", "ii7", "V7"], Eb, "bossa"), Eb));
assert.equal(tonicCorpus(bossa, C), tonicCorpus(next(["Imaj7", "ii7", "V7", "V7/7"], C, "bossa"), C));
assert.ok(tonicCorpus(next(["♯iv°7", "ii7", "V7"], C, "bossa"), C) > 0, "back off past an unseen context");

const adventurous = (adventure) => Array.from({ length: 6 }, (_, seed) =>
  S.continueProgression(r(["I", "vi"], C), { key: C, style: "pop", adventure, length: 8, seed }));
const calm = adventurous(0), wild = adventurous(1);
const offScale = (groups) => groups.flat().filter(({ id }) => id === "best").flatMap(({ chords }) => chords)
  .filter(({ category }) => category !== "diatonic").length;
assert.ok(offScale(wild) > offScale(calm), "higher adventure samples more chromatic moves across the same seeds");
assert.notDeepEqual(calm, wild);

console.log(`chord-suggest: legacy + ${rankings} ranking and ${batches} continuation scenarios, ${S.STYLES.length} styles, ${corpusChunks.length} lazy chunks, 12 adventure samples ok`);
