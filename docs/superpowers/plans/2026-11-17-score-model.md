# Score Model Implementation Plan

**Goal:** Display-only MIDI notation, MusicXML 4 export, and safe text saving.
**Architecture:** Pure TypeScript uses integer ticks (96 per quarter), quantizes copies, assigns two voices and splits at metrical boundaries. XML serializes the same ticks. The native bridge owns the asynchronous chooser; a guarded headless path exercises the same writer.
**Tech Stack:** TypeScript, esbuild/node assertions, JUCE C++, Python XML checks.

- [x] Create `ui/src/lib/notation.ts` and `ui/tests/notation.mjs`: quantization, spelling, voices, rests, beams, ties and source identity. Run `node ui/tests/notation.mjs`.
- [x] Create `ui/src/lib/musicxml.ts` and `ui/tests/musicxml.mjs`: serialize partwise attributes and polyphony. Parse with Python ElementTree and check tick totals.
- [x] Add native `file.save_text`, bridge types/mock and protocol documentation; test cancellation, UTF-8, extension and protected destinations without a chooser.
- [x] Run every `ui/tests/*.mjs`, `npx tsc --noEmit`, related native regressions and quick checks after memory check. Inspect `git diff --check` and protected paths.
- [x] Record API signatures, named rule coverage, algorithm and verification in `.runtime/codex-briefs/score-model.result.md`; commit with latest author identity, never push.
