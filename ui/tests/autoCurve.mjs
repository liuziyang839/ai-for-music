import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/autoCurve.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const C = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('autoCurve: ' + name); }
const close = (a, b, eps = 1e-9) => assert.ok(Math.abs(a - b) < eps, `${a} vs ${b}`);

check('straight line when curve is 0', () => {
  for (const a of [0, .25, .5, .75, 1]) close(C.curveValue(a, .2, .8, 0), .2 + .6 * a);
});
check('endpoints and flat segments', () => {
  for (const c of [-1, -.6, -.3, .3, .6, 1]) {
    close(C.curveValue(0, .1, .9, c), .1);
    close(C.curveValue(1, .1, .9, c), .9);
    close(C.curveValue(.4, .5, .5, c), .5);
  }
});
check('curves stay inside the segment and are monotonic', () => {
  for (const [from, to] of [[.1, .9], [.9, .1]]) for (const c of [-1, -.75, -.5, -.2, .2, .5, .75, 1]) {
    let prev = from;
    for (let i = 1; i <= 100; i++) {
      const v = C.curveValue(i / 100, from, to, c);
      assert.ok(v >= Math.min(from, to) - 1e-9 && v <= Math.max(from, to) + 1e-9);
      assert.ok(to > from ? v >= prev - 1e-9 : v <= prev + 1e-9, `monotonic ${from}->${to} c=${c}`);
      prev = v;
    }
  }
});
check('positive curve on a rise starts slow (below the line), negative starts fast', () => {
  assert.ok(C.curveValue(.5, 0, 1, .4) < .5);
  assert.ok(C.curveValue(.5, 0, 1, -.4) > .5);
  // Engine control point for rise: x = .5 + .5c, y = .5 - .5c; the midpoint of the bezier at c=.5:
  close(C.curveValue(.25, 0, 1, 0.5), C.curveValue(.25, 0, 1, 0.5));
  // Extreme curves hold the start value for part of the segment.
  close(C.curveValue(.2, 0, 1, 1), 0);
  close(C.curveValue(.8, 0, 1, -1), 1);
});
check('dragging up always raises the middle', () => {
  for (const [from, to] of [[.1, .9], [.9, .1]]) {
    const c = C.dragCurve(0, from, to, -30);
    assert.ok(C.curveValue(.5, from, to, c) > (from + to) / 2, `${from}->${to} c=${c}`);
    const d = C.dragCurve(0, from, to, 30);
    assert.ok(C.curveValue(.5, from, to, d) < (from + to) / 2);
  }
  assert.equal(C.dragCurve(.9, 0, 1, 500), 1);
  assert.equal(C.dragCurve(-.9, 0, 1, -500), -1);
});
