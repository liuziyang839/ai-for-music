import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const src = `export * from '${fileURLToPath(new URL('../src/lib/chordDetect.ts', import.meta.url)).split(String.fromCharCode(92)).join('/')}';
export { voiceProgression, performChords } from '${fileURLToPath(new URL('../src/lib/chordPerform.ts', import.meta.url)).split(String.fromCharCode(92)).join('/')}';`;
const out = await build({ stdin: { contents: src, resolveDir: fileURLToPath(new URL('..', import.meta.url)), loader: 'ts' }, bundle: true, write: false, platform: 'node', format: 'esm', target: 'es2022' });
const D = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('chordDetect: ' + name); }

const prog = [{ root: 3, quality: 'major' }, { root: 0, quality: 'minor7' }, { root: 8, quality: 'major7' }, { root: 10, quality: 'sus4' },
  { root: 3, quality: 'major', bass: 7 }, { root: 9, quality: 'diminished7' }, { root: 5, quality: 'minor' }, { root: 10, quality: 'dominant7' }];
const voiced = D.voiceProgression(prog, { octave: 4 });
for (const pattern of ['block', 'pulse8', 'strum', 'arpUp', 'oompah', 'bossa']) {
  check(`recovers the progression played as ${pattern}`, () => {
    const notes = D.performChords(voiced, { pattern, chordBeats: 4, barBeats: 4, seed: 5, humanize: .3 });
    const got = D.detectChords(notes, 8);
    assert.equal(got.length, prog.length, JSON.stringify(got.map(c => [c.root, c.quality, c.bass])));
    got.forEach((c, i) => {
      assert.equal(c.root, prog[i].root, `chord ${i}`);
      assert.equal(c.quality, prog[i].quality, `chord ${i}`);
      assert.equal(c.bass, prog[i].bass ?? null, `chord ${i} bass`);
      assert.equal(c.startBeat, 8 + i * 4);
      assert.equal(c.endBeat, 8 + i * 4 + 4);
    });
  });
}
check('a melody is not chordal; a pad is', () => {
  const melody = [60, 62, 64, 65, 67].map((pitch, i) => ({ pitch, startBeat: i, lengthBeats: 1, velocity: 90 }));
  assert.ok(D.chordiness(melody) < .1);
  assert.ok(D.chordiness(D.performChords(voiced, { pattern: 'block', chordBeats: 4, barBeats: 4 })) > .9);
});
