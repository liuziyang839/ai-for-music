import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({ entryPoints: [fileURLToPath(new URL('../src/lib/arrange.ts', import.meta.url))], bundle: true, write: false, platform: 'node', format: 'esm', target: 'es2022' });
const A = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('arrange: ' + name); }

// Am (2 bars) · F · C/E · G7, starting at bar 3.
const chords = [{ root: 9, quality: 'minor', startBeat: 8, endBeat: 16 }, { root: 5, quality: 'major', startBeat: 16, endBeat: 20 },
  { root: 0, quality: 'major', bass: 4, startBeat: 20, endBeat: 24 }, { root: 7, quality: 'dominant7', startBeat: 24, endBeat: 28 }];
const tones = (c) => new Set(({ minor: [0, 3, 7], major: [0, 4, 7], dominant7: [0, 4, 7, 10] })[c.quality].map(s => (c.root + s) % 12));
const inside = (notes) => chords.forEach((c) => notes.filter(n => n.startBeat >= c.startBeat - 1e-6 && n.startBeat < c.endBeat - 1e-6).forEach(n => {
  assert.ok(n.startBeat + n.lengthBeats <= c.endBeat + 1e-6, 'note runs past its chord');
}));

check('root bass plays each chord\'s bass note (slash bass too) low, held to the next chord', () => {
  const notes = A.arrangePart(chords, 'bass', 'root-whole');
  assert.deepEqual(notes.map(n => n.pitch % 12), [9, 5, 4, 7]);
  assert.ok(notes.every(n => n.pitch >= 28 && n.pitch <= 39));
  assert.deepEqual(notes.map(n => n.startBeat), [8, 16, 20, 24]);
  inside(notes);
});
check('root + fifth uses only chord tones', () => {
  const notes = A.arrangePart(chords, 'bass', 'root-fifth');
  chords.forEach(c => notes.filter(n => n.startBeat >= c.startBeat && n.startBeat < c.endBeat)
    .forEach(n => assert.ok(tones(c).has(n.pitch % 12), `${n.pitch % 12} not in chord at ${c.startBeat}`)));
});
for (const [role, style] of [['keys', 'pulse8'], ['arp', 'arpUp'], ['pad', 'pad'], ['pad', 'pad-half'], ['pluck', 'pluck-syn']]) {
  check(`${role} / ${style} stays in its chords and their spans`, () => {
    const notes = A.arrangePart(chords, role, style);
    assert.ok(notes.length > 0);
    inside(notes);
    chords.forEach(c => notes.filter(n => n.startBeat >= c.startBeat - 1e-6 && n.startBeat < c.endBeat - 1e-6)
      .forEach(n => assert.ok(tones(c).has(n.pitch % 12), `${role}: ${n.pitch % 12} not in chord at ${c.startBeat}`)));
  });
}
check('guesses the role from a track or instrument name', () => {
  assert.equal(A.guessRole('Bass 1'), 'bass'); assert.equal(A.guessRole('贝斯'), 'bass'); assert.equal(A.guessRole('Pluck Lead'), 'pluck');
  assert.equal(A.guessRole('Warm Pad'), 'pad'); assert.equal(A.guessRole('电钢琴'), 'keys'); assert.equal(A.guessRole('Lead'), null);
});
