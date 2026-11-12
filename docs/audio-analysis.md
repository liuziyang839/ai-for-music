# Native audio analysis

## Rapid polyphonic notes: prerequisite for vocal editing

The original stage-B acceptance below covered sustained chords, so its perfect
scores did not establish short-note performance. Its 15-frame duration cutoff
discarded rapid musical notes. A new experiment retains the original PCM fixtures
and adds separately seeded sixteenths at 120 BPM (110 ms gates), eighth/sixteenth
triplets (150/75 ms), 60/70/80 ms grace notes, and dense overlapping voices with
80/100 ms upper notes. The sampler release is explicitly 5 ms, preventing a long
release from disguising short MIDI notes as sustained audio. All sound is locally
synthesized; there are no new model/runtime downloads or licenses.

The old default achieves only .229730/.212838 short recall on the two tuning
pianos. This raw failure is retained in `.runtime/polyphony-short-before.json`.
The new grid evaluates 189 combinations on tuning data only. Of those, 26 pass
per-timbre F1 >= .80 and short recall >= .90 plus the original sustained-case F1
gate. Selection prioritizes both gates, worst short recall, worst rapid/sustained
F1, macro F1, then distance from official thresholds. The selected onset/frame
thresholds are .5/.3, duration cutoff 4 frames, independent raw onset .65.
Events must be strictly longer than the cutoff: at least 5 model frames, about
58 ms. Harmonic ratio/overlap and inference are unchanged. Explicit .5/.3/11
decoding without harmonic suppression still provides the archived official check.

Settings, source/decoder hashes and the tuning report were frozen before opening
held-out results. The immutable experiment is retained in
`.runtime/polyphony-short-selected.json`, with tuning and holdout reports under
the same prefix. The versioned digest/settings record is
`tests/fixtures/polyphony-short-selection.json`. Tuning uses only warm/bright
pianos; holdout adds unseen electric piano and plucked guitar, different
progressions and seeds. Each timbre has 400 rapid-corpus notes, including 296
short references, plus the original 72 sustained notes.

| Held-out timbre | Rapid F1 | Short recall | Sustained F1 |
|---|---:|---:|---:|
| Warm piano | .854077 | .993243 | .862275 |
| Bright piano | .844444 | .996622 | .837209 |
| Electric piano | .887151 | .993243 | .905660 |
| Plucked guitar | .859611 | .993243 | .852071 |

Matching is one-to-one exact MIDI pitch and onset within the existing 50 ms
tolerance. Short means source MIDI duration <= 150 ms. The matcher uses maximum
cardinality so repeated attacks cannot reuse a prediction. Six scoring
counterexamples cover wrong pitches, duplicate matching, assignment order,
short/overall recall separation, extra events and split independence.

By rhythmic class, held-out short recall is 1.00 for sixteenths, grace and dense
voices, and .981771 for triplets. Grace-note precision is only .569733 and its
F1 is .725898: the accepted per-timbre aggregate meets the requested gate, but
recovering short notes admits false positives. The old sustained perfect-score
claim does not apply to these new defaults. Real recordings remain unverified.

Production verification must run new native jobs on the immutable PCM inputs;
cached note results cannot establish the current application's behavior. It
also compares every production event with decoding the captured tensors using
the frozen settings. Build/production/full-P1 acceptance is recorded separately
in `.runtime/polyphony-short-production.json` and
`.runtime/p1-polyphony-short-regressions.json`.

```powershell
powershell -ExecutionPolicy Bypass -File scripts/build.ps1 -SkipUI -TestMidi -AnalysisTests
& build/AFMBasicPitchTest_artefacts/Release/AFMBasicPitchTest.exe
python -m unittest discover -s tests -p test_polyphony_short_metrics.py -v
python tests/test_polyphony_short.py
python tests/run_p1_regressions.py --stage polyphony-short
```

The development build reuses verified existing inference/UI dependencies. The
P1 runner now includes the complete analysis suite, short-note production suite,
scoring tests and native decoder regression. Existing projects' audio and saved
MIDI are unaffected; only newly requested harmony analysis uses the new defaults.

Final prerequisite executable SHA-256:
`25d6f2a2ffdd9d8cbbbf5d6a1c8381680a717e4c5c0585ab6859e0d7e037eb67`.
The production 32-case held-out run exactly matches every frozen-settings event.
All 11 analysis groups and all 39 complete-P1 groups meet their gates on this
executable. MCP passes 126 tests; all UI suites pass. PDC completes 46 cases,
44 aligned, retaining only `dynamic` and `isolated_dynamic` as the authorized
exceptions (raw PDC exit code 1). No measured realtime assertion failed, so no
environmental waiver or alternating baseline replay was used. Native decoder and
six scoring counterexamples pass. No new worktree or package install was used.

The following sections retain the previous builds' historical evidence.

The initial stage A failure is preserved in `.runtime/analysis-before-continuation.json`
and the earlier raw reports. The authorized continuation repaired detection and
completed all eight A acceptance groups on executable SHA-256
`71420115582a67206931d0dd719e47f48517c84a072c247fd4ca668a12a92ae2`.
Stage A did not enable harmony. Its full P1 is accepted at 35/35 on
this same executable; PDC has 46 completed cases with only `dynamic` and
`isolated_dynamic` exceptions. Existing acceptance thresholds are unchanged.

The raw P1 run passed 34/35: MCP's hardcoded 171-tool catalog count had not yet
included the eight new tools. The corrected catalog requires 179 tools and all
eight explicit names; the complete 125-test MCP suite then passed. The initial
exit-code-1 report is preserved as `.runtime/p1-analysis-A-initial-regressions.json`;
`.runtime/p1-analysis-A-regressions.json` records the same-build MCP retest and
acceptance. No realtime exception or baseline comparison was needed.

Fixed-build evidence: `.runtime/analysis-A-final.json`. Melody F1 1.00, maximum
onset error 28 ms, wrong pitches/extra vibrato notes zero. Key top-1 95.83%, top-3
100% over 48 cases. Tempo preferred accuracy 30/32 = 93.75%; either candidate
32/32; first-beat maximum error 2.887 ms. The two remaining preferred errors are
four-floor 60/75 BPM selected at double tempo. All 32 original tempo cases and
their accent structures are unchanged: none was removed, replaced or relabelled.

Drum onset F1 for 808/909 class/overlap cases is 0.956522/0.954545, with 100%
classification of matched attacks. Additional sixteenth-hat/ornament cases at
140 BPM achieve 0.976378/0.976 onset F1 and 100%/98.36% matched classification.
The original misses were two simultaneous hats and one simultaneous snare per
kit, without false detections. Reports retain every reference, miss and extra.

The stretched render contains exactly 16 attacks, maximum grid error 6 ms, no
extra attacks. The original 208 ms observation came from 2 ms RMS windows
following low-frequency tail cycles; those crossings also exist in the source.
A 12 ms cycle-stable envelope observes the entire render without truncation or
grid-conditioned search. Injecting an extra attack after the final beat is
detected, so repeated tails/loops cannot pass by being ignored. No playback or
warp boundary change was justified by the measured audio.

Real CPU inference of 60 seconds executes 37 windows: ORT `Run` calls total
1.361349 seconds; complete decode/resample/verify/load/infer time is 2.750074
seconds. Five cancellations occur after completed inference windows (CPU
inference progress >= 16%); all worker PIDs exit and host handles remain
338/338/338/338/338. Concurrent synthetic playback has zero callback overruns.
A same-size bit-flipped model is rejected by SHA-256, and restoring it succeeds.
MIDI application, original preservation, one-step undo/redo, save/reopen, duplicate
and stale-project rejection, and the deployed production UI workflow all pass.
Stage B is recorded separately below; its new executable does not inherit this
A-build acceptance.

## Stage B: native polyphony and tuned postprocessing

`src/BasicPitch.cpp` retains official 0.4.0 onset/residual-energy decoding,
including inferred onsets, strict peaks, adjacent-bin clearing and official frame
timing. The graph uses 43844 input samples and 30 overlapping output frames.
Matching-rate 22050 Hz PCM passes through unchanged. The SHA-256 object owns its
provider buffer until `BCryptDestroyHash` completes.

The original two piano timbres scored 0.857143/0.750000 with the official default
decoder: 36/36 reference notes each, with 12/24 false positives. Previous native
note/onset/contour tensors were bit-identical to official Python 0.4.0/ORT 1.23.2;
raw note counts/pitches/velocities matched, maximum timing delta 3.553e-15 s.
Those failures remain in `.runtime/analysis-B-first.json`. The authorized follow-up
keeps F1 >= .80 and adds product postprocessing; it does not alter the model.

Candidates are considered strongest first using mean note activation. A weaker
upper note is removed only if a retained lower note covers at least 70% of its
frames, its activation over that overlap is below 80% of the lower note, and its
pitch is 12/19/24/28/31/34/36 semitones above the lower note. A raw model onset
peak >= .5 within three frames of the upper note's start protects it, including
simultaneous independently attacked octaves. Frame-difference inferred onsets do
not count as independent support. Synthetic activation regressions also preserve
stronger upper voices, nonharmonic chord tones and briefly/nonoverlapping notes.

Parameters were selected on tuning data alone: 81 combinations of onset
(.4/.5/.6), frame (.25/.3/.4), minimum frames (8/11/15), and independent-onset
support (.35/.5/.65). Selection maximizes worst-timbre F1, then macro F1, then
minimizes distance from official settings. The selected default is onset .5,
frame .4, minimum 15 frames (about 174 ms) and independent onset .5. The JSON
selection and tuning-report SHA-256 were frozen before any held-out rendering.
No parameter was changed after opening the holdout.

Each split contains two different 12-chord, 36-note progressions per timbre,
including 2–4 simultaneous notes. The original 36-note progression remains in
tuning. Tuning seeds are 734105/194812; held-out seeds are 918273/582901, with
different progressions including independently played octaves. The alternate
tuning and both held-out progressions add seeded dynamics, short reverb and
approximately -38 dB noise. Every input is rendered through the native sampler;
no downloaded corpus is used. Held-out electric piano (decaying FM/additive) and
plucked guitar (plucked harmonic envelope) are unseen during tuning.

| Split | Timbre | Notes | Precision | Recall | F1 |
|---|---|---:|---:|---:|---:|
| Tuning | Warm piano | 72 | 1.000 | 1.000 | 1.000 |
| Tuning | Bright piano | 72 | 1.000 | 1.000 | 1.000 |
| Holdout | Warm piano | 72 | 1.000 | 1.000 | 1.000 |
| Holdout | Bright piano | 72 | 1.000 | 1.000 | 1.000 |
| Holdout | Electric piano | 72 | 1.000 | 1.000 | 1.000 |
| Holdout | Plucked guitar | 72 | 1.000 | 1.000 | 1.000 |

Matching requires exact MIDI pitch and onset within 50 ms. Both per-timbre and
individual-progression held-out F1 must reach .80. The chosen thresholds eliminate
most original false positives; the harmonic filter removes two remaining bright
piano events in the original tuning progression. This is synthetic acceptance,
not an estimate of arbitrary recorded music performance.

The harmony UI has a 0–100% sensitivity slider, default 50%. MCP and the native
bridge expose `sensitivity:0..1`. Higher values lower onset/frame thresholds and
minimum duration; lower values reduce false positives. The exact mapping and
returned `decoderSettings` are documented in the bridge protocol. The parameter
only affects newly requested harmony analysis and does not change stored projects.

The original official Python venv was already cleaned before this continuation.
No packages were downloaded or installed in this run. Regenerated original PCM
hashes match the archived official inputs exactly. On the current captured tensors,
the standalone native decoder can reproduce official default events using
.5/.3/11 with harmonic filtering disabled. Acceptance compares those events with
`tests/fixtures/basic-pitch-official-*.json`, requiring exact input/model hashes.
The earlier tensor equality is historical evidence; this continuation's event
comparison does not pretend to be a new Python tensor comparison. The optional
`--reference-python` route still runs official inference in a preexisting venv.

Tuning, frozen selection and held-out reports are `.runtime/analysis-B-tuning.json`,
`.runtime/analysis-B-selected.json` and `.runtime/analysis-B-holdout.json`.
The final executable's complete feature and P1 evidence is recorded separately in
`.runtime/analysis-B-final.json` and `.runtime/p1-analysis-B-regressions.json`.
The production React/WebView fixture checks harmony preview and slider propagation
as well as application/undo and tempo/key actions. Built/deployed assets must
match by hash; any undeletable obsolete JS must be unreferenced and listed in the
cleanup manifest.

Final executable SHA-256:
`ed3e2534218bde209e2154d3ba0a9de2f5ba706d4f41f78da8a952d09d2fb67b`.
All 11 analysis feature groups pass on this build. Full P1 reaches 35/35 accepted
groups, including 126 MCP tests and every UI suite. PDC completes all 46 cases
with only the authorized `dynamic` and `isolated_dynamic` failures. Native
activation regressions first failed without harmonic suppression and then passed
with it. Native and existing-dependency UI builds also pass.

The raw P1 run is retained as `.runtime/p1-analysis-B-initial-regressions.json`
(exit code 1, 34/35). The fader benchmark's first `session.get` connection was
refused before any plugin scanning or performance measurement; the initial
realtime assertions themselves passed. Fixed-count follow-up checks achieve
20/20 independent host startups and 3/3 complete five-case fader suites, retaining
all reports in `.runtime/analysis-B-fader-rechecks.json`. The original refusal's
cause was not established. No measured realtime assertion failed and no realtime
exception/baseline waiver was used. The final acceptance report links both the
original failure and every recheck. The regression runner also now archives the
actual `automation-modes.json` (20 current-build passing cases), correcting its
old reference to an unrelated historical mixing summary.

On the 60-second input, 37 ORT windows total 1.424051 seconds; complete harmony
decode/validation/load/inference/postprocessing takes 1.888865 seconds. Five
in-inference cancellations release all worker processes; host handles remain
338/338/338/338/338. Concurrent synthetic playback records zero callback
overruns. Model tampering is rejected, restoration works, and harmony result
application/undo/redo/save/reopen preserves the original audio.

Real recordings, listening quality, manual visual layout and physical audio/MIDI
devices remain unverified. The synthetic music uses sustained 2–4-note chords;
it does not establish accuracy on rapid short notes, dense arrangements or other
recording conditions. A fresh official Python tensor run was not performed in
this continuation; the exact-hash archived event comparison is described above.

No new worktree was created, and owned native/WebView test processes have exited.
Automatic approval rejected removal of 406 verified owned temporary directories
and one unreferenced obsolete UI JS file, returning only `blocked by policy`.
Exact paths and workspace/link checks are retained in
`.runtime/analysis-B-postprocess-cleanup.json`; no alternative deletion route was
used. Reports, seeds, references and predictions remain archived independently.

## Execution and source time

Analysis runs in an owned native child process, before constructing any Session
or audio device. A dedicated thread performs decoding, DSP and CPU inference. The
UI/audio host never loads ONNX Runtime. Small control files carry progress and
cancellation. Cancellation requests a cooperative stop, then terminates only that
job's worker if necessary. Finished jobs release process handles and retain results.

Requests select an audio clip or a local file and optional source range, up to 600
seconds. Existing warp, speed/pitch processing and take comps must be bounced first.
Results use seconds relative to the analyzed range. MIDI application maps them
through the current tempo map at the clip's absolute position. Source file identity,
size/modification time, clip state and Edit identity are checked before application.
File analysis accepts `startBeat` for insertion. Analysis is read-only; explicit
application is one undoable edit. Original audio is preserved when creating MIDI.

## Algorithms

* Melody: native probabilistic YIN, CMNDF troughs with beta(2,18) threshold prior,
  voiced/unvoiced Viterbi decoding and stable-pitch/transient note segmentation.
  Optional continuous-pitch output uses 14-bit pitch wheel and ±2 semitones.
* Drums: existing transients plus independent seven-band spectral flux, followed
  by merged candidate times and separate notes for overlapping drum classes.
  Attack-centred Hann features retain short hats; subtracting pre-attack spectral
  backgrounds suppresses earlier drum tails. Dense rhythms use shorter windows
  and sub-hop feature alignment. Nonnegative spectral prototype fits classify
  simultaneous hits; nearly collinear prototypes cannot create duplicate classes.
  Classes map to kick 36, snare 38, hat 42 and other 39. Velocity follows attack
  energy. The four-class mode does not promise the original exact drum identity.
* Tempo: onset periodicity candidates, dynamic-programming beat paths, a broad
  log-Gaussian prior centred on 120 BPM, kick/downbeat and snare/backbeat metric
  salience, and weighted linear period refinement. Preferred and half/double alternatives include the
  first-beat position. Constant tempo only; free-tempo maps remain P2.
* Key: interpolated spectral peaks, tuning-aware HPCP and Pearson correlations
  against 24 Krumhansl-Schmuckler major/minor profiles; three ranked candidates.

Sparse drum prototypes are an implementation choice within the specified band
feature classifier, intended to handle overlapping hits. Real recordings remain
unverified. The recommendation uses transient density and spectral noisiness;
users explicitly choose the conversion mode.

## Assets and licenses

CPU only, telemetry disabled, intra/inter-op thread counts both one. The worker
resamples to mono 22050 Hz with windowed sinc. Inference uses no Python runtime or
online service. Models are never downloaded at application startup.

`scripts/fetch-inference.ps1` obtains only these pinned official assets, validates
hashes, caches under `.deps/`, and stages DLL/model/manifest/notices under `app/`
and the native build directory. It does not update a portable distribution.

* [ONNX Runtime 1.23.2 CPU Windows x64](https://github.com/microsoft/onnxruntime/releases/tag/v1.23.2), MIT.
  ZIP SHA-256 `0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd`.
  DLL SHA-256 `dec964ab1ee36cc9b0ae247d13b376627992fc57dec0454354017ab8fd84f1ea`.
* [Spotify basic-pitch v0.4.0 ONNX](https://github.com/spotify/basic-pitch/blob/v0.4.0/basic_pitch/saved_models/icassp_2022/nmp.onnx), Apache-2.0.
  230444 bytes, SHA-256 `2c3c1d144bfa61ad236e92e169c13535c880469a12a047d4e73451f2c059a0ec`.

`models/manifest.json` records versions, URLs, sizes, licenses and SHA-256 values.
Before creating an inference session, the worker verifies model and DLL size/hash
and runtime version. The DLL stays loaded until every ORT object is destroyed.
`analysis.inference_probe` exercises real inference with 43844-sample windows and
overlapping 172-frame outputs. Harmony uses the native decoder above. Settings → About
shows licenses and source links; exact notices are in `third_party/inference/`.

## Verification

Corpus audio is generated locally using FourOsc, the sampler and synthesized drum
kits, with seeded scripted perturbations. No dataset is downloaded. Reports retain
reference/predicted events, timings, accuracy and failed-gate details. Numerical
comparison with official Python supports a preexisting isolated reference venv,
or archived events after exact input/model hash validation as described above.
No system Python packages are installed. Owned temporary directories are removed
afterwards or recorded in the cleanup manifest if policy blocks deletion.
