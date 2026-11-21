import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/clipGain.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const G = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('clipGain: ' + name); }

check('dB <-> y round-trips and clamps', () => {
  for (const db of [-36, -12, 0, 6, 12]) assert.equal(G.yToDb(G.dbToY(db, 10, 80), 10, 80), db);
  assert.equal(G.dbToY(-80, 10, 80), 90);
  assert.equal(G.dbToY(40, 10, 80), 10);
  assert.equal(G.yToDb(500, 10, 80), -36);
});
check('envelope is linear in dB and holds outside its points', () => {
  const pts = [{ beatInClip: 1, gainDb: -6 }, { beatInClip: 3, gainDb: 0 }];
  assert.equal(G.gainAt([], 2), 0);
  assert.equal(G.gainAt(pts, 0), -6);
  assert.equal(G.gainAt(pts, 2), -3);
  assert.equal(G.gainAt(pts, 9), 0);
});
check('placing keeps points sorted, unique and inside the clip', () => {
  let r = G.placePoint([], -1, 2, -3, 4);
  r = G.placePoint(r.points, -1, 1, -6, 4);
  assert.deepEqual(r.points.map(p => p.beatInClip), [1, 2]);
  assert.equal(r.index, 0);
  r = G.placePoint(r.points, 0, 3, -1, 4); // move first point past the second
  assert.deepEqual(r.points.map(p => p.beatInClip), [2, 3]);
  assert.equal(r.index, 1);
  r = G.placePoint(r.points, -1, 2, 5, 4); // same beat replaces
  assert.equal(r.points.length, 2);
  assert.equal(r.points[0].gainDb, 5);
  assert.equal(G.placePoint([], -1, 99, 0, 4).points[0].beatInClip, 4);
});
