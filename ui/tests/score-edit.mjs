// Score editor helpers (lib/scoreEdit.ts): scale-step moves under key signatures.
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

const out = await build({ entryPoints: [fileURLToPath(new URL("../src/lib/scoreEdit.ts", import.meta.url))], bundle: true, write: false, platform: "node", format: "cjs" });
const mod = { exports: {} };
new Function("require", "module", "exports", out.outputFiles[0].text)(() => ({}), mod, mod.exports);
const { moveSteps, pitchOfStep, diatonic } = mod.exports;

// C major: C4 up a step is D4, E4 up is F4 (a semitone), B4 up is C5.
assert.equal(moveSteps(60, 1, 0), 62);
assert.equal(moveSteps(64, 1, 0), 65);
assert.equal(moveSteps(71, 1, 0), 72);
assert.equal(moveSteps(60, -1, 0), 59);
assert.equal(moveSteps(60, 7, 0), 72, "seven steps is an octave");
// G major (1 sharp): E4 up a step is F♯4.
assert.equal(moveSteps(64, 1, 1), 66);
// E♭ major (3 flats): D4 up is E♭4, A♭4 down is G4.
assert.equal(moveSteps(62, 1, -3), 63);
assert.equal(moveSteps(68, -1, -3), 67);
// Chromatic notes keep their accidental: a lowered note stays lowered after the move.
assert.equal(moveSteps(63, 4, 0), 70, "E♭5 → B♭5 (four steps, flat kept)");
assert.equal(moveSteps(66, 1, 0), 68, "F♯ → G♯");
// Steps round-trip for notes in the key (chromatic notes may respell, as in notation programs).
for (const fifths of [-6, -3, -1, 0, 2, 5]) for (let p = 36; p <= 84; p++) {
  if (pitchOfStep(diatonic(p, fifths), fifths) !== p) continue;
  assert.equal(moveSteps(moveSteps(p, 3, fifths), -3, fifths), p, `round trip ${p} in ${fifths}`);
}
// Staff steps: C4 is step 28, the treble top line F5 is step 38.
assert.equal(diatonic(60, 0), 28);
assert.equal(pitchOfStep(38, 0), 77);
assert.equal(pitchOfStep(38, 1), 78, "F♯5 in G major");
assert.equal(pitchOfStep(26, -2), 57, "A3 (bass top line) in B♭ major");
assert.equal(pitchOfStep(27, -2), 58, "B♭3 in B♭ major");
console.log("score-edit: ok");
