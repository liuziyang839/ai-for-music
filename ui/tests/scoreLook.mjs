import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
// theme.ts reads localStorage and writes CSS variables on load; bare stand-ins keep it headless.
globalThis.localStorage = { getItem: () => null, setItem: () => {} };
globalThis.document = { documentElement: { style: { setProperty() {}, colorScheme: '' } } };
// zustand pulls React (CommonJS) into the bundle; a tiny stand-in store is enough for the pure colour functions.
const stubZustand = { name: 'stub-zustand', setup(b) {
  b.onResolve({ filter: /^zustand$/ }, () => ({ path: 'zustand', namespace: 'stub' }));
  b.onLoad({ filter: /.*/, namespace: 'stub' }, () => ({ loader: 'js', contents: 'export const create = (fn) => { let s; s = fn((p) => { s = { ...s, ...p }; }, () => s); return () => s; };' }));
} };
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/theme.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022',plugins:[stubZustand]});
const M = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
const { luminance } = await (async () => {
  const c = await build({entryPoints:[fileURLToPath(new URL('../src/lib/color.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
  return import('data:text/javascript,' + encodeURIComponent(c.outputFiles[0].text));
})();
function check(name, fn) { fn(); console.log('scoreLook: ' + name); }
const tokens = (id) => M.derive(M.PRESETS.find((p) => p.id === id).base);

check('follow-theme ink contrasts with the page on every preset (light presets get dark ink)', () => {
  for (const p of M.PRESETS) {
    const c = M.scoreColors(M.derive(p.base), M.SCORE_DEFAULT);
    assert.ok(Math.abs(luminance(c.ink) - luminance(c.paper)) > 0.35, `${p.id}: ink ${c.ink} on ${c.paper}`);
  }
  assert.ok(luminance(M.scoreColors(tokens('mist'), M.SCORE_DEFAULT).ink) < 0.1, 'mist ink is dark');
});
check('white paper is light with dark ink whatever the theme', () => {
  for (const id of ['graphite', 'mist', 'solarized']) {
    const c = M.scoreColors(tokens(id), { ...M.SCORE_DEFAULT, mode: 'paper' });
    assert.ok(luminance(c.paper) > 0.8 && luminance(c.ink) < 0.05, id);
  }
});
check('selection colour stays readable on the chosen paper', () => {
  // A pale accent on white paper must be pushed darker; a dark accent on black paper lighter.
  const pale = { ...tokens('night') };
  const onWhite = M.scoreColors(pale, { mode: 'custom', paper: '#ffffff', ink: '#000000' });
  assert.ok(Math.abs(luminance(onWhite.accent) - 1) >= 0.28, `accent ${onWhite.accent}`);
  const onBlack = M.scoreColors({ ...tokens('mist'), accent: '#102040' }, { mode: 'custom', paper: '#000000', ink: '#ffffff' });
  assert.ok(luminance(onBlack.accent) >= 0.2, `accent ${onBlack.accent}`);
});
check('custom uses exactly the chosen paper and ink', () => {
  const c = M.scoreColors(tokens('graphite'), { mode: 'custom', paper: '#123456', ink: '#fedcba' });
  assert.equal(c.paper, '#123456'); assert.equal(c.ink, '#fedcba');
});
