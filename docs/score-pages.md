# Project score pages

The score library engraves the MIDI on the project timeline, with a full score and a part for each included track. Display quantization applies to a notation copy. Notes in saved clips retain their original pitch, position and length.

## Component API

Use `ui/src/lib/scorePages.ts` from the score panel.

```ts
const engine = createScorePageEngine();
const missing = await prepareScoreGlyphs(backend, session);
const score = engine.build(session); // full score
const part = engine.build(session, {
  view: { kind: "part", trackId },
  range: { startBeat: 16, endBeat: 48 },
});
const page = part.pages[0];
const hit = hitTestScorePage(page, viewBoxX, viewBoxY);
```

- Keep one engine for the lifetime of the score panel. Pass immutable bridge snapshots. `engine.clear()` releases the current score cache. `buildProjectScore(session, options)` and `layoutScorePages(model)` provide one-shot equivalents.
- Call `getScoreTracks(session, settings?)` for effective inclusion, order, and inferred instrument settings. `SCORE_INSTRUMENTS` and `GM_SCORE_DRUMS` populate the instrument and percussion controls. Settings default to `session.score` and can be supplied explicitly during a layout preview.
- `ScorePage.svg` is a portable monochrome SVG with an explicit viewBox. Insert it as markup or use a Blob URL. Each page also supplies physical dimensions, margins, systems, staves, measure spans and individual note boxes. Geometry uses viewBox coordinates. Convert display coordinates before calling `hitTestScorePage`.
- A hit includes the page and the system, track, staff and bar when applicable. Note hits include a list of source references. `noteIndex` indexes `clip.notes`. For a loop occurrence it is `-1` and `sourceIndex` indexes `clip.sourceNotes`. `noteKey` uses the native note ID when present and the original pitch and beat otherwise. Written pitch is supplied for the glyph. Use the source reference for edits.
- `scoreMeasureSpans(model)` describes printed measure spans. For a multi-measure rest, the hit provides the first bar and the number of bars.
- Select a part with `{ kind: "part", trackId }`. The part inherits full score settings and applies its `partLayout` override. The selection includes every intersected measure and trims notes to the requested beat interval. The original bar numbers and absolute start ticks remain available.
- `prepareScoreGlyphs(backend, session, settings?, views?)` prepares the score and its parts before engraving. Pass a list of views to prepare their text only. Use its `{ regular, bold }` arrays for the missing-character indicator and call `engine.build` again after preparation if an earlier preview was already drawn.
- The lower-level `collectScoreText(session, settings?, views?)` lists code points outside bundled coverage by weight. `ensureScoreGlyphs(backend, codepoints, weight)` requests new code points and returns the unavailable subset. The supplemental glyph registry deduplicates concurrent requests and retains two weights separately.

## Settings and project storage

`score.get` and `session.score` return a layout override, a dictionary of track overrides and a score order. Existing projects start with empty overrides. Defaults include instrument and MIDI tracks, use A4 portrait, written pitch, 13 mm margins and 5.5 mm staves. The track name, instrument plugin names and drum rack inform instrument selection. Instrument definitions specify written staff clefs, sounding MIDI range, and the interval from written to sounding pitch.

`instrumentNames` defaults to `zh`, using the instrument table's `nameZh` and `abbreviationZh`. Set `en` for English or `track` to use full track names for both labels. In `zh` and `en`, the generic `treble` instrument uses the track name as its full label. Its short label uses up to two Han characters from the track name or up to four letters from the first Latin word followed by a period. Names with neither use the whole track name. A track's `name` and `abbreviation` override the corresponding labels independently. The full label also appears on the part, in part export filenames, and in MusicXML `part-name`.

Use `score.set_layout` with `{ patch }`, `score.set_track` with `{ trackId, patch }`, and `score.reorder` with `{ trackIds }`. Each edit is an undo transaction. Null fields restore inheritance. A null track patch removes that track's override. The settings are saved in the project's edit tree and follow the usual project dirty, autosave and reload behavior. Track IDs missing from the current session are ignored when arranging the score, so undoing a track deletion can restore its score settings. [Bridge protocol](bridge-protocol.md).

## Measures, systems and pages

Measure boundaries follow the meter map. Tracks share the same tick grid and horizontal measure width. The project model unfolds looped MIDI clips, trims hidden material, joins consecutive clip material, and fills gaps with rests. The notation engine splits sustained notes into tied values. Distinct durations and overlapping notes can use two voices per staff, controlled by `voiceThresholdBeats`. Piano pitches split across the grand staff at the selected threshold. Drum notes use the GM position and notehead table with per-track overrides.

A system is filled by estimated glyph widths and the optional printed measure limit. Width estimates include accidentals, simultaneous heads, active signatures and annotation labels. A VexFlow formatter gives all staves the same horizontal note origin and timing grid. System height includes staff ink estimates for ledger lines and stems, plus separate lines for rehearsal, tempo, chord and bar information. An oversized system is scaled uniformly to fit. A part can combine consecutive empty measures of the same signature into a numbered multi-measure rest. The rest takes one printed measure slot. New annotations and signature changes break the run.

Page breaks are set using the normal gap of half a staff height (20 viewBox units). Once those breaks are set, a nonfinal page with at least two systems can distribute its spare space when the systems and their normal gaps fill at least 60% of the available body. The first-page title is excluded from that body. Extra space is capped at two staff heights per gap (80 units, for 100 total), so the largest stretch stays proportional to the notation size. Sparse pages and the final page keep their normal gaps, leaving unused space below the music. The threshold and cap are local defaults inspired by Dorico's fill threshold and MuseScore's maximum system distance. [Dorico vertical spacing](https://www.steinberg.help/r/dorico-pro/6.2/en/dorico/topics/page_formatting/page_formatting_vertical_spacing_per_layout_options_r.html), [MuseScore pages and vertical spacing](https://handbook.musescore.org/formatting/pages-and-vertical-spacing).

The model caches notation by track, input settings and MIDI clip identity. When a clip changes, the affected track is recalculated and identical measures retain their identity. The page engine uses bar, staff and geometry identities to reuse engraved systems, then regenerates SVG only for pages whose contents or system placements changed. Adding dense material can change the subsequent system breaks. `ScorePages.stats` exposes the number of systems and pages redrawn. The benchmark uses 200 bars, 8 tracks and 4 quarter notes per bar per track, edits one note in an immutable session update, and includes SVG generation. Run `node ui/tests/score-pages.mjs --performance` with the lane's realtime lease.

Adding supplemental glyphs refreshes the text measurement cache. Each system and first-page heading key tracks the available glyphs it uses. Other systems can stay cached whenever the new text metrics leave their geometry intact. An already engraved SVG and the PDF rendered from that snapshot use the same stored paths.

## Export

`ui/src/lib/scoreExport.ts` exposes the following.

- `projectScoreToMusicXml(model)` produces MusicXML 4.0 partwise. It writes one part per track, including clefs, separate voice cursors, ties, key and meter changes, tempo and rehearsal directions, harmony symbols and drum instrument IDs. Written-pitch parts encode the written-to-sounding interval. Concert-pitch exports give the original MIDI pitches. A multi-measure rest is represented by a measure-style directive while retaining the individual measure cursors.
- `scorePagesToPdf(pages)` uses the same vector drawing and page dimensions as SVG, including outlined glyphs. `saveScorePages(backend, pages, format, suggestedName?)` opens the desktop save chooser or makes a browser download.
- `saveScoreSet(backend, session, format, options?)` collects the score and its parts in one folder chooser. The desktop writer validates and stages the files, then publishes each with an exclusive destination name. If a filename already exists it tries ` (2)`, ` (3)` and so on. A publish error returns the completed paths and the error. Browser batch export requires the File System Access directory picker.

## Current limits

- The notation is a display interpretation of MIDI. Sub-grid timing and overlapping third voices follow the existing notation model. Only MIDI arrangement material enters the score. Playback effects, CCs, expressive pitch curves and audio are outside the notation model.
- Chord, rehearsal and key changes keep their beat positions in the model and MusicXML. An inline key signature is engraved before the following note column, or at the end of a sustained bar. Printed tempo marks represent tempo-map points.
- MusicXML encodes written octaves 0 through 9. An out-of-range written octave causes an export error. Titles, labels, and marks use UTF-8.
- Vector text uses bundled Academico and Bravura with supplemental Windows outlines. The browser mock returns empty supplemental coverage to keep system fonts and a CJK subset out of the product bundle. Unavailable characters are reported to the caller and use the placeholder glyph in previews and exports. `registerScoreFallbackFont(face, weight?)` also accepts compatible outlines provided by the application.
- PDF glyph outlines preserve shapes and printing dimensions. Text selection and extraction are unavailable in the outlined PDF.
- music21 imports the display positions and durations of unpitched notes but ignores per-note instrument IDs. The export test checks the GM pitch at each XML note through its `midi-unpitched` instrument reference and independently checks the displayed notes read by music21.

## Verification

The Node suites are `ui/tests/score-pages.mjs`, `ui/tests/score-pages-export.mjs` and `ui/tests/score-pages-fonts.mjs`. The native and independent export suites are `tests/test_score_pages.py` and `tests/test_score_unicode.py`, or `tests/run_regressions.py --only score_pages,score_unicode`. Install `lxml`, `music21`, `pypdf`, and raster verifier `resvg-py` in a project-local `.runtime` virtual environment. The Unicode comparison uses `pdftoppm` and resvg at 432 DPI at the same physical page scale, then prints the mean absolute pixel difference and ink-mask Dice score per page. Pass `--performance` to the Unicode suite for the 200-Han-character cold request and layout benchmark. Place the three official MusicXML 4.0 schema files under `.runtime/score-pages/xsd` or pass `--xsd`. Both suites accept `--artifacts` to keep their generated files. [MusicXML 4.0 schema files](https://www.w3.org/2021/06/musicxml40/listings/).
