import assert from "node:assert/strict";
import { clip, loadScoreModules, note, session, track } from "./score-pages-fixtures.mjs";

const A = await loadScoreModules();
const cp = ch => ch.codePointAt(0);
const face = { units: 2048, ascent: 1700, descent: -350 };
const square = [2048, 80, 20, 1930, 1830, "M80 20L1930 20L1930 1830L80 1830Z"];
const calls = [];
const absent = 0x10ffff;
const backend = { request: async (method, params) => {
  assert.equal(method, "font.outlines");
  calls.push(params);
  return { ok: true, result: { ...face,
    glyphs: Object.fromEntries([...params.text].map(cp).filter(ch => ch !== absent).map(ch => [ch, square])),
  } };
} };

const one = session("黔", [track("vn", "Violin II", [clip("a", 0, 4, [note(64, 0)])])], 120,
  { score: { layout: { instrumentNames: "en", barsPerSystem: 1 }, tracks: {}, order: [] },
    markers: [{ name: "渝", startBeat: 84 }],
  });
const engine = A.createScorePageEngine();
const before = engine.build(one);
assert.ok(before.pages.length > 1);
assert.match(before.pages[0].svg, /regular-63/);
const originalPdf = A.scorePagesToPdf(before);
const collection = A.collectScoreText(one, undefined, [{ kind: "score" }]);
assert.deepEqual(collection, { regular: [], bold: [cp("黔"), cp("渝")] });
const titleOnly = await A.ensureScoreGlyphs(backend, [cp("黔"), cp("黔")], "bold");
assert.deepEqual(titleOnly, []);
const title = engine.build(one);
assert.equal(title.stats.redrawnSystems, 0);
assert.equal(title.stats.redrawnPages, 1);
assert.match(title.pages[0].svg, /supplement-bold-40660/);
assert.deepEqual(A.scorePagesToPdf(before), originalPdf, "The previously engraved PDF remains consistent with its SVG");
const markPage = title.pages.find(p => p.systems.some(row => row.firstBar === 21)).index;
const concurrent = await Promise.all([
  A.ensureScoreGlyphs(backend, [cp("渝"), absent], "bold"),
  A.ensureScoreGlyphs(backend, [cp("渝")], "bold"),
]);
assert.deepEqual(concurrent, [[absent], []]);
assert.deepEqual(await A.ensureScoreGlyphs(backend, [absent, cp("渝")], "bold"), [absent]);
assert.equal(calls.length, 2);
const changed = engine.build(one);
assert.equal(changed.stats.redrawnSystems, 1);
assert.equal(changed.stats.redrawnPages, 1);
for (const page of changed.pages) assert.equal(page.svg === title.pages[page.index].svg, page.index !== markPage);
assert.deepEqual(await A.ensureScoreGlyphs(backend, [cp("渝")], "regular"), []);
assert.equal(calls.length, 3, "Regular and bold have distinct glyph coverage");
assert.equal(engine.build(one).stats.redrawnPages, 0);

const localized = { ...one, projectName: "山海", tempoMap: [{ beat: 0, bpm: 100, text: "慢板" }],
  score: { layout: { subtitle: "合奏", composer: "天地", arranger: "流水" }, tracks: {
    vn: { name: "弦乐组", abbreviation: "弦组", partLayout: { subtitle: "独奏" } },
  }, order: [] } };
const all = A.collectScoreText(localized);
assert.ok([..."弦乐组合奏天地流水独奏"].every(ch => all.regular.includes(cp(ch))));
assert.ok([..."山海慢板渝"].every(ch => all.bold.includes(cp(ch))));
assert.equal(A.DEFAULT_SCORE_LAYOUT.instrumentNames, "zh");
assert.ok(A.SCORE_INSTRUMENTS.every(i => i.nameZh && i.abbreviationZh));
const named = A.projectScoreToMusicXml(A.buildProjectScore(localized));
assert.match(named, /<part-name>弦乐组<\/part-name><part-abbreviation>弦组<\/part-abbreviation>/);
for (const [mode, name] of [["en", "Violin II"], ["zh", "小提琴 II"], ["track", "Violin II"]]) {
  const settings = { layout: { instrumentNames: mode }, tracks: {}, order: [] };
  assert.ok(A.projectScoreToMusicXml(A.buildProjectScore(one, { settings })).includes("<part-name>" + name + "</part-name>"));
}

const genericNames = [
  ["cn", "合成主奏", "合成主奏", "合成"],
  ["en", "Nebula Rise", "Nebula Rise", "Nebu."],
  ["full", "Echo Pad", "North & West", "Echo."],
  ["short", "星云伴奏", "星云伴奏", "星伴"],
];
const generic = session("Generic tracks", genericNames.map(([id, trackName]) =>
  track(id, trackName, [clip(id, 0, 8, [note(64, 0), note(65, 4)])])), 8, {
  score: { layout: { barsPerSystem: 1 }, tracks: { full: { name: "North & West" }, short: { abbreviation: "星伴" } }, order: [] },
});
const staffLabels = node => node.nodeName === "text" && Number(node.attrs.x) < 0
  ? [node.textContent] : node.children.flatMap(staffLabels);
const exportCalls = [];
const saveBackend = { request: async (method, params) => { exportCalls.push({ method, params }); return { ok: true }; } };
for (const mode of ["zh", "en", "track"]) {
  const settings = { ...generic.score, layout: { ...generic.score.layout, instrumentNames: mode } };
  const total = engine.build(generic, { settings });
  assert.ok(total.score.parts.every(part => part.instrument.id === "treble"));
  const names = genericNames.map(([, , name]) => name);
  const shortNames = genericNames.map(([id, trackName, , short]) => mode === "track" && id !== "short" ? trackName : short);
  const drawings = total.pages.flatMap(page => page.drawing.slice(1));
  assert.equal(drawings.length, 2);
  assert.deepEqual(staffLabels(drawings[0].root), names, mode + " full staff labels");
  assert.deepEqual(staffLabels(drawings[1].root), shortNames, mode + " later-system staff labels");

  const xml = A.projectScoreToMusicXml(total.score);
  for (const [i, name] of names.entries()) {
    const escaped = name.replaceAll("&", "&amp;");
    assert.ok(xml.includes("<part-name>" + escaped + "</part-name><part-abbreviation>" + shortNames[i] + "</part-abbreviation>"));
  }
  const regular = A.collectScoreText(generic, settings).regular;
  assert.ok([..."合成主奏星云伴奏"].every(ch => regular.includes(cp(ch))));

  await A.saveScoreSet(saveBackend, generic, "musicxml", { settings });
  const batch = exportCalls.at(-1);
  assert.equal(batch.method, "file.save_score_batch");
  assert.deepEqual(batch.params.files.map(file => file.suggestedName),
    ["Generic tracks", ...names.map(name => "Generic tracks - " + name)]);
  assert.match(batch.params.files[1].text, /<part-name>合成主奏<\/part-name>/);
  const view = { kind: "part", trackId: "en" };
  await A.saveScorePages(saveBackend, engine.build(generic, { view, settings }), "pdf");
  assert.equal(exportCalls.at(-1).method, "file.save_binary");
  assert.equal(exportCalls.at(-1).params.suggestedName, "Generic tracks - Nebula Rise");
}

const old = { document: globalThis.document, setInterval: globalThis.setInterval };
try {
  globalThis.document = { documentElement: { style: { setProperty() {} } } };
  globalThis.setInterval = () => 0;
  const { createMockBackend } = await loadScoreModules(true);
  const mock = createMockBackend();
  const revision = (await mock.request("session.get")).revision;
  const empty = await mock.request("font.outlines", { text: "中文（日本語）", weight: "bold" });
  assert.equal(empty.ok, true);
  assert.equal(empty.revision, revision);
  assert.deepEqual(empty.result.glyphs, {});
  assert.equal((await mock.request("font.outlines", { text: 1 })).ok, false);
  assert.equal((await mock.request("score.set_layout", { patch: { instrumentNames: "track" } })).ok, true);
  assert.equal((await mock.request("score.get")).result.layout.instrumentNames, "track");
} finally { Object.assign(globalThis, old); }
console.log("score fonts: per-weight collection, request deduplication, scoped invalidation and instrument names passed");
