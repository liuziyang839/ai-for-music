import assert from 'node:assert/strict';
import { build } from 'esbuild';
import { fileURLToPath } from 'node:url';
const out = await build({entryPoints:[fileURLToPath(new URL('../src/lib/projectHub.ts', import.meta.url))],bundle:true,write:false,platform:'node',format:'esm',target:'es2022'});
const H = await import('data:text/javascript,' + encodeURIComponent(out.outputFiles[0].text));
function check(name, fn) { fn(); console.log('projectHub: ' + name); }

check('key labels skip "off" and unknown modes', () => {
  assert.equal(H.keyLabel({ root: 9, mode: 'minor' }), 'A 小调');
  assert.equal(H.keyLabel({ root: 1, mode: 'major' }), 'C♯ 大调');
  assert.equal(H.keyLabel({ root: 0, mode: 'off' }), '');
  assert.equal(H.keyLabel(null), '');
  assert.equal(H.keyLabel({ root: 14, mode: 'dorian' }), 'D 多利亚');
});
check('durations and sizes read naturally', () => {
  assert.equal(H.durationLabel(0), '0:00');
  assert.equal(H.durationLabel(204.4), '3:24');
  assert.equal(H.durationLabel(3725), '1:02:05');
  assert.equal(H.bytesLabel(null), '—');
  assert.equal(H.bytesLabel(512), '512 B');
  assert.equal(H.bytesLabel(1536), '1.5 KB');
  assert.equal(H.bytesLabel(25 * 1024 * 1024), '25 MB');
});
check('relative times', () => {
  const now = new Date(2026, 10, 19, 15, 0).getTime();
  assert.equal(H.relativeTime(now - 20_000, now), '刚刚');
  assert.equal(H.relativeTime(now - 5 * 60_000, now), '5 分钟前');
  assert.equal(H.relativeTime(new Date(2026, 10, 19, 9, 5).getTime(), now), '今天 09:05');
  assert.equal(H.relativeTime(new Date(2026, 10, 18, 23, 30).getTime(), now), '昨天 23:30');
  assert.equal(H.relativeTime(new Date(2026, 10, 16, 12, 0).getTime(), now), '3 天前');
  assert.equal(H.relativeTime(new Date(2026, 9, 2, 12, 0).getTime(), now), '2026-10-02');
  assert.equal(H.relativeTime(0, now), '');
});
check('meta line lists tempo, key, metre, length and tracks', () => {
  const m = { bpm: 92.5, key: { root: 7, mode: 'major' }, timeSig: { numerator: 6, denominator: 8 }, lengthSeconds: 64, trackCount: 5 };
  assert.deepEqual(H.metaLine(m), ['92.5 BPM', 'G 大调', '6/8', '1:04', '5 轨']);
  assert.deepEqual(H.metaLine({ ...m, key: { root: 0, mode: 'off' } }), ['92.5 BPM', '6/8', '1:04', '5 轨']);
  assert.deepEqual(H.metaLine(null), []);
});
check('cover bars stay inside the box and keep track colours', () => {
  const cover = [
    { colour: '#ff0000', clips: [{ startSeconds: 0, endSeconds: 10 }, { startSeconds: 20, endSeconds: 40 }] },
    { colour: null, clips: [{ startSeconds: 5, endSeconds: 60 }] },
    { colour: '#00ff00', clips: [] },
  ];
  const bars = H.coverBars(cover, 30, 160, 90, 'fallback');
  assert.equal(bars.length, 3);
  for (const b of bars) {
    assert.ok(b.x >= 0 && b.x + b.w <= 160 + 1e-6, JSON.stringify(b));
    assert.ok(b.y >= 0 && b.y + b.h <= 90 + 1e-6, JSON.stringify(b));
  }
  assert.equal(bars[0].colour, '#ff0000');
  assert.equal(bars[2].colour, 'fallback');
  assert.ok(bars[2].y > bars[0].y, 'second track is a lower lane');
  // Clips past the stated length stretch the scale instead of overflowing.
  assert.ok(bars[2].x + bars[2].w <= 160 * 0.95 + 1e-6);
  assert.deepEqual(H.coverBars([], 10, 160, 90, 'x'), []);
  assert.deepEqual(H.coverBars(undefined, 10, 160, 90, 'x'), []);
});
check('many tracks merge into a bounded number of lanes', () => {
  const cover = Array.from({ length: 64 }, (_, i) => ({ colour: '#123456', clips: [{ startSeconds: i, endSeconds: i + 2 }] }));
  const bars = H.coverBars(cover, 70, 160, 90, 'x', 12);
  assert.equal(new Set(bars.map((b) => b.y.toFixed(3))).size, 12);
});
check('template labels translate built-ins and keep user templates', () => {
  assert.equal(H.templateLabel({ id: 'beat', name: 'Beat', category: 'Composition', builtin: true }).name, 'Beat 制作');
  const mine = H.templateLabel({ id: 'x1', name: '我的乐队', category: '现场', builtin: false });
  assert.equal(mine.name, '我的乐队');
  assert.equal(mine.category, '现场');
  assert.equal(H.templateLabel({ id: 'x2', name: 'Live', category: 'Recording', builtin: false }).category, '录音');
});
check('paths and names', () => {
  assert.equal(H.joinPath('C:\\Music\\Projects\\', '新歌'), 'C:\\Music\\Projects\\新歌');
  assert.equal(H.joinPath('C:/Music/Projects', 'Song'), 'C:/Music/Projects/Song');
  assert.equal(H.projectFolder('C:/Music/Projects/Song/project.aimusic'), 'C:/Music/Projects/Song');
  assert.equal(H.projectFolder('C:\\Music\\Song\\project.aimusic'), 'C:\\Music\\Song');
  assert.equal(H.baseName('C:\\Music\\Song\\'), 'Song');
  assert.equal(H.nameProblem(''), '');
  assert.equal(H.nameProblem('夜行列车'), '');
  assert.ok(H.nameProblem('a/b'));
  assert.ok(H.nameProblem('demo.'));
  assert.ok(H.nameProblem('x'.repeat(121)));
});
check('tags are unique and sorted', () => {
  assert.deepEqual(H.allTags([{ tags: ['rock', 'demo'] }, { tags: ['demo'] }, { tags: [] }]), ['demo', 'rock']);
});
