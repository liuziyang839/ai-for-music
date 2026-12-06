import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/chordPerform.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const P = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('chordPerform: ' + name); }

const prog = [{ root: 0, quality: 'major' }, { root: 7, quality: 'major' }, { root: 9, quality: 'minor' }, { root: 5, quality: 'major' }];
const voiced = P.voiceProgression(prog, { octave: 4 });

check('voicing keeps the bass in C2–B2 and on the chord root', () => {
  assert.deepEqual(voiced.map(v => v.bass), [36, 43, 45, 41]);
  for (const v of voiced) assert.ok(v.upper.length >= 3 && v.upper.every(n => n >= 48 && n <= 84), JSON.stringify(v));
  assert.equal(P.voiceProgression([{ root: 0, quality: 'major', bass: 4 }])[0].bass, 40, 'slash chord bass');
  assert.equal(P.voiceProgression(prog, { bass: false })[0].bass, null);
});
check('voice leading moves the upper voices a little, not by leaps', () => {
  for (let i = 1; i < voiced.length; i++) {
    const move = voiced[i].upper.reduce((s, n) => s + Math.min(...voiced[i - 1].upper.map(p => Math.abs(p - n))), 0);
    assert.ok(move <= 8, `chord ${i} moved ${move}`);
  }
});
for (const p of P.PATTERNS) check(`${p.id}: every note sits inside its chord and has a valid velocity`, () => {
  const notes = P.performChords(voiced, { pattern: p.id, chordBeats: 4, barBeats: 4, bpm: 120, seed: 3 });
  assert.ok(notes.length >= 4, 'has notes');
  for (const n of notes) {
    const chord = Math.floor(n.startBeat / 4 + 1e-9);
    assert.ok(chord >= 0 && chord < 4, JSON.stringify(n));
    assert.ok(n.startBeat + n.lengthBeats <= (chord + 1) * 4 + 1e-6, 'does not ring into the next chord ' + JSON.stringify(n));
    assert.ok(n.lengthBeats > 0 && Number.isInteger(n.velocity) && n.velocity >= 1 && n.velocity <= 127);
    const pcs = new Set([...voiced[chord].upper, voiced[chord].bass, voiced[chord].bass + 7].map(x => x % 12));
    assert.ok(pcs.has(n.pitch % 12), `pitch ${n.pitch} belongs to chord ${chord}`);
  }
  for (let i = 1; i < notes.length; i++) assert.ok(notes[i].startBeat >= notes[i - 1].startBeat, 'sorted');
});
check('same seed gives the same part, another seed varies it', () => {
  const a = P.performChords(voiced, { pattern: 'pulse8', chordBeats: 4, seed: 5, humanize: .5 });
  const b = P.performChords(voiced, { pattern: 'pulse8', chordBeats: 4, seed: 5, humanize: .5 });
  const c = P.performChords(voiced, { pattern: 'pulse8', chordBeats: 4, seed: 6, humanize: .5 });
  assert.deepEqual(a, b);
  assert.notDeepEqual(a, c);
});
check('downbeats are louder than offbeats, bass louder than inner voices', () => {
  const notes = P.performChords(voiced, { pattern: 'pulse8', chordBeats: 4, humanize: 0, phrase: false });
  const chordNotes = notes.filter(n => n.pitch >= 48);
  const avg = xs => xs.reduce((s, n) => s + n.velocity, 0) / xs.length;
  const down = chordNotes.filter(n => Math.abs(n.startBeat % 4) < 1e-6);
  const off = chordNotes.filter(n => Math.abs((n.startBeat % 1) - .5) < 1e-6);
  assert.ok(avg(down) > avg(off) + 10, `${avg(down)} vs ${avg(off)}`);
  const first = notes.filter(n => n.startBeat === 0);
  const bass = first.find(n => n.pitch < 48), inner = first.filter(n => n.pitch >= 48).sort((x, y) => x.pitch - y.pitch)[1];
  assert.ok(bass.velocity > inner.velocity);
});
check('dynamics shifts the whole part', () => {
  const soft = P.performChords(voiced, { pattern: 'block', chordBeats: 4, dynamics: 0, humanize: 0 });
  const loud = P.performChords(voiced, { pattern: 'block', chordBeats: 4, dynamics: 1, humanize: 0 });
  assert.ok(loud[0].velocity - soft[0].velocity >= 40);
});
check('half-bar chords and 3/4 bars stay in their spans', () => {
  for (const [chordBeats, barBeats] of [[2, 4], [3, 3], [8, 4]]) {
    const notes = P.performChords(voiced, { pattern: 'arpUp', chordBeats, barBeats });
    for (const n of notes) {
      const i = Math.floor(n.startBeat / chordBeats + 1e-9);
      assert.ok(n.startBeat + n.lengthBeats <= (i + 1) * chordBeats + 1e-6, JSON.stringify({ chordBeats, n }));
    }
    assert.ok(Math.max(...notes.map(n => n.startBeat)) < 4 * chordBeats);
  }
});
check('strums roll the strings with a few milliseconds between them', () => {
  const notes = P.performChords(voiced, { pattern: 'strum', chordBeats: 4, bpm: 120, humanize: 0 });
  const first = notes.filter(n => n.startBeat < 0.1 && n.pitch >= 48).map(n => n.startBeat).sort((a, b) => a - b);
  assert.ok(first.length >= 3 && first[first.length - 1] - first[0] > 0.02 && first[first.length - 1] - first[0] < 0.1, JSON.stringify(first));
});
check('note events group simultaneous starts', () => {
  const ev = P.noteEvents(P.performChords(voiced, { pattern: 'block', chordBeats: 4, humanize: 0 }));
  assert.equal(ev.length, 4);
  assert.ok(ev.every(e => e.notes.length >= 4));
});

check('bass "fifth" hits use the chord\'s own fifth, also over a slash bass', () => {
  const chords = [{ root: 9, quality: 'diminished7' }, { root: 5, quality: 'half_diminished7' }, { root: 3, quality: 'major', bass: 7 }, { root: 0, quality: 'augmented' }];
  const voiced = P.voiceProgression(chords, { octave: 4 });
  for (const pattern of ['oompah', 'bossa']) {
    const notes = P.performChords(voiced, { pattern, chordBeats: 4, barBeats: 4, seed: 3 });
    chords.forEach((c, i) => {
      const allowed = new Set([...voiced[i].upper, voiced[i].bass].map(n => n % 12));
      for (const n of notes.filter(n => n.startBeat >= i * 4 && n.startBeat < i * 4 + 4))
        assert.ok(allowed.has(n.pitch % 12), `${pattern}: ${n.pitch % 12} is not in chord ${i}`);
    });
  }
  // E♭/G: the fifth over the G bass is B♭, not D.
  const slash = P.performChords([voiced[2]], { pattern: 'oompah', chordBeats: 4, barBeats: 4, seed: 1 }).filter(n => n.pitch < 48);
  assert.deepEqual([...new Set(slash.map(n => n.pitch % 12))].sort((a, b) => a - b), [7, 10]);
});
