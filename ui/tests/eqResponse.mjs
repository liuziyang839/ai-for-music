import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/eqResponse.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const E = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
const band = (o) => ({ enabled: true, type: 0, frequency: 1000, gain: 0, q: Math.SQRT1_2, slope: 12, channel: 0, solo: false, ...o });
const near = (a, b, tol, msg) => assert.ok(Math.abs(a - b) <= tol, `${msg}: ${a} vs ${b}`);
const at = (bands, f, view = 'leftDb') => E.eqResponse(bands, 48000, [f])[view][0];
function check(name, fn) { fn(); console.log('eqResponse: ' + name); }
check('bell peaks at its gain and is flat far away', () => {
  near(at([band({ gain: 6 })], 1000), 6, 1e-6, 'centre');
  near(at([band({ gain: -9, q: 2 })], 1000), -9, 1e-6, 'cut centre');
  near(at([band({ gain: 6 })], 20), 0, .05, 'far low');
});
check('shelves reach their gain, cuts are -3 dB at the corner and follow the slope', () => {
  near(at([band({ type: 1, gain: 8, frequency: 200 })], 20), 8, .1, 'low shelf');
  near(at([band({ type: 2, gain: -5, frequency: 4000 })], 20000), -5, .2, 'high shelf');
  for (const slope of [6, 12, 18, 24, 48]) near(at([band({ type: 3, frequency: 1000, slope })], 1000), -3.01, .02, `low cut ${slope}`);
  near(at([band({ type: 3, frequency: 1000, slope: 24 })], 250), -48, .5, 'two octaves at 24 dB/oct');
  near(at([band({ type: 4, frequency: 1000, slope: 12 })], 4000), -24, .5, 'high cut two octaves');
});
check('tilt pivots at its frequency, notch and band pass shape', () => {
  near(at([band({ type: 7, gain: 6, frequency: 1000 })], 1000), 0, .05, 'pivot');
  near(at([band({ type: 7, gain: 6, frequency: 1000 })], 20000) - at([band({ type: 7, gain: 6, frequency: 1000 })], 20), 6, .3, 'span');
  assert.ok(at([band({ type: 5, q: 4 })], 1000) < -60, 'notch');
  near(at([band({ type: 6 })], 1000), 0, 1e-6, 'band pass centre');
});
check('channel routing: left only, mid only, disabled and solo', () => {
  const left = [band({ gain: 6, channel: 3 })];
  near(at(left, 1000, 'leftDb'), 6, 1e-6, 'left'); near(at(left, 1000, 'rightDb'), 0, 1e-6, 'right untouched');
  const mid = [band({ gain: 6, channel: 1 })];
  near(at(mid, 1000, 'midDb'), 6, 1e-6, 'mid'); near(at(mid, 1000, 'sideDb'), 0, 1e-6, 'side untouched');
  near(at([band({ gain: 6, enabled: false })], 1000), 0, 1e-9, 'disabled');
  const solo = [band({ gain: 12, frequency: 100 }), band({ frequency: 1000, solo: true })];
  near(at(solo, 1000), 0, 1e-6, 'solo band pass centre'); assert.ok(at(solo, 100) < -10, 'others muted by solo band pass');
  near(E.bandResponse(band({ gain: 6 }), 48000, [1000])[0], 6, 1e-6, 'band contour');
});
