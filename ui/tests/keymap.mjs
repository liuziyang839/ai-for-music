import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const store = new Map();
globalThis.localStorage = { getItem: k => store.get(k) ?? null, setItem: (k, v) => store.set(k, String(v)), removeItem: k => store.delete(k) };
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/keymap.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const K = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('keymap: ' + name); }
const ev = (key, mods = {}) => ({ key, code: key === ' ' ? 'Space' : '', ctrlKey: false, metaKey: false, altKey: false, shiftKey: false, repeat: false, target: null, defaultPrevented: false, preventDefault() {}, ...mods });

check('chords are canonical', () => {
  assert.equal(K.chordOf(ev('s', { ctrlKey: true })), 'Ctrl+S');
  assert.equal(K.chordOf(ev('O', { ctrlKey: true, shiftKey: true })), 'Ctrl+Shift+O');
  assert.equal(K.chordOf(ev(' ')), 'Space');
  assert.equal(K.chordOf(ev('F5')), 'F5');
  assert.equal(K.chordOf(ev('Shift', { shiftKey: true })), '');
  assert.equal(K.chordOf(ev('k', { metaKey: true, altKey: true })), 'Ctrl+Alt+K');
  assert.equal(K.normaliseChord('ctrl + shift + o'), 'Ctrl+Shift+O');
});
check('every built-in key is unique', () => {
  const keys = K.COMMANDS.map(c => c.key);
  assert.equal(new Set(keys).size, keys.length);
  assert.equal(new Set(K.COMMANDS.map(c => c.id)).size, K.COMMANDS.length);
});
check('no bindings: events pass through untouched', () => {
  const e = ev('r');
  assert.equal(K.applyKeymap(e, {}), e);
});
check('a moved command answers to its new key and its old key is freed', () => {
  const b = { record: 'Shift+Space' };
  const mapped = K.applyKeymap(ev(' ', { shiftKey: true }), b);
  assert.equal(mapped.key, 'r');
  assert.equal(mapped.shiftKey, false);
  assert.equal(K.applyKeymap(ev('r'), b), null, 'R no longer records');
  const other = ev('q');
  assert.equal(K.applyKeymap(other, b), other, 'unrelated keys pass');
});
check('swapping two commands', () => {
  const b = { loop: 'C', metronome: 'L' };
  assert.equal(K.applyKeymap(ev('c'), b).key, 'l');
  assert.equal(K.applyKeymap(ev('l'), b).key, 'c');
});
check('function key and modifier mapping', () => {
  const b = { samples: 'Ctrl+B' };
  const m = K.applyKeymap(ev('b', { ctrlKey: true }), b);
  assert.equal(m.key, 'F5');
  assert.equal(m.ctrlKey, false);
  assert.equal(K.applyKeymap(ev(' '), { play: 'Space' }).code, 'Space');
  const space = K.applyKeymap(ev('p'), { play: 'P' });
  assert.equal(space.key, ' ');
  assert.equal(space.code, 'Space');
});
check('a cleared command has no key', () => {
  const b = { crossfade: '' };
  assert.equal(K.applyKeymap(ev('x'), b), null);
  assert.equal(K.effectiveKey(K.COMMANDS.find(c => c.id === 'crossfade'), b), '');
});
check('conflicts list the other owners', () => {
  assert.deepEqual(K.conflicts('record', 'L', {}).map(c => c.id), ['loop']);
  assert.deepEqual(K.conflicts('loop', 'L', {}), []);
  assert.deepEqual(K.conflicts('record', 'L', { loop: 'Shift+L' }), []);
});
check('save drops defaults; export and import round-trip', () => {
  K.saveBindings({ record: 'R', loop: 'Shift+L' });
  assert.deepEqual(K.loadBindings(), { loop: 'Shift+L' });
  const text = K.exportBindings();
  assert.deepEqual(K.parseBindings(text), { loop: 'Shift+L' });
  assert.throws(() => K.parseBindings('{"x":1}'));
  assert.deepEqual(K.parseBindings('{"format":"afm-keymap","version":1,"bindings":{"loop":"shift+l","nope":"A","save":5}}'), { loop: 'Shift+L' });
});
