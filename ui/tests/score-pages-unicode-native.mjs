import assert from "node:assert/strict";
import { randomUUID } from "node:crypto";
import { readFile, writeFile, mkdir } from "node:fs/promises";
import { createConnection } from "node:net";
import { join } from "node:path";
import { benchmarkFixture, clip, loadScoreModules, note, session, track } from "./score-pages-fixtures.mjs";

const endpoint = process.env.AFM_SCORE_FONT_ENDPOINT;
if (!endpoint) {
  console.log("score Unicode native fixture is exercised by tests/test_score_unicode.py");
  process.exit(0);
}
const A = await loadScoreModules();
const config = JSON.parse((await readFile(endpoint, "utf8")).replace(/^\uFEFF/, ""));
assert.equal(config.host, "127.0.0.1");
assert.equal(config.protocol, 1);
const faces = { regular: {}, bold: {} };
const requestMs = [];
const backend = { native: true, request(method, params) {
  const began = performance.now();
  return new Promise((resolve, reject) => {
    const chunks = [];
    const socket = createConnection({ host: config.host, port: config.port }, () => {
      socket.write(JSON.stringify({ id: randomUUID(), token: config.token, method, params }) + "\n");
    });
    socket.setTimeout(20000, () => socket.destroy(new Error("Font outline request timed out")));
    socket.on("error", reject);
    socket.on("data", chunk => {
      chunks.push(chunk);
      if (!chunk.includes(10)) return;
      socket.destroy();
      try {
        const response = JSON.parse(Buffer.concat(chunks).toString("utf8").split("\n", 1)[0]);
        requestMs.push(performance.now() - began);
        if (response.ok) Object.assign(faces[params.weight ?? "regular"], response.result.glyphs);
        resolve(response);
      } catch (err) { reject(err); }
    });
    socket.on("close", () => reject(new Error("Font outline connection closed before a reply")));
  });
} };

const title = "山海弦歌";
const publishing = { subtitle: "江南合奏（全谱）", composer: "作曲张华", arranger: "编曲李明" };
const tracks = [
  track("vn", "弦乐轨道", [clip("v", 0, 84, [note(64, 0), note(65, 44), note(66, 80)])]),
  track("fl", "江南笛声", [clip("f", 0, 84, [note(72, 0), note(75, 24), note(72, 62)])]),
];
const local = session(title, tracks, 84, { markers: [{ name: "排练甲", startBeat: 4 }, { name: "第２乐章", startBeat: 48 }],
  tempoMap: [{ beat: 0, bpm: 100, text: "从容" }, { beat: 48, bpm: 128, text: "渐快" }],
  score: { layout: { ...publishing, instrumentNames: "track", barsPerSystem: 1 }, order: [],
    tracks: { vn: { instrument: "violin", name: "华彩乐器", abbreviation: "华彩" }, fl: { instrument: "flute" } } },
});

if (process.argv.includes("--performance")) {
  // Include exactly 200 distinct Han code points in visible score text.
  const song = benchmarkFixture();
  const han = new Set([...title]);
  for (let next = 0x4e00; han.size < 200; next++) han.add(String.fromCodePoint(next));
  const chars = [...han];
  song.projectName = title;
  song.score.layout.instrumentNames = "track";
  song.score.layout.composer = chars.slice(4, 12).join("");
  song.score.layout.arranger = chars.slice(12, 20).join("");
  for (const [i, part] of song.tracks.entries()) part.name = chars.slice(20 + i * 2, 22 + i * 2).join("");
  song.markers = chars.slice(36).reduce((markers, char, i) => {
    const index = Math.floor(i / 10);
    if (!markers[index]) markers[index] = { name: "", startBeat: index * 32 };
    markers[index].name += char;
    return markers;
  }, []);
  const views = [{ kind: "score" }];
  const engine = A.createScorePageEngine();
  const began = performance.now();
  const missing = await A.prepareScoreGlyphs(backend, song, undefined, views);
  const prepared = performance.now();
  const engraved = engine.build(song);
  const cold = performance.now() - began;
  assert.deepEqual(missing, { regular: [], bold: [] });
  const requested = A.collectScoreText(song, undefined, views);
  assert.equal(new Set([...requested.regular, ...requested.bold]).size, 200);
  assert.equal(requestMs.length, 2);
  assert.ok(engraved.pages.every(page => !/regular-63/.test(page.svg)));
  const changed = structuredClone(song.tracks[3].clips[10]);
  changed.notes[4].pitch -= 2;
  const next = { ...song, tracks: song.tracks.map((t, i) => i === 3
    ? { ...t, clips: t.clips.map(c => c.id === changed.id ? changed : c) } : t) };
  const editStart = performance.now();
  const edited = engine.build(next);
  const editMs = performance.now() - editStart;
  console.log(JSON.stringify({ han: 200, nativeBridgeMs: requestMs.slice(), preparationMs: prepared - began,
    layoutMs: cold - (prepared - began), coldMs: cold, editMs, ...edited.stats, pages: engraved.pages.length }));
  assert.equal(edited.stats.redrawnSystems, 1);
  assert.equal(edited.stats.redrawnPages, 1);
  assert.ok(cold <= 1500, "Cold outline request and score layout exceeded 1500 ms");
  assert.ok(editMs <= 150, "Single-note score layout exceeded 150 ms");
}

const unavailable = await A.prepareScoreGlyphs(backend, local);
assert.deepEqual(unavailable, { regular: [], bold: [] });
const firstCount = requestMs.length;
await A.prepareScoreGlyphs(backend, local);
assert.equal(requestMs.length, firstCount);
const engine = A.createScorePageEngine();
const out = process.env.AFM_SCORE_UNICODE_ARTIFACTS;
await mkdir(out, { recursive: true });
const manifest = [];
const visit = (node, predicate) => predicate(node) ? node : node.children.map(child => visit(child, predicate)).find(Boolean);

function ink(node, face) {
  const size = Number.parseFloat(node.attrs["font-size"]);
  assert.ok(size > 0, node.attrs);
  let x = Number(node.attrs.x), min = Infinity, max = -Infinity;
  for (const ch of node.textContent) {
    const glyph = face[ch.codePointAt(0)];
    assert.ok(glyph, ch);
    const scale = size / 2048;
    min = Math.min(min, x + glyph[1] * scale);
    max = Math.max(max, x + glyph[3] * scale);
    x += glyph[0] * scale;
  }
  return { min, max };
}
for (const view of [{ kind: "score" }, { kind: "part", trackId: "vn" }]) {
  const result = engine.build(local, { view });
  const name = view.kind === "score" ? "unicode-score" : "unicode-part";
  assert.ok(result.pages.length >= (view.kind === "score" ? 2 : 1));
  assert.ok(result.pages.every(page => !/regular-63/.test(page.svg)), "No replacement mark in any SVG page");
  assert.match(result.pages[0].svg, /supplement-bold-/);
  assert.match(result.pages[0].svg, /supplement-regular-/);
  const page = result.pages[0];
  const meta = visit(page.drawing[0].root, node => node.nodeName === "text" && node.textContent === title);
  assert.ok(meta, "Chinese title emitted");
  const { min, max } = ink(meta, faces.bold);
  assert.ok(Math.abs((min + max) / 2 - page.width / 2) < 0.12, "Chinese title ink is centered");
  if (view.kind === "score") for (const label of ["华彩乐器", "江南笛声"]) {
    const node = visit(page.drawing[1].root, node => node.nodeName === "text" && node.textContent === label);
    assert.ok(node, label);
    const box = ink(node, faces.regular);
    assert.ok(box.max < -12, "Instrument label leaves space before the staff");
    assert.ok(page.drawing[1].x + box.min * (page.drawing[1].scale ?? 1) > page.margins.left, "Label fits the left margin");
  }
  for (const page of result.pages) await writeFile(join(out, name + "-" + (page.index + 1) + ".svg"), page.svg);
  await writeFile(join(out, name + ".pdf"), A.scorePagesToPdf(result));
  const xml = A.projectScoreToMusicXml(result.score);
  for (const text of [title, publishing.composer, publishing.arranger, "华彩乐器", "排练甲", "渐快"])
    assert.ok(xml.includes(text), text);
  await writeFile(join(out, name + ".musicxml"), xml);
  manifest.push({ filename: name, widthMm: page.widthMm, heightMm: page.heightMm, pages: result.pages.length,
    expected: result.score.parts.map(p => ({
      clefs: p.instrument.clefs, instrument: p.instrument.id, transpose: 0, writtenFifths: 0, keyOffsets: [0], voices: 1,
      notes: tracks.find(t => t.id === p.trackId).clips[0].notes.map(n => [n.pitch, n.startBeat, n.lengthBeats]),
    })),
  });
}
await writeFile(join(out, "manifest.json"), JSON.stringify(manifest, null, 2));
console.log("score Unicode: native regular and bold outlines, centered title, name margins, PDFs, SVGs and UTF-8 MusicXML exported");
