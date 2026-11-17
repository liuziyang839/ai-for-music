# Score model lane result

Worktree: `.worktrees/score-model`; branch: `lane/score-model`; base: `5679898`. No push, merge, protected UI component or CSS edits.

## Public API

```ts
const TICKS_PER_BEAT = 96;
toScore(notes: readonly MidiScoreNote[], meter: readonly Meter[], key: ScoreKey,
        offsetBeats?: number, options?: NotationOptions): Score;
buildScore: typeof toScore;
keyFifths(key: ScoreKey): number;
spellPitch(pitch: number, fifths: number): Spelling;
toMusicXml(score: Score, options?: { title?: string; partName?: string; tempo?: number }): string;
```

`MidiScoreNote = { id, pitch, startBeat, lengthBeats, velocity }`. Meter beats are relative to the clip origin; `offsetBeats` pads the first measure before clip beat zero. The first meter at beat 0 applies to the padded first bar. Later meter beats include that offset. Use the session meter active at clip start as beat zero, and subtract the clip's timeline beat from subsequent map changes. Measures expose absolute (padded) `startTick`, local event `startTick`, integer `durationTicks`, meter, voices, and beam event indices. A voice has `number`, `stem`, and ordered `events`. Events have `durations: { value, dots }[]` (currently one glyph per tied segment), `sourceIds`, outgoing `ties` by source ID, per-note spellings/accidentals and tie flags, and optional tuplet grouping/start/stop. Staves are treble then bass for auto/grand (including empty measures); explicit treble/bass is one staff. Display edits should use `sourceIds` to locate original MIDI records. Quantization never changes the input.

`Backend.request<SaveTextResult>('file.save_text', { suggestedName, extension, text })` uses the normal response envelope. Native desktop opens a save chooser. Cancel returns `{ cancelled: true }`, success `{ path }`. Existing files outside the project cannot be overwritten; new outside files are restricted to Documents/Desktop/Music, with canonical-path checks. Extension is enforced, UTF-8 is limited to 16 MiB. Mock downloads a Blob. Headless tests use `--test-inputs` plus `testPath`, unavailable to ordinary requests. Export does not modify revision/undo/redo.

## Rule coverage (exact test names)

`ui/tests/notation.mjs`:
- `syncopation ties, bar ties, aligned half`: offbeat quarter splits into tied eighths, cross-bar ties retain IDs, aligned half stays intact.
- `compound beams and dotted quarter`: 6/8 three-eighth beams and dotted quarter.
- `auto triplets and 30ms timing errors`: auto eighth triplets and straight eighths with ±0.06 beat jitter at 120 BPM.
- `two voices and nearest third voice source retention`: up/down stems, max two voices and all third-voice IDs preserved.
- `grand staff chord split`: cross-split chord separates per pitch.
- `key spelling major/minor and accidental persistence`: Eb/A/C spelling, major/minor fifths, accidental carry within a bar and suppressed across tied barlines.
- `empty measure and exact voice totals and source round trip`: measure rests, integer totals for every staff/voice, input immutability and IDs on tied segments.
- `offset padding, meter map and explicit grids`: first-bar padding, time changes, all six explicit grids.
- `display cleaning and mixed per-beat auto grid`: cleaning and straight/triplet choices in adjacent beats.
- `triplet rests complete a beat and chromatic naturals`: rest completion in tuplets and natural spelling in sharp/flat keys.
- `odd-meter beam grouping`: 5/8 = 3+2, 7/8 = 2+2+3.
- `half-grid cleaning can be disabled`: a mixed-grid half-unit gap is absorbed only when clean is enabled; deterministic midpoint rounding prevents binary floating-point ties from shortening a triplet.
- `key-dependent chromatic spelling and minor signatures`: sharp/flat chromatic direction and minor keys.

`ui/tests/musicxml.mjs`:
- `xml structure, attributes, staves, typed durations, exact voice totals`: Python ElementTree parses 4.0 partwise XML and checks every staff/voice integer total, backup cursor, note-type/dot/tuplet duration, title escaping and two staves. JS also checks key, chord, tie/tied, accidentals, voice/staff, tempo, tuplet and beam tags.
- `musicxml: mock save download and history`: Blob UTF-8 content, extension/name, unchanged revision and bad extension rejection.

`tests/test_save_text.py`:
- `file.save_text: cancel, UTF-8, suffix, replacement, protected paths, validation, history and test guard`: real native writer without a dialog, including rejection of system paths and ordinary headless test-path bypass.

## Auto grid algorithm

Use 96 integer ticks per quarter. Assign an onset within 0.065 beat of an integer beat to that beat (protects early/late performed downbeats). For each beat, choose the coarsest straight candidate in 96/48/24/12 ticks explaining all onsets within 6.25 ticks (~32.6 ms at 120 BPM), and the coarsest triplet candidate 32/16 ticks with the same tolerance. Choose triplets when they explain the data more coarsely than the straight candidate, or improve mean squared onset error by >1 tick². Otherwise use straight, capped at 24 ticks to retain sixteenth-note duration resolution. Quantize copies of onset/end, enforce at least one grid unit, optionally absorb half-grid gaps/overlaps, allocate at most two voices, and split at bar/metrical boundaries. Third concurrent material joins the voice with nearest pitch and receives ties where other note boundaries split it. Triplet beats include explicit rests and bracket grouping. All voice totals use integers.

## Verification

- Native Release build: `powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -Jobs 5 -SkipUI` succeeded (worktree-owned build and copied `.deps`).
- `python tests/test_save_text.py`: passed against the lane executable.
- `python tests/run_regressions.py --tier quick --only commands,webhost --jobs 2`: 2 passed, 0 failed, 0 pending; evidence `.runtime/regressions-quick.json` and `.runtime/score-quick.log`.
- All 30 `ui/tests/*.mjs`: passed, including native mix-assistant/smart-tempo harnesses; evidence `.runtime/score-ui.log`. The entire set was rerun after the midpoint correction.
- `npx tsc --noEmit` from `ui`: clean.
- `git diff --check` and staged protected-path checks: clean.
- Memory checked before builds/native suites; headroom remained above 8 GiB. Realtime suites used the repository's global lease. Only related quick native suites ran because the portable host was present; no full native regression or portable update.
- MusicXML validation used independent ElementTree structure/cursor/duration checks; an interactive MuseScore import was not performed.
- Build, quick-run and native test evidence is retained under this worktree's `.runtime`; no owned host or build processes remain. Read-only `.tools` and `ui/node_modules` junctions remain for reproducibility; remove junctions before deleting this worktree.
