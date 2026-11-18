import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/midiTools.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const M = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('clipPlayedNotes: ' + name); }
const note = (startBeat, lengthBeats, pitch = 60) => ({ pitch, startBeat, lengthBeats, velocity: 100 });
const clip = (o) => ({ id: 'c', type: 'midi', startBeat: 8, lengthBeats: 4, offsetBeats: 0, notes: [], ...o });

check('plain clip keeps each note with its index and cuts at the clip end', () => {
  const r = M.clipPlayedNotes(clip({ notes: [note(0, 1), note(3, 2, 62), note(5, 1)] }));
  assert.deepEqual(r.map((n) => [n.startBeat, n.lengthBeats, n.index]), [[0, 1, 0], [3, 1, 1]]);
});
check('looped clip repeats the source notes and marks repeats as not directly editable', () => {
  const r = M.clipPlayedNotes(clip({ looped: true, loopLengthBeats: 1, loopStartBeat: 0, sourceNotes: [note(0, .5)], lengthBeats: 3 }));
  assert.deepEqual(r.map((n) => n.startBeat), [0, 1, 2]);
  assert.ok(r.every((n) => n.index === -1));
});
check('looped clip honours the offset and never returns notes outside the clip', () => {
  const r = M.clipPlayedNotes(clip({ looped: true, loopLengthBeats: 2, loopStartBeat: 0, offsetBeats: 1, sourceNotes: [note(0, 1), note(1.5, .5)], lengthBeats: 3 }));
  for (const n of r) assert.ok(n.startBeat >= 0 && n.startBeat + n.lengthBeats <= 3 + 1e-9, JSON.stringify(n));
  assert.deepEqual(r.map((n) => n.startBeat).sort((a, b) => a - b), [0.5, 1, 2.5]);
});
