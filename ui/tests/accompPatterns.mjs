import assert from "node:assert/strict";
import { build } from "esbuild";
import { fileURLToPath } from "node:url";

const { outputFiles } = await build({
  entryPoints: [fileURLToPath(new URL("../src/lib/chordPerform.ts", import.meta.url))],
  bundle: true, write: false, platform: "node", format: "esm", target: "es2022",
});
const { loadAccompPatterns, performChords, voiceProgression, PATTERNS } =
  await import("data:text/javascript," + encodeURIComponent(outputFiles[0].text));
const patterns = await loadAccompPatterns();
const voiced = voiceProgression([
  { root: 0, quality: "major" }, { root: 7, quality: "dominant7", bass: 11 },
  { root: 9, quality: "minor" }, { root: 5, quality: "major" },
]);
const ids = new Set(PATTERNS.map(pattern => pattern.id));
assert.equal(ids.size, 11);
const meters = new Set();
const styles = new Map();
const roles = new Set(["bass", "fifth", "octave", "chord", "tone"]);
const seenRoles = new Set();

for (const pattern of patterns) {
  const { id, style, meter, hits, source, swing } = pattern;
  assert.ok(id && !ids.has(id), id);
  ids.add(id);
  assert.ok(pattern.name && pattern.family && pattern.tip);
  assert.ok(source === "POP909" || source === "规则", source);
  const [numerator, denominator] = meter;
  assert.ok(Number.isInteger(numerator) && numerator > 0 && [4, 8].includes(denominator), id);
  if (swing !== undefined) assert.ok(swing >= 0 && swing <= 1, id);
  const bar = numerator * 4 / denominator;
  meters.add(meter.join("/"));
  styles.set(style, (styles.get(style) ?? 0) + 1);
  assert.ok(hits.length, id);
  for (const { at, len, role, tone, velocity, register } of hits) {
    assert.ok(Number.isFinite(at) && at >= 0 && at < bar && len > 0 && at + len <= bar + 1e-9, id);
    assert.ok(roles.has(role), id);
    seenRoles.add(role);
    assert.ok(role === "tone" ? Number.isInteger(tone) && tone >= 0 : tone === undefined, id);
    assert.ok(register === undefined || (role === "tone" && register === "bass"), id);
    assert.ok(velocity >= 0 && velocity <= 1, id);
  }
  for (const chordBeats of [bar, bar / 2, bar * 1.02, 2 * bar]) {
    const notes = performChords(voiced, { pattern, chordBeats, barBeats: 4, humanize: 1, seed: 13 });
    const played = new Set();
    let last = -1;
    for (const note of notes) {
      const { pitch, startBeat, lengthBeats, velocity } = note;
      const i = Math.floor(startBeat / chordBeats);
      assert.ok(i >= 0 && i < 4 && startBeat >= last, id);
      last = startBeat;
      played.add(i);
      assert.ok(lengthBeats > 0 && startBeat + lengthBeats <= (i + 1) * chordBeats + 1e-9, id);
      assert.ok(Number.isInteger(pitch) && pitch >= 0 && pitch <= 127, id);
      assert.ok(Number.isInteger(velocity) && velocity >= 1 && velocity <= 127, id);
      const { bass, upper } = voiced[i];
      assert.ok([...upper, bass, bass + 7].some(n => n % 12 === pitch % 12), id);
    }
    if (chordBeats === bar) assert.equal(played.size, 4, id);
  }
}
assert.ok(["3/4", "6/8", "12/8"].every(meter => meters.has(meter)));
assert.deepEqual(seenRoles, roles);
assert.deepEqual([...styles.keys()].sort(), [
  "ballad", "pop_upbeat", "rock", "rnb", "funk", "jazz", "swing", "bossa_nova", "samba", "reggae_ska",
  "montuno", "country", "gospel", "classical", "waltz", "electronic", "lofi", "cinematic", "piano_song",
].sort());
assert.ok([...styles.values()].every(count => count >= 3 && count <= 8));
assert.ok(patterns.some(p => p.source === "POP909") && patterns.some(p => p.source === "规则"));

const swing = patterns.find(p => p.id === "swing-walk");
const options = { chordBeats: 4, humanize: 0, phrase: false };
const swung = performChords(voiced, { ...options, pattern: swing });
const straight = performChords(voiced, { ...options, pattern: { ...swing, swing: 0 } });
assert.ok(swung.some(n => Math.abs(n.startBeat - (1.5 + 1 / 6)) < 1e-9));
assert.ok(straight.some(n => n.startBeat === 1.5));
assert.ok(swung.some(n => n.startBeat === 1 && n.pitch === 40), "third of C stays in the bass register");
console.log(accompSummary());

function accompSummary() {
  return 'accompPatterns: ' + patterns.length + ' patterns, ' + styles.size + ' styles, ' + [...meters].sort().join(', ');
}
