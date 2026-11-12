# Native audio analysis

The initial stage A failure is preserved in `.runtime/analysis-before-continuation.json`
and the earlier raw reports. The authorized continuation repaired detection and
completed all eight A acceptance groups on executable SHA-256
`71420115582a67206931d0dd719e47f48517c84a072c247fd4ca668a12a92ae2`.
Stage B harmony transcription is not enabled. Full P1 is accepted at 35/35 on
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
Stage B F1 and official Python parity remain unverified at this stage.

The production UI fixture injects its observer alongside the actual deployed
App, using a disjoint request-ID range. It opens the audio context menu and
exercises recommendation, preview, application, undo and tempo/key candidates.
Every current Vite artifact must match the deployed hash. An obsolete hashed JS
file whose deletion was denied can remain only when no current HTML/JS/CSS
references it; its presence and hash are retained in the evidence.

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
overlapping 172-frame outputs. Harmony decoding remains stage B. Settings → About
shows licenses and source links; exact notices are in `third_party/inference/`.

## Verification

Corpus audio is generated locally using FourOsc, the sampler and synthesized drum
kits, with seeded scripted perturbations. No dataset is downloaded. Reports retain
reference/predicted events, timings, accuracy and failed-gate details. Numerical
comparison with official Python basic-pitch in B uses a temporary `.runtime/`
venv as explicitly authorized by the continuation. No system Python packages are
installed; the venv and other owned temporary directories are removed afterwards.
