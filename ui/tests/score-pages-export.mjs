import assert from "node:assert/strict";
import { mkdir, writeFile } from "node:fs/promises";
import { join } from "node:path";
import { loadScoreModules, projects } from "./score-pages-fixtures.mjs";

const A = await loadScoreModules();
const engine = A.createScorePageEngine();
const out = process.env.AFM_SCORE_EXPORT_FIXTURES;
if (out) await mkdir(out, { recursive: true });
const manifest = [];
for (const [name, song] of Object.entries(projects)) {
  for (const view of [{ kind: "score" }, ...song.tracks.map(t => ({ kind: "part", trackId: t.id }))]) {
    for (const paper of ["a4", "letter"]) {
      const settings = { ...song.score, layout: { ...song.score.layout, paper } };
      const layout = engine.build(song, { view, settings });
      const xml = A.projectScoreToMusicXml(layout.score), pdf = A.scorePagesToPdf(layout);
      const filename = [name, view.trackId ?? "score", paper].join("-");
      assert.match(xml, /<score-partwise version="4.0">/);
      assert.equal([...xml.matchAll(/<score-part id=/g)].length, layout.score.parts.length);
      assert.equal([...xml.matchAll(/<part id=/g)].length, layout.score.parts.length);
      assert.equal(Buffer.from(pdf.subarray(0, 8)).toString("ascii"), "%PDF-1.4");
      if (name === "winds") assert.match(xml, /<transpose><diatonic>-?[0-9]+<\/diatonic><chromatic>-[0-9]+<\/chromatic>/);
      if (name === "pop" && (!view.trackId || view.trackId === "dr")) {
        assert.match(xml, /<clef number="1"><sign>percussion<\/sign>/);
        assert.match(xml, /<unpitched><display-step>[A-G]<\/display-step>/);
        assert.match(xml, /<notehead>diamond<\/notehead>/);
        assert.match(xml, /<midi-unpitched>37<\/midi-unpitched>/);
      }
      if (view.kind === "part") assert.match(xml, /<multiple-rest>[0-9]+<\/multiple-rest>/);
      if (out) {
        await writeFile(join(out, filename + ".musicxml"), xml);
        await writeFile(join(out, filename + ".pdf"), pdf);
        if (paper === "a4" && view.kind === "score")
          for (const page of layout.pages) await writeFile(join(out, filename + "-" + (page.index + 1) + ".svg"), page.svg);
      }
      const expected = layout.score.parts.map(p => {
        const track = song.tracks.find(t => t.id === p.trackId);
        return { instrument: p.instrument.id, clefs: p.instrument.clefs, transpose: p.transpose.chromatic,
          writtenFifths: p.fifths[0], voices: p.staves.reduce((max, s) => Math.max(max, ...s.measures.map(m => m.voices.length)), 0),
          keyOffsets: song.harmony?.keys.map(key => key.beat) ?? [0],
          // Signed MIDI transposition and timeline values are checked against the
          // authored clip notes, independently of the export model.
          notes: track.clips.flatMap(c => c.notes.map(n => [n.pitch, c.startBeat + n.startBeat, n.lengthBeats])),
        };
      });
      manifest.push({ filename, widthMm: layout.pages[0].widthMm, heightMm: layout.pages[0].heightMm, pages: layout.pages.length, expected });
    }
  }
}

const calls = [];
const backend = { request: async (method, params) => { calls.push({ method, params }); return { ok: true }; } };
const layout = engine.build(projects.pop);
await A.saveScorePages(backend, layout, "pdf");
assert.equal(calls.at(-1).method, "file.save_binary");
assert.ok(Buffer.from(calls.at(-1).params.base64, "base64").subarray(0, 5).equals(Buffer.from("%PDF-")));
await A.saveScoreSet(backend, projects.winds, "musicxml");
assert.equal(calls.at(-1).method, "file.save_score_batch");
assert.equal(calls.at(-1).params.files.length, 4);
await A.saveScorePages(backend, layout, "musicxml");
assert.equal(calls.at(-1).method, "file.save_text");
if (out) await writeFile(join(out, "manifest.json"), JSON.stringify(manifest, null, 2));
const old = { document: globalThis.document, window: globalThis.window, setInterval: globalThis.setInterval };
const files = new Map([["Score.pdf", new Blob(["existing"])]]);
let downloaded;
try {
  globalThis.document = { documentElement: { style: { setProperty() {} } },
    createElement() { return { click() { downloaded = { name: this.download, url: this.href }; } }; } };
  globalThis.window = { showDirectoryPicker: async () => ({
    async *values() { for (const name of files.keys()) yield { name }; },
    getFileHandle: async name => ({ createWritable: async () => ({
      write: async data => files.set(name, data), close: async () => {}, abort: async () => {},
    }) }),
  }) };
  const { createMockBackend } = await loadScoreModules(true);
  globalThis.setInterval = () => 0;
  const browser = createMockBackend();
  globalThis.setInterval = old.setInterval;
  const boot = await browser.request("session.get");
  const trackId = boot.result.tracks[0].id;
  assert.equal((await browser.request("score.set_track", { trackId, patch: {
    instrument: "piano", partLayout: { orientation: "landscape" },
  } })).ok, true);
  assert.equal((await browser.request("score.get")).result.tracks[trackId].instrument, "piano");
  await browser.request("edit.undo");
  assert.deepEqual((await browser.request("score.get")).result, { layout: {}, tracks: {}, order: [] });
  await browser.request("edit.redo");
  assert.equal((await browser.request("score.get")).result.tracks[trackId].partLayout.orientation, "landscape");
  const before = await browser.request("session.get");
  const pdf = { suggestedName: "Score", extension: "pdf", base64: Buffer.from(A.scorePagesToPdf(layout)).toString("base64") };
  assert.equal((await browser.request("file.save_binary", pdf)).ok, true);
  assert.equal(downloaded.name, "Score.pdf");
  assert.equal((await (await fetch(downloaded.url)).text()).slice(0, 5), "%PDF-");
  assert.deepEqual((await browser.request("file.save_score_batch", { files: [pdf, pdf] })).result,
    { paths: ["Score (2).pdf", "Score (3).pdf"] });
  assert.equal(await files.get("Score.pdf").text(), "existing");
  assert.equal((await browser.request("session.get")).revision, before.revision);
} finally { Object.assign(globalThis, old); }
console.log("score export:", manifest.length, "MusicXML/PDF variants and save requests passed");
