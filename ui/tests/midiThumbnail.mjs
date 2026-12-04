import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/midiThumbnail.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const M = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('midiThumbnail: ' + name); }

const note = (pitch, startBeat, lengthBeats = 0.25, velocity = 90) => ({ pitch, startBeat, lengthBeats, velocity });
// Every note must lie inside some bar of the same pitch.
function covered(notes, bars) {
  const rows = new Map();
  for (const b of bars) (rows.get(b.pitch) ?? rows.set(b.pitch, []).get(b.pitch)).push(b);
  return notes.every((n) => (rows.get(n.pitch) ?? []).some((b) => b.startBeat <= n.startBeat + 1e-9
    && n.startBeat + n.lengthBeats <= b.startBeat + b.lengthBeats + 1e-9));
}

check('small clips are drawn note for note', () => {
  const notes = Array.from({ length: 900 }, (_, i) => note(48 + (i % 24), i * 0.25));
  assert.equal(M.thumbnailBars(notes, 225), notes);
});
check('a dense 1388-note transcription keeps every note visible', () => {
  const notes = [];
  for (let i = 0; i < 1388; i++) notes.push(note(36 + ((i * 7) % 50), i * 0.166, 0.2 + (i % 5) * 0.1, 20 + (i % 90)));
  const bars = M.thumbnailBars(notes, 232);
  assert.equal(bars, notes, 'under the budget nothing is merged');
  const many = [];
  for (let i = 0; i < 12000; i++) many.push(note(40 + (i % 40), i * 0.05, 0.04));
  const merged = M.thumbnailBars(many, 600);
  assert.ok(merged.length <= M.THUMBNAIL_MAX_BARS, `bounded: ${merged.length}`);
  assert.ok(covered(many, merged), 'every note is inside a bar');
  assert.ok(new Set(merged.map((b) => b.pitch)).size === 40, 'every pitch row survives');
});
check('merging never joins different pitches or far-apart notes', () => {
  const notes = [];
  for (let i = 0; i < 3000; i++) notes.push(note(60, i * 0.01, 0.005));
  notes.push(note(61, 100, 1));
  notes.push(note(60, 900, 1));
  const bars = M.thumbnailBars(notes, 1000, 64);
  assert.ok(bars.length <= 64);
  assert.ok(covered(notes, bars));
  assert.ok(bars.some((b) => b.pitch === 61 && b.startBeat === 100));
  assert.ok(bars.some((b) => b.pitch === 60 && b.startBeat === 900), 'a distant note keeps its own bar');
});
check('the cache returns the same array for the same clip object', () => {
  const clip = { notes: [note(60, 0)], lengthBeats: 4 };
  assert.equal(M.midiThumbnail(clip), M.midiThumbnail(clip));
});
