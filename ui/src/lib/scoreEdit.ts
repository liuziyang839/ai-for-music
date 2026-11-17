// Score editing helpers: scale-step movement under a key signature (diatonic transposition the
// way notation programs do it: up a step on the staff, keeping chromatic notes chromatic).
import { spellPitch } from "./notation";

const NOTE_NAMES = ["C", "D", "E", "F", "G", "A", "B"];
const NATURALS = [0, 2, 4, 5, 7, 9, 11];

/** Diatonic step of a pitch in a key signature (C0 = 0), choosing the spelling the score uses. */
export function diatonic(pitch: number, fifths: number) {
  const s = spellPitch(pitch, fifths);
  return s.octave * 7 + NOTE_NAMES.indexOf(s.step);
}
/** Pitch of a diatonic step under a key signature. */
export function pitchOfStep(step: number, fifths: number) {
  const octave = Math.floor(step / 7), idx = ((step % 7) + 7) % 7;
  const sharps = [3, 0, 4, 1, 5, 2, 6], flats = [6, 2, 5, 1, 4, 0, 3];
  const alter = fifths > 0 && sharps.slice(0, fifths).includes(idx) ? 1 : fifths < 0 && flats.slice(0, -fifths).includes(idx) ? -1 : 0;
  return (octave + 1) * 12 + NATURALS[idx] + alter;
}
/** Move a pitch by scale steps in the key (keeps chromatic notes chromatic by moving the step and keeping the offset). */
export function moveSteps(pitch: number, steps: number, fifths: number) {
  const d = diatonic(pitch, fifths);
  const offset = pitch - pitchOfStep(d, fifths);
  return pitchOfStep(d + steps, fifths) + offset;
}

