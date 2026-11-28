import assert from "node:assert/strict";
import { clip, loadScoreModules, note, projects, session, track } from "./score-pages-fixtures.mjs";

const A = await loadScoreModules();
const old = { document: globalThis.document, setInterval: globalThis.setInterval };
let mock;
try {
  globalThis.document = { documentElement: { style: { setProperty() {} } } };
  globalThis.setInterval = () => 0;
  const { createMockBackend } = await loadScoreModules(true);
  const snapshot = await createMockBackend().request("session.get");
  assert.equal(snapshot.ok, true);
  mock = snapshot.result;
} finally { Object.assign(globalThis, old); }

const normalGap = 20;
const gapLimit = 100;
const epsilon = 1e-6;
const near = (actual, expected, message) =>
  assert.ok(Math.abs(actual - expected) < epsilon, message + " (" + actual + " vs " + expected + ")");
const gaps = page => page.systems.slice(1).map((row, i) => {
  const prev = page.systems[i];
  return row.y - prev.y - prev.height;
});
const bodyHeight = page => page.height - page.margins.bottom - page.systems[0].y;
const naturalHeight = page => page.systems.reduce((total, row) => total + row.height, 0)
  + normalGap * (page.systems.length - 1);

// Measured after merging c357144, before changing system placement.
const previousPageCount = { mock: 5, quartet: 2, winds: 1, pop: 1 };
for (const [name, song] of Object.entries({ mock, ...projects })) for (const paper of ["a4", "letter"]) {
  const settings = song.score ?? A.EMPTY_SCORE_SETTINGS;
  const result = A.createScorePageEngine().build(song, { settings: { ...settings, layout: { ...settings.layout, paper } } });
  assert.ok(result.pages.length <= previousPageCount[name], name + " gained a page on " + paper);
  const rows = result.pages.flatMap(page => page.systems);
  assert.equal(rows[0].firstBar, result.score.bars[0].index);
  assert.equal(rows.at(-1).lastBar, result.score.bars.at(-1).index);
  rows.slice(1).forEach((row, i) => assert.equal(row.firstBar, rows[i].lastBar + 1));
  for (const page of result.pages) {
    for (const gap of gaps(page)) {
      assert.ok(gap >= normalGap - epsilon && gap <= gapLimit + epsilon,
        `${name} ${paper} page ${page.index + 1} gap ${gap.toFixed(2)} is outside [20, 100]`);
      if (page === result.pages.at(-1)) near(gap, normalGap, name + " last page uses normal spacing");
    }
  }
  if (name === "mock") {
    near(gaps(result.pages[0])[0], gapLimit, "Mock first page reaches the cap");
    if (paper === "a4") {
      const nearlyFull = result.pages[1];
      const extra = (bodyHeight(nearlyFull) - naturalHeight(nearlyFull)) / gaps(nearlyFull).length;
      assert.ok(extra > 0 && extra < gapLimit - normalGap);
      gaps(nearlyFull).forEach(gap => near(gap, normalGap + extra, "Nearly full page uses its available space"));
    } else {
      assert.ok(gaps(result.pages.at(-1)).length > 0, "Mock Letter final page exercises the normal gap");
    }
  }
  console.log("score spacing", name, paper, result.pages.length, JSON.stringify(result.pages.map(page =>
    gaps(page).map(gap => Number(gap.toFixed(2))))));
}

// Extreme pitches make the third system too tall to fit on a sparse page.
// The first page has two systems, so the threshold, rather than the row count, excludes justification.
const tracks = Array.from({ length: 4 }, (_, i) => track(String(i), "Lead " + i, [clip("c" + i, 0, 24,
  [note(60, 0), note(60, 4), note(13, 8), note(116, 8), note(60, 12), note(60, 16), note(60, 20)])]));
const sparse = session("Sparse page", tracks, 24, { score: { layout: { barsPerSystem: 1 }, tracks: {}, order: [] } });
const { pages } = A.createScorePageEngine().build(sparse);
assert.equal(pages.length, 3);
assert.equal(pages[0].systems.length, 2);
assert.ok(naturalHeight(pages[0]) / bodyHeight(pages[0]) < .6, "Fixture is below the natural fill threshold");
near(gaps(pages[0])[0], normalGap, "Sparse nonfinal page uses normal spacing");
const finalPage = pages.at(-1);
assert.equal(finalPage.systems.length, 3);
assert.ok(naturalHeight(finalPage) / bodyHeight(finalPage) >= .6, "Final fixture is above the natural fill threshold");
gaps(finalPage).forEach(gap => near(gap, normalGap, "Final page uses normal spacing even above the fill threshold"));
console.log("score spacing: sparse nonfinal and multi-system final pages use the normal gap");
