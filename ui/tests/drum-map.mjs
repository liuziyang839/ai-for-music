// The drum page's rows follow the target instrument's drum map (src/lib/drumMap.ts): every drum of the map, rows with
// hits kept, empty rows outside the map dropped, never more than 32 rows and never a row with hits lost.
import assert from "node:assert/strict";
import { createRequire } from "node:module";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const require = createRequire(import.meta.url);
const result = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/drumMap.ts", import.meta.url))], bundle: true, write: false,
  platform: "node", format: "cjs", plugins: [{ name: "stub-store", setup(b) { b.onResolve({ filter: /(store|music)$/ }, (a) => ({ path: a.path, namespace: "stub" }));
    b.onLoad({ filter: /.*/, namespace: "stub" }, () => ({ contents: "export const backend = {}; export const noteName = (n) => 'N' + n;", loader: "ts" })); } }] });
const module = { exports: {} };
new Function("require", "module", "exports", result.outputFiles[0].text)(require, module, module.exports);
const { rowsFor, sameRows, GM_KIT, GM_DRUMS, MAX_ROWS, drumMapKey } = module.exports;

const lane = (note, hits = 0) => ({ note, steps: Array.from({ length: hits }, (_, i) => ({ index: i })) });
const make = (note) => lane(note);
const map = (notes) => ({ source: "rack", label: "x", entries: notes.map((note) => ({ note, name: String(note) })) });

assert.ok(GM_KIT.length >= 12 && GM_KIT.every((n) => GM_DRUMS[n]), "the GM kit rows all have names");
assert.deepEqual(rowsFor([], map([36, 38, 42]), make).map((l) => l.note), [36, 38, 42], "a new pattern gets every drum of the map");
// the old 7-row default: rows with hits stay (at the end when outside the map), empty ones outside the map go
const old = [lane(36, 4), lane(38, 2), lane(42), lane(46), lane(56, 1), lane(39), lane(53)];
const rows = rowsFor(old, map([36, 38, 39, 42, 46, 41, 45, 48]), make);
assert.deepEqual(rows.map((l) => l.note), [36, 38, 39, 42, 46, 41, 45, 48, 56]);
assert.equal(rows[0].steps.length, 4, "existing rows keep their hits");
assert.ok(sameRows(rowsFor(rows, map([36, 38, 39, 42, 46, 41, 45, 48]), make), rows), "syncing twice changes nothing");
// at most 32 rows; rows with hits are never dropped, empty map rows give way
const many = Array.from({ length: 40 }, (_, i) => 30 + i);
const full = rowsFor([lane(100, 3), lane(101, 3)], map(many), make);
assert.equal(full.length, MAX_ROWS);
assert.ok(full.some((l) => l.note === 100) && full.some((l) => l.note === 101), "hits outside the map survive a full map");
assert.notEqual(drumMapKey({ id: "t", plugins: [{ id: "a", type: "instrument", name: "A" }] }), drumMapKey({ id: "t", plugins: [{ id: "b", type: "instrument", name: "B" }] }),
  "changing the instrument changes the key (the rows follow)");
console.log("drum-map ok");
