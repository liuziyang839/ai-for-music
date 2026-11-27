import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/ccLanes.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const L = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('ccLanes: ' + name); }

check('labels and ranges', () => {
  assert.equal(L.ccLabel('cc1'), '调制轮');
  assert.equal(L.ccLabel('cc93'), 'CC 93');
  assert.equal(L.ccLabel('pitchbend'), '弯音');
  assert.deepEqual(L.laneRange('pitchbend'), [-1, 1]);
  assert.deepEqual(L.laneRange('cc64'), [0, 127]);
  assert.equal(new Set(L.CC_LANES.map(l => l.lane)).size, L.CC_LANES.length);
});
check('held values draw as a staircase to the clip end', () => {
  assert.deepEqual(L.stepPoints([], 4), []);
  assert.deepEqual(L.stepPoints([{ beat: 1, value: 10 }, { beat: 2, value: 90 }], 4),
    [{ beat: 1, value: 10 }, { beat: 2, value: 10 }, { beat: 2, value: 90 }, { beat: 4, value: 90 }]);
  assert.deepEqual(L.stepPoints([{ beat: 5, value: 3 }], 4).at(-1), { beat: 5, value: 3 });
});
check('expression kinds cover MPE dimensions', () => {
  assert.deepEqual(L.EXPR_KINDS.map(k => k.id), ['pitchbend', 'pressure', 'timbre']);
});
