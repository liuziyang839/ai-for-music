import assert from "node:assert/strict";
import { benchmarkFixture, clip, loadScoreModules, note, projects, session, track } from "./score-pages-fixtures.mjs";

const A = await loadScoreModules();
if (process.argv.includes("--performance")) {
  const song = benchmarkFixture(), edit = A.createScorePageEngine();
  const before = performance.now();
  const layout = edit.build(song);
  const cold = performance.now() - before;
  // Immutable session/track/clip/note update, as delivered by the bridge.
  const changed = structuredClone(song.tracks[3].clips[10]);
  changed.notes[4].pitch -= 2;
  const next = { ...song, tracks: song.tracks.map((t, i) => i === 3
    ? { ...t, clips: t.clips.map(c => c.id === changed.id ? changed : c) } : t) };
  const editStart = performance.now();
  const updated = edit.build(next);
  const incremental = performance.now() - editStart;
  console.log(JSON.stringify({ bars: layout.score.bars.length, tracks: layout.score.parts.length, notes: 6400,
    coldMs: cold, incrementalMs: incremental, ...updated.stats, pages: layout.pages.length }));
  assert.equal(layout.score.bars.length, 200);
  assert.equal(updated.stats.redrawnSystems, 1);
  assert.ok(cold <= 1500, "Cold score layout exceeded 1500 ms");
  assert.ok(incremental <= 150, "Single-note score layout exceeded 150 ms");
}
const engine = A.createScorePageEngine();
const epsilon = .012;
const inside = (box, within) => box.x >= within.x - epsilon && box.y >= within.y - epsilon &&
  box.x + box.width <= within.x + within.width + epsilon && box.y + box.height <= within.y + within.height + epsilon;

for (const [name, song] of Object.entries(projects)) for (const paper of ["a4", "letter"]) {
  const settings = { ...song.score, layout: { ...song.score.layout, paper } };
  const result = engine.build(song, { settings });
  assert.equal(result.score.parts.length, song.tracks.length);
  assert.ok(result.pages.length);
  const same = A.createScorePageEngine().build(song, { settings });
  assert.equal(result.pages.length, same.pages.length);
  assert.deepEqual(result.pages.map(p => p.svg), same.pages.map(p => p.svg));
  for (const page of result.pages) {
    const { margins } = page;
    const usable = { x: margins.left, y: margins.top, width: page.width - margins.left - margins.right, height: page.height - margins.top - margins.bottom };
    let bottom = usable.y;
    assert.match(page.svg, /^<svg xmlns=/);
    assert.match(page.svg, /<use href=/);
    for (const row of page.systems) {
      assert.ok(row.y >= bottom - epsilon, name + " overlapping systems");
      assert.ok(inside(row, usable), name + " out-of-page system");
      bottom = row.y + row.height;
      let prior = row.y;
      for (const staff of row.staves) {
        assert.ok(inside(staff, row), name + " out-of-system staff");
        assert.ok(staff.y >= prior - epsilon, name + " overlapping staves");
        prior = staff.y + staff.height;
        staff.measures.forEach((bar, i) => {
          assert.ok(inside(bar, staff), name + " out-of-staff measure");
          assert.ok(bar.noteStartX >= bar.x && bar.noteEndX <= bar.x + bar.width + epsilon && bar.noteStartX < bar.noteEndX);
          assert.equal(bar.x, row.staves[0].measures[i].x);
          assert.equal(bar.width, row.staves[0].measures[i].width);
        });
      }
      for (const n of row.notes) {
        const staff = row.staves.find(s => s.trackId === n.trackId && s.staff === n.staff);
        const measure = staff.measures.find(m => m.bar === n.bar);
        assert.ok(inside(n, measure), name + " out-of-measure note " + JSON.stringify(n) + " in " + JSON.stringify(measure));
        const hit = A.hitTestScorePage(page, n.x + n.width / 2, n.y + n.height / 2);
        assert.equal(hit.trackId, n.trackId);
        assert.ok(hit.notes?.[0]?.clipId);
      }
    }
  }
  console.log("score geometry", name, paper, result.pages.length);
}

const winds = projects.winds;
const written = engine.build(winds).score;
const concert = engine.build(winds, { settings: { ...winds.score, layout: { pitch: "concert" } } }).score;
const firstPitch = p => p.staves[0].measures[0].voices[0].events.find(e => e.notes.length).notes[0].pitch;
assert.deepEqual(written.parts.map(firstPitch), [62, 60, 64]);
assert.deepEqual(concert.parts.map(firstPitch), [60, 53, 55]);
assert.deepEqual(written.parts.map(p => p.fifths[0]), [2, 1, 3]);
assert.deepEqual(concert.parts.map(p => p.fifths[0]), [0, 0, 0]);
assert.deepEqual(written.bars[7].keyChanges, [{ tick: 96, key: { root: 5, mode: "minor" } }]);
assert.deepEqual(written.parts[0].inlineFifths[7], [{ tick: 96, fifths: -2 }]);
const partView = { kind: "part", trackId: "cl" };
const part = engine.build(winds, { view: partView });
assert.equal(part.score.layout.paper, "letter");
assert.equal(part.score.parts.length, 1);
assert.deepEqual(part.score.parts[0].staves, written.parts[0].staves);
assert.deepEqual(A.scoreMeasureSpans(part.score).filter(m => m.count > 1), [{ start: 2, count: 5 }]);
const collapse = part.pages.flatMap(p => p.systems.flatMap(s => s.staves[0].measures)).find(m => m.count === 5);
assert.equal(collapse.bar, 2);
const restPage = part.pages.find(p => p.systems.some(s => s.staves[0].measures.includes(collapse)));
assert.equal(A.hitTestScorePage(restPage, collapse.x + 2, collapse.y + collapse.height / 2).measureCount, 5);

const landscape = engine.build(winds, { settings: { ...winds.score, layout: { orientation: "landscape" } } });
assert.deepEqual([landscape.pages[0].widthMm, landscape.pages[0].heightMm], [297, 210]);

const dense = session("Dense bar", [track("dense", "Flute", [clip("fast", 0, 4,
  Array.from({ length: 32 }, (_, i) => note(i % 2 ? 62 : 73, i / 8, 1 / 8)))])], 4, {
    score: { tracks: { dense: { grid: "1/32" } }, order: [], layout: {
      staffSizeMm: 10, marginsMm: { top: 20, right: 40, bottom: 20, left: 40 },
    } },
  });
const denseResult = engine.build(dense);
const denseRow = denseResult.pages.flatMap(page => page.systems)[0];
assert.equal(denseRow.notes.length, 32);
for (const box of denseRow.notes) assert.ok(inside(box, denseRow.staves[0].measures[0]), "dense note overflow");

const loop = { ...clip("loop", 4, 8, []), looped: true, loopStartBeat: 0, loopLengthBeats: 2, sourceNotes: [{ ...note(72, 0), noteId: "loop-source" }] };
const loopSong = session("Loop selection", [track("loop-track", "Flute", [loop])], 12);
const selection = engine.build(loopSong, { range: { startBeat: 5, endBeat: 10 } });
assert.deepEqual(selection.score.bars.map(b => b.index), [1, 2]);
const sourceRefs = [...selection.score.parts[0].sources.values()];
assert.equal(sourceRefs.length, 2);
assert.ok(sourceRefs.every(ref => ref.noteKey === "loop-source" && ref.sourceIndex === 0 && ref.noteIndex === -1));

console.log("score pages: geometry, transposition, parts, source hits and loops passed");
