# UI ↔ Engine bridge protocol (v3, v2 commands compatible)

## AI session players

Stage A (`0cd6852`), Stage B (`2c1f783`) and Stage C are implemented, fixing persisted XML
attribute restoration, equal-beat bar-note ordering and frozen-clip ID serialization, and
exposing six typed MCP tools (`players.list`, `players.create`, `players.set`,
`players.regenerate`, `players.convert`, `players.generate`). See [verification status](ai-players.md#当前验收状态).

Player clips are native MIDI clips with optional `player` settings in clip snapshots.
`AFM_PLAYER` stores the settings and per-bar dependency keys. Generated notes use the
ordinary native playback, freeze, export and persistence paths. See [player design](ai-players.md).

| Command | Parameters and behavior |
|---|---|
| `players.create` | `{kind,trackId?,startBeat?:0,lengthBeats?:32,name?,...settings}` creates a linked clip. Omit trackId to create a drum machine with a synthesized kit or a FourOsc bass/electric-keyboard voice. Returns settings plus clipId, trackId, noteCount and generation diagnostics. |
| `players.set` | `{clipId,...settings}` patches settings and generated notes in one undo transaction. |
| `players.regenerate` | `{clipId}` increments the unsigned 32-bit seed, regenerates and supports one-step undo. |
| `players.convert` | `{clipId}` removes the player link while retaining the exact native note sequence. One undo restores the link. |
| `players.list` | Read-only `{}` returns `{players,styles}`. Styles include names, suggestedSwing and backbeatMinimum. Frozen entries include frozen=true. |
| `players.generate` | `{clipId,kind,...settings}` generates once into an ordinary non-looped instrument MIDI clip. Resulting notes are editable. One undo restores the original notes. |

Kinds are `drummer`, `bass`, `keyboard`. Styles are `pop`, `rock`, `rnb`, `lofi`,
`electronic`, `jazz`, `funk`, `bossa`. Common settings are complexity=.5, energy=.5,
fill=.5, humanize=.12 and grooveAmount=1, each in 0–1. Swing is .5–.75 and defaults
to the selected style's suggestion on creation. Seed is an integer 0–4294967295.
Identical settings, seed and dependencies reproduce identical note events.

`pieces` is a partial boolean object with kick, snare, closedHat, openHat, toms,
crash, percussion and clap. Clap defaults off, the other pieces default on.
Bass defaults to low=28/high=52 and keyboard to low=48/high=84. Low/high are inclusive
MIDI pitches 0–127. A narrow keyboard register uses fewer voices. Registers unable
to contain the required tones reject publication. Texture is block, arpeggio or
syncopated. `followKick` defaults false. `kickTrackId:""` automatically selects the
first drummer, while an explicit ID selects a MIDI track's kick notes 35/36.

Choose either `grooveTrackId` or `grooveId`, with empty strings clearing references.
Audio reference capture uses the existing worker-side transient detector and Groove.
MIDI references include visible loop iterations. The dependency graph rejects cycles
before state changes. Missing groove references report a warning and use the player's grid.

Harmony resolves per range from the chord track, applied harmony-analysis MIDI,
then the project key's default progression. The default progression uses major when
project.key.mode is off. SongMap chorus sections increase energy and section endings
apply the fill probability. Dependency keys cover only relevant bars and groove cells.
Keyboard voicing dependencies propagate until the outgoing voices stabilize.
List diagnostics include updatedBars, generationMs, publicationMs, harmonySource and
workerThread. Generation timing includes worker planning and dependency comparisons.

The UI uses `players.set {clipId,gestureId,phase,...settings}` with phase begin,
update, end or cancel. Updates preview native MIDI during playback. End commits both
axes and dependent players in one undo action. Cancel restores the captured state.
Other edits and save commit an active gesture first. These internal gesture fields
use the ordinary revision/retry envelope. Generation completes on a worker before
publication and command return. Linked notes require conversion before manual MIDI
editing. Structural player edits reject recording.

## Private realtime diagnostics

Normal release builds accept `--test-latency` only together with
`--headless --test-inputs`. This selects the private hosted device without opening
audio/MIDI hardware or enabling MIDI injection. It adds no public MCP tools.
Normal startup rejects the diagnostic commands.

| Command | Parameters and behavior |
|---|---|
| `test.realtime.start` | `{trackId}`; begin one fixed-capacity observation of a track volume or VCA controller. A second start is rejected. No edit/revision/undo change. |
| `test.realtime.get` | Read the QPC observation: `ticksPerSecond`, `sampleRate`, `blockSizeSamples`, `targetKind`, `dropped`, and `updates`. |

Updates retain the existing MIDI probe schema: ingress/first-applied ticks,
device block/sample offset, requested native value and status. Only `applied`
records are valid latency observations; `pending`, `applying`, `superseded`,
missing or dropped updates cannot be omitted to improve a result. Replacing the
project detaches and clears the observation after playback quiesces. The existing
compile-time guarded `test.midi.*` contract is unchanged.

`AFM_MESSAGE_THREAD_TRACE=1` enables >5 ms source-labelled task diagnostics in
`.runtime/message-thread`; an explicit directory chooses another destination.
`0` or an unset value disables it. See [task coverage and trace schema](message-thread-diagnostics.md).
Tracing, or `AFM_CONTROL_TIMING=1` alone, additionally places `controlTiming` in
TCP response envelopes, with raw host QPC phase timestamps and frequency.
`AFM_CLIENT_TIMING=1` makes the Python client add its separate `clientTiming`
durations. Neither optional envelope is project state or part of public tool
results; client and host clocks must not be subtracted from one another.

## Smart Tempo

Audio and MIDI performances use the existing isolated analysis worker and job
progress/cancellation protocol. Beat times are seconds relative to the visible
clip start. Detection returns an onset-envelope, interval-state dynamic-programming
path with slowly changing tempo and skipped-beat interpolation. Accents estimate
the downbeat phase. Confidence values describe onset support and accent separation.

| Command | Parameters and behavior |
|---|---|
| `tempo.detect_curve` | Read-only `{clipId, beatsPerBar?}` returns `{jobId}`. Audio uses native-rate decoding and highest-magnitude channel samples for onset extraction. MIDI uses distinct note-on times and velocity/chord strength. The visible range is 0.1–600 seconds. |
| `jobs.get` | Completed Smart Tempo results add `clipId`, `beats:[{seconds,confidence,bpm?,downbeat}]`, `beatsPerBar`, `beatUnit`, `downbeatIndex`, `bpm`, `confidence`, `downbeatConfidence`, `elapsedSeconds` and `secondsPerMinute`. `beatUnit` is quarter notes per detected beat. |
| `tempo.get_curve` | Read-only `{clipId,jobId?}` returns `{curve,affectedClips,duration,expectedRevision}`. A completed job or saved correction must match the source and project session. |
| `tempo.set_curve` | `{clipId,jobId?,beats?,downbeatIndex?}` saves corrections in one undo step. Supply 4–4096 strictly ordered `{seconds,confidence?}` points. Adjacent intervals must fit 20–300 quarter-note BPM. |
| `tempo.adapt_to_clip` | `{clipId,jobId?,beats?,downbeatIndex?,otherContent?:"time"|"bars"}`. The default is `time`. Writes integrated per-beat tempo intervals and a meter anchor at the first detected downbeat. The source performance retains absolute timing. |
| `tempo.conform_clip` | `{clipId,jobId?,beats?,downbeatIndex?,targetBeat?}`. Conforms to the current tempo grid through pitch-preserving Warp for audio and piecewise event mapping for MIDI. `targetBeat` optionally locates the first detected beat. |
| `tempo.settings` | Read-only `{}` returns `{autoAnalyzeRecording:false}` on fresh settings. |
| `tempo.settings_set` | `{autoAnalyzeRecording:boolean}` persists the global recording preference outside project history. Completed recordings queue background analysis when enabled. Application remains explicit. |

Applying or correcting a curve uses the ordinary expected-revision transaction
boundary. Each application is one undo step. Corrections are stored in an
`AFM_SMART_TEMPO` clip child and survive project save/reopen. Job application checks
the Edit identity, clip state and audio source size/modification stamp. MIDI job
validation also includes the tempo map used to convert note times.

Adaptation preserves every beat's integrated time with step-tempo intervals. A
same-meter change at the first detected downbeat supports pickups and establishes
the new bar origin. In `time` mode, MIDI note-on/off, controller and SysEx times are
converted through the old/new tempo sequences. Loops are expanded and existing
MIDI quantisation/groove timing is materialized for absolute-time preservation.
Existing Warp maps acquire equivalent time-mapped anchors.
In `bars` mode, other content uses the host's musical-position remapper, including
automation and loop bounds. Ordinary source-speed audio retains its duration.

The clip context menu opens the Chinese design-system dialog. It lists other
clips before adaptation, defaults to absolute time, displays both confidences,
and supports pointer/keyboard beat correction and manual downbeat selection.
Selected clips display draggable beat markers in the arrangement. The three
public MCP names are `tempo.detect_curve`, `tempo.adapt_to_clip` and
`tempo.conform_clip`. `get_analysis_job` and `cancel_audio_analysis` manage jobs.

Run `python tests/test_smart_tempo.py` for the synthesized acceptance corpus,
edit/render/reopen checks, actual deployed UI and MCP checks. Timing checks acquire
the repository-global exclusive `realtime.lock`. Results are written to
`.runtime/smart-tempo.json`.

## Native audio analysis

Analysis is asynchronous and read-only until an application command. Harmony uses
native Basic Pitch CPU inference and onset-aware harmonic suppression.
See [verification status and design](audio-analysis.md). Diagnostic
`captureTensors:true` for harmony/probe jobs returns an owned `tensorFile` and
`tensorFrames`; harmony also includes pre-filter `rawNotes` for comparison.

| Command | Parameters and behavior |
|---|---|
| `analysis.audio_to_midi` | Exactly one `clipId` or absolute `path`; `mode:"melody"|"harmony"|"drums"`, optional `pitchBends:false`; harmony accepts `sensitivity:0..1` (default `.5`); returns `{jobId}` without editing |
| `analysis.tempo`, `analysis.key`, `analysis.inspect` | Same source; return a read-only background job for tempo, key or mode recommendation |
| `analysis.inference_probe` | Same source; real native CPU inference diagnostic; adds `inferenceWindows`, `inferenceSeconds`, `inferenceSecondsPerMinute`, `modelSessionSeconds` |
| `jobs.get` | `{jobId}`; analysis adds `progress:0..1`, `message`, `workerPid`; completed `result` includes `ok`, `algorithm`, `audioSeconds`, `elapsedSeconds`, `secondsPerMinute` |
| `analysis.cancel` | `{jobId}`; stops only the owned analysis worker, without editing musical content/revision |
| `analysis.apply_midi` | `{jobId}`; new instrument/MIDI track in one undo step |
| `analysis.apply_tempo` | `{jobId,candidate?:0|1,action?:"project"|"stretch"}`; defaults to candidate 0/project |
| `analysis.apply_key` | `{jobId,candidate?:0|1|2}`; defaults to candidate 0; uses `project.key` |
| `analysis.models` | `{licenses?:false}`; pinned model/runtime provenance and optional full notices |

### Song analysis

| Command | Payload and result |
|---|---|
| `analysis.song` | `{clipId or trackId, range?, beatModel?, chordModel?}` returns `{jobId}`. A track must identify one forward audio clip. `range: {start, end}` is in source-file seconds and must fit the visible clip. `beatModel` accepts `beat-this-small0` (default) or `smart-tempo`. `chordModel` accepts `chordino` (default) or `spectral-chroma`. |
| `analysis.chord_pick` | `{jobId, index, alternative}` swaps the selected chord with the zero-based alternative and returns the updated chord row. The song job changes immediately. Project revision and undo history stay the same. |
| `analysis.song_apply` | `{jobId, tempo?, chords?, key?, snap?, range?}` applies selected lanes in one `analysis.song_apply` undo transaction. `tempo` defaults to `none`. `chords` and `key` default to false. `snap` defaults to `none`. |

The completed `jobs.get` result contains `ok`, `clipId`, `range`,
`beats: [{t, beat, confidence}]`, `downbeats: [t]`,
`meter: {num, den, confidence}`, `tempo: {bpm, stable, curve: [{t, bpm}]}`,
`key: {root, scale, confidence, alt?} | null`,
`chords: [{start, end, startBeat, endBeat, root, quality, bass?, confidence, alternatives}]`
and `models: {beat, chord}` with the engines used for the result. Chords
contain three distinct alternatives with the same `root`, `quality`, `bass`
and `confidence` fields. Roots and bass are pitch classes numbered from C = 0.
Chordino maps its vocabulary to the HarmonyMap qualities, including sevenths,
and emits slash bass as `bass`. Chordino leaves no-chord spans as gaps. Its
preview confidence averages the HMM posterior for the label over the segment's
frames, summing the probabilities of states that yield the same label. The
three alternatives are the remaining chord labels with the highest scores.
Chord changes require explicit application. `alt` is the duration-weighted
chord-based key estimate when it differs from the existing audio key analysis.
Unpitched or unmetered audio can produce empty lanes. An absent explicitly
selected model produces a completed job result with `ok: false`,
`errorCode: "model_missing"` and `modelId`. Use `analysis.cancel` to stop the
owned worker.

Source times `t`, `start` and `end` are in seconds, including any source
offset at the visible clip boundary. Preview beat coordinates use the
prospective full tempo curve when one is available. Application recomputes
coordinates using the chosen tempo mode and the clip's current position.

- `curve` uses step tempos between detected pulses and anchors the project
  meter to the detected bar phase. Beat This! can interpolate internal
  pulse gaps when neighboring intervals agree and extend a consistent
  downbeat phase to the first complete detected pulse. Clip
  playback keeps its source offset, duration and project time. Existing tempo
  points outside the detected beat span retain their project beat positions.
- `constant` installs one average BPM at beat 0 and moves the analyzed clip
  so its first downbeat lands on the next available barline at that BPM.
  The project start remains at time zero. This tempo mode is project-wide.
- `chords: true` replaces the portion of the HarmonyMap covered by the apply
  range. Chords crossing the boundary are trimmed or split to retain their
  outside portions. `snap: "beat"` and `snap: "bar"` use detected pulse
  and downbeat times respectively, bounded by the selected range. Apply
  `harmony.replace` for later project chord edits.
- `key: true` applies the primary key within the selected range on the
  HarmonyMap key lane. The previous active key resumes after the range.

An optional apply range must be inside the analyzed source range. It limits
the chord and key replacement and the detected pulses used by curve mode.
The standalone Smart Tempo `tempo.detect_curve` retains its original
onset tracker, job result and snapshot shape. See the [song analysis evaluation](research/chord-beat-ab-2026-11.md)
for the compatibility comparison.

File requests support optional `firstSeconds`, `endSeconds`, `startBeat` (insertion
position), with a 600-second range limit. Existing transformed/take-comp clips must
be bounced first. Note times and pitch-bend times are seconds relative to the
analyzed range. Notes have `startSeconds,endSeconds,pitch,velocity`; bends have
`seconds,value:0..16383`, range ±2 semitones. Tempo returns two
`{bpm,score,firstBeatSeconds}` candidates; key returns three
`{root:0..11,mode:"major"|"minor",score}` candidates. Applications require normal
expected-revision handling and reject stale source/Edit and duplicate application.

Harmony returns `sensitivity`, `decoder`, `decoderSettings` and
`suppressedHarmonics`. At default sensitivity `.5`, onset/frame thresholds are
`.5/.3`, minimum-duration cutoff is 4 frames (about 46 ms), and independent raw
onset support requires `.65`. The decoder retains events strictly longer than
the cutoff, so the shortest retained grid duration is 5 frames (about 58 ms).
Sensitivity `s` maps onset to `.5-.4*(s-.5)`, frame
to `.3-.3*(s-.5)`, and the cutoff to `max(3,round(4-12*(s-.5)))`. The upper note
must overlap a stronger lower note for at least 70% of its length, have less than
80% of its overlapping activation, and lack independent raw onset support before
an interval of 12/19/24/28/31/34/36 semitones can be removed. Existing melody/drum
defaults are unchanged; explicit bridge sensitivity is valid only for harmony.
Short-note tuning and held-out evidence are recorded in `polyphony-short-selection.json`
under `tests/fixtures`. These settings affect new analyses; saved MIDI and ordinary
audio playback are unchanged.

## Vocal pitch editing

All note times are source-file seconds. Mutations use the normal revision protocol.
Each `pitch.edit` command is one undo step. UI drags preview locally and submit on
release. Background completion publishes the cache through that history action.

| Command | Parameters and result |
|---|---|
| `pitch.analyze` | `{clipId}` starts pYIN detection and returns `{jobId}` |
| `pitch.get` | Read-only `{clipId}` returns `model`, `pending`, `ready`, `error`, `warning`, original/playback paths, visible source range and `extraLatencySamples:0` |
| `pitch.edit` | `{clipId,blobIds?,transposeCents?,driftStrength?,vibratoScale?,formantSemitones?,preserveFormants?,targetFirstSeconds?,targetEndSeconds?}` sets absolute parameters and returns a cache job or `{ready:true}` |
| `pitch.quantize` | `{clipId,blobIds?,strength:0..1}` uses current `project.key` and returns a cache job |
| `pitch.split` | `{clipId,blobId,sourceSeconds}` retains the edited curve and time map |
| `pitch.merge` | `{clipId,blobIds}` merges adjacent blobs and retains their edited curves/time anchors |
| `pitch.reset` | `{clipId,blobIds?}` resets selected/all edits, complete reset restores original samples |
| `pitch.bounce` | `{clipId}` creates a new managed float WAV and replaces the clip source after completion, undo restores editable state |
| `pitch.render` | `{clipId}` regenerates a cache from saved parameters |
| `pitch.cancel` | Read-only `{jobId}` stops the owned worker, preserving saved parameters for retry |

Pitch/formant limits are ±2400 cents/±24 semitones, drift 0–1 and vibrato 0–2.
Time ratios are 0.25–4 with nonoverlapping targets inside the source duration.
Absolute time editing selects one blob. Splits retain at least 20 ms on each side.
Existing transformed, take-comp, frozen and ARA clips use the existing eligibility
checks. Pending/failed renders retain the prior complete playback cache. Reopen
automatically rebuilds pending/missing caches. Changed sources invalidate caches.
Polyphonic/noisy routing reports `复音素材，音质可能下降`, including per-region fallback.
[Design and evidence](vocal-pitch-editing.md)

## Clip-level ARA 2

ARA uses the official Celemony SDK 2.3.0 with the existing JUCE and Tracktion host
implementation. Audio-clip snapshots add optional `ara` with `enabled`, `ready`,
`pluginId`, `name`, `version`, `warning` and `error` for opted-in clips. The UI shows
`ARA 插件在主进程中运行`. Instances are marked in-process before construction.

| Command | Parameters and result |
|---|---|
| `ara.plugins` | Read-only `{}` returns `{sdkVersion,inProcess:true,plugins:[{id,name,version,manufacturer}]}` from scanned ARA2-capable VST3 descriptions |
| `ara.get` | Read-only `{clipId}` returns the clip summary, source/host seconds and active binding diagnostics |
| `ara.enable` | `{clipId,pluginId}` binds a scanned ARA2 VST3, returns the summary and creates one undo step |
| `ara.disable` | `{clipId}` releases the binding, retains saved state for history/re-enabling and returns the summary |
| `ara.editor` | `{clipId,visible:boolean}` opens or closes the bound plugin editor |

Mutations use standard revision validation. Enable/disable reject recording and
noneditable tracks. Existing take comps, reverse, clip effects, warp, speed/pitch
processing or active/pending vocal-pitch caches require a bounced audio source.
Invalid capability/source/binding operations restore the captured prior state.

`ara.get` adds `clipId`, `sourcePath`, `hostStartSeconds`, `hostDurationSeconds` and
`sourceOffsetSeconds`. Bound clips also expose `sourceId`, `modificationId`,
`documentArchiveId`, `instanceId`, `hasEditor`, `isolation` and `diagnostics`.
Diagnostics contain `bound`, `analysing`, `sourceReadCalls`, `sourceReadFrames`,
`sourceReadFailures`, `analysisStarts`, `analysisCompletions`, `analysisProgress`,
`sourceSampleRate`, `sourceFrames`, `sourceChannels`, `sourcePath`, `content`,
`analysisReportedComplete` and `regions`. Region objects record the last values
actually submitted to the plugin with `modificationStart`, `modificationDuration`,
`playbackStart`, `playbackDuration`, `transformationFlags`, `revision` and `valid`.
All positions and durations are seconds. Move/trim/copy use these submitted values.

Reported analysis completion requires actual source reads and available declared
content or completed plugin analysis callbacks. An idle plugin with no declared
analysis remains pending. The panel polls active clips every 250 ms.

Use `plugin.parameters`, `plugin.parameter_set` and `plugin.editor` with the
returned `instanceId`. Parameter history resolves the
active recreated instance by clip ID. `plugin.remove` and disabling through
`plugin.enable` delegate to clip ARA disable. Direct isolation changes, single
instance reload and slot moves return a clip-ARA-specific restriction.

The project stores the ARA document archive and source/modification IDs, plus
`AFM_ARA_PROCESSOR` opaque processor/native-parameter state. Copy, save, save-as
and history capture live state before reconstruction. Missing-plugin archives
remain available for a later binding retry.

`plugins.list` exposes `ara`, `ara2`, `araLowestApiGeneration` and
`araHighestApiGeneration`. The generation values follow the SDK enum, where 2
means ARA 1.0 Final and 4 means ARA 2.0 Final. A native factory plugInName fallback
handles differing audio/ARA class names. Scanning Pro 9.1.0.5 now reports
`ara:true,ara2:false` and bounds 2–2. The selector and enable command require ARA2.

Six automated host groups pass, including source access through the JUCE
reference fixture and fresh-process document/processor recovery. The user has
approved committing the verified host. Auto-Tune and Melodyne each retain four
pending checks for source analysis, processed playback, move/trim/copy and reopen.
The installed commercial targets provide no ARA2 extension. Acceptance reports
use `status:"pending",passed:null,reason` for these checks, count them separately,
and return success when the completed run has no failures. Aggregate `passed`
becomes true after every check has actually passed.
[Acceptance and manual verification](vocal-pitch-editing.md)

## Sampler and drum machine

Stage C passes 20 feature groups and originally 28/29 complete P1 groups. Its former end-to-end MIDI fine comparison reached 7/10 current-build passes and 5/10 for HEAD in alternating runs. Stage C was accepted by explicit review (commits `28ed4c2`, `1f272c3`, `261d583`). The unreliable fine comparison remains historical evidence; host-internal timing uses median +1 ms and p95 +2 ms, while output observation retains the 40 ms limit. See [measurement roles](realtime-output-observation.md). PDC aligns 44/46 cases with the authorized dynamic exceptions. The production UI exercises start, end, loop boundaries and crossfade through one live gesture each, including undo, redo and cancellation. Alt controls loop boundaries and Shift controls crossfade.

`plugin.builtin` accepts `afm_sampler` and `afm_drum_machine` at instrument destinations. Snapshots add `sampler` with `version:2`, `type`, `instanceId`, `sourceFile` and `pads`. Pads include zero-based `slot`, MIDI `note`, copied `file`, `seconds`, `sampleRate`, `detectedRoot`, `detectedFrequency`, 256 waveform peaks, RackZones `zone` and physical parameter values. `sampler.get {instanceId}` reads the same metadata. The sampler has 867 automatable parameters and the drum machine has 899. Globals are `polyphony`, `mono`, `glide`. Pad IDs run from `p1.mode` through `p32.muted`, with each drum pad also exposing `output`. Query `plugin.parameters` for ranges, defaults and choices. Both processors use zero-latency sample rendering.

- `sampler.load {path?|uploadId?, instanceId?|trackId?, mode?, note?, root?, slot?, zone?, replaceAll?, sensitivity?, gapMs?}` returns `{trackId,instanceId,sampler}`. Choose one source and at most one destination. Omitting the destination creates an instrument track. An ordinary instrument destination is replaced in the same undo transaction. Modes are `classic`, `one_shot`, `slice`. Slice loading replaces pad mappings and requires completed preview. Files are copied to project Assets. Structural sample edits require stopped transport.
- Read-only `sampler.slice_preview {path?|uploadId?,sensitivity?,gapMs?}` returns existing transient-analysis status and markers. Poll until `ready`. The slice writer preserves the decoded source rate from 8 to 192 kHz.
- Transient `sampler.upload` uses `phase:"begin"` with `filename` and integer `bytes` up to 64 MiB, returning `uploadId`. Ordered `chunk` requests provide integer `offset` and standard `dataBase64` up to 512 KiB decoded bytes. A repeated range must match received bytes. `end` requires the full length and returns `path` and readiness. `cancel` is idempotent. Successful sample loading consumes the temporary upload. Upload operations preserve project history and revision.
- `drum.kit_list {}` reads the 808/909 synthesized kit catalog. `drum.kit_load {trackId,kit}` replaces drum-machine pads in one transaction.
- `drum.outputs_activate {trackId}` assigns loaded pad slots to individual stereo buses and returns existing `outputBuses`. Bus zero is the owner, and further buses use managed instrument-output tracks.
- `drum.pad_send_set {trackId,note,returnId,db}` activates outputs and calls the corresponding output channel's `routing.send_set`. Sends inherit the existing automation and MIDI Learn targets.

`drum.pad_set` accepts the modern pad parameter fields, root/mode/slot and RackZones `zone`. DrumPattern steps add `probability` (default 1), and patterns add integer `seed` (default 0). The deterministic unsigned hash uses seed, note and actual repeated step index. Portable presets embed source bytes and remap them into fresh project Assets on application. The factory catalog includes three sampler parameter presets and three drum-machine presets with synthesized assets.

## Spectral equaliser, loudness and spectrum built-ins

`plugin.builtin` accepts `afm_spectral_eq`, `afm_lufs` and `afm_spectrum` at the existing track, master, new-track and parallel-branch destinations. They use the embedded editor, automation, MIDI Learn, preset and parameter-metadata paths. All three report zero latency. The spectral equaliser has eight bands with stable `b1.enabled`, `b1.type`, `b1.frequency`, `b1.gain`, `b1.q`, `b1.slope`, `b1.channel`, `b1.solo` IDs through `b8.*`. Filter types are bell, low shelf, high shelf, low cut, high cut, notch, bandpass and tilt. Channel values are stereo, Mid, Side, left and right. Cut slope is 6–96 dB/oct in steps of 6. Effective frequency is clamped to `0.49 * sampleRate`. The implementation uses minimum phase. Linear phase is unimplemented.

Analysis parameters are `fftSize` with choices 1024/2048/4096/8192/16384, `averageMs`, `slope` in dB/oct, `channelMode` for stereo/M/S, `freeze`, `source` for pre/post/both and `peakHold`. EQ defaults to both spectra and the analyser defaults to post. The loudness meter exposes `target` in LUFS and `running` for integrated/LRA accumulation. Momentary, short-term and true peak continue while accumulation is paused.

Read-only `plugin.telemetry {instanceId}` returns common sample-rate/latency fields, `fftFrames`, `spectrumActive`, `frozen`, `droppedSamples`, `droppedPackets`, `messageThreadMeanMicros` and `messageThreadMaximumMicros`. The equaliser adds `response {frequenciesHz,leftDb,rightDb,midDb,sideDb,bands}` computed from the audio coefficient design. Active spectrum subscriptions add `spectrum {fftSize,binWidthHz,slopeDbPerOctave,channelMode,channels}`. Each channel contains `name`, `averageDb`, `peakHoldDb`, `peakFrequencyHz` and `peakLevelDbFS`. Loudness adds `loudness {seconds,momentary,shortTerm,integrated,lra,truePeakDbTP,maximumMomentary,maximumShortTerm,history}`. History rows contain elapsed seconds, momentary, short-term and integrated LUFS, covering the latest minute. Values at or below −120 represent silence or a measurement awaiting enough audio.

`plugin.analysis_subscribe {instanceId,subscriptionId,enabled}` manages transient FFT subscriptions. Each ID is 1–100 characters, up to 64 IDs per instance. Renew enabled subscriptions at least once per 2500 ms. Closing a panel releases its ID immediately. The audio producer and 30 Hz consumer use bounded SPSC queues. FFT runs on the message thread while a subscription is active and freeze is off. Queue loss remains observable in telemetry. These commands preserve project revision and history.

The `afm_meters` display spectrum adds `frequenciesHz` with 256 logarithmically spaced points. Each interval retains its maximum and levels are rounded to 0.1 dB. Direct telemetry and MCP return the complete uniform FFT grid. Numerical peak-frequency and peak-level readouts retain the FFT calibration. Meter serialization uses round-trip `std::to_chars` for doubles and JUCE string escaping. The WebView constructs the final JSON string and delivers the existing event payload. A panel renews its FFT lease each second and reads full telemetry when meter events have been absent for 1500 ms.

Native function `afm_analysis_stats` returns the last 300 emitted meter callbacks with `collectionMicros`, `serializationAndEmitMicros` and `totalMicros`. These measure occupied callback wall time. Analysis timer costs are reported separately in plugin telemetry. On Windows, `threadCpuMicros` is cumulative user plus kernel CPU time for the message thread from `GetThreadTimes`, and `monotonicMicros` supplies its observation interval. Their deltas measure whole-thread CPU utilization and CPU idle proportion. WebView animation-frame intervals are recorded separately by the UI fixture.

`plugin.analysis_reset {instanceId}` clears integrated loudness, LRA, maxima, history and spectrum peak hold. `instanceId:"master"` is accepted by reset and telemetry for the final output loudness observer. The `afm_meters` event includes analysis devices in `plugins` and master data in `masterLoudness`. Measurements use the host's live stereo buses. Stage B evidence is stored under `stageB` in `.runtime/builtin-plugins.json`.

Stage B passes all 14 feature groups and 28 P1 regression groups. PDC aligns 42/44 cases with the authorized dynamic exceptions. The loudness meter uses a 4x, 64-tap-per-phase Kaiser-windowed sinc detector. All 27 generated true-peak cases pass the signed +0.2/−0.4 dB limits from EBU Tech 3341 (2023), section 2.9 Table 1 cases 15–23, printed page 9. Every signal retains its signed error in the report. Original failed attempts and the post-measurement MIDI stop revision-race correction remain in the evidence. [EBU Tech 3341](https://tech.ebu.ch/docs/tech/tech3341.pdf)

## AI for Music dynamics built-ins

`plugin.builtin` accepts `afm_limiter`, `afm_gate`, `afm_saturator` and `afm_multiband` with the existing track, master, new-track or parallel-branch destination. Plugin snapshots include `builtinType` for these types. They run in the main process. Isolation commands apply to external plugins.

`plugin.parameters {instanceId}` adds `minimum`, `maximum`, `defaultValue`, `step`, `unit` and `choices` for each new parameter. Parameter IDs are persistent. Values accepted by `plugin.parameter_set` and `parameter.live` remain normalized 0–1. Every setting is automatable and supports MIDI Learn. LR4 bands use stable IDs such as `b2.downThreshold`, `b2.upRatio`, `b2.solo` and `b2.bypass`. Their effective frequency order and DSP equations are described in DEVELOPMENT.md.

Read-only `plugin.telemetry {instanceId}` returns `{instanceId,type,sampleRate,latencySamples,gainReductionDb,upwardGainDb}` for dynamics devices. Gain arrays have four entries, with inactive bands at zero. `afm_meters` additionally carries `plugins`, a record keyed by plugin instance ID with these telemetry objects, sampled on the message thread at the existing 30 Hz rate. Audio callbacks publish fixed-size atomic meter values. Analysis devices return their loudness and spectrum fields through the same telemetry entry point.

### Pitch Tune

Insert `afm_pitch_tune` (音高修正) using `plugin.builtin`. Use `plugin.parameters` for parameter IDs, raw ranges and choice order. `plugin.parameter_set` takes a normalized value. Track inserts expose the same IDs to automation as `<instanceId>:<parameterId>`. `plugin.editor` reports `embedded`.

`plugin.pitch_tune_get {instanceId}` reads the assigned MIDI track. `plugin.pitch_tune_set_midi_source {instanceId,trackId}` sets it, with `null` clearing the assignment. Both return `{instanceId,trackId}`. The assignment is undoable and stored with the insert. MIDI targets are absolute note numbers from the assigned track's arranged MIDI clips, including clip offsets and loops. Empty MIDI target intervals pass the latency-aligned dry signal. Project and chord modes read the timeline harmony map. [Pitch Tune parameters and fallback rules](pitch-tune.md)

`plugin.telemetry {instanceId,afterSequence?}` returns `{instanceId,type,sampleRate,latencySamples,sequence,seconds,inputMidi,confidence,targetMidi,correctionCents,activeNotes,nextSequence,truncated,history}`. Each history row contains `{sequence,seconds,inputMidi,confidence,targetMidi,correctionCents,activeNotes}`. Pitch is fractional MIDI in the configured A4 reference. Undetected input and unavailable targets are `null`. `activeNotes` is a sorted set of pitch classes, with `0` for C. `seconds` is the plugin's PDC-adjusted project position and may jump on seeks or loops. The monotonically increasing sequence is per plugin instance lifetime.

Poll at about 30 Hz and pass the previous `nextSequence` as `afterSequence`. Omit the cursor for the available history. History has one point per 10 ms and up to 400 points. `truncated` indicates that a nonzero cursor was older than the history or belonged to an earlier instance lifetime. The top-level readings are the latest published point. Each poll reads atomic snapshots of the audio thread's bounded ring.

`routing.sidechain_set` accepts the new gate and multiband instances. The main stereo pair stays on inputs 0–1 and the detector uses inputs 2–3. The gate exposes detector filters, listen and ducking as ordinary parameters. Gate default lookahead is zero, limiter lookahead is 0.5–5 ms, and saturation oversampling is off/2x/4x with 2x as default. Exact active delay can be read from telemetry and participates in PDC.

`preset.list {includeFactory?:false}` retains the existing user-library query. With `includeFactory:true` it also generates and includes Chinese factory presets stored in `Presets/Factory` with the existing payload format. `preset.apply`, `preset.update` and `preset.save` use the normal mechanisms. The device browser includes factory presets.

The UI opens these devices in its embedded React device chain. The device's detach control opens a movable, resizable React panel inside the application. `plugin.editor` on these types returns `{instanceId,editor:"embedded"}` for the frontend. External and classic plugin editors retain their established entry points. Stage A evidence and coverage are recorded in `.runtime/builtin-plugins.json`.

The resumed stage A implementation passes 13/13 feature groups, including all five saturation curves at both required sample rates and three drives, actual 4x lookahead peak detection, musical gain-reduction comparison, wet/dry phase alignment, complete wrapper timing and continuous-play latency changes. Saturation now reports 61/76 samples for 2x/4x and zero with oversampling off. Complete regression and commit status are recorded in the report; later stages require this full gate.

The original full replay failed the existing fader `realtime` round-trip gate (<1600 frames). The continuation retains that report and adds measured maxima, quantiles, update identities and structured failure diagnostics. Ten consecutive repeats pass. An independently built HEAD `82adf0b` and the current build also pass ten alternating runs each. Round-trip median and p95 differences are 0.250 ms and 0.104 ms, meeting the user's environmental-flake policy. Raw evidence is retained in `.runtime/builtin-A-fader-repeat.json` and `.runtime/builtin-A-fader-comparison.json`.

The continuation passes 13/13 feature groups. Its complete raw replay passes 25/27 regression groups, with fader and paired-fader realtime failures retained. Each subsequent failing timing metric meets the user's ten-repeat and ten-alternating-run policy. The final follow-delay medians are both 14.5 ms and current/baseline p95 values are 18/16 ms. Per-update follow medians are equal and the p95 difference is −0.313 ms. MIDI replay also passes at MIDI/fader medians of 13/14.75 ms. All 27 groups satisfy the stage gate under that policy. The report retains raw exit code 1 and an explicit environmental acceptance. Nine UI suites, 117 MCP tests, four deterministic observation tests and the UI build pass. PDC aligns 39/41 cases, with only the allowed dynamic exceptions and all ten built-in cases aligned.

## MIDI Learn

`midi_map.list {}` is read-only and returns `{mappings,inputs,learning,learnedId,learnError,focus,droppedEvents}`.
Rows contain `{id,name,scope,source,target,min,max,takeover,buttonMode,curve,invert,forward,enabled,timeoutMs}` and runtime `{missing,conflict,status,direction,active,error,resolvedTarget}`. Direction +1/-1 requests moving up/down for pickup; 0 means no pending direction. Missing targets retain identity and rebind after undo.

`source` is `{device?:"*",channel?:1,type,number?,encoding?:"absolute"}`. Types: `cc`, `cc14`, `nrpn`, `pitch`, `pressure`, `note`. Channels: 1–16. CC/note: 0–127; CC14 MSB number: 0–31; NRPN: 0–16383. Pitch/pressure omit number. CC14/NRPN combine `(MSB<<7)|LSB` and emit complete LSB arrivals, with state per port/channel. Relative CC formats: `twos_complement`, `offset_64`, `sign_magnitude`. Device IDs refer to enabled engine inputs; `*` matches enabled inputs only.

Targets use `{method,params}`: existing live track gain/pan (including master), `vca.gain`, `routing.send_set`, `plugin.parameter_set`, `macro.set`; switches/actions `track.mute/solo/arm/select`, `transport.play/stop/toggle/record/loop/metronome/seek`, `marker.jump`. Seek supplies `beat`, markers `markerId`. Focus targets are `focus.gain/pan` with `{}`, `focus.macro/plugin` with zero-based `{index:0..7}`, `focus.send` with `{index:0..1}`. `midi_map.focus {trackId?,instanceId?}` updates transient focus without revision or undo; empty strings clear it.

- `midi_map.create` takes a row without ID. Defaults: scope `project`, takeover `pickup`, forward false, enabled true, curve `linear`, buttonMode `toggle`, timeoutMs 500. Min/max use command units (dB, pan −1..1, normalized 0..1); gain defaults −60..+6 dB. Min must be less than max; use invert to reverse.
- `midi_map.update {id,...fields}` validates the entire resulting row before replacing supplied fields. Source/target objects are complete replacements. Scope can change to `global`.
- `midi_map.delete {id}` removes a row. `midi_map.set_enabled {id,enabled}` disables/enables it.
- `midi_map.learn {target,...mappingOptions}` arms learning; `{cancel:true}` cancels. Learning saves after 250 ms idle and only then advances revision. Move relative controls both directions; ambiguous sequences remain manually editable.

Persistent edits use normal request IDs and revision checks. Project rows use project undo/persistence; globals use engine preferences. Project source matches precede globals, disabled rows do not claim a source, overlaps expose conflicts. Consumed messages never reach keyboard state, aggregates or track recording; `forward:true` allows them through.

Continuous input reuses `parameter.live`: first changing accepted value begins, 500 ms without change ends (50–5000 ms configurable). Focus/structure changes release gestures. The MIDI callback publishes accepted values through the atomic realtime override. Message-thread replay uses the input playback clock for automation/undo and cannot overwrite a newer realtime publication. Updates use resolved parameters without enumerating unrelated parameters. Existing automation modes and pass undo apply. Pickup waits for crossing, jump sets immediately, scaling anchors hardware/parameter positions; relative CC bypasses absolute pickup. Linear volume means dB-linear; log uses an endpoint-preserving exponential curve.

Test-only `test.midi.inject {device?:"test:1",messages:[{bytes:[status,data1,data2?],delayMs?:0}]}` accepts 1–4096 channel messages (2/3 bytes) or complete SysEx messages (3–256 bytes, F0/F7 framing), scheduled on the dedicated test MIDI thread. `test.midi.capture {clear?:true}` returns `{output,received,forwarded,droppedEvents,maxDispatchMicros,frames}`; output entries are `{controllerId,device,bytes}` and clearing only affects captured output. Test ports `test:1`–`test:4` and `test:out:1`–`test:out:4` are in memory. Both a build with `AFM_ENABLE_MIDI_TESTS=ON` and **all** `--headless --test-inputs --test-midi` flags are required; normal builds/startup reject the methods. No test methods are MCP tools.

`test.midi.block_message {milliseconds:1..1000}` stalls only the private fixture message thread to verify callback-side audio changes. Six public MCP names exactly match `midi_map.list/create/update/delete/learn/set_enabled`; typed schemas and usage are in `ai/README.md`. Mapping mode is Ctrl+Shift+M; Ctrl+M retains add-marker. Source encoding learns after a 250 ms idle observation window. Acceptance requires ten alternating MIDI/fader pairs and MIDI median <= fader median + 1 ms, with all pair differences retained. Write thinning preserves the first source input even on a constant plateau; its timing limit remains 480 samples. Evidence and coverage limits: `.runtime/midi-learn.json`.

Test-only `test.midi.quiesce {}` joins the input thread and clears pending control events before controller destruction. Further injection is rejected; capture and the host remain available. Normal project replacement retains input. This method shares the same compile/startup guards as injection.

Realtime validation checks each update against the captured same-sample signal/reference gain ratio within the existing 40 ms window and 0.3 dB tolerance. Independent block-RMS delay fitting, residual, sample-jump and callback-overrun gates remain unchanged. This avoids averaging over a smoothed intermediate value; see [the retained-failure diagnosis](realtime-output-observation.md).

## Existing bridge

### MIDI editing tools

`midi.quantize` retains its existing `clipId`, `grid`, `strength` and `lengths` arguments and boolean result when `noteIndices` is omitted. Selected-note tools return `clipId,changed,noteIds` so the UI retains selection after timing edits. Omitted options use the legacy straight-grid start/length calculation on current timing. `grid` is in quarter-note beats. Optional `gridType` is `straight`, `triplet` (grid × 2/3), `dotted` (grid × 1.5), or `bar` (project meter boundaries, used by the existing whole-bar Q shortcut). `swing` is 0.5–0.75. Odd grid points occur at `2 * grid * swing` within each two-step pair, and equal-distance ties choose the later grid point.

`captureRange` is a distance in beats, default 4096. `captureMode` is `inside` by default or `outside`. The onset's distance to the chosen grid selects the whole note for the operation. `ends` is `off`, `end` or `length`. Off retains duration, end quantizes the release position, and length quantizes duration to a positive grid multiple. The legacy `lengths:true` selects length when `ends` is omitted. `randomTicks` is a symmetric onset range from 0 to 960. One tick is 1/960 quarter note. `seed` is an integer from 0 to 4294967295, default 0. Final starts/ends fit the visible clip. `fromOriginal:true` recomputes from the first saved timing. Its API default is false, while the advanced UI dialog initially enables it. `grooveId` selects an existing repeating project groove as the grid.

The first quantization stores source coordinates in each note's `AFM_ORIGINAL_START`, `AFM_ORIGINAL_LENGTH` and stable `AFM_NOTE_ID`. Optional snapshot fields are `noteId`, `originalTiming:{startBeat,lengthBeats}` and `muted`. `midi.set_notes` retains note attributes and saved timing when the UI returns `noteId`, including copied notes. `midi.restore_timing {clipId,noteIndices?}` restores that first timing after any number of quantizations. These commands edit original native events and retain CC, pitch bend, release velocity, mute and expression metadata. `noteIndices` uses the current visible snapshot's zero-based note order. Omit it for all visible notes. The note-transform commands also accept `clipIds` for a single batch transaction.

`midi.groove_extract` accepts the existing `groove.capture` parameters and returns the same saved template. MIDI capture takes `clipId,name,grid,stepCount?,noteIndices?`. Audio capture uses `audio:{sourceVersion,hits:[{sourceSeconds,strength?}]}` from `audio.transients`. Templates remain in `AFM_GROOVES` and can be applied through `midi.quantize.grooveId` or the existing groove commands.

`project.key {root?,mode?,fold?,snap?,clipId?,inherit?,referenceMode?,referenceTrackIds?}` queries when only `clipId` or no fields are supplied. Root is 0–11. Modes are `off`, `major`, `minor`, `dorian`, `phrygian`, `lydian`, `mixolydian`, `locrian`, `harmonic`, `melodic`, `pentaMajor`, `pentaMinor`, `blues`. Project defaults are A, off, fold false and snap false. Project settings live in `AFM_MIDI_EDITOR` and appear as `Session.midiEditor`. A clip override lives in `AFM_SCALE`, appears as `Clip.scale` with `inherited:false`, and is released with `inherit:true`. Inherited scales resolve against the current project settings. `midi.scale_quantize {clipId,root?,mode?,noteIndices?}` uses the effective key and resolves equal-distance pitch ties downward within 0–127.

Reference mode is `auto` (other tracks), `selected` (the saved `referenceTrackIds`), or `off`. Opened MIDI clips use the UI clip selection and can switch the currently editable clip. Other opened clips and reference tracks render readonly translucent notes in the current clip's absolute time range. Looped snapshots carry `sourceNotes`, `loopStartBeat` and `loopLengthBeats`, so the UI expands only overlapping reference ranges. Muted references use lower opacity. Fold displays scale rows and marks out-of-scale editable notes at their nearest displayed row. Snap applies to drawing, dragging, keyboard transposition and step entry.

`clip.merge {clipIds,name?}` consolidates 2–128 MIDI clips on one track. The result spans the earliest start through the latest end and preserves rests between clips, loop expansion, clip gain, note mute, MIDI channels, controller events and pitch bend. Source streams retain native playback pairing across same-pitch overlaps. Split provenance joins adjoining fragments of the same original note and deduplicates carried controller state. Explicit clip duplication gets independent provenance. `clip.split` retains `{clipId,beat}` and additionally accepts `{clipIds,beat?}` or `{clipId|clipIds,startBeat,endBeat}`. Omitted beat uses the playhead. Range splitting cuts each interior boundary in one undo step.

`midi.humanize {clipId,time?:0,velocity?:0,length?:0,timeUnit?:"ticks",seed?:0,noteIndices?}` uses independent symmetric timing, velocity and duration ranges. Time/length range is 0–960 ticks or ms. Velocity range is 0–126. The seeded generator is deterministic for identical input, and feasible proposals stay within their requested ranges, clip edges and same-pitch neighbours. Existing same-pitch overlap groups retain their timing. `midi.legato {clipId,lengthBeats?,noteIndices?}` extends to the next selected onset or the clip end, or sets a supplied fixed duration. `midi.velocity {clipId,mode?,value?,end?,factor?,centre?,noteIndices?}` supports `fixed`, onset-based `ramp`, and `scale` around a centre. Factor 0–4 compresses/expands and results clamp to 1–127. `midi.strum {clipId,ticks?:12,direction?:"up",noteIndices?}` delays simultaneous notes by 0–960 ticks per pitch, upward or downward, within clip/neighbour bounds.

`arp.set {trackId,...settings}` queries with trackId alone and updates supplied settings in one transaction. The optional `afm_arpeggiator` MIDI processor precedes the instrument and reports zero latency. Settings are `enabled` (false), `mode` (`up`, `down`, `up_down`, `played`, `random`, `chord`), `rate` (0.25 beats, 1/64–16), `rateType` (`straight`, `triplet`, `dotted`), `gate` (0.8, 0.01–1 of the swung interval), `octaves` (1–4), `swing` (0.5–0.75), `latch` (false), `sync` (true), `rateHz` (8, 0.1–100 for free-running mode), `velocity` (`original` or `fixed`), `fixedVelocity` (100) and `seed` (0–4294967295). Settings live in the plugin's `AFM_ARP` property and appear as `Track.arpeggiator`. Up/down mode visits endpoints once. Played mode follows incoming note order. Random mode uses seeded MT19937 modulo the candidate count. Synchronized pulses use absolute project beat boundaries and follow the tempo map. Stopped audition advances from the current playhead sample position and reanchors after a seek, stop or reset. Unconfigured tracks have no processor. Native bypass follows the stored enabled setting through undo/redo and reopening, and disabled arpeggiators are omitted from the audio graph.

`arp.render {trackId,clipIds?,startBeat?,endBeat?,name?}` runs the same integer-sample scheduler while stopped, using the current audio sample rate. It creates a copied instrument track with its arpeggiator disabled, writes a new MIDI clip and mutes source clips in one undo step. The default range spans chosen unmuted clips. The maximum is 4096 beats, one hour and 200000 events. The result includes `trackId,clipId,events,sampleRate,latencySamples`. Printed timing carries `AFM_EXACT_TIMING` to compensate the native note-off nudge on playback. Old projects acquire a processor when arpeggiator settings are first configured. The copied-instrument-track print workflow was confirmed by Claude.

The piano-roll toolbar, empty-grid context menu, Ctrl+right-click note menu, arrangement clip menu and typed MCP tools expose these operations. Q and S retain their existing shortcuts. New combinations are Ctrl+Alt+Q/R for quantization/restoration, K/G for key/reference settings, F/N for fold/snap, J/X for merge/range split, A/H for arpeggiator/humanize and L/V/U for length/velocity/strum. Native acceptance, UI checks and regression evidence are recorded by `tests/test_midi_tools.py` in `.runtime/midi-tools.json`.

The current run passes all six feature groups in default and test builds, all 29 regression groups, eight UI suites and 117 MCP tests. The initial full-run MIDI latency failure was followed by two consecutive passing ten-pair replays under the original fader-plus-1-ms gate. Final VCA round-trip maximum is 629 frames under the exclusive 1600-frame limit. Stopped audition at beats 24 and 32 after a tempo change at beat 16 matches every expected note-on/off sample. PDC completes 31 cases with only the two specified dynamic failures. Full attempts and coverage limits are recorded in `.runtime/midi-tools.json`.

### Controller settings

Stage B feature acceptance is 9/9, Stage A replay is 10/10 and all 23 regression groups meet their gates; only the two explicitly allowed PDC failures remain. Default-build and startup injection guards pass. The earlier VCA failure is resolved as an existing test-observation defect without changing the program's realtime path or the 40 ms threshold. See `.runtime/midi-learn.json` for exact evidence and coverage limits.

`midi_controller.list {}` is read-only: `{controllers,inputs,outputs,bank,templates,droppedInput,droppedOutput}`. Controller rows contain `{id,name,input,output,enabled,extender,inputConnected,outputConnected,touched,offset,error}`. Touched is a 9-bit mask. `midi_controller.configure {controllers:[{id?,name?,input,output,enabled?:true,extender?:false}]}` validates the entire replacement before persistence, rejects duplicate IDs/input/output ports, and stores global settings. At most eight units are allowed. Real output handles are opened only for explicitly configured ports in a device-enabled host. Test mode never opens them.

`error` also exposes the last rejected navigation action. Navigation during recording is rejected without interrupting recording or escaping the dispatcher; the next accepted control clears that error. Navigation uses the normal transaction/revision boundary.

`midi_controller.apply_template {templateId,input}` creates editable global mappings. IDs: `eight_knobs_transport` (CC 0–7 -> focus macros, CC 80–85 -> play/stop/record/loop/metronome/home) and `eight_faders` (CC 0–7 -> `bank.gain {index:0..7}`). Both default to Pickup. `bank.gain` follows the current MCU bank, or tracks 1–8 without MCU. Existing project mappings retain priority over these global templates.

MCU ports reserve the protocol's messages. Runtime bindings are separate from editable user mapping rows. Eight strips use pitch-wheel channels 1–8 for native fader position, CC16–23 sign-magnitude for pan, notes 0–7/8–15/16–23/24–31 for arm/solo/mute/select, and notes104–112 for direct touch begin/end. Main units also use pitch channel9 for master. Bank notes46/47 move the enabled units' total width; channel notes48/49 move one. CC60 jog moves quarter-beat ticks; notes91/92 seek four beats; notes86/89/93–95 operate loop/click/stop/play/record. Same-burst bank/fader order is retained. `midi_map.list.focus.selectionSerial` advances on hardware selection so the UI can follow it without overriding later mouse selection.

Feedback is capped at 20 Hz with change detection: pitch motors, Note On LEDs, CC48–55 V-Pot rings, ASCII LCD SysEx `F0 00 00 66 14/15 12 offset text F7`, channel-pressure meters `(strip<<4)|level` (0–13). LCD has 56 characters per line; each strip has six plus a separator, with dB on line two. Motors are suppressed during touch. Meter initialization uses command20 per strip and command21 horizontal mode. Device-ready SysEx command01 and output reconnection resend full state. Output capture is bounded to 8192 messages. HUI is outside this implementation.

The desktop UI is a React app (`ui/`) running inside a JUCE `WebBrowserComponent` (WebView2).
It talks to the native engine **only** through the same command layer the MCP server uses
(`Session::request`). There is no second code path for UI edits.

```
React UI ──(native function "afm_request")──┐
                                            ├─ Session::request(envelope) ─ Tracktion Engine
MCP server ─(TCP loopback, ControlServer)───┘
             ▲
Native ──(events "afm_state", "afm_state_patch", "afm_transport", "afm_meters", "afm_activity")──▶ React UI
```

## 1. Native functions (registered with `Options::withNativeFunction`)

| Name | Args | Resolves with |
| --- | --- | --- |
| `afm_request` | `[envelope]` — `{id, method, params, expectedRevision?}` (no token) | the response object from `Session::request` (`{id, ok, revision, result | error}`) |
| `afm_dialog` | `[{kind, title?}]` — kind ∈ `open_project`, `save_project_as`, `import_audio`, `import_midi`, `export_midi`, `choose_plugin`, `choose_plugin_folder` | absolute path string, or `null` if cancelled. Uses an async `juce::FileChooser`; resolve the completion only when the chooser closes. MIDI export chooses a new `.mid` filename. |
| `afm_window` | `[{action, jobId?}]` — action ∈ `minimize`, `toggle_maximize`, `close`, `reveal_export` | Window actions return `true`. `reveal_export` looks up a successful export job by ID and reveals its output in the file manager. It returns whether that output exists. |

UI requests omit `expectedRevision` **for UI-originated edits**; the native side must accept
mutations without `expectedRevision` when they come through `afm_request` (the UI is always
looking at the latest pushed state and works optimistically). The MCP/TCP path keeps requiring
`expectedRevision` exactly as today. Every request originating from the UI is tagged
`source: "ui"`, TCP requests `source: "ai"` (used for the activity feed).

## 2. Events pushed native → UI (`emitEventIfBrowserIsVisible`)

| Event | When | Payload |
| --- | --- | --- |
| `afm_state` | Initial page state, project replacement, or recovery when the consumer's stream revision is no longer available. Legacy consumers that never request `session.sync` receive full states on changes. | full Session object (§3), with `syncRevision` and per-entity `version` |
| `afm_state_patch` | After opting in via `session.sync`, on dirty entity changes. UI commands flush immediately; non-UI/native changes coalesce at up to 5 Hz. Clean ticks do not rebuild snapshots or serialize JSON. | revisioned patch (§2.1) |
| `afm_transport` | 30 Hz | `{playing, recording, positionBeats, positionSeconds, bpm, cpu}` (`cpu` = 0..1 engine CPU usage if cheaply available, else omit) |
| `afm_meters` | 30 Hz while playing; once at 0 when playback stops | `{master: [l, r], tracks: {[trackId]: [l, r]}}` — peak linear gain 0..~2 since last emission, from each track's level meter plugin / master level measurer |
| `afm_activity` | after every **mutating** request from either source | `{source: "ui" | "ai", method, ok, error?, revision, at: ms epoch}` |

### 2.1 Incremental synchronization

`session.get {}` remains the complete, uncached engine snapshot for MCP and diagnostics,
including every MIDI clip's complete `notes`. It does not opt a browser into patches.
The UI initializes and resynchronizes with the read-only command
`session.sync {baseRevision?: number}` through the same `Session::request` boundary.
Omit the base (or pass `-1`) to explicitly request a complete cached snapshot.
This read does not alter command revision, undo, or activity history.

```ts
type SyncReply = { kind: "full"; state: Session }
  | { kind: "patch"; state: StatePatch }
  | { kind: "unchanged"; revision: number };
interface StatePatch {
  baseRevision: number;
  revision: number; // always baseRevision + 1
  fields: Partial<Omit<Session, "tracks" | "syncRevision">>;
  tracks: Omit<Track, "clips">[]; // complete metadata, not partial entity merges
  clips: { trackId: string; clip: Clip }[]; // complete changed/new clip
  removedTrackIds: string[];
  removedClipIds: string[];
  trackOrder?: string[]; // present only when ordering/membership changes
  clipOrder: { trackId: string; clipIds: string[] }[]; // changed owners only
}
```

`Session.revision` still means optimistic concurrency for commands. A separate,
process-local `syncRevision` orders the UI stream, including native/plugin changes,
devices, recording, recovery, preset libraries, and asynchronous job completion.
It increases once per materialized change batch; project replacement always emits
a full snapshot and continues the process-local stream counter. Track and clip
`version` values increase when their cached contents change; a clip edit does not
increase its owner's metadata version. Versions are not saved in the project.

The native cache retains the latest patch. A matching base receives that patch;
the current revision receives `unchanged`; any older/unknown base receives `full`.
The browser push cursor is independent of a command reply's cursor. Thus a command
reply and an event can contain the same patch. Ignore duplicates whose revision is
at most the applied `syncRevision`. Apply a newer patch only if its base equals the
applied revision and its revision is exactly base + 1. On a gap, invalid owner/order,
or missing initial state, request one serialized `session.sync {baseRevision:-1}`.
Reject stale full replies by `syncRevision`; continue normal pushes after recovery.
Do not infer stream continuity from command reply revisions.

An initial module-script handshake can precede WebView's page-load completion.
Reset protocol/cursor state when navigation starts, preserve that handshake when
loading finishes, and seed the initial push cursor from its successful full reply
to avoid a duplicate large initial event. Subsequent pulls do not advance the push
cursor. The production-App test asserts five initial edits emit patches, not fulls.

Apply metadata upserts, clip upserts, deletions and explicit orders atomically.
Entity upserts replace all metadata (so removed optional fields disappear).
Unchanged tracks, clips and nested data retain their existing JS object identity;
only edited owners receive new clip arrays. Full recovery snapshots also reconcile
objects by stable ID. Transport position, meter, current BPM and live scene/chain
playback remain separate telemetry and are omitted from cached full states/patches.

Invalidation observes the Edit ValueTree (including undo/redo and recording edits),
UndoManager, native plugin Selectable notifications and both JUCE/Tracktion device managers.
Bounded polling observes job/recovery/audition flags; it does not traverse project
tracks, clips or notes. Track/clip membership and ID indexes are updated on structural
changes. Tempo changes invalidate all affected beat coordinates. Shared-rack changes
invalidate dependent track metadata. Global scene/library data is cached between
changes. A clean `pushState` returns before snapshot building and JSON serialization.

MIDI data remains in each clip cache, and is sent only with that clip's upsert.
This avoids introducing divergent note ownership across piano roll, steps, scenes,
groove operations and copy/paste. Commands already bound an editable clip to 10,000
notes. The arrangement renderer samples at most 128 thumbnail notes per immutable
clip object. The tradeoff is that editing a very dense clip still rebuilds/transmits
that clip's notes; unrelated project notes have no synchronization cost. An editor
subscription protocol can be added separately if dense-clip measurements warrant it.

Project-capacity checks for adding/duplicating tracks, multi-output receivers,
MIDI import, slice pads and bouncing accept up to 512 tracks, so ordinary commands
remain usable in the 200-track target fixture. Per-request batch/input-file limits
(for example 128 tracks in one MIDI file) are unchanged.

`afm_sync_stats []` is a read-only bridge diagnostic native function returning
cumulative `{calls,milliseconds,messages,bytes}`. Time covers `pushState` on the
message thread, including event dispatch; bytes are compact UTF-8 payload bytes,
excluding the JUCE/WebView envelope. The benchmark observes payload bytes and
command-to-event receipt in the actual WebView; it does not claim audio latency or
React paint latency. No diagnostics modify project/undo state.

## 3. Session object (`session.get` result, also `afm_state` payload)

All musical positions are in **quarter-note beats** (`*Beat`, `*Beats`). Seconds only where the
key says `Seconds`.

```ts
interface Session {
  revision: number;
  syncRevision?: number; // present in cached UI full snapshots
  presetLibraryRevision: number; // increments after a library save or metadata update
  projectName: string;            // project folder name
  projectPath: string;            // absolute path to project.aimusic, or empty in scratch
  project: { path: string | null; scratch: boolean; dirty: boolean };
  bpm: number;
  timeSig: { numerator: number; denominator: number };
  timeSignatureMap: { beat: number; bar: number; numerator: number; denominator: number }[];
  markers: { id: string; name: string; color: string; startBeat: number; endBeat: number | null }[];
  meter: { bar: number; beatInBar: number; barStartBeat: number; numerator: number; denominator: number };
  loop: { enabled: boolean; startBeat: number; endBeat: number };
  metronome: boolean;
  metronomeAccent: boolean;
  metronomeTarget: "main" | "cues" | "both"; // default "both"
  cues: Cue[];                    // up to 4 independent headphone cue mixes
  cueListen: string | null;       // runtime-only cue ID monitored on 1/2 (not saved)
  undo: string; redo: string;     // descriptions, "" if none
  canUndo: boolean; canRedo: boolean;
  playing: boolean;
  positionBeats: number; positionSeconds: number;
  lengthBeats: number;            // end of last clip in beats (0 if empty)
  audioDevice: string; sampleRate: number; bufferSize: number;
  aiEndpoint: boolean;            // ControlServer listening
  patterns: { id: string; name: string; color: string; lengthBeats: number; lanes: { trackId: string; noteCount: number }[]; instanceCount: number }[];
  master: { gainDb: number; pan: number; plugins: Plugin[] };
  tracks: Track[];
  jobs: Job[];                    // running / recently finished scan+render jobs (last 10)
}

interface Track {
  id: string;
  version?: number;              // UI metadata cache version
  name: string;
  color: string;                  // "#rrggbb"; persisted on the track (te::Track colour)
  kind: "instrument" | "audio" | "group" | "return" | "instrument_output";
  enabled: boolean;               // Track::isProcessing(false); false disables main + cue processing
  muted: boolean; solo: boolean; armed: boolean;
  gainDb: number;                 // track VolumeAndPan plugin
  pan: number;                    // -1..1
  clips: Clip[];
  plugins: Plugin[];              // insert effects and instruments
  outputId: string;               // group ID or "master"
  instrumentOutput: { trackId: string; busIndex: number; enabled: boolean } | null;
  canFreeze: boolean;             // channel supports freeze
  frozen: { mode: "pre_fader" | "instrument"; sourceClips: number; sourcePlugins: string[]; missingAudio: boolean } | null;
  sends: { id: string; returnId: string; db: number; preFader: boolean; enabled: boolean }[];
}

interface Clip {
  id: string;
  version?: number;              // UI clip cache version
  type: "midi" | "audio";
  name: string;
  color?: string;
  startBeat: number; lengthBeats: number;
  lengthSeconds: number;          // physical duration, used for fades and display
  offsetBeats: number;            // content offset (audio trim)
  muted: boolean;
  notes?: Note[];                 // midi only, startBeat relative to clip start
  midiChannel?: number;           // MIDI clip's channel, 1..16
  patternId?: string;             // read-only cross-track Pattern ID when linked
  patternInstanceId?: string;     // read-only shared placement instance ID across lanes
  file?: string;                  // audio source path, empty for composite clips
  gainDb?: number;                // audio only
  fadeInMs?: number; fadeOutMs?: number;
  fadeInCurve?: FadeCurve; fadeOutCurve?: FadeCurve;
  fadeInEndBeat?: number; fadeOutStartBeat?: number; // absolute handle positions
  fadeInRange?: { startBeat: number; endBeat: number };  // original curve on a sliced clip
  fadeOutRange?: { startBeat: number; endBeat: number };
  fadeInEditable?: false; fadeOutEditable?: false;     // a speed fade instead of a gain fade
  warp?: { version: string; anchorCount: number };  // present on enabled Warp clips
  looped?: boolean;                // MIDI only
  takeStack?: {
    crossfadeMs: number;
    takes: { takeId: number; name: string; file: string; startBeat: number; endBeat: number; missing: boolean }[];
    sections: { takeId: number; startBeat: number; endBeat: number }[];
  };
}

interface Note { pitch: number; startBeat: number; lengthBeats: number; velocity: number; startsBeforeClip?: boolean }

interface Plugin {
  id: string; name: string;
  manufacturer: string;
  type: "instrument" | "effect";
  builtin: boolean;               // Tracktion built-in (4OSC etc.)
  enabled: boolean;
  ready: boolean; error: string;
  hasEditor: boolean;
  presetKey: string;            // stable preset identity, or empty if unsupported
  sidechainChannels: number;     // 0 when unsupported or still loading
  sidechainSourceId: string | null;
  outputBuses: { index: number; name: string; channels: number; enabled: boolean; trackId: string | null }[];
}

interface Job { jobId: string; kind: "scan" | "render" | "stems"; running: boolean; result: any }
```

## 4. Commands (`method` values)

Existing commands keep working unchanged (backward compatibility with `tests/integration.py`).
New/extended ones are marked ★. Every mutating command is a single undo transaction.
Track IDs may be the literal `"master"` where noted.

### Project / transport
- `session.get` {}
- `session.sync` {baseRevision?: number} — read-only UI stream handshake/pull/recovery (§2.1)
### Project hub

The host returns `session.get.project: {path: string | null, scratch: boolean, dirty: boolean}`.
The compatibility fields `projectPath` and `projectName` remain available. `projectPath` is an empty string in the hub.
Session snapshots and incremental state use the same fields.

| Method | Parameters and result |
|---|---|
| `projects.list` | `{scope: "recent" \| "all", query?, tag?, sort?: "recent" \| "modified" \| "name" \| "bpm"} → {projects, folders}`. Query matches names and tags. Pinned cards sort first. The all scope adds projects found under the workspace Projects directory and configured folders. |
| `projects.folders_set` | `{folders: string[]} → string[]` replaces the additional folder list. |
| `projects.pin`, `projects.star`, `projects.tag` | `{path, pinned}`, `{path, starred}`, `{path, tags}` respectively. Returns the saved recent record. |
| `projects.forget` | `{path} → true` removes a recent record. |
| `project.rename` | `{path, name} → {path}` renames a closed project's directory. Paths refer to project manifests. |
| `project.duplicate` | `{path, name?, location?, collectExternal?} → {path}` copies the last saved project to a new folder. |
| `project.trash` | `{path} → {id, path, name, trashedAt}` moves a closed project to workspace trash. |
| `project.restore_trash` | `{id} → {path}` restores to the original location. |
| `projects.trash_list`, `projects.trash_empty` | `{} → entries` and `{} → []`. Empty is an explicit permanent deletion command. |
| `project.reveal` | `{path} → true` reveals the manifest in the file manager. |
| `startup.get`, `startup.set` | Read or write `{action: "hub" \| "last" \| "new"}`. Defaults to hub. An explicit launch path takes precedence. |
| `project.create` | `{template?, name?, location?, bpm?, key?: {root, mode}, timeSig?: {numerator, denominator}, sampleRate?, unsaved?} → Session`. `location` is the absolute parent directory. `project.new` is the legacy alias. |
| `project.open`, `project.close` | `{path, unsaved?} → Session` and `{unsaved?} → Session`. Close returns to scratch. |
| `project.save` | `{} → {path}`. Returns the current project directory. Saving scratch creates and opens a named project. |
| `project.save_as` | `{path, collectExternal?} → {path}`. The input and result are directory paths. Publishes and switches to a new copy, leaving the original saved files intact. |
| `app.quit` | `{unsaved?} → true` confirms a host quit. |
| `templates.list` | `{} → [{id, name, category, builtin}]`. Built-in IDs are blank, arrangement, beat, vocals and mix. |
| `template.save_current`, `template.delete` | `{name, category, includeMedia?} → template` and `{id} → true`. |
| `project.versions` | `{path?} → [{id, kind: "manual" \| "auto", createdAt, bytes}]`. Defaults to the active project. |
| `project.version_open` | `{id, path?, name?, location?, unsaved?} → Session` opens a version as a new project copy. |
| `project.version_restore` | `{id, path?, unsaved?} → Session` restores a saved version in its project and opens it. |
| `project.media_report` | `{} → [{path, name, status: "internal" \| "external" \| "missing", bytes, references}]`. Bytes is null when the file is missing. |
| `project.collect` | `{paths?: string[]} → {changed, media}` collects the selected external references in one undo transaction. Omit paths to collect all available external media. |
| `project.relink`, `project.relink_search` | `{from, to}` and `{folder}` both return `{changed, media}`. Search updates missing references with unambiguous matches. |
| `project.archive_export` | `{path, includeMedia} → {path, files, bytes}`. Path is a new ZIP file. |
| `project.archive_import` | `{zip, location} → {path, files}`. Location is the new project directory. Path in the result is the imported project manifest. |
| `track.monitor` | `{trackId, mode: "in" \| "auto" \| "off"} → {mode}`. Track snapshots expose `monitor` and retain the independent `armed` field. |

Project cards include `path`, `name`, `lastOpenedAt`, `pinned`, `starred`,
`tags`, `status` (ok, failed or missing), `lastOpenResult` (ok, failed or null),
`error`, `recoverable` and `metadata`. Metadata can be null. Its schema
includes `bpm`, `key`, `timeSig`, `sampleRate`, `lengthBeats`,
`lengthSeconds`, `trackCount`, `modifiedAt`, `hostVersion` and `cover`.
Each cover entry is `{colour, clips: [{startSeconds, endSeconds}]}`.
All time stamps for cards, metadata and versions are Unix milliseconds.

A dirty project switch or quit without a decision returns
`{ok: false, error: "unsaved_changes", errorCode: "unsaved_changes", projectName}`.
Retry with a fresh request ID and `unsaved: "save"` or `"discard"`.
Cancel leaves the command unconfirmed. The native window emits
`afm_quit_requested {errorCode, projectName}` when it needs the UI to confirm
a quit. Save As publishes activity events with `method: "project.save_as"`,
`phase: "copying" | "validating" | "complete" | "failed"` and the destination `path`.

See [project hub storage and compatibility](project-hub.md).

- `transport.play` {} · `transport.stop` {} · ★`transport.toggle` {}
- `transport.seek` {seconds} **or** ★{beat}
- ★`transport.loop` {enabled?, startBeat?, endBeat?} — sets edit loop range and transport looping
- ★`transport.metronome` {enabled}
- ★`timesig.set` {numerator 1..32, denominator ∈ 1,2,4,8,16}

### Song structure

- `marker.set` {markerId?, name?, startBeat?, endBeat?, color?} creates a point or range marker. A new marker requires a name and start. An omitted end retains the previous value. Use `null` to convert a range to a point. An edit returns the saved marker with its stable ID.
- `marker.remove` {markerId} removes one marker. `marker.jump` {markerId? | direction: "previous" | "next", edge?: "start" | "end"} positions the playhead and returns the chosen marker. Previous and next refer to marker starts. `marker.loop` {markerId} sets both loop bounds and jumps to the start of the range in one transaction.
- `timesig.set` {numerator, denominator, beat?, fromBeat?} inserts or updates a change at a quarter-note beat. Omit `beat` for the opening meter. Pass `fromBeat` to move an existing change. `timesig.remove` {beat} removes a later change. Denominators are 1, 2, 4, 8 and 16, with numerators 1 to 32.
- The opening meter stays at beat zero. Later changes start a new bar at their given beat. A change can shorten the previous bar. `timeSig` remains the opening meter for existing callers. `meter` describes the playhead's current bar, signature and notated beat, all 1-based except the absolute `barStartBeat`. The fast `afm_transport` event includes it.
- `transport.metronome` {enabled?, accentBars?} sets the supplied fields. The click follows the current meter. Accent uses the stronger click on bar starts.

### Rearrange sections

- Read-only `section.preview` and undoable `section.apply` accept {markerId, operation: "move" | "copy", beforeBeat}. Choose a range marker. The insertion beat refers to the timeline before the edit. Moving after the original range closes its gap before placing it. Copying inserts the new range and shifts following content to the right.
- The response includes `startBeat`, `endBeat`, `bar`, `affectedClips`, `splitClips`, `newClips`, `automationLanes` and `addedMarkers`. Apply also returns the resulting `marker`. Pass the preview response's `revision` as the apply envelope's `expectedRevision` to guard against intervening edits.
- Clips that cross cuts are split with their source offsets, note data, fades and take choices. Copied clips share their source media. Track and master automation, locators, tempo and meter travel with the material. A cut inside a bar can make a short bar, then the next original downbeat re-anchors its meter.
- A range marker that becomes disjoint splits into new editable ranges. The fragment containing its original start keeps the ID. Loop and punch ranges follow when they remain contiguous. Fragmented loop or punch ranges keep their original beat positions. Playback and recording must be stopped and tracks unfrozen. Cuts through legacy curved automation or non-linear tempo ramps require a different boundary.

### Tempo map

- `tempo.set` {bpm, beat?, fromBeat?, transition?, endBpm?} inserts or updates a point. Omit `beat` for the opening tempo. Supply both beats to move a point. BPM is 20–300. A new point defaults to `step`. Editing retains the transition when omitted.
- `tempo.remove` {beat} removes a later point. `tempo.replace` {points: [{beat, bpm, transition?, endBpm?}]} replaces up to 512 points in one transaction. Keep an opening point at beat zero and at least one MIDI tick between points.
- `step` holds a point's BPM until the next point. `linear` changes BPM linearly over the intervening quarter-note beats. Optional `endBpm` sets the speed reached just before switching to the next point's BPM. Pass `null` to follow the next point again. The last point holds its BPM. Legacy curve shapes read as `custom` and remain editable by omitting the transition.
- Read-only `tempo.convert` accepts {beats: number[]} or {seconds: number[]} and returns [{beat, seconds, bpm}] in the input order. Use 1–64 positions.

### Saved playback orders

- `session.get` includes `chains`, an array of {id, name, steps}, where a step is {markerId, repeats}. `chainPlayback` is null outside audition. During audition it contains {chainId, name, occurrence, markerId, positionSeconds, positionBeat, seconds}; it also streams via `afm_transport`. Audition positions use the compiled timeline.
- `chain.save` {chainId?, name, steps} creates or replaces an order in one undoable edit. Supply 1–64 steps referencing range markers, with 1–32 repeats per step and at most 256 occurrences. `chain.remove` {chainId} is undoable. A deleted or point-only marker is reported when planning a saved order.
- Read-only `chain.preview` {chainId} returns {chainId, name, occurrences, endBeat, seconds, clipCount, automationLanes, markerCount}. Occurrences report {markerId, name, step, repeat, sourceStartBeat, sourceEndBeat, startBeat, endBeat, startSeconds, endSeconds}. Step, repeat and occurrence indexes are zero-based.
- `chain.play` {chainId, occurrence?} starts the compiled timeline from one occurrence and `chain.stop` {} ends audition. Global transport stop also stops audition. Audition uses an isolated playback graph and leaves the source cursor and revision intact.
- `chain.flatten` {chainId, path?} writes a separate editable project and returns {path, plan}. Pick an empty folder or omit the path to create one under Projects. The source project remains open. Unfreeze source tracks before flattening.
- `render.start` and `render.stems` accept `chainId` as the complete range, with optional `tailSeconds`. Omit other range selectors. A stem manifest includes the compiled `playbackOrder`.
- `session.get` adds `tempoMap: [{beat, seconds, bpm, transition, endBpm?}]` and `currentBpm`. The existing `bpm` remains the opening tempo. The fast `afm_transport` event's `bpm` follows the playhead. Musical edits follow the beat grid, with source-speed audio and absolute take comp timing. Tempo edits require stopped recording and unfrozen tracks.

### Scene grid and performance

- Read-only `scene.get` returns {scenes, playback}. A scene is {id, name, color, stopEmpty, cells}. A cell is {trackId, loop, clip} and uses the same clip description as the timeline. `session.get` includes `scenes` and `scenePlayback`. `afm_transport` streams `scenePlayback` with {overrides, cells, capture}. Live cells are keyed by clip ID and report {playing, queued, phaseBeat}. Queued state is "play", "stop" or null.
- While stopped, `scene.save` {sceneId?, name, color?, stopEmpty?} returns {sceneId}. `scene.move` {sceneId, index} reorders rows and cells. `scene.remove` {sceneId} removes a row and its cells. These edits can be undone.
- `scene.cell_set` {sceneId, trackId, clipId?, lengthBeats?, name?, loop?} copies a timeline or scene clip, creates empty MIDI with lengthBeats, clears the cell with a null clipId, or changes an existing cell's name and loop mode. A populated cell returns {clipId}. MIDI editing and `clip.audio_set` also accept cell clip IDs while stopped. Ordinary timeline geometry commands require timeline clip IDs.
- `scene.launch` {sceneId, trackId?, quantize?} launches all populated cells in a row or the cell of one track. Empty cells keep their playback source unless stopEmpty is set on a row launch. `scene.stop` {trackId?, quantize?} stops scene clips and leaves overridden tracks silent. Both return {beat, clipCount}. Quantization is "bar" (default), "beat", "half" or "immediate". Beats use quarter notes and align to the current bar. A launch from stopped begins at the current playhead.
- `scene.return` {trackId?} switches one or all tracks to the arranger at the next block. Global transport stop also restores arranger playback. Scene triggers preserve the project revision and undo history.
- `scene.capture_begin` {} starts capture with the timeline loop off and input recording stopped. `scene.capture_end` {} or global stop finalizes it. Capture status is {state, startBeat, lengthBeats, clipCount, error}. `scene.capture_write` {startBeat?} places independent clips on their tracks as one undoable edit and returns {startBeat, clipIds}. Stop playback before writing. The default is the first downbeat at or after the arrangement end. A conflicting placement leaves the pending capture available. `scene.capture_discard` {} discards it. The pending capture lives in the open session until written or discarded.

### Harmony lanes and MIDI parts

- Read-only `harmony.get` returns {chords, keys, qualities, scales}. A chord is {id, startBeat, endBeat, root, quality, inversion, bass, symbol, pitchClasses}. A key change is {beat, root, scale, pitchClasses}. Root and bass are pitch classes 0–11, with C = 0. Bass can be null. Chord intervals use absolute, half-open quarter-note beat ranges. Key changes apply until the next point. The catalog lists {id, suffix, toneCount} for each quality and string IDs for the scales.
- `harmony.replace` {chords?, keys?} replaces either lane. Omit a lane to keep it. Send an empty array to clear it. Supply each chord's {id?, startBeat, endBeat, root, quality, inversion?, bass?} and each key's {beat, root, scale}. Keep existing IDs for chord edits. Chord spans cannot overlap. The result contains both lanes. The edit regenerates linked notes and is one undo transaction. Unfreeze linked tracks before changing chords.
- Read-only `harmony.preview` {startBeat, endBeat, style?, octave?, velocity?, stepBeats?, gate?} returns {startBeat, endBeat, part, notes}. Style is `chords`, `bass` or `arp`. Bass defaults to octave 2 and the other styles default to octave 4. Default velocity is 92, stepBeats 0.5 and gate 0.82. Notes use clip-relative beats. Gaps in the chord lane stay silent.
- `harmony.generate` takes the preview fields plus {trackId, linked?, name?, midiChannel?}. It places a MIDI clip in a vacant interval on the instrument track and returns {clipId, noteCount, linked}. The default is linked on MIDI channel 1. The range must span at least 1/16 of a quarter-note beat and contain notes. Use the revision from the preview to apply the same harmony map.
- `harmony.part_set` {clipId, style?, octave?, velocity?, stepBeats?, gate?} changes a linked clip's settings and returns {clipId, noteCount, linked}. `harmony.detach` {clipId} leaves ordinary editable MIDI. Linked timeline clips report `harmonyPart` in their snapshots. A scene copy retains the notes as independent MIDI.
- `harmony.audition` {trackId, root, quality, inversion?, bass?, octave?, velocity?} plays guide notes through the chosen instrument and returns {pitches}. Instead of a chord, `pitches` (1–12 integer MIDI notes) plays an explicit voicing (the chord assistant voice-leads its ideas), and `{trackId, stop: true}` silences the guide notes and returns `{pitches: []}`. Audition preserves the revision and undo history.
- `harmony.stamp` {clipId, pitch, startBeat, lengthBeats, quality?, inversion?, bass?, velocity?} adds a voicing to an ordinary non-looped MIDI clip. Supply quality to use pitch as the MIDI root. Omit it to use the timeline chord at that position with the octave from pitch. Scene cells require an explicit quality. Returns {clipId, noteCount} for the added notes.

Stop transport before making a harmony edit or auditioning. `session.get` includes `harmony` with both lanes.

### Drum rack and shared patterns

- Insert the built-in sampler with `plugin.builtin` {type:"drum_rack", newTrack:true, name?}. It can also be inserted on an existing track without an instrument. Read-only `drum.rack_get` {trackId} returns {instanceId, pads}. The track snapshot includes this information under `drumRack`.
- `drum.pad_set` {trackId, note, path?, name?, gainDb?, pan?, tune?, choke?, startSeconds?, endSeconds?, muted?, gated?} creates, replaces or edits a pad. New pads require a sample path. Mono and stereo sources up to 30 seconds are copied into the project. Note numbers are 0–127, with up to 32 mapped pads per rack. Tune is in semitones and trim is in source seconds. Choke group 0 is disabled. Groups 1–16 release previous voices when a pad in the group is hit. Gated playback also releases at note-off. Replacing a sample defaults to the new file's full range and preserves other settings.
- `drum.pad_remove` {trackId, note} clears the mapping. Pad edits return the rack description. `drum.pad_audition` {trackId, note, velocity?} sends a transient guide note through the instrument track and preserves the project revision.
- Read-only `drum.pattern_get` {} returns summaries, also available as `session.get.drumPatterns`. Include {patternId} for full lanes. A summary has {id, name, stepCount, stepBeats, swing, lengthBeats, references, seed}. A lane is {note, cycle, stepBeats, stepCount, steps} and a step is {index, velocity?, repeats?, offset?, gate?, probability?}. Each lane uses a unique MIDI note. Replies always include the lane's effective `stepBeats` and derived `stepCount`. Step indices start at zero and use that lane's own grid. A cycle of zero spans the full pattern duration. A positive cycle repeats after that many lane steps.
- `drum.pattern_save` {patternId?, name?, stepCount?, stepBeats?, swing?, lanes?, seed?} creates or updates a pattern. New patterns default to 16 sixteenth-note steps. Pattern stepCount is 1–128, with up to 32 lanes. Pattern and lane stepBeats accept 1, 1/2, 1/3, 1/4, 1/6, 1/8, 1/12 or 1/16 quarter-note beats, covering quarter through sixty-fourth notes and triplets. Each input lane optionally supplies `stepBeats`, which inherits the pattern rate when omitted. Its stepCount is max(1, round(lengthBeats / lane.stepBeats)), with halves rounded up, up to 2048 steps. Lane cycle and indices must fit that count. Swing delays odd lane steps by 0–0.4 of that lane's step duration. Each step has 1–8 hits, an offset from −0.25 to 0.25 of its lane step, and a gate of 0.1–1 of its hit interval. Events stop at the pattern duration. Pass a lane array to replace it as a whole. Read-only `drum.pattern_preview` takes the same fields and returns {pattern, notes}, with clip-relative positions. Supply the preview revision when applying. Legacy lanes without a stepBeats property retain inherited timing, including previously saved pattern rates.
- `drum.pattern_place` {patternId, trackId, startBeat? or sceneId?, linked?, midiChannel?, loop?} places a pattern in an empty timeline range or scene cell. Exactly one destination is required. Scene loop and the shared link default to true. The result contains {clipId, patternId, linked, noteCount}. Linked clips expose `drumPatternId`. Changes update their MIDI in one undo step. Full-length placements resize with the pattern when the new range is available. Trimmed placements retain their window and offset.
- `drum.pattern_save`, `drum.pattern_clone`, `drum.pattern_place` and `drum.pattern_detach` accept edits during playback and reject edits during recording. Saves compile MIDI on the message thread and update linked clips through `replaceMidiNotes` / Tracktion `MidiList`, using the same clip-change notifications as `midi.set_notes`. Tracktion processes its normal asynchronous graph update while transport advances. Consecutive successful saves to one pattern with gaps up to 300 ms share one undo step. Other mutations, undo/redo and project changes end the group. Request IDs and expectedRevision retain their normal semantics. A rejected save preserves the last successful state and history.
- A previously stored legacy pattern rate can be echoed unchanged in a save or preview. Echoing that effective legacy rate on inherited lanes preserves their inheritance. The host checks these echoes against the stored pattern.
- `drum.pattern_clone` {patternId, name?, clipId?} makes an independent pattern, optionally moving a selected linked clip to it. `drum.pattern_detach` {clipId} leaves ordinary MIDI. `drum.pattern_remove` {patternId} removes an unused pattern while stopped. A scene performance written to the arranger uses independent MIDI. Pad editing and audition require stopped transport.

### Cross-track patterns (`pattern.*`)

- Project snapshots expose `session.get.patterns: PatternSummary[]`, where each summary is `{id, name, color, lengthBeats, lanes: {trackId, noteCount}[], instanceCount}`. Linked timeline and scene MIDI clips expose read-only `patternId` and `patternInstanceId` (mutually exclusive with `drumPatternId`).
- Read-only `pattern.get` `{}` returns `PatternSummary[]`; `pattern.get` `{patternId}` returns `{id, name, color, lengthBeats, lanes: {trackId, notes: Note[]}[], instanceCount}` with pattern-relative quarter-note positions.
- Each lane binds one instrument track (`!isMixerTrack && isInstrumentTrack`, including drum-rack and `afm_drum_machine` tracks storing ordinary MIDI notes). Up to 256 patterns per project, up to 128 unique-track lanes per pattern, up to 10,000 notes per lane, and `lengthBeats` in `0.0625..4096` (default `16.0` = 4 bars in 4/4).
- All mutating `pattern.*` commands run in one undo transaction, validate atomically before modifying the project, work during live playback without stopping transport, and reject while `transport.isRecording()`.
- `pattern.save` `{patternId?, name?, color?, lengthBeats?, lanes?}` creates or updates a pattern and returns its full detail. When `lanes` (`{trackId, notes, midiChannel?}[]`) is provided, it replaces the lane set as a whole and synchronizes all existing timeline and scene placements (adding clips for new lanes, updating kept lanes, deleting clips for removed lanes, or rejecting atomically if any target timeline window or scene cell is occupied). Changing `lengthBeats` resizes full-length placements and keeps trimmed timeline placements at their trimmed window.
- `pattern.lane_set` `{patternId, trackId, notes, midiChannel?}` adds or replaces one lane and synchronizes all placements; `pattern.lane_remove` `{patternId, trackId}` removes one lane and deletes its clips across all placements. Deleting a track via `track.delete` removes its lane and clips in the same undo step.
- Editing MIDI notes or channel in place on any linked timeline or scene clip (`midi.set_notes`, `midi.step_set`, `midi.toggle_note`, `midi.channel_set`, `midi.note_chance_set`, `midi.quantize`, `midi.restore_timing`, `midi.scale_quantize`, `midi.humanize`, `midi.legato`, `midi.velocity`, `midi.strum`, `groove.midi_apply`, `harmony.stamp`) directly updates that lane in the Pattern and refreshes every other timeline and scene placement in one undo transaction.
- `pattern.place` `{patternId, startBeat | sceneId, loop?}` creates one linked MIDI clip per lane sharing a new `instanceId` and returns `{patternId, instanceId, startBeat? | sceneId?, lengthBeats, clipIds}`.
- `pattern.move_instance` `{instanceId, startBeat}`, `pattern.duplicate_instance` `{instanceId, startBeat}`, `pattern.trim_instance` `{instanceId, startBeat?, endBeat?}` (retaining source `offsetBeats` within `[0, pattern.lengthBeats]`), and `pattern.remove_instance` `{instanceId}` operate on the entire instance group. Calling `clip.move`, `clip.duplicate`, `clip.resize`, or `clip.delete` on any member clip operates synchronously on the whole `patternInstanceId` group on their assigned lane tracks; `clip.split` and `clip.merge` reject linked clips until detached.
- `pattern.make_unique` `{instanceId, name?}` clones the pattern and relinks only that placement (`{patternId, instanceId, clipIds, pattern}`). `pattern.detach` `{instanceId}` strips `patternId` and `patternInstanceId` so the clips become ordinary independent MIDI clips (`{instanceId, clipIds}`). `pattern.remove` `{patternId}` deletes an unplaced pattern.
- `pattern.from_clips` `{clipIds, name?, color?}` synthesizes a new Pattern from 1–128 ordinary non-looped timeline MIDI clips on instrument tracks and replaces them in-place with one linked placement (`{patternId, instanceId, startBeat, lengthBeats, clipIds, pattern}`).

### Tracks
- `track.add` {name, ★kind?: "instrument"|"audio", ★index?, ★color?} → {trackId}. `kind:"instrument"` also inserts the built-in 4OSC synth unless `instrument:false`.
- ★`track.delete` {trackId}
- ★`track.rename` {trackId, name}
- ★`track.color` {trackId, color "#rrggbb"}
- `track.color_batch {tracks: [{trackId, color}]}` — validate all track IDs and colors before applying them in one undo step. Returns `{changed}`.
- ★`track.move` {trackId, index}
- `track.gain` {trackId | "master", db -100..12}
- ★`track.pan` {trackId | "master", pan -1..1}
- ★`track.enable` {trackId, enabled: boolean} → {trackId, enabled} — enables or disables track processing (rejects VCA tracks and recording).
- `track.mute` / `track.solo` {trackId, enabled}
- `track.arm` {trackId, enabled} arms the assigned input for recording.

### Mixer routing

- `track.add` accepts `kind: "group"` for a summing channel or `kind: "return"` for a send receiver. Both start at unity and accept insert effects. Source and group tracks can route to a group or to the master. Return tracks feed the master.
- `routing.output_set` {trackIds: string[], outputId: "master" | groupId} sets one or more main outputs in a single edit. IDs survive track reordering and project reopen.
- `routing.send_set` {trackId, returnId, db?, preFader?, enabled?} → {sendId}. Creates or updates one send per destination. New sends start enabled at −18 dB, after track gain and pan. `preFader: true` taps after inserts and before gain and pan. `db` accepts −100..+6.
- `routing.send_remove` {trackId, returnId} removes the send with its automation. Both can be restored by undo. Feedback cycles are rejected. Routing topology changes require recording to be stopped.
- Tracks include `outputId` and `sends: {id, returnId, db, preFader, enabled}[]`. `automation.params` returns `send:<sendId>` for each send gain. Send gains use the same normalized scale as the volume fader.
- Deleting a group reconnects its sources to the group's downstream output. Deleting a return removes the associated sends. Source/group solo preserves their returns, and mute on a source suppresses both dry and sent audio.
- `routing.sidechain_set` {instanceId, sourceTrackId: string | null} → {instanceId, sourceTrackId}. Connects a track's post-fader output to the detector of a track, group, return, or master insert. Pass `null` to disconnect. Each insert accepts one source. A built-in compressor switches detector mode with the connection. A VST3 with stereo main input/output uses its first enabled mono or stereo auxiliary input. Select external detection within the VST3 when required by its controls.
- Sidechain dependencies take part in the same cycle checks as outputs and sends. Deleting the source disconnects its receivers. Undo restores the source and its connections in one transaction. The route follows stable IDs on reorder, duplication and reopen. Ordinary material tracks still feed their sidechain connections when muted or excluded by solo. The main mix and both stem modes process the detector independently of its contribution to the output.
- `routing.instrument_outputs_set` {instanceId, busIndices: number[]} → {instanceId, outputBuses}. Selects additional mono or stereo output buses reported by a VST3 instrument. Index 0 always belongs to the source track. Enabled buses share the original VST3 instance and appear on dedicated mixer channels. Passing an empty array disables their input while retaining channel settings. A source or plugin removal disconnects these channels. Duplicating the source makes an independent instrument with no extra channels initially. Both stem modes can include the active output channels.

### Clips
- `midi.add` {trackId, name, startBeat, lengthBeats, notes, midiChannel?} → {clipId}
- `midi.channel_set` {clipId, midiChannel} selects the clip's MIDI channel from 1 to 16, independently of its notes.
- ★`clip.move` {clipId, startBeat, trackId?} — moves (optionally to another track); keeps length
- ★`clip.resize` {clipId, startBeat, lengthBeats} — trims either edge. For audio clips adjust offset when the start edge moves so content stays put.
- ★`clip.delete` {clipIds: string[]}
- ★`clip.duplicate` {clipId, startBeat?, trackId?} → {clipId}; default startBeat = end of source
- ★`clip.split` {clipId, beat} → {clipIds: [left, right]}. Splits inside a gain fade preserve the original curve across both pieces.
- ★`clip.rename` {clipId, name}
- ★`clip.mute` {clipId, enabled}
- `clip.gain_envelope_set {clipId, points: [{beatInClip, gainDb}]}` returns true. Use at most 10000 unique beat positions within the audio clip and gains from -120 to +48 dB. The host sorts the points and interpolates linearly in dB between them, holding the first and last gains outside their points. `points: []` clears the envelope. Audio clip snapshots include optional `gainEnvelope` of the same shape. Clip moves and copies carry these clip-relative points. Splits interpolate and add an edge point to both pieces. Clip gain and envelope gain multiply before the fades in playback and rendering.
- `clip.audio_set` {clipId, gainDb?, fadeInMs?, fadeOutMs?, fadeInEndBeat?, fadeOutStartBeat?, fadeInCurve?, fadeOutCurve?} updates clip gain and fades in one transaction. `FadeCurve` is `linear`, `equal_power`, `smooth` or `slow`. Choose a millisecond duration or an absolute timeline handle beat for each edge. Pass 0 milliseconds to clear that edge's fade.
- `clip.crossfade_preview` {leftClipId, rightClipId, lengthMs?, curve?} previews two adjoining or overlapping audio clips on one arrangement track. The default uses the existing overlap or tries 20 ms at a cut. `curve` is `equal_power` by default or `linear` for equal gain. The plan reports the sorted IDs, `startBeat`, `endBeat`, `startSeconds`, `endSeconds`, `lengthMs`, `requestedMs`, `curve` and `clamped`. Request `lengthMs: 0` to preview collapsing the overlap at its midpoint.
- `clip.crossfade` uses the same parameters as the preview. Apply against the preview's `expectedRevision` to update both edges and gain fades in one undo step. The two source positions remain aligned in the timeline. A preview can cap extension to the available source audio and adjacent fades or clips.
- ★`midi.set_notes` {clipId, notes: Note[]} — replaces all notes in one transaction (UI commits a whole drag gesture this way). Validate like `midi.add`; notes may not start before 0; clamp nothing silently — reject invalid.
- `midi.step_set` {clipId, pitch, startBeat, enabled, lengthBeats?, velocity?} — sets a MIDI step in a non-looped clip. Start is relative to the visible clip. Supply a duration when enabling. A matching note keeps its length and changes velocity only if provided. Disabling removes matching note onsets. Other notes, including the trimmed source range, are preserved.
- `midi.toggle_note` (existing)
- ★`midi.quantize` {clipId, grid: beats e.g. 0.25, strength?: 0..1 default 1, lengths?: bool}
- `audio.import` {trackId, path, startSeconds | ★startBeat}
- ★`audio.peaks` {clipId, points: 16..4096} → `{channels: n, peaks: number[]}` read-only. Peaks are interleaved min/max pairs covering the visible clip. Warped clip bins follow target beats. For an individual audio clip, `view: "source"` returns equal-duration bins in source seconds and accepts optional `startSeconds` and `endSeconds` bounds.
- `audio.transients` {clipId, sensitivity?: 0..1, minimumGapMs?: 12..500, startSeconds?, endSeconds?} analyzes the visible source asynchronously. Poll with the same parameters and new request IDs until `status: "ready"`. `queued` or `analyzing` indicates pending work. The result includes `sourceVersion` and the analyzed range. Ready results include `markers` with `sourceSeconds`, current timeline `beat`, `strength` and `editable`. The source range may cover up to 600 seconds and results are capped at 512 markers.
- `audio.transient_preview` {clipId, sourceVersion?, sourceSeconds: number[], mode: "slice" | "quantize" | "pads" | "groove", grid?, strength?, firstNote?, muteSource?, grooveId?, timing?, capture?, phase?} plans edits to selected source times. For `quantize`, provide grid spacing in quarter-note beats and optional `strength` from 0 to 1. Existing Warp anchors and clip boundaries stay fixed. Plans include `sourceVersion`, `canApply` and `positions` with original and final timeline beats and a status for each point. Quantize plans include the proposed anchors. Slice plans include `sliceCount`.
- For `pads`, choose 1–31 cut points in a mono or stereo clip. `firstNote` defaults to 36 and `muteSource` defaults to true. The plan adds `sampleRate` and `pads` with the consecutive MIDI `note`, absolute `startBeat` and `endBeat`, and 48 kHz WAV frame count for each slice.
- `audio.transient_apply` uses the preview parameters, the returned `sourceVersion` and the preview's `expectedRevision`. A timeline slice result includes `clipIds` in timeline order. Quantizing creates or extends the pitch-preserving Warp map. Pads mode requires stopped playback and returns the plan and a `jobId` without changing the revision. Each mode commits in one undo transaction.
- In `groove` mode, pass `grooveId` and the optional timing, capture and phase settings below. The plan reports moved or protected onsets and the resulting Warp anchors. The selected internal anchors may move while unselected existing anchors and visible edges stay fixed.

### Timeline range edits

All seven commands return true, reject during recording and use one undo
transaction per successful edit. The range object is
`{startBeat, endBeat, trackIds?}`, with a positive half-open interval
`[startBeat, endBeat)`. Omit `trackIds`, use `"*"`, or pass `[]` to select all
arrangement tracks. Otherwise use a unique array of track IDs. Track order
follows the session and preserves gaps between selected tracks.

| Method | Parameters | Effect |
| --- | --- | --- |
| `range.delete` | `{range, close?}` | Removes content in the interval. With `close: true`, shifts subsequent content left by the interval length. |
| `range.cut` | `{range}` | Copies the interval to the clipboard and removes the selected content. |
| `range.copy` | `{range}` | Copies the interval and its relative clip, lane and track positions. Undo and redo restore the corresponding clipboard contents. |
| `range.paste` | `{atBeat, trackId?, insert?}` | Places copied clips at the destination and replaces the corresponding automation interval. Omit `trackId` to use the original track IDs. A supplied ID anchors the first copied track. With `insert: true`, opens an interval of the copied length before placing the contents. |
| `range.insert_silence` | `{range}` | Opens an interval at `startBeat` and shifts the remainder right by the interval length. |
| `range.split` | `{range}` | Splits audio and MIDI clips at interior edges of the interval. |
| `range.duplicate` | `{range}` | Places a copy immediately at `endBeat` using the same tracks. |

Clipboard contents belong to the open project. Paste rejects if a source track
used for default mapping has been deleted, if the relative destination tracks
do not exist, or if a destination lacks the source automation target ID.
Clip copies have new IDs. Ordinary paste and duplicate may overlap existing
clips. Grouped clips and linked pattern instances must be ungrouped or detached
before a range edit can affect them. Audio splits use the normal clip split path
to preserve source offsets, Warp and gain fade anchors. Fixed-speed audio keeps
its sample duration when relocated. A clipboard excerpt keeps its original
audio source window across tempo edits.

A MIDI note intersected by an edge ends at the edge and its continuation begins
at the edge of the right piece with the same pitch and velocity. A piece removed
by the operation drops the corresponding fragment. This follows Cubase's
[Split MIDI Events](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/preferences/preferences_editing_midi_r.html)
setting when enabled. Looped MIDI clips keep the source phrase and clip the
events at the new visible edges.

Automation on the selected tracks follows the same delete, copy and shift
intervals. Boundary points preserve the one-sided values and curved subsegments.
A gap holds the automation value at its beginning. Coincident points represent
a jump and are evaluated in order, with the right-hand value at the jump.
Marker, chord, tempo, meter and other global timeline positions stay fixed.


### Project groove templates

- `groove.get` {grooveId?} lists the project templates or describes one. Summaries also appear in `session.get.grooves`. Details include the base `grid` in quarter-note beats, `stepCount`, and sparse `cells` with a zero-based `index`, timing `offset` in beats and optional reference `velocity`.
- `groove.capture_preview` {clipId, name, grid, stepCount?, noteIndices?, audio?: {sourceVersion, hits: [{sourceSeconds, strength?}]}} captures visible MIDI onsets or audio hits. Omit MIDI indices for all visible note onsets. Audio requires hits from a matching source version and accepts relative strengths from 0 to 1. The cycle begins at the clip start and repeats for `stepCount * grid` beats. The default cycle is the visible length rounded to the nearest grid step, limited to 256 steps. Each populated cell uses its strongest measured reference.
- `groove.capture` uses the same parameters and preview revision to save the template. `groove.rename` {grooveId, name} and `groove.remove` {grooveId} update the library. Up to 64 named templates are stored in the edit, independent of the source clips and committed results.
- `groove.midi_preview` {grooveId, targets: [{clipId, noteIndices?}], timing?, velocity?, capture?, phase?} previews up to 32 clips and 10000 notes. `noteIndices` use the session clip's visible note order. `timing` defaults to 1, `velocity` to 0 and `capture` to 1. Each is between 0 and 1. Capture sets the eligible distance to the nearest straight grid as a fraction of half a step. `phase` is `clip` or `bar`, starting the cycle at the clip or containing bar start. Accents add the reference velocity's deviation from the template mean to the existing note velocity. Empty slots leave notes alone.
- `groove.midi_apply` commits the same plan against the preview revision in one undo step. Timing that would cross a visible edge or collide with a same-pitch note stays put. Notes keep their original lengths, metadata and source trim, and MIDI controller events stay at their positions.

### Audio Warp

- Read-only `warp.get` {clipId} returns {clipId, enabled, available, reason, sourceDuration, sourceStart, sourceEnd, startBeat, lengthBeats, offsetBeats, anchors}. Source bounds and duration are in seconds. Each anchor has {sourceSeconds, targetBeat}. The anchor's project beat is `startBeat - offsetBeats + targetBeat`.
- `warp.enable` {clipId, sourceBpm?} initializes the two file boundary anchors. With no source BPM, it infers the rate from the current clip length. `warp.set` {clipId, anchors} replaces the map in one undoable edit. Use 2–4098 anchors with increasing source time and target beats. Include the fixed {sourceSeconds: 0, targetBeat: 0} and the end of the original file. Segment rates are 10–600 BPM. The visible source window is retained when anchor positions change.
- `warp.disable` {clipId} restores source-speed playback of the current source window. The three edits return the same shape as `warp.get`. Warp clip trims and positions follow the project beat grid.

### Sample editor

`sample.*` works on individual mono or stereo waveform clips. `sample.get` returns
`{clipId, sampleEdits, sourcePath, renderPath, sourceSampleRate, sourceLength, renderLength, renderStatus, jobId?, renderError?}`.
Arrangement clip snapshots expose the list as `sampleEdits` and the remaining audio metadata as `sampleEditor` (without `clipId`).
Each step is `{id, op, start, end, params, enabled, pasteSourcePath?, deviceName?, result?}`. All intervals are half-open and measured in integer frames.
Stored step ranges always refer to the **original source**. Edit and preview requests default to
`space:"original"`; use `space:"render"` to select frames from the committed render. Waveform,
measure, audition, zero crossing, export and new-clip intervals always refer to the current render.

| Command | Parameters and behavior |
| --- | --- |
| `sample.get` | `{clipId}` reads the committed list and paths. Status is `ready`, `rendering`, `missing` or `error`. |
| `sample.plugin_targets` | `{}` returns `{builtins,plugins}`. Built-in rows are `{builtin,name}`. Catalog rows are `{pluginId,name,manufacturer,format,isolation:"worker"}`. The catalog includes scanned, unblocked VST2/VST3 audio effects. |
| `sample.device_sources` | `{clipId}` lists track effects available for offline capture as `[{trackId,trackName,pluginId,name,kind,bypassed}]`. The clip's track appears first, followed by the other tracks and the master channel (`trackId:"master"`). Here `pluginId` is an **instance ID** and `kind` is `"builtin"`, `"vst2"`, or `"vst3"`. Instruments, MIDI processors, unsupported devices and unavailable external instances are excluded. |
| `sample.peaks` | `{clipId,startSample,endSample,width,channel?}`. Width 1?65536, channel 0 or 1. Returns `{mode,values,width,startSample,endSample,sampleRate,channels,valueChannels}`. In `peaks` mode `values` contains exact min/max pairs over the requested channel or both. In `samples` mode it contains the actual samples, interleaved if both channels are requested. Effective width is capped to the frame count. |
| `sample.edit` | `{clipId,op,start,end,params,space?,scope?}`. Appends a step. With `scope:"all"`, the named clip determines the original range and the same step is appended to all arrangement clips sharing its original path. The default affects only the named clip. |
| `sample.update` | `{clipId,id,params?,enabled?}`. Patches operation parameters and/or bypasses a step. |
| `sample.remove` | `{clipId,id}`. Removes the named step. |
| `sample.clear` | `{clipId}`. Clears the list and restores the original source. |
| `sample.preview` | `{clipId,op,start,end,params,space?}`. Plays the candidate result with its audible tail and up to 0.5 seconds of context on either side. Returns `{clipId,playing,frames,result?}` or a job. |
| `sample.preview_stop` | `{}`. Stops sample preview or audition and cancels pending sample previews. |
| `sample.audition` | `{clipId,start,end,loop?}`. Plays the current render over the requested interval. Returns `{clipId,playing,frames,loop}`. |
| `sample.zero_crossing` | `{clipId,sample,direction}`, where direction is `backward`, `forward`, or `nearest`. Returns `{found,sample}`. An unavailable crossing has `sample:null`. Uses the sum of the channels and breaks ties toward the earlier frame. |
| `sample.measure` | `{clipId,start,end}` returns `{peak,peakDb,truePeakDb,rms,rmsDb,integratedLufs,dcOffset}`. Peak and RMS are linear amplitudes, and DC is a per-channel array. LUFS uses the existing gated meter and returns ?120 below its reporting floor. |
| `sample.to_clip` | `{clipId,start,end,trackId?,beat?}` creates a new clip containing the current selection and returns `{clipId,trackId}`. Default placement is the selection's position on the source track. |
| `sample.export` | `{clipId,start,end,path,format?,sampleRate?,bitDepth?,quality?,bitrateKbps?,dither?,loudness?}`. Accepts an absolute or project-relative path, creates parent directories, and writes a new file. On collisions it tries `name (2).ext`, `name (3).ext`, and so on. The result's `path` is the actual absolute output path. Uses the export formats and encoder options supported by `render.start`, with WAV as the default. |

For `space:"render"`, the host reverses the enabled length changes and checks that the
integer original boundaries map forward to the exact requested bounds. At a collapsed
deletion or crop seam, a range start (or insertion point) uses the later original
boundary and a range end uses the earlier one. An inserted span can lie strictly inside
the selection. A start can touch its right edge and an end can touch its left edge.
Bounds inside newly inserted material or at a frame that stretch cannot represent fail
with `error:"range_unmappable",errorCode:"range_unmappable"`. A selection can cross a stretch
boundary when both endpoints map exactly.

Gain uses `{db}`. Normalize defaults to peak dBFS with `{mode?:"peak",targetDb}`.
`{mode:"lufs",targetLufs,truePeakDb?}` uses the gated, integrated loudness of the processed
audio inside the selection. It applies one gain to every channel. A supplied true-peak limit
reduces the gain when needed. The step result is
`{kind:"lufs",measuredLufs,measuredTruePeakDb,appliedGainDb,truePeakLimited}`. The selection must
contain at least 400 ms of audio above the loudness gate. The target range is −70 to 0 LUFS and the
optional limit range is −120 to 0 dBTP. `sample.update` accepts `truePeakDb:null` to remove that limit.

Fade uses `{curve?}` with
`linear`, `equal_power`, `exponential` (same shape as the clip's `slow` fade), or `smooth`.
`silence`, `reverse`, `invert`, `dc_remove`, `delete` and `crop` use empty parameters.
`insert_silence` uses `{samples}`. `paste` uses `{sourceClipId,sourceStart,sourceEnd,sourceSpace?,mode?}`.
The default `sourceSpace:"original"` reads the source clip's original file. With `sourceSpace:"render"`,
the bounds select exact PCM in its committed render, including inserted and stretched audio.
The host freezes that PCM as a content-addressed float WAV under `media/sample-paste/`.
The stored step keeps `sourceSpace:"render"` and zero-based offsets into that file, available as
`pasteSourcePath`. Subsequent edits to the clipboard clip leave the snapshot intact. Collect and
media-inclusive archive include it. To switch the source space of an existing step, supply a
`sourceClipId` and the new source bounds. The default mode is `insert`; `overwrite` replaces up to
the end of the destination and extends it if needed.
For paste and silence insertion, use `start == end` at the insertion point.
`pitch_shift` uses `{semitones?,cents?}`; `time_stretch` uses `{ratio}` between 0.25 and 4.
Use `start:0,end:sourceLength` for a whole-source edit.

`plugin` uses `{pluginId,state,tailSeconds?}` for a catalog effect or `{builtin,state,tailSeconds?}`
for a device from `sample.plugin_targets`. `state` is standard base64 (up to 1,048,576 characters).
An empty string uses the default effect state. For built-ins, encode UTF-8 JSON with
`{properties?,parameters?}`. `properties` uses the `plugin.state` property names and
`parameters` maps automatable parameter IDs to normalized 0–1 values. The Gain device also accepts
`{gainDb}`. VST3 accepts the host's native state bytes or a `.vstpreset`; VST2 accepts FXP/FXB or a
native state chunk. A state copied from a project XML attribute must be decoded from JUCE's
length-prefixed encoding before re-encoding it as standard base64.

For `sample.edit` and `sample.preview`, `{fromDevice:{trackId,pluginId},tailSeconds?}` captures
one live instance from `sample.device_sources`. A bypassed source is processed with its current
settings. Capture takes place when the request is accepted. An isolated instance supplies a fresh
snapshot from its child process. The saved step has `deviceName` and canonical `pluginId` (catalog ID)
or `builtin` plus base64 `state`. External captures use the native state chunk and can include
`deviceParameters` (normalized values by native parameter ID) and `deviceMix` (linear `dry` and
`wet` gains). This preserves live settings even if some host parameter changes are still pending
in the plugin. The saved data is independent of the live instance, including after it is removed.
Updating the tail or bypass preserves the snapshot. Supplying a replacement `state` to
`sample.update` clears the captured display name, native parameter overrides and wet/dry mix.

An audio effect runs in a disposable headless worker. It uses mono or stereo main buses, no MIDI and
a 120 BPM playhead. Its reported processing latency is compensated. The optional `tailSeconds` (0–60)
overrides the reported tail. The processed selection replaces the selected samples. The tail mixes
into the following samples and is truncated at the end of the file. A selection ending at the last
frame extends the file by its tail. The step result is
`{kind:"plugin",tailSeconds,tailFrames,latencyFrames,isolation:"worker"}`.
An enabled LUFS or plugin step whose original interval was removed by an earlier step is skipped and
returns `{kind,skipped:true}`. During failure, crash, cancellation or timeout, the job keeps the
previous clip render and committed list. `sample.preview` processes the effect on the same worker path.

Stack mutations return the current `sample.get` shape with `updatedClipIds`, or
`{clipId,jobId,renderStatus:"rendering"}`. Poll `jobs.get` for `progress` and the completed
`result`, which adds `ok` and reports an error if publication failed. The previous render
remains active until publication. `jobs.cancel` cancels a pending sample job. Each successful
stack mutation or new clip is one undo step. Preview, audition and read commands leave the
project revision and undo history unchanged. See [sample editor behavior](sample-editor.md).

### Audio takes

- `takes.get` {clipId} returns the take stack with absolute beat ranges. Each take has a local numeric ID. A partial take can start after the visible clip starts or end before it ends. `audio.peaks` accepts an optional `takeId` for one aligned lane and returns zero outside that take's coverage. Omitting it previews the active comp.
- `takes.import` {clipId, path, name?, offsetSeconds?} copies audio into project assets and adds it as an alternative. When the existing clip is a plain waveform, this returns a new composite `clipId` and `takeId`. Existing trim, gain and fades are retained. The source offset refers to the imported file.
- `takes.choose` {clipId, takeId, startBeat?, endBeat?} changes the selection and returns the new stack. Provide both absolute bounds to choose a range. Omitting both bounds selects the available part of that take and preserves the rest of the comp.
- `takes.rename` {clipId, takeId, name} changes the lane label. `takes.crossfade_set` {clipId, milliseconds} chooses 0–100 ms for take transitions. The actual overlap fits the source material at each seam.
- `takes.audition` {clipId, takeId, startBeat?, endBeat?} plays the original audio through the current device with the project transport stopped. `takes.audition_stop` {} stops it. These operations leave project revision and undo unchanged. The snapshot's `takePreview` identifies the active preview or is null.

### MIDI takes

- A MIDI clip with cycle or punch takes includes `midiTakeStack` with `{clipId, takes, sections, editable}`. Take rows contain `{takeId, kind, lap, name, startBeat, endBeat, complete}`. `kind` is `cycle`, `original` or `punch`. IDs are local to the clip. Lap numbers can skip empty passes and are zero for original and punch takes. Punch rows show only the available part. `sections` identifies the chosen absolute beat ranges. `editable` is false when clip looping is enabled.
- Read-only `midi_takes.get` {clipId} adds `notes` to each take row. Note starts are relative to the visible clip. The result clip keeps its own editable MIDI sequence and the takes stay available when the clip is split or copied.
- `midi_takes.choose` {clipId, takeId, startBeat?, endBeat?} chooses a range in one undoable edit. Supply both absolute beat bounds or omit both to choose the available part of the take. Outside material and source takes are retained. `midi_takes.rename` {clipId, takeId, name} changes one lane label.
- `midi_takes.audition` takes the same range parameters. With the transport stopped, it plays the source through the original track and returns `{clipId, takeId}`. `midi_takes.audition_stop` {} stops audition and restores the cursor and loop state. Audition preserves the project revision and undo history. `session.get.midiTakePreview` is the active preview or null.

### MIDI input recall

- Read-only `midi.recall_preview {trackId, performanceId?, anchorBeat?}` lists up to 12 recent performances on the track and prepares one placement. Choose an ID from `performances` or omit it for the latest. An empty history has no `previewId`. `anchorBeat` overrides the cursor only for stopped input. Playback input keeps its performed beat positions and loop passes. Each proposed clip contains its MIDI channel, absolute beat range, overlaps, and a per-pass count and preview of notes and controls.
- `midi.recall_apply {previewId}` writes the reviewed placement in one undo step and returns `{clipIds, trackId, mode}`. Pass the preview's exact revision. The preview can expire and can be applied once. New input can be previewed independently of an existing plan. Existing material is preserved. Multiple loop passes use the editable MIDI take stack.
- History retains up to three minutes of monitored input and 32,768 recent channel messages across tracks. It resets when opening or creating a project. Recording and arrangement playback do not feed the history. Ordinary notes and controls are retained. An open note gets an ending at preview time and the preview reports `closedNotes`. `droppedEvents` reports recent input overload.

### Track versions

- Read-only `track_versions.get {trackId, versionId?}` lists versions, the active and selected IDs, and the selected version's clip placements. Existing audio and instrument tracks begin with the `original` version. Versions created together list `related` track/version pairs and each track's source version when it is still available.
- `track_versions.create {trackIds, name, source: "copy"|"empty"}` creates and activates an alternative across the requested tracks. `track_versions.activate {targets: [{trackId, versionId}]}` switches the requested set in one edit. `track_versions.rename {targets, name}` and `track_versions.delete {targets}` manage names and versions. Deleting the active version switches to a remaining one. Each track keeps at least one version.
- `track_versions.copy_clips {trackId, versionId, clipIds}` copies selected inactive clips to the current version on that track at their previewed positions. Copies receive fresh IDs. Ordinary clip commands operate on the active arrangement. Track versions share track settings, plugins, track automation, routes and scene slots.
- Use the preview revision for mutations. A batch uses one undo step. Recording guards version edits, and frozen tracks must be unfrozen to change arrangement contents. Inactive beat-based clips resolve against the current tempo map. Audio takes preserve absolute time as in the active arrangement.

### Track macros

- Read-only `macro.get {trackId}` lists the track's macros, their current and stored values, automation targets, mappings and variation IDs. All positions and endpoints use normalized values from 0 to 1. `plugin.parameters` includes `macroId` when a device parameter is mapped.
- `macro.configure {trackId, macroId?, name?, value?, mappings?}` creates a macro when given a name and no ID. Supplying mappings replaces its assignments. Each entry is `{instanceId, parameterId, from, to, curve?}` with `linear`, `ease_in` or `ease_out`. Both endpoints may be supplied in reverse order. A target can belong to one macro. Use up to 16 macros per track and 32 mappings per macro.
- `macro.set {trackId, macroId, value}` changes the knob's stored position. `automation.set` with the returned `automationParam` writes its timeline curve. Automation playback and export use the same mapping. `macro.remove {trackId, macroId}` removes the knob and restores independent parameter automation or keeps the last audible manual value.
- `macro.capture_variation {trackId, name, variationId?}` saves stored positions. `macro.recall_variation {trackId, variationId}` restores them as one undoable edit. `macro.delete_variation {trackId, variationId}` deletes a snapshot. Use the read revision for mutations. Editing mappings requires a stopped transport.
- Track presets saved with macros include positions, mappings and variations. Loading rebinds the targets to the new device instances. Track automation stays with the project.

### Parallel racks

- In `session.get`, a rack occupies one position in the track's `plugins` array and includes `branches`. Each branch exposes `id`, `name`, `gainDb`, `pan`, `muted`, `solo`, `gainParam`, `panParam` and its ordered `devices`. The device IDs work with the existing editor, parameters, presets and macro commands.
- `rack.create {trackId, kind, name?, index?, instanceIds?}` creates an `effect` or `instrument` rack. It returns `{rackId, branchId}`. Supply consecutive main-chain device IDs in order to move them into the first branch in one undo step. Otherwise an effect rack starts with a unity dry branch and an instrument rack starts with an empty branch.
- `rack.rename {rackId, name}` changes the label. `rack.remove {rackId}` removes the entire rack. `rack.branch_add {rackId, name?, muted?}` returns a new `branchId`. An added effect branch starts muted by default. `rack.branch_remove {rackId, branchId}` deletes the branch and its devices. Keep at least one branch per rack.
- `rack.branch_set {rackId, branchId, name?, gainDb?, pan?, muted?, solo?}` sets gain in −100..+6 dB and pan in −1..+1. Solo auditions the selected branches, including branches whose saved mute is on. Use `automation.set` with the branch gain or pan target to write a curve. Manual gain and pan edits are available when their lanes are empty.
- `rack.device_move {rackId, branchId, instanceId, index?}` moves a device from the same track's main chain or another branch of the same rack. `plugin.load` and `plugin.builtin` also accept `{rackId, branchId}` as the destination. Indices are zero-based. Use `plugin.move` to reorder an existing branch device.
- Each rack supports up to 8 branches, 16 devices per branch and 32 devices total. An effect branch receives stereo audio. An instrument branch can have one instrument at its start and effects after it. Branches use main buses, with mono instrument output fed to both channels. Stop playback to change wiring. Branch mixing works during ordinary playback.
- Instrument racks include per-branch `zone` settings and a `selector {position, param, automated}` in `session.get`. `rack.zones_set {rackId, zones: [{branchId, zone}]}` replaces the full zone settings of the listed branches as one edit. Each zone can supply `keys`, `velocity`, `selector` as `{low, high, fadeIn?, fadeOut?}` and `transpose` in semitones from −48 to +48. Unspecified ranges pass the full input. Velocity begins at 1, the other ranges at 0. All end at 127. Fades attenuate note-on velocity from zero at the relevant boundary to full weight inside the range.
- `rack.selector_set {rackId, position}` sets the stored chain position from 0 to 127. Use `automation.set` with `selector.param` and normalized values to control it on the timeline. Manual selector changes are available when its lane has no points. Older racks initialise their zone graph at the first zone or selector edit while stopped. Subsequent zone and selector edits can run during ordinary playback. Held notes keep their original branch and transposition for note-off.
- Read-only `rack.preview_note {rackId, pitch, velocity, position?}` applies the current MIDI zones to one note without triggering it. It reports the resulting pitch and velocity, admission, and whether the branch mix and instrument switches permit output. With no position supplied it uses the effective selector.
- Rack presets include branch structure and static settings. Presets with MIDI zones use schema version 3. Schema versions 1 and 2 remain readable. Song automation and arrangement material remain in the project.

### Named MIDI articulations

- `articulation.map_get {trackId}` reads the ordered `slots` and the project revision. `articulation.map_set {trackId, slots}` replaces the map while stopped. Each slot has `{id?, name, kind, channel?, number, value?}`. Omit the ID for a new slot. Keep the ID when renaming or remapping an existing slot. The first slot is the default. The map supports up to 64 uniquely named slots.
- The output `kind` is `key`, `cc`, or `program`. MIDI channel 0 follows the clip, and 1–16 choose a fixed channel. A latching key uses a MIDI note number and velocity 1–127. A CC uses controller 0–119 and value 0–127. A program uses a zero-based program number. The track's instrument rack passes switch keys through its note zones with their original pitch and velocity.
- `articulation.clip_get {clipId}` reads the revision and lane of an arrangement or scene MIDI clip. `articulation.marker_set {clipId, beat, id}` sets or replaces the marker at a clip-relative quarter-note beat. Use ID 0 to remove it. For a looped clip the beat resolves to the source position and applies to each repetition.
- The session snapshot includes `track.articulationMap` and `clip.articulations {initialId, changes, truncated}` where available. Each change is `{beat, id}`. The lane uses a nonzero `initialId` when the clip has a resolved starting articulation. A retained marker may refer to a slot that was removed or belongs to a different track.

### Plugins
- `plugins.list` {} → adds ★`category` (descriptor category string) and `instrument`
- `plugins.scan` {path} (single .vst3, existing) · ★`plugins.scan_folder` {path?} — default `C:\Program Files\Common Files\VST3`; one worker job that scans every `.vst3` under the folder **each in its own child process sequentially** (so one crashing plugin doesn't kill the scan); job result includes `{added, failed: [{path, error}]}`.
- `plugin.load` {trackId | "master", pluginId, ★index?} · `plugin.builtin` {trackId, ★type?: "4osc" (default) | "eq" | "reverb" | "delay" | "compressor" | "chorus"} — map to Tracktion built-ins (FourOscPlugin, EqualiserPlugin, ReverbPlugin, DelayPlugin, CompressorPlugin, ChorusPlugin)
  Both commands accept `newTrack: true` with optional `name` and `color` in place of `trackId`. The host creates the appropriate track and inserts the plugin in one undoable action. The result includes `trackId`, `instanceId` and `name`.
- ★`plugin.remove` {instanceId}
- ★`plugin.enable` {instanceId, enabled}
- ★`plugin.move` {instanceId, index}
- `plugin.parameters` {instanceId} · `plugin.parameter_set` {instanceId, parameterId, normalized}
- `plugin.editor` {instanceId} — opens or raises a ready plugin's editor. Built-ins have a generic editor. The desktop opens the editor after a manual VST3 insert once the instance is ready.

### Sound library

- `preset.list` {} returns `{presets, unreadable}` from the workspace library. Each entry has `id`, `name`, `kind`, `favorite`, `createdAt` in milliseconds, `devices`, `missingDevices` and `versionDifferences`. Device summaries contain `key`, `name`, `manufacturer`, `version` and `instrument`. Track presets also include `trackKind`, `color`, `gainDb` and `pan`.
- `preset.save` {name, kind, instanceId? | trackId?} returns the new entry. `device` captures a single instance. `effects` captures the track or master's insert effects in order. `track` captures a regular audio or instrument track's devices and static mix settings.
- `preset.update` {presetId, name?, favorite?} changes only the supplied metadata. Save and update use request IDs and the current expected project revision. Both advance `presetLibraryRevision` and leave the project revision and history intact.
- `preset.apply` {presetId, instanceId? | trackId? | newTrack: true, replaceEffects?} returns `{presetId, trackId, instanceIds, versionDifferences, warnings}`. Choose exactly one destination. An instance destination changes the state of the same plugin class and preserves its identity, routing and automation curves. Effects append by default and can replace inserts explicitly. A track preset replaces the devices on a matching track type, applies static gain and pan where no curve exists and preserves its clips, input, output and sends. Host-side routes into or out of individual replaced devices must be reconnected. New tracks start with a fresh arrangement. This is one undoable edit.
- Missing VST3 dependencies prevent an insert or chain load before replacement. The state stays in the host and includes the plugin's native state block and its parameter snapshot. Asset files, timelines, automation curves, sends and host routing are project data.

### Edit / render / jobs

- `midi.import {path | dataBase64+name?, startBeat?, adoptTempo?, adoptTimeSignatures?}` imports PPQ SMF type 0/1, at most 1 MiB, 128 source tracks and 200000 events. Default start is 0; map adoption defaults false. Each non-conductor source track creates one instrument track with the default instrument, and each MIDI channel creates its own clip. Returns `{trackIds, clipIds, notes, adoptedTempo, adoptedTimeSignatures}`. Files, events, track limits and maps are validated before editing. Tracks, clips and adopted maps form one undo transaction and one revision. Recording blocks import. Browser drops use Base64 bytes from the actual File object, with the same limits and command path as menu/MCP import.
- Adopted maps replace the corresponding project map at and after startBeat, offsetting file positions by startBeat. Earlier map points remain. Tempo is 20–300 BPM, meters 1–32 over 1/2/4/8/16; each map supports at most 512 points. Existing material is remapped to retain musical positions. Frozen tracks must be thawed before adopting maps. SMPTE and asynchronous type-2 files are rejected without changing the project.
- `midi.export {scope?: "project"|"track"|"clips", trackId?, clipIds?, path?}` writes SMF type 1 at 9600 PPQ. Track scope requires trackId; clips scope requires 1–128 arrangement MIDI clip IDs. Default destination is a new UUID-named file in Exports. Supplied paths must end in `.mid`/`.midi` and must not exist. Publication uses a temporary file. The result is `{path, tracks, clips, ticksPerQuarterNote}`. Export requires the current revision and deduplicates request IDs, emits activity, and leaves project revision and undo unchanged. Files retain absolute project beats and full tempo/meter maps. Loops/trim are flattened to visible raw notes; note/release velocities and stored channel controls are retained. Tempo ramps become discrete 1/16-beat samples. This is editor MIDI exchange, not a promise of full MPE expression or plugin-generated MIDI capture.
- `render.start`, `render.cue` and `render.stems` accept `format?: "wav"|"aiff"|"flac"|"ogg"|"mp3"` and `sampleRate?: 44100|48000|96000`. The default is WAV at the project sample rate. Every stem, including the optional reference mix, uses the selected format.
- WAV and AIFF accept `bitDepth: 16|24|32`. 16 and 24 are integer PCM and 32 is floating point (AIFF-C for AIFF). The default is 24 for a mix or cue and 32 for stems. FLAC is always 24-bit PCM. For 16-bit WAV or AIFF, `dither?: "tpdf"|"shaped"|"none"` defaults to `"tpdf"`. Shaped dither adds first-order noise shaping. Undithered conversion truncates toward zero and saturates to the signed 16-bit range.
- Ogg Vorbis accepts integer `quality: 0..10` and defaults to 5. MP3 uses the bundled, in-process LAME encoder at 44100 or 48000 Hz. It accepts `bitrateKbps: 128|160|192|224|256|320` CBR and defaults to 192. Omit `bitDepth` for Ogg and MP3. Their result fields `bitDepth` and `floatingPoint` describe the JUCE decoder's nominal sample representation. MP3 results expose decoded frames including codec delay and padding. The LAME tag carries trim information for players that support gapless decoding.
- `render.start` and `render.cue` accept `loudness?: {mode: "normalize", targetLufs: number, truePeakDb: number}`. Typical loudness targets are -14, -16 and -23 LUFS with a -1 dBTP ceiling. The allowed intervals are -70..0 LUFS and -20..0 dBTP. The export measures the float render, applies broadband gain and true-peak limiting, and measures the decoded result. The job fails if the decoded file cannot meet a tolerance of 0.1 LU and the specified ceiling, or the source has no measurable gated loudness. Measuring integrated loudness requires at least 400 ms of programme.
- A render result includes `loudness: {before, after, appliedGainDb, targetLufs?, truePeakLimitDb?, errorLu?}`, with `before` and `after` each reporting `{integratedLufs, lra, truePeakDb}`. An unmeasurable level is represented by -120. Stems report loudness per file in the manifest and job result, with `appliedGainDb: 0`. A stem batch validates any supplied loudness options and exports the original mix levels. The stem manifest retains `format: "ai-for-music-stems"` and uses `audioFormat` for the codec name.
- MCP exposes `import_midi`, `export_midi` and adds format, sample_rate and bit_depth to `render_and_analyze` / `export_stems`. Repeatable verification is `python tests/test_file_exchange.py` (dependencies in `tests/requirements-exchange.txt`); report `.runtime/file-exchange-verification.json` compares every note including release velocity, tempo/meter, undo/reopen, browser-drop bytes and decoded lossless audio samples at all three sample rates.

- `edit.undo` · `edit.redo`
- `render.start` {seconds | ★startBeat+endBeat | markerId} · `jobs.get` {jobId}. A range marker supplies both bounds and labels the output file.
- `track.freeze` {trackId, mode?: "pre_fader" | "instrument", tailSeconds?} → {jobId}. Queues the entire track while transport is stopped and the track disarmed. The default `pre_fader` commits clips, the instrument and inserts. `instrument` commits clips through the instrument and keeps following inserts live. Either preserves the live fader, pan, sends, routing and their automation. Freeze from the primary track of a shared instrument to commit its active outputs together. The job result includes `files` with one asset per track, and unfreezing any member restores the group. Output channels can also be bounced individually. Frozen clips and archived devices stay locked. Tempo changes require thawing.
- `track.unfreeze` {trackId} restores the archived source clips, IDs, device states and insert automation in one edit. It remains available if the managed cache WAV is missing.
- `track.bounce` {trackId, startBeat?, endBeat?, tailSeconds?, muteSource?} → {jobId}. Creates an editable audio track after the source's inserts and before its mixer, with a copy of its mixer settings and automation. Supply both beats for an explicit range. Omission renders from the first source clip through its end and defaults to muting the source track. Partial bounces keep the source. A positive tail requires the range to reach the last clip. Includes active individual instrument outputs.
- Freeze and bounce produce stereo 32-bit float WAVs in project `Assets` at the current device rate (48 kHz when headless). Tails accept 0–30 seconds. The render must end within 30 minutes of project start. The worker plays preroll before an in-song range so the audio retains note, automation and detector history. The `track_render` job reports `operation`, `trackName`, and on success the target track and clip IDs, WAV path, sample rate, frame count and start seconds.
- Queueing a track render leaves the revision and undo history unchanged. The finished file and track update publish as one edit if the project path and revision still match. If the project changed, the job fails without applying the edit. Undo retains the managed file for redo.
- The `track_render` job for pads uses `operation: "slice_pads"`. It renders the selected clip with its visible trim, Warp, gain and fades, then creates a drum rack, one MIDI clip and optional source clip mute. Completion adds `trackId`, `clipId`, `sourceClipId`, `padCount`, `sampleRate`, `sourceMuted` and the managed sample folder `path`. Publication also requires that the source version still matches.
- `render.stems` {startBeat, endBeat, mode?, trackIds?, sampleRate?, bitDepth?, tailSeconds?, includeMix?} → {jobId, total}. The range must be at least 0.1 seconds within the project timeline, including a tail of 0 to 30 seconds. Output is streamed in blocks after a disk space check. A positive tail requires the range to reach the last clip. The defaults are `mix_stems`, all eligible tracks, the project sample rate (48000 Hz for older projects), 32-bit floating-point WAV, zero tail, and no separate reference. All files are stereo.
- `render.stems` also accepts a range `markerId` in place of both explicit bounds. The destination folder carries the marker name. The job result and `stems.json` carry the original marker as it was when the job was queued.
- `mix_stems` renders each selected top-level channel before master processing. Groups include their sources, returns include their sends, and track mute and solo are respected. `tracks` renders individual material tracks with inserts, gain, pan and automation, independent of downstream groups and returns. This mode bypasses track mute and solo and preserves clip mute. `includeMix` adds the entire original master mix with master processing in either mode.
- While a stem job runs, `jobs.get` reports `{completed, total, trackName}` in its result. On success, the result contains the export folder `path`, start/end beats, absolute start seconds, format, common frame count, and file entries with absolute paths, relative names, track IDs, peak and RMS. The on-disk `stems.json` has relative file names and no machine-specific paths.
- `jobs.cancel` {jobId} cancels a running mix, cue, stem or track render job. Each job renders one immutable snapshot and publishes only after the files are complete. A cancelled or failed job returns `ok: false` and cleans up temporary files. Starting either kind requires no active scan/render or recording. `project.save_as` reports an error while either job is running in the project being copied. Stem export and job cancellation are outside the edit undo history.

## 5. Native host requirements

- WebView2 via `JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1` and the `Microsoft.Web.WebView2` NuGet package under `.deps/webview2` (fetched by `scripts/bootstrap.ps1`, pinned version, `JUCE_WEBVIEW2_PACKAGE_LOCATION`).
- User data folder: `<workspace>/.runtime/webview`.
- UI files served with `withResourceProvider` from `<exe dir>/ui/` (copied from `ui/dist` by `scripts/build.ps1`). Correct MIME types for html/js/css/svg/woff2/png/json.
- `--dev-ui <url>` flag loads a Vite dev server instead (e.g. `http://localhost:5173`).
- Background colour of the window/webview `#0e1014` to avoid a white flash.
- Keyboard: the webview owns keyboard focus; the UI implements shortcuts and calls commands.
- `--headless` keeps working (no window, ControlServer only) for tests.
- External and classic plugin editors use native `DocumentWindow`s. AI for Music dynamics use embedded or application-internal floating React panels.

## 6. v3 additions (automation, recording, track duplicate)

### Automation
Each track in the Session object gains:
```ts
automation: AutomationLane[];   // only parameters that currently have at least one point
interface AutomationLane {
  param: string;                // "volume" | "pan" | "<pluginInstanceId>:<parameterId>"
  name: string;                 // display name, e.g. "音量", "声像", "Pro-Q 3 · Band 1 Gain"
  points: { beat: number; value: number }[];  // value normalised 0..1, sorted by beat
  valueText?: string;           // current value as display text
}
```
Normalisation: volume uses Tracktion's fader position (0..1, ~0.77 = 0 dB); pan 0..1 with 0.5 = centre; plugin parameters use their own normalised range.

Commands (each mutating one is a single undo transaction):
- `automation.params {trackId}` → read-only list of automatable params on the track: `[{param, name, value, valueText}]` (volume, pan, then every automatable parameter of every user plugin; cap 400).
- `automation.set {trackId, param, points: [{beat, value, curve?}]}` — replaces the whole curve. `points: []` removes the curve and leaves the parameter at its current value. Validate beat ≥ 0, 0 ≤ value ≤ 1, ≤ 10000 points.
- `automation.point_curve {trackId, param, index, curve}` and
  `automation.point_curve_batch {trackId, param, points: [{index, curve}]}` return true.
  Each zero-based index addresses the starting point of an existing segment.
  Batch updates affect one lane and use one undo step. Use distinct indices and
  at most 10000 updates. The last point has no outgoing segment.
- Curvature ranges from -1 to +1. Zero gives linear interpolation and is the
  default for saved points without a curve. Positive values delay the change
  and negative values bring it forward, approaching a step at either extreme.
  Snapshots include the point's `curve`. After a range edit, a point can also
  include `curveWindow: {start, end, from, to}`, describing the fraction of the
  original segment traversed by the new segment and the original normalized
  endpoint values. Setting the point's curvature replaces that slice.
- Playback, snapshots and export evaluate the same curve. The native track
  fader and pan evaluate curved automation at audio sample positions.
  Plugin automation uses the plugin's supported control update rate.
- Playback must follow the curves (Tracktion does this once the curve exists). The track's static `gainDb`/`pan` stay as the value when no curve exists.

### Recording
- Session gains `recording: boolean` and `inputs: {id, name, type: "audio"|"midi"}[]` (available input devices).
- Track gains `input: string | null` (assigned input device id).
- `track.input {trackId, inputId | null}` — assign an input device to the track (audio inputs only on audio tracks, MIDI on instrument tracks).
- Audio entries in `session.get.inputs` include one-based `channels`. A stereo group and its mono inputs have distinct input IDs and can be assigned to different tracks at the same time.
- `track.arm {trackId, enabled}` enables recording on the assigned input. On a track that has never had an input assigned, arming uses All MIDI Ins for instruments or the first available audio input for audio tracks. In auto monitor mode, arming an instrument track also enables MIDI monitoring through its instrument.
- `transport.record {}` toggles recording. Loop recording starts at the left marker. With an armed audio input, the loop must be at least two seconds and captures separate audio passes. A subsequent audio recording can add takes to an existing untrimmed stack at the same range. Stopping commits available recordings in the "Record" undo transaction.
- `transport.midi_cycle {mode: "takes"|"overdub"}` saves the project's mode, exposed as `session.get.midiCycleMode`. The default is `overdub`. MIDI-only cycles can be as short as 100 ms or two audio buffers, whichever is greater. `takes` keeps each nonempty pass and selects the latest complete take if available. `overdub` replays previous passes as the loop wraps and merges their notes into one independent clip. An existing untrimmed, unlinked MIDI clip can be reused when its range and channel match.
- `transport.punch {enabled?, startBeat?, endBeat?, preRollBars?, postRollBars?, countIn?, midiMode?}` sets the project’s audio and MIDI punch settings. Bounds are absolute quarter-note beats and at least 20 ms apart. Roll lengths are whole bars from 0 to 8, defaulting to 1 before and 0 after. Pre-roll clamps to the start of the project. `countIn` adds pre-roll clicks while retaining the metronome setting. Punch and loop modes exclude each other and retain their own markers.
- When punch is enabled, `transport.record` captures armed audio and MIDI inputs in the same Record transaction. Input is cropped to the actual marked portion, including notes that cross a boundary. `midiMode` defaults to `replace`, which appends a partial take within one compatible clip or trims intersecting MIDI clips and places a new one. `layer` keeps the new input in a separate clip. An empty MIDI pass retains the prior arrangement. Controller-only MIDI is placed in its own clip.
- The automatic commit advances the project revision. Post-roll playback can continue after `recording` becomes false. `session.get.punch` includes the settings and `phase` (`idle`, `pre_roll`, `capturing` or `post_roll`). The fast transport event also includes `punchPhase`.
- MIDI input from all connected MIDI devices should be usable without extra setup.

### Tracks
- `track.duplicate {trackId}` → `{trackId}` new track inserted below with copies of plugins (including state), clips, notes, automation, mix settings; name gets " 2" suffix.

## Automatic save and crash recovery

`recovery.status {}` is read-only and returns `{enabled, intervalSeconds, versions, pending,
previousExitUnclean, writing, error, path, savedAt}`. The session snapshot includes
the same object as `recovery`. `autosave.set {enabled?, intervalSeconds?, versions?}` accepts
1–3600 seconds (default 120) and 1–50 retained automatic versions (default 10), persists engine preferences and does not advance
the project revision or enter undo history. Both bridges use normal request IDs.

`recovery.choose {version: "autosave" | "saved"}` requires the current revision on
TCP, advances revision and creates no undo transaction. Until a choice is made,
project edits, saves and switches are blocked. Both on-disk versions survive the
choice. Explicit save confirms the version and cleans recovery
copies while keeping version history. Closing an unresolved prompt retains recovery for the next launch.
Autosave only writes dirty edits to `.autosave/recovery.tracktionedit`, using a
detached engine tree and background serialization/atomic replacement. The worker also retains a dated copy in `.versions/`. It never
updates the formal manifest or session file, and never requests plugin state or
stops transport during playback/recording. Unsynchronized plugin-internal state
and unfinished recordings are outside the recovery guarantee.

MCP tools: `get_recovery_status`, `set_autosave`, `choose_recovery_version`.
Repeatable verification: `python tests/test_autosave_p0.py`, report
`.runtime/autosave-verification.json`.

## Audio hardware and isolated settings

These commands configure the engine, independently of the project. None changes
the project revision or creates an undo transaction. `audio.devices` is read-only
and emits no activity. `audio.set` and `audio.test_tone` emit normal activity but
do not require `expectedRevision` on either bridge. Request IDs still deduplicate
retries, including test tones.

`audio.devices {}` returns this exact result shape (the ordinary bridge envelope
still wraps it in `result`):

```ts
{
  types: Array<{
    name: string;
    outputs: string[];
    inputs: string[];
  }>;
  current: {
    type: string;
    output: string;
    input: string;
    sampleRate: number;
    bufferSize: number;
    availableSampleRates: number[];
    availableBufferSizes: number[];
    outputLatencyMs: number;
    inputLatencyMs: number;
    systemDefaultOutput: string;
    isVirtual: boolean;
  };
  hardwareMidiAllowed: boolean;
  hardwareMidiInputs: number;
  hardwareMidiOutputs: number;
  error?: string;
}
```

Windows includes every compiled JUCE backend: `Windows Audio` (WASAPI shared),
`Windows Audio (Exclusive Mode)`, `Windows Audio (Low Latency Mode)` and
`DirectSound` and `ASIO` (bundled JUCE SDK). `systemDefaultOutput` is the friendly name
of the default Windows render endpoint reported by WASAPI shared; it is an empty
string if unavailable. Device names use the native strings unchanged, including
Unicode. `isVirtual` checks the output name for virtual/虚拟, UU, VB-Audio,
CABLE, Voicemeeter, remote and Hosted Device. It is a heuristic.

If no device is open, rates/buffer/latencies are zero, supported-value lists are
empty, output/input may be empty, and `error` explains how to select an output.

For native virtual-output diagnostics, launch with `AFM_DISABLE_HARDWARE_MIDI=1`.
This process policy stops physical MIDI discovery before constructing or opening
devices, including saved enabled inputs/outputs. `hardwareMidiAllowed` reports
false when that policy is active. The WASAPI diagnostic checks it before
`audio.set`. The two hardware MIDI counts enumerate constructed physical devices
(including disabled ones); both must remain zero throughout isolated tests.
The diagnostic also rejects any MIDI input except the engine's in-process
`all_midi_in` collection, which opens no physical port on its own.

`audio.set {type?, output?, input?, sampleRate?, bufferSize?}` returns the new
`current` object directly. Supply at least one field, using names from
`audio.devices`. `input: ""` disables capture; output must name an available
device. Omitted values retain the current setup. When changing backend, omitted
names use that backend's defaults. When changing devices/backends, omitted rate
and buffer size use the new device's defaults. Requested rate/buffer values must
be supported exactly; JUCE rounding is treated as a failure. Failures return
`ok: false` and a clear error, restoring the preceding working setup. Stop
recording before selecting hardware. Hosted Device cannot be selected here.

ASIO input and output must use the same driver (empty input disables capture).
Changing the ASIO output follows it with the input unless input is explicit.
ASIO setups are preflighted in a disposable `--probe-asio` child with an 8-second
deadline, including saved setups before engine initialization. A hung/crashed
probe does not load that driver in the host. The preceding device is restored;
if restoration fails the host attempts WASAPI shared. `audio.devices.error`
reports unavailable/disconnected outputs and saved-driver fallback. The UI
offers an explicit Windows Audio fallback. Runtime driver processing remains
in the host, so this is initialization protection rather than driver isolation.
Input channels 1, 2 and stereo 1+2 use the same stable routing as WASAPI.
The UI's driver round-trip estimate is inputLatencyMs + outputLatencyMs;
physical loopback measurement requires an actual output-to-input connection.
`audio.control_panel {}` opens the current driver's native panel on a user
request, rejects recording, refreshes and persists the actual setup after return.
It uses engine-command revision/undo semantics. A driver may expose only its
current buffer in availableBufferSizes and require its panel to change it.

The command uses Tracktion's own JUCE AudioDeviceManager, flushes pending wave
input/output rebuilds, validates the default wave output, refreshes track outputs
and restores available input assignments before returning. Master routes follow
the new default wave output. The actual setup is saved synchronously to
Tracktion/JUCE engine preferences, outside project undo.

`audio.test_tone {seconds?, frequency?}` starts a sine mixed into the CURRENT
device's output by a temporary JUCE audio callback. Duration is 0.2–3 seconds
(default 1), frequency 20–20000 Hz (default 440, below Nyquist), peak level
−18 dBFS, with 20 ms fades. The callback detaches when finished or the device
changes. The result is `{played: true, device: string}` once playback starts;
it does not wait for the tone to finish. An unavailable output returns a clear
error. The edit, master fader, mute states and transport do not control this tone.

`session.get` adds `audioDeviceType: string` and `audioOutputIsVirtual: boolean`
beside `audioDevice`. These are cheap, stable fields; snapshots do not scan
devices, query system defaults or include changing latency/CPU diagnostics.

Pass `--settings-dir <directory>` or set `AFM_SETTINGS_DIR` to store ALL engine
preferences/cache in that directory, including `Settings.xml`. The flag takes
precedence. Ordinary launches keep `%APPDATA%/AIForMusic`. Startup discards
legacy Hosted Device preferences and recovers unavailable saved hardware to the
system default. `--headless` leaves hardware off at startup; `audio.set` can enable
it later, and `--audio-devices` enables it at startup for headless device diagnostics.
Hosted tests always pass a private
settings directory (with a workspace-local fallback for `--test-inputs`). Offline
render children automatically use a private `<result-name>.settings` directory
beside their result file, including when launched from the GUI.

MCP exposes `get_audio_devices`, `set_audio_device` (`device_type`, `output`,
`input`, `sample_rate`, `buffer_size`) and `play_test_tone` (`seconds`, `frequency`).


## Optional per-instance VST3 isolation

Native VST2 extends these same commands and transport. The catalog reports
`format:"VST2"` for JUCE's saved `VST` format, `architecture:64`, and
`defaultIsolationMode:"per_instance"`. VST3 still defaults to `in_process`.
Stage 2 saves per-instance hosting as `AFM_ISOLATION_ROUTING_MODE="per_instance"`
with `AFM_ISOLATION_MODE="in_process"` as the older-host fallback. This host
honours the original property for phase-1 projects and uses the original
format's default if neither property exists. ARA always uses in-process hosting.
VST2 descriptions and presets remain VST2 when reloading projects.
Ildaeil projects are not rewritten. Both formats can switch modes using the commands below.

`plugins.scan {path}` also accepts a VST2 `.dll`. `plugins.scan_folder {path?}`
searches DLLs and VST3 bundles; omitted path uses configured scan paths. The default
paths are the system VST3 directory plus `C:\Program Files\VSTPlugins`,
`C:\Program Files\Steinberg\VstPlugins` and `C:\Program Files\Common Files\VST2`.
PE headers are inspected without executing the DLL. 32-bit plugins are rejected with
`32 位插件不受支持`. Folder results include `unsupported:[{path,error}]`, also present
in `failed` for existing clients. Shell subplugins retain individual JUCE IDs.
Each scan candidate has a disposable child and the existing 90-second timeout.

Read-only `plugins.settings {}` returns `{paths:string[],showAllFormats:boolean}`. Engine command
`plugins.settings_set {paths?:string[],showAllFormats?:boolean,defaultIsolationGrouping?:string}` updates supplied settings, with up to 64 absolute paths,
persists in the private/settings directory, and returns the same shape. Missing
directories are allowed for removable drives and skipped when scanning. An empty
array disables default folder scanning. This setting changes neither project revision
nor undo history. MCP exposes these as `get_plugin_scan_paths` and `set_plugin_scan_paths`.

Device preset keys accept `vst2:` as well as `vst3:`; they never cross formats.
The complete format-preference and explicit Ildaeil-conversion commands are not yet
implemented: phase A's real-plugin gate must pass first.

New VST3 loads default to the main process and new VST2 loads default to
per-instance isolation. `plugins.settings` returns `defaultIsolationGrouping`.
Set it through `plugins.settings_set` to `format_default`, `in_process`,
`instance`, `manufacturer`, `track`, or `shared`. The setting applies to new
loads, with the selected preference persisted on each plugin. Saved projects
keep their existing preferences when this setting changes.

`plugin.load` accepts `isolationMode?: "in_process" | "per_instance"` and
`isolationGrouping?: "instance" | "manufacturer" | "track" | "shared"`.
Supply `isolationMode:"per_instance"` with the grouping to override the saved
application default. For an explicit per-instance mode the omitted grouping is
`instance`. Clip-level ARA always uses the main process.

- `plugin.isolation.status {instanceId}` is read-only. It returns `mode`,
  `grouping`, `status` (`running`, `crashed`, `unresponsive` or `loading`),
  `name`, `version`, `generation`, `crashCount`, `pid`, `latencySamples`,
  `previousCrashCount`, `automaticReload`, `autoReloadBlocked` and diagnostics.
  Isolated instances also have a `group` object. Omit `instanceId` to read
  `{groups, defaultIsolationGrouping}` for the edit. Group rows include `id`,
  `key`, `grouping`, `instances` (instance ID, name and status), `pid`,
  `workingSetBytes`, `commitBytes` (private commit), `roundTrips`,
  `averageRoundTripUs`, `maxRoundTripUs` and `timeouts`. Memory is null when
  Windows cannot query the process. Round trips count audio submissions,
  including batches, per child generation.
- `plugin.isolation.set {instanceId, mode, grouping?}` uses the same mode and
  grouping values as `plugin.load`. It requires the current revision on TCP
  and is one undoable preference action. It recreates the processor in place
  while retaining the instance ID, native state, parameter identities, automation
  and routing. Stop playback and recording before switching. A rejected
  checkpoint returns `checkpointWarning` when the switch uses the preceding
  accepted state instead.
- `plugin.isolation.reload {instanceId}` restores each member's accepted
  state and parameter tuple in a new child process and makes the whole
  group available together. It requires the current TCP revision for request
  validation and deduplication and leaves revision and undo history intact.
  If initial loading failed before a proxy existed, stop recording to retry
  the initial load for that instance.
- `plugin.editor {instanceId}` opens an isolated plugin's own child window, owned
  by the main application window. `open:false` closes that child editor. No extra
  host plugin-editor wrapper is created for an isolated instance.

The proxy carries the prepared native input and output buses in native channel
order. Connected sidechains and active shared-rack outputs keep their routing
when hosting mode changes. MIDI returned by the plugin replaces the callback's
input MIDI and keeps each event's block-relative sample position. In
`plugin.isolation.status`, `nativeInputChannels` and `nativeOutputChannels` show
the prepared totals. `audioDiagnostics.midiOutputDropped` counts output events
dropped by the 64 KiB shared ring or the receiving buffer's reserved capacity.
The count belongs to the proxy and survives a child reload. Render workers
restore the saved hosting preference for mixes, both stem modes, bounce and freeze.

The host automatically retries the first two observed crashes of the same plugin
binary during a run, using an idle control-operation boundary. The third crash
sets `autoReloadBlocked:true`; automatic recovery stops. Explicit reload remains
available. Plugin history is local under `.runtime/plugin-isolation`, with at most
256 detailed events (identity, version, timestamp, generation, reason and actual
exit code). A timeout discovered before process reaping stores a null exit code
with `exitCodePending:true`; the existing event is finalized after reaping without
incrementing its count or changing its timestamp. Catalog entries with prior
faults include `isolationSuggested` and `previousCrashCount` for the next-load
choice. The configured default still applies to new loads.

Version-scoped acceptance exceptions include optional `mainProcessReason` in
`plugins.list`. The load dialog displays that reason and starts with main-process
hosting selected. The user can still explicitly select per-instance hosting.
An isolated load or runtime failure displays its error/reason and a main-process
recommendation alongside reload controls.

Instrument children retain the native enabled auxiliary output buses in bounded,
preallocated scratch buffers. Only the main stereo pair is transported. This
matches the native Tracktion instrument bus activation used by the tested
Omnisphere version while keeping the phase-1 public routing surface.

Parameter IPC carries a value and its host revision in one 64-bit atomic
snapshot. Plugin-origin updates are adopted with a matching-revision CAS so a
concurrent host automation write wins. Host acknowledgements and native listener
events use separate notification semantics.

Native loading/DSP attribution uses a crash-only private journal: a preallocated
thread-local context identifies the active native call, and the Windows unhandled
exception handler writes that context only for an actual fatal exception. The
next launch merges it into history once. Forced termination and a generic unclean
project marker do not imply a plugin crash. The current journal scopes cover
native factory creation and host DSP dispatch. State/editor calls outside those
scopes and independent plugin worker threads without an active host call context
remain unattributed.

Stop, explicit save, stopped autosave and editor close establish recovery-cache
boundaries. The source takes a brief processing barrier to produce an original
candidate state/parameter tuple. An unpublished validator restores that original
candidate once; its state is not fed back through repeated serialization/restore
roundtrips. Source processing resumes while validation loads/runs. Raw state and
native normalized parameters are exported from one immutable accepted point,
pinned through later engine serialization without holding processing locks.
Restoring saved native values synchronously refreshes Tracktion's automation
parameter caches before macro mappings are reapplied. The first curve block then
compares against the actual restored value.
During recording, the host retains the preceding accepted recovery point. Live autosave continues copying a detached engine tree; it does
not stop playback/recording or request native plugin state. Failed processing
triggers cannot replace the coherent recovery cache. The authoritative global
recording policy also covers disabled/suspended isolated instances. A validator
startup/resource/timeout error leaves a healthy source running and exposes
`checkpointError`. Explicit save, render and preset exports then fail rather than
silently claiming to export fresh state. Stop/autosave may retain the preceding
accepted point. An explicitly rejected state faults only the isolated source;
saving its last accepted safe point remains available.

Remote control waits keep the native message loop responsive. Session rejects
actual reentrant requests while an operation owns edit/processor state. TCP
requests arriving during that interval remain pending with bounded timer backoff,
subject to the existing cancellation/deadline rules; their envelope and request
ID stay unchanged. Background autosave, UI snapshot pushes and automatic reload
wait for an idle boundary.

MCP tools are `read_plugin_isolation`, `set_plugin_isolation` and `reload_plugin`;
`add_plugin` accepts optional `isolation_mode`. Repeatable product verification is
`tests/test_isolation_phase1.py`. `tests/test_isolation_native_history.py` checks an
expected native AV in a private hosted process, one-time history import and absence
of attribution after a forced kill. Presence of these scripts is not a claim that
all checks have passed for a particular build.


VST2 catalog format preference: `plugins.list {showAllFormats?:boolean}` defaults to
persisted `showAllFormats` (false). A matching VST3 hides the VST2 catalog row.
Compatibility CIDs (JUCE replacement convention and moduleinfo Compatibility)
precede normalized manufacturer/name fallback. `otherFormats` on VST3 rows lists
VST2 IDs and the match reason; visible VST2 rows contain `preferredPluginId`.
Filtering never changes `plugin.load` resolution or saved VST2 identities.
MCP `list_available_plugins(show_all_formats=...)` overrides the catalog preference;
`set_plugin_scan_paths(show_all_formats=...)` persists it without changing scan paths.


`plugin.convert_to_vst2 {instanceId}` explicitly converts one Ildaeil/Carla VST2 instance.
Stop playback/recording and scan the embedded x64 DLL first. The native candidate is
validated before replacement. Returns `{instanceId,name,format:"VST2",automationMappings}`.
Retains the instance ID, position, bypass and host wet/dry automation. Native automation
requires a unique name match and unchanged parameter ID. One undo restores the live
wrapper state. Missing/multiple/unknown plugins, unsupported Carla routing/mixing or
unmapped automation return an error without replacement. Chunk and complete normalized
parameter states are recognized. MCP: `convert_plugin_to_native_vst2(instance_id)`.


## Live parameter gestures

`parameter.live` provides non-writing Touch control for continuous UI gestures.
Existing `track.gain`, `track.pan`, `routing.send_set`, `rack.branch_set` and
`plugin.parameter_set` calls retain their single-call undo behavior.
A separate command keeps their revision and retry contracts explicit.

Begin with `{gestureId, phase:"begin", target:{method,params}}`. Target methods
and parameters are listed below.

For a shared XY gesture, begin with `{gestureId,phase:"begin",targets:[{method,params},...]}`
and send `{gestureId,phase:"update"|"end",values:[...]}` in the same target order.
Groups contain 1–16 distinct parameters. The host resolves all targets at begin
and validates every value before applying an update. End creates one undo action
for all explicit values. Cancel restores every target without adding an undo
action. Automation recording retains the existing whole-pass undo behavior. EQ
node frequency and gain use this shared transaction and the existing 60 Hz
coalescing scheduler.

| method | target.params | update/end value |
| --- | --- | --- |
| `track.gain` | `{trackId}` including `master` | dB, ?100 to +12 |
| `track.pan` | `{trackId}` including `master` | ?1 to +1 |
| `routing.send_set` | `{trackId,returnId}` for an existing send | dB, ?100 to +6 |
| `cue.send_set` | `{cueId,trackId,parameter?:"db"\|"pan"}` for an existing cue send | dB ?100 to +12, or pan ?1 to +1 |
| `rack.branch_set` | `{rackId,branchId,parameter:"gainDb"\|"pan"}` | dB ?100 to +6, or pan ?1 to +1 |
| `plugin.parameter_set` | `{instanceId,parameterId}` | normalized 0 to 1 |

Send `{gestureId,phase:"update",value}` while moving and
`{gestureId,phase:"end",value}` on release. `{gestureId,phase:"cancel"}` restores
the pre-gesture explicit value without an undo step. IDs identify an active
gesture within one session. Ordinary envelope request IDs still deduplicate
retries. Each request uses a distinct request ID. TCP retains expectedRevision
validation. Begin/update/cancel retain the project revision. End advances it once
and creates one undo action capturing the explicit value before the gesture and
the final value. Undo/redo use the resolved parameter and retain its owner.
The result includes `elapsedMicros` measured across the native request boundary, including validation and dispatch.

Begin resolves the target once. Update only sets that parameter through a
Tracktion atomic Touch override. It neither records automation nor changes a
one-point curve, writes undo actions, scans other parameters or rebuilds the
audio graph. Tracktion's existing volume/pan and send gain smoothing consumes the
new value in the current processing path. Plugin-defined smoothing remains the
plugin's responsibility. End returns control to the automation curve at the
current transport position, through the same native smoothing path.

The UI scheduler retains the newest value with one outstanding request and one
pending value, limited to 60 animation frames per second. Local control state
wins over incoming patches until end/cancel and the final synchronization finish.
Live requests do not cause immediate WebHost state pushes or activity events.
Existing 5 Hz dirty-state polling remains available to other views. End pushes
normal state, matching `session.get`. Track/master `gainAutomated` and
`panAutomated`, send `automated` and parameter-list `automated` expose curve
presence. Native Touch is independent of automation recording modes, reserving
that layer for future Read/Touch/Latch/Write policy.

Parameter command undo/redo refreshes the affected plugin. Initial command
execution skips the undo refresh. Structural edits retain the broad refresh
fallback because removing/recreating routing, racks and macro mappings can affect
multiple owners. Live gestures use their own single-parameter undo action.

Repeatable checks are `python tests/test_fader_live.py` and
`node ui/tests/fader-live.mjs`. Native measurements are written to
`.runtime/fader-live.json`. The pre-change executable can be supplied with
`--baseline-exe`. Its TCP round-trip duration is reported separately from native
handler timing.


For native before/after timing, run `python tests/build_fader_baseline.py` after
native test processes exit, followed by `python tests/test_fader_live.py`.
The opt-in builder instruments the original `15cedd2` Session request and global
parameter-refresh implementation using the current pinned engine and other
sources. It restores the current source, object and executables byte-for-byte
in a finally block and retains `.runtime/fader-instrumented-baseline.exe`.
The report labels this variant `beforeInstrumented` and records its provenance.
The separate original executable remains the TCP round-trip reference.
The live test's two-second 60 Hz ramp holds its turning point for four frames,
allowing native smoothing to reach the minimum before reversing direction.

## Per-track automation modes (P1 A)

`track.automation_mode {trackId? | trackIds? | all?:true, mode?, glideMs?}`
returns `[{trackId,mode,glideMs}]`. A query omitting mode/glideMs is read-only.
Modes are `off`, `read` (default for old projects), `touch`, `latch`, `write`.
Batch validation resolves every ID before mutation. Set modes while stopped.
`glideMs` is a project setting from 1 to 2000 ms, default 50 ms.
Snapshots expose `automationMode` and `automationWriting`; each entry of the
existing `automation.params` array adds `mode` and `writing`.

Off uses the explicit value and skips curve reading. Read retains non-writing
live Touch behavior. Touch writes from begin through end, then glides to the
pre-segment curve. Latch writes from first touch through stop, holding after
release. Write starts every available target at play and continues through stop.
Both Latch and Write retain their modes after stop, and resume their defined
behavior on the next play. Release/stop time is the final written value's time;
a glide endpoint follows that time. Loop passes split at the loop boundaries.
A playback pass writes curves without per-update undo actions and commits one
curve snapshot action at stop. `automation.set` retains its explicit replacement
semantics. `parameter.live` additionally accepts `macro.set {trackId,macroId}`
with normalized values. Frozen macros and macro-owned target parameters retain
host editing restrictions. Frozen pre-fader audio retains writable mixer/send parameters.
`automation.params` also exposes `writable` and a Chinese `restriction` message.
`parameter.live` replies include `automationTimeSeconds`, the native playback-context
clock at handling time (one device block of precision). The writer never rejects
short gestures. Stopped native edits use the existing parameter undo path; Read
releases restore a prior value only when a curve actually exists.

Use the live end reply's `automationTimeSeconds` to measure the release boundary.
The transport display fields `positionSeconds` and `positionBeats` use the engine's
50 Hz cached display position.

Isolated VST3/VST2 editor gestures carry the child audio-block playhead time through
an ordered, bounded queue. Child playhead holds extend the touched interval while
input edits determine interpolation knots. Parameter notifications and non-parameter
state refreshes have separate delivery paths. Timestamped native gestures use source
edits as writing input. `plugin.isolation.status.audioDiagnostics.parameterEventsDropped`
reports queue overflow. The same-executable IPC version is 4.

In-process message-thread editor callbacks sample the plugin playhead and deliver
their values synchronously. Held intervals sample that playhead as well. Bulk
parameter refreshes have explicit refresh provenance for the writing policy.

Stopping playback drains published isolated edits before committing the pass's
curve undo action. Loop boundaries preserve the live override and recording state.

Continuous gestures use straight segments and RDP thinning. The time budget is
min(device block duration, 10 ms), normalized-value budget 0.0005, and the
vertical error ceiling is 0.0035. Same-time input keeps the newest value; timer
hold endpoints are provisional rather than recorded input. Test point counts and
reconstruction errors are in the P1 report. Off/Read never write curves.
Test fixture Gesture Test is a latched one-shot; a short external control pulse
starts a complete native Gain begin/perform/end gesture without opening an editor.

## Folder commands

Folder headers are audio-track states with `AFM_KIND=folder`. Snapshot tracks include nullable `folderId`, zero-based `folderDepth`, and folder-only `folderType`, `folderCollapsed`, `folderChildren`, `folderOverview`. Overview entries have `trackId`, `name`, `startBeat`, `lengthBeats`.

- `folder.create {name, trackIds, type?: organizational|summing, parentId?}` returns `{folderId}`.
- `folder.add_tracks {folderId, trackIds}` moves members and complete subtrees, rejecting cycles.
- `folder.remove_tracks {folderId, trackIds}` moves direct members to the parent's level.
- `folder.set_collapsed {folderId, collapsed}` changes visibility metadata.
- `folder.set_type {folderId, type}` converts organizational/summing routing.
- `folder.delete {folderId, mode: keep_tracks|delete_tracks}` explicitly selects member preservation.

Track mute/solo/arm/color operate on folder descendants. Own mute/solo flags survive ancestor overrides. Track move/duplicate handles the entire subtree. Folder operations reject recording-time structural changes and roll back validation failures. Summing members output to the closest summing ancestor. Original outputs are restored upon leaving. Folder headers cannot freeze, and organizational headers cannot host plugins. Existing groups keep their bus behavior. All musical folder mutations share the standard revision, retry and undo rules.

## VCA commands

`vca.create {name, trackIds?}` returns `{vcaId}`. `vca.assign {vcaId, trackIds}` and `vca.unassign {vcaId, trackIds}` update direct memberships atomically. Track IDs may identify tracks, folders or nested VCAs. Cycles are rejected. `vca.gain {vcaId, db}` accepts -100..12 dB. `vca.delete {vcaId}` removes the controller and references. `vca.combine {vcaId}` copies lost control contributions into member envelopes and removes the controller in one undo transaction, while stopped.

Track snapshots use `kind=vca`, `vcaMembers` for direct member IDs, `vcaControllers` for resolved `{id,name}` ancestors and `effectiveGainDb` for the effective level at the cursor. `afm_transport.effectiveGains` streams effective levels by track ID. Member `gainDb` remains its own static fader position. Common track mute/solo and automation commands apply to VCA heads. Their sole automation target is `volume`.

VCA control faders span silence through +12 dB. `-100` denotes silence. Their normalized `volume` automation spans this full range. Member faders retain their existing +6 dB maximum. A hidden, zero-latency `afm_vca_gain` processor follows member volume/pan and precedes all post-fader sends. It sums distinct controllers, ancestors and baked envelopes in dB, caps the total VCA contribution at +24 dB, then applies a 15 ms gain ramp. Pre-fader sends retain their signal. Post-fader sends follow VCA gain and automation. Live updates retain the existing graph and processor. The processor and envelope stores are excluded from user plugin lists and chains.

Snapshots expose boolean `vcaGainLimited`. `afm_transport.vcaGainLimited` contains the IDs currently reaching the +24 dB contribution limit, including during automation/live gestures. The UI displays “已达 VCA 增益上限”. The limit applies after summing live and combined contributions, so combining saturated controllers preserves output.

`parameter.live` accepts `{method:"vca.gain",params:{vcaId}}` as well as the existing track-gain target. The same begin/update/end/cancel and one-gesture undo rules apply. VCA playback modes, recording ranges and one-pass undo follow stage A.

Distinct VCA ancestors add once in dB. Organizational folders expand to descendants, stopping gain inheritance at summing buses. Summing folders receive their own control offset at the bus. Muting and soloing propagate through the complete membership graph. VCA heads have no clips, inserts, sends or audio routes and are excluded from stems.

Combine preserves each lost source's original fader-domain interpolation in a hidden member envelope. Members expose these editable curves as `vca:<envelopeId>` automation targets. The source's original read policy is retained at combine time. Explicit member-mode selection releases that policy, and explicit envelope-curve editing releases it for that curve. Existing member faders, automation and surviving controller paths continue to contribute. Current inherited mute/solo flags are copied into members. Normal deletion releases those flags through the common control synchronizer.

## Native audio stem separation

`stems.separate {clipId, mode?: "four"|"vocals"|"instrumental", quality?: "fast"|"high", tier?: "fast"|"quality"|"vocals", lossless?: boolean}`
returns `{jobId}`. This revisioned start command snapshots only the visible audio clip. Defaults are
four, fast (SCNet INT8), lossless=true. The quality tier uses SCNet-large INT8. An explicit tier
selects the model when both fields are present. Legacy quality values `fast` and `high` still select
SCNet and SCNet-large. The vocals tier uses Kim Mel-Band RoFormer and defaults to `mode:"vocals"`.
It also accepts `mode:"instrumental"`. Its accompaniment is the aligned input less the predicted vocals.
It starts an owned render/analysis process and publishes all result clips automatically as one undo
transaction when complete. Ordinary editing and playback continue; recording prevents start/publication.

`stems.estimate {clipId, tier?, quality?}` uses the same tier mapping. It returns the estimated wall
time and whether the estimate comes from local measurements.

`stems.models_status {}` returns `{tiers: [{tier,id,name,bytes,downloaded,bundled,
estimatedSecondsPerMinute,estimatedMeasured}]}`. The query checks local file presence and size.
The worker verifies SHA-256 before each model load. The vocals tier requires an explicit download
when its model is absent. Its pinned download is 464,050,097 bytes.

`stems.model_download {id}` starts an owned download and returns `{jobId,id}`. A repeat while
the same model is downloading returns the same job. Optional models are stored in
`<workspace>/Models`, outside the project Assets. An interrupted transfer leaves a partial file
that the next explicit request resumes. A complete file is published after a SHA-256 check.
The WebView receives `afm_stem_model_progress {jobId,id,receivedBytes,totalBytes,state,error?}`.
States are `downloading`, `verifying`, `completed`, `failed` and `cancelled`. Headless and UI
clients can poll `stems.status {jobId}` or `jobs.get {jobId}` for the same transfer fields,
`kind:"stem_model_download"`, `running` and the final `result`. `stems.cancel` also accepts
a running download ID.

`stems.status {jobId}` (read only) returns `{jobId,kind:"separation",running,progress,message,
elapsedSeconds,remainingSeconds,workerPid,result}`. `remainingSeconds=0` during initial preparation
means no calibrated estimate is available. Result includes `ok`, model ID, file/stem/track/clip IDs,
folderId, source sample rate, exact frames/channels, residualRmsDbfs, maximumReconstructionError,
inferenceSeconds, processingSeconds and peakWorkingSetBytes. File paths are managed project Assets.

`stems.cancel {jobId}` cancels only that running separation, waits for its owned worker to stop and
cleans its snapshot/staging directory. No partial tracks or finished assets remain. Changed source
clip/file/project rejects automatic application. Failed results contain a Chinese error. A successful
four/vocals job adds an organizational folder, aligned float WAV clips with copied gain/pan/fades and
mutes the original clip in one undo step; redo and save/reopen retain the Assets. Instrumental mode
keeps only the accompaniment. Undo retains files needed for redo.

The worker verifies both model and ORT DLL byte counts/SHA-256 before loading and uses CPU ORT 1.23.2.
INT8 describes stored weights; inference uses float32. Models and licenses are in models/manifest.json
and third_party/scnet. No model download occurs during a separation request. See stem-separation.md
for frozen reference revisions, synthetic gates and performance scope.

## Follow Actions & MIDI Note Probability

Scene cells (`SceneCell`), scene rows (`Scene`), and ordinary MIDI clips support deterministic probability-driven playback across live audio and offline exports:

- `scene.follow_set`: Configures Ableton-style A/B follow actions in one undoable transaction (safe during live playback; takes effect on the next boundary without audio graph rebuilds):
  - **Cell mode** (`{sceneId, trackId, enabled?, action?|actionA?, actionB?, chanceA?, linked?, followBeats?, loops?, jumpIndex?|jumpSceneId?|jumpIndexA?|jumpSceneIdA?, jumpIndexB?|jumpSceneIdB?, quantize?}`): Evaluates strictly within the same track column after `loops * (linked ? clip.lengthBeats : followBeats)` quarter-note beats. Supported actions: `none`, `stop`, `again`, `previous`, `next`, `first`, `last`, `any`, `other`, `jump`. Boundary wrap semantics: `next` advances to the next populated cell downward and wraps from the last populated cell back to `first`; `previous` steps upward and wraps from `first` to `last`; `any` chooses uniformly among all populated cells in the column (including self); `other` chooses uniformly among populated cells excluding self (falling back to self only if a single populated cell exists); `jump` targets exact zero-based row `jumpIndexA`/`jumpIndexB` (stopping the track if that cell is empty).
  - **Scene mode** (`{sceneId, enabled?, action?|actionA?, actionB?, chanceA?, bars?, jumpIndex?|jumpSceneId?|jumpIndexA?|jumpSceneIdA?, jumpIndexB?|jumpSceneIdB?, quantize?}`): Evaluates row-wide transitions after `bars` (`1..1024`) musical bars, launching all tracks simultaneously at the exact bar/follow sample boundary (`0`-sample error) and honoring target `stopEmpty`.
  - `enabled: false` clears both actions to `none`. `enabled: true` only validates: it is rejected ("Choose a non-none actionA or actionB…") unless the resulting `actionA`/`actionB` is not `none`, so turn follow actions on by sending an action (the UI sends `{actionA: "next", chanceA: 1}`).
- `scene.follow_seed {seed?: uint32, reroll?: boolean}`: Sets or re-rolls the project-level `sceneFollowSeed` (`0..4294967295`, default `0`) and returns `{seed}`. Identical `sceneFollowSeed` and starting scene/cell produce identical sequences across live playback, `render.start`, `render.stems`, `track.freeze`, and `track.bounce` (all four render commands accept optional `sceneId`, and automatically snapshot active live scene/cell state when omitted).
- `midi.note_chance_set {clipId, chance?: 0..1, velocityRange?: -127..127, noteIndices?: int[], seed?: uint32, reroll?: boolean}`: Sets per-note probability (`chance`, omitted when `1.0`), uniform integer velocity deviation (`velocityRange`, sampling uniformly in `[min(v, clamp(v+range, 1, 127)), max(v, clamp(v+range, 1, 127))]`, omitted when `0`), and/or clip-level `seed` (`0..4294967295`, also accepted on `midi.add` and `midi.set_notes`). Legacy clips with default values play note-for-note identically.
- Snapshot additions: `Session.sceneFollowSeed`, `Scene.follow`, `SceneCell.follow`, `ScenePlayback.activeSceneId`, `scene.get.followSeed`, `Clip.seed` (MIDI), and `Note.chance` / `Note.velocityRange` (when non-default).
- MCP tools: `scene.follow_set`, `scene.follow_seed`, and `midi.note_chance_set`.

## Cue Mix (Control Room, P2)

Projects support up to 4 independent headphone cue mixes (`Session.cues: Cue[]`) isolated from `render.start`, `render.stems`, `track.freeze`, and `track.bounce`:

- **Snapshot & Telemetry**:
  - `Cue`: `{ id, name, color, gainDb (-100..12), muted, output: { channels: [left, right] } | null, clickDb: number | null, sends: CueSend[] }`.
  - `CueSend`: `{ id, trackId, db (-100..12), pan (-1..1), preFader (default true), enabled (default true), automated }`.
  - `Session.cueListen: string | null`: runtime-only cue ID currently monitored on main stereo output `1/2` (`null` when monitoring the main mix); never saved to project files and reset on `project.new` / `project.open`.
  - `Session.metronomeTarget: "main" | "cues" | "both"` (default `"both"`): controls whether the enabled metronome sounds in the main output, in cues with `clickDb != null`, or both.
  - `Meters.cues`: `{ [cueId]: [leftPeak, rightPeak] }` in `afm_meters`.
  - `audio.devices` `current.outputChannelNames: string[]`: 1-based hardware/hosted output channel labels used to build selectable stereo pairs (`3/4`, `5/6`, …).
- **Commands**:
  - `cue.get {cueId?}` (read-only): returns a single `Cue` when `cueId` is supplied, or `{cues, cueListen, metronomeTarget, outputChannelNames}`.
  - `cue.add {name?, color?}` → `Cue` (max 4 cues; rejects while recording).
  - `cue.set {cueId, name?, color?, gainDb?, muted?, output?, clickDb?}` → `Cue` (`output` must be `null` or `{channels: [l, r]}` with distinct integers `> 2` within current device channel count and non-overlapping with other cues; changing `output` rejects while recording, whereas level/mute/click edits work live during playback and recording).
  - `cue.remove {cueId}` → `{removed}` (deletes the cue and all its sends in one undo transaction; clears `cueListen` if active; rejects while recording).
  - `cue.send_set {cueId, trackId, db?, pan?, preFader?, enabled?}` → `CueSend` (defaults `preFader: true`, `db: 0`, `pan: 0`, `enabled: true`; unaffected by main track `mute`/`solo`, silenced when the track is disabled via `track.enable {trackId, enabled: false}`; supports automation lanes `cue_send:<id>` and `cue_pan:<id>`, `parameter.live`, and MIDI Learn; does not consume the 16 user plugin/send slots).
  - `cue.send_remove {cueId, trackId}` → `{removed: true}` (rejects while recording).
  - `cue.copy_main {cueId}` → `Cue` (copies every direct material track's static `gainDb`, `pan`, and main audibility into pre-fader cue sends and clears mixer-bus sends for that cue in one undo transaction; rejects while recording).
  - `cue.listen {cueId: string | null}` → `{cueListen}` (5 ms clickless crossfade on `1/2` without rebuilding the audio graph, stopping playback, incrementing `revision`, or entering undo history).
  - `transport.metronome_target {target: "main" | "cues" | "both"}` → `{metronomeTarget}` (also accepted as optional `target` in `transport.metronome`).
  - `render.cue {cueId, ...}` → `{jobId}` (offline stereo render of one cue mix with full PDC and cue click, accepting the same range/marker/scene/chain and export parameters as `render.start`).
- **MCP tools**: `cue.get`, `cue.add`, `cue.set`, `cue.remove`, `cue.send_set`, `cue.copy_main`, `cue.listen`, `transport.metronome_target`, `track.enable`, and `render.cue`.

## MIDI Logical Editor (Transform, P2)

Structured JSON rule filtering and note transformations across 1–128 MIDI clips in a single undo transaction, with non-destructive live preview and built-in/user presets:

- **Commands**:
  - `midi.logical {targets, mode?, conditions?, actions?, presetName?, preview?: false, seed?: 0}` → `{changed, clips: [{clipId, matched: number[], noteIds?: string[], notes?: Note[]}], matchedCount, clamped, revision}`:
    - `targets`: `1..128` distinct `{clipId, noteIndices?}` entries (`noteIndices` uses 0-based `visibleNotes` order; omit for all visible notes). Clip eligibility matches `midi.velocity`/`midi.humanize` (timeline and scene MIDI clips, looped clips, and `pattern.*` instances are editable and sync pattern lanes; AI Player `AFM_PLAYER`, linked `harmonyPart`, linked `drumPatternId`, audio clips, and frozen tracks reject with the same messages; mutating calls reject while recording).
    - `mode`: `"select"` (returns matched indices without changing project `revision` or undo history), `"transform"`, `"delete"`, or `"copy"` (retains original notes and inserts transformed copies with fresh `noteId`s).
    - `presetName`: optional factory or user preset name (mutually exclusive with `conditions` and `actions`; supplies `mode`, `conditions`, and `actions` when `mode` is omitted).
    - `preview: true`: read-only; returns `matched`, post-rule visible `notes`, `changed`, and `clamped` without modifying `revision` or undo history.
    - `seed`: deterministic `uint32` (`0..4294967295`, default `0`) for `random` actions.
  - `logical.presets {}` (read-only) → `{factory: LogicalPreset[], user: LogicalPreset[]}` (14 Chinese factory presets plus up to 200 cross-project user presets stored in engine preferences under `AFM_LOGICAL_PRESETS`).
  - `logical.preset_save {name, preset: {mode, conditions, actions, description?}}` → `LogicalPreset` (`name` trimmed `1..60` single-line characters; overwrites existing user preset of the same name; rejects factory preset names and >200 user presets; increments `presetLibraryRevision` without changing project `revision` or undo).
  - `logical.preset_delete {name}` → `{deleted: true, name}` (rejects factory preset names and missing names; increments `presetLibraryRevision` without changing project `revision` or undo).
- **Conditions (`0..12`, AND-combined, optional `not?: boolean`)**:
  - `pitch` (`0..127`) & `pitchClass` (`0..11`): `eq`, `ne`, `lt`, `le`, `gt`, `ge`, `inside` (`[value, value2]`), `outside`, `in` (`values: int[]`).
  - `velocity` (`0..127`), `length` (beats), `position` (clip-relative beats), `beatPosition` (`[0, grid)` beats; requires `grid: 0.001..4096`), `barBeat` (1-based notated beat in bar following the project time-signature map), `chance` (`0..1`), `chordRank` (0-based low-to-high voice index within simultaneous-onset cluster, negative values such as `-1` index from top `chordSize + value`; optional `tolerance` in beats, default `1/64`), `chordSize` (`1..128`, optional `tolerance`, default `1/64`): `eq`, `ne`, `lt`, `le`, `gt`, `ge`, `inside`, `outside`.
  - `muted`, `inScale` (uses clip scale override or `project.key`; rejects when effective scale mode is `"off"`): `eq` (`value: boolean`).
  - `index` (0-based onset-ordered index in clip): `eq`, `ne`, `lt`, `le`, `gt`, `ge`, `inside`, `outside`, `every` (`value` = period `N` in `1..1024`, `value2` = 0-based offset `M` in `0..N-1`, default `0`, matching `index % N == M`).
  - Invalid property/operator combinations or out-of-range values reject atomically with 1-based diagnostics (`Condition K: ...`).
- **Actions (`1..16` in `transform`/`copy`; empty in `select`/`delete`; sequential)**:
  - `pitch`: `set` (`0..127`), `add` (`-127..127` semitones), `mirror` (`0..127` axis), `random` (`[value, value2]` semitone offset), `toScale` (snaps to effective scale, downward tie-break).
  - `velocity`: `set` (`1..127`), `add` (`-127..127`), `multiply` (`0..1000` percent), `compress` (`value` center `1..127`, `value2` ratio `0..10`), `limit` (`[value, value2]` in `1..127`), `random` (`±value` in `0..127`).
  - `length`: `set` (`0.001..4096` beats), `add` (`-4096..4096` beats), `multiply` (`0.1..1000` percent), `limit` (`[value, value2]` beats), `random` (`±value` ticks, `1 tick = 1/960` beat).
  - `position`: `add` (`-4096..4096` beats), `random` (`±value` ticks), `multiply` (`0..1000` percent from clip start).
  - `chance`: `set` (`0..1`), `add` (`-1..1`).
  - `muted`: `set` (`boolean`), `toggle`.
  - Domain clamping (`pitch` `0..127`, `velocity` `1..127`, `position` `[0, clipLength - 1 tick]`, `length` `[1 tick, clipLength - position]`, `chance` `0..1`) never drops notes and reports clamped note count in `clamped`. CC, pitch bend, SysEx, release velocity, `noteId`, `velocityRange`, and `originalTiming` (`midi.restore_timing`) are preserved.
- **MCP tools**: `midi_logical`, `midi_logical_presets`, `midi_logical_preset_save`, and `midi_logical_preset_delete`.

## Track Modulators (LFO / Envelope Follower / Step, P2)

Cubase 13-style track-level modulators (up to 8 modulators per track, up to 32 targets per modulator) that additively modulate device parameters (including devices inside parallel racks) or track macros without overwriting stored parameter values or automation curves:

- **Snapshot & Discovery**:
  - `Track.modulatorCount?: number`: omitted when 0; otherwise count of modulators on the track.
  - `plugin.parameters {instanceId}`: each parameter includes `modulatorIds: string[]` (ordered IDs of track modulators targeting it).
  - `macro.get {trackId}`: each macro includes `modulatorIds: string[]`.
  - `automation.params {trackId}`: exposes modulator parameters with Chinese labels (`<ModulatorName> 速度/相位/平滑`, `<ModulatorName> 起音/释放/增益`, `<ModulatorName> 步长/滑音`) and IDs `mod:<modulatorId>:rate`, `mod:<modulatorId>:phase`, `mod:<modulatorId>:smooth`, `mod:<modulatorId>:attackMs`, `mod:<modulatorId>:releaseMs`, `mod:<modulatorId>:gainDb`, `mod:<modulatorId>:stepBeats`, `mod:<modulatorId>:glide` (with Chinese freeze restriction `请先解冻轨道再编辑调制器自动化` when frozen).
- **Commands**:
  - `modulator.get {trackId}` (read-only) → `{trackId, modulators: Modulator[], revision}`.
  - `modulator.configure {trackId, modulatorId?, type?, name?, enabled?, bipolar?, settings?, targets?}` → `{modulatorId, modulator: Modulator, revision}`:
    - Omit `modulatorId` (with `type: "lfo" | "envelope" | "step"`) to create a modulator (default names `"LFO N"` / `"包络 N"` / `"步进 N"`, `enabled: true`).
    - `lfo` defaults & ranges: `bipolar: true`, `shape: "sine"` (`"sine" | "triangle" | "saw_up" | "saw_down" | "square" | "sample_hold" | "smooth_random"`), `sync: "tempo"` (`"tempo" | "free"`), `rate: 1` (`0.0625..64` beats/cycle in `"tempo"`, `0.01..40` Hz in `"free"`), `phase: 0` (`0..1`), `retrigger: "transport"` (`"transport" | "note"`), `smooth: 0` (`0..1`). Random shapes (`sample_hold`, `smooth_random`) use deterministic per-cycle hashing seeded from the modulator ID so repeated renders, seeks, and loops match bit-for-bit in `"tempo"` mode.
    - `envelope` defaults & ranges: `bipolar: false`, `source: ""` (`""` taps own track post-device-chain / pre-fader; another audio-producing `trackId` taps post-mute sidechain audio in the same graph block with 0-block latency), `attackMs: 10` (`0.1..500`), `releaseMs: 150` (`5..5000`), `gainDb: 0` (`-24..24`).
    - `step` defaults & ranges: `bipolar: false`, `steps: [1, 0.5, 0.75, 0.25, 1, 0, 0.5, 0.25]` (`1..32` values in `0..1`), `stepBeats: 0.25` (`0.0625..4`), `glide: 0` (`0..1`).
    - `targets`: replaces assignments with `0..32` entries `{instanceId, parameterId, depth}` or `{macroId, depth}` (`depth` in `-1..1`). Multiple modulators targeting the same parameter sum additively onto its manual/automation base value clamped to `0..1`. Parameters controlled by a track macro cannot be targeted directly (modulate the controlling macro instead).
    - Single atomic undo step; invalid requests leave project state and `revision` untouched.
  - `modulator.remove {trackId, modulatorId}` → `{trackId, modulatorId}`: deletes the modulator and restores all targets to their exact unmodulated base values in one undo step.
  - `modulator.values {trackId}` (read-only, lightweight ~20 Hz UI poll) → `{values: {[modulatorId]: number}, targets: [({instanceId, parameterId} | {macroId}) & {base: number, modulated: number}]}`.
  - `parameter.live`: accepts `{method: "modulator.configure", params: {trackId, modulatorId, settings: {...}}}` (or `setting`/`parameter` key) for continuous numeric settings and `{method: "modulator.configure", params: {trackId, modulatorId, target: {instanceId, parameterId, depth?} | {macroId, depth?}}}` for live target depth gestures, coalescing into a single undo step on `phase: "end"`.
- **Persistence, Presets & Duplication**:
  - Saved in projects, duplicated on `track.duplicate` (remapping device, rack-branch device, and macro targets), and included in `kind: "track"` sound presets (`preset.save` / `preset.apply`). If an envelope sidechain `source` track is unavailable or invalid when applying a preset, `source` resets to `""` and `preset.apply` includes an explanatory entry in `warnings`. Deleting a modulated device or macro automatically removes dangling assignments and restores them on undo.
- **MCP tools**: `modulator_get`, `modulator_configure`, and `modulator_remove`.

## Chord Pads (P2)

Cubase-style per-instrument-track chord pads implemented via a zero-latency pre-arpeggiator, pre-instrument MIDI processor (`afm_chord_pads`):

- **Data model**:
  - `ChordPad`: `{ root: 0..11, quality: string, inversion: 0..(toneCount-1), bass: 0..11 | null, symbol: string (read-only) }`, sharing the exact `qualities` table and `{root, quality, inversion, bass}` fields with `harmony.*`.
  - `ChordPadSettings`: `{ enabled: boolean (default false), pads: ChordPad[] (1..16, default 8 C-major diatonic triads), triggerNote: 0..127 (default 36 = C1), octave: 1..7 (default 4 = C4), voiceLeading: boolean (default true), spread: "close" | "open" (default "close"), bass: boolean (default true), strumMs: 0..200 (default 0), latencySamples: 0 }`.
  - In `session.get`, configured instrument tracks expose `track.chordPads: ChordPadSettings`.
- **Commands**:
  - `chordpads.get {trackId}` (read-only) → `{trackId, ...ChordPadSettings, inAudioGraph, revision}`. Unconfigured tracks return defaults with `enabled: false` without creating a processor.
  - `chordpads.set {trackId, enabled?, pads?, triggerNote?, octave?, voiceLeading?, spread?, bass?, strumMs?}` → `{trackId, ...ChordPadSettings, inAudioGraph, revision}`. Updates only supplied fields (`pads` replaces the pad array); creates `afm_chord_pads` at index 0 of the track plugin list (before `afm_arpeggiator` and the instrument) on first edit; single atomic undo step. When `enabled: false`, `afm_chord_pads` is omitted from the audio graph.
  - `chordpads.suggest {root?: 0..11, scale?: "major" | "minor", style?: "triads" | "sevenths"}` (read-only) → `{pads: ChordPad[]}` (8 pads: diatonic I–VII in major or natural minor with harmonic-minor V/V7, plus pad 8 = `V7` for `"triads"` or tonic triad `I`/`i` for `"sevenths"`; defaults `root`/`scale` to the chord track key at the playhead, or C major).
  - `chordpads.trigger {trackId, pad: 0..(pads.length-1), on: boolean, velocity?: 1..127 (default 100)}` → `{pad, notes: number[]}`. Non-undoable live mouse/computer-keyboard trigger; works while transport is stopped or playing; retriggering the same pad closes its previous notes first; `on: false` closes only that pad's notes.
  - `chordpads.audition {trackId, voice: string (1–32 chars), on: boolean, pitches?: 1–12 MIDI notes (required when on), velocity?: 1..127 (default 96), sustain?: boolean}` → `{voice, pitches}`; `{trackId, stopAll: true}` → `{voices: 0}`. Non-undoable live audition for the chord assistant: each voice holds its own notes, so several chords can sound at once (hold one suggestion key, then another); works while stopped or playing. `on` closes that voice's previous notes first; `on: false` closes only that voice. With `sustain: true` the host lifts and re-presses CC64 before the new notes (pedal change on the chord change), so released chords ring until the next one; a later non-sustain chord or `stopAll` lifts the pedal. Track deletion and chord-pad release also close every audition voice.
  - `chordpads.activity {trackId}` (read-only, ~20 Hz UI poll) → `{active: number[], notes: number[]}` reporting currently sounding pad indices (both MIDI keyboard triggers and `chordpads.trigger`) and sorted sounding MIDI pitches.
- **Realtime processing, Note-Off & Recording**:
  - Transforms live MIDI input (from MIDI input devices and `chordpads.trigger`) while passing existing track MIDI clips through untouched. Notes outside `[triggerNote, triggerNote + pads.length - 1]` pass through unchanged.
  - Full note-off guarantee on normal release, retrigger, editing pads/settings while held, stopping transport, disabling the processor, deleting the track or instrument, and undo/redo.
  - During MIDI recording on an armed track, the recorded clip stores the actual emitted chord notes (including voicing and `strumMs` timing) and passthrough notes, excluding raw trigger keys, for both MIDI input and `chordpads.trigger`.
  - Persists with the project, duplicates with `track.duplicate`, and saves/loads with `kind: "track"` sound presets (`preset.save` / `preset.apply`).
- **MCP tools**: `chordpads_get`, `chordpads_set`, `chordpads_suggest`, and `chordpads_trigger`.

### Audio clip processing (audio-process lane)

`clip.audio_set` additionally accepts optional `transpose`, `reversed`, `polarityInverted`,
`channels`, `pan`. Only supplied fields change. All fields (including gain/fades) validate
before mutation; one request is one undo step. Timeline and stopped scene clip IDs are accepted.
Existing recording, frozen-track and track-edit guards still apply.

| Field | Values | Snapshot default |
|---|---|---|
| transpose | finite number -24..24 semitones, rounded to 0.01 | 0 |
| reversed | boolean | false |
| polarityInverted | boolean | false |
| channels | stereo, left, right, mono, swap | stereo |
| pan | finite number -1..1 | 0 |
| sourceChannels | read-only 1 or 2 | decoded source count |

Every audio clip snapshot emits all six fields, including defaults. Pitch uses independent
pitch shifting, retaining timeline length; Warp's source tempo mapping also retains this shift.
Channel processing precedes clip gain/pan: left/right duplicate the selected channel to both
outputs, mono averages (L+R)/2, swap exchanges L/R. Mono sources only accept stereo.
Polarity negates both outputs. These are saved in the clip state, and copy/split retain them.

`clip.normalize {clipId, targetDb?: number = -0.1, mode?: "peak" = "peak"}` returns
`{gainDb, peakDb}`. It scans the currently visible source interval (offset/length/speed,
reverse, Warp map and selected channels), ignoring existing gain/pan/fades/polarity;
transpose peaks approximate source peaks. It replaces gainDb with clamp(targetDb - peakDb,
-60, 24), in one undo step. A clamp may prevent reaching the requested target. It never
rewrites the source file. Scanning currently executes synchronously on the command thread.

Exact processing validation errors:
- `transpose must be between -24 and 24 semitones`
- `pan must be between -1 and 1`
- `channels must be stereo, left, right, mono or swap`
- `This audio file is mono`
- `Cannot normalize a silent clip`
- `targetDb must be between -24 and 0`
- `mode must be peak`

`audio.peaks` computes min/max pairs after channel selection and polarity, with source
bins mirrored for reversal. It excludes gain, pan and fades; transpose leaves its shape
unchanged. It reads the original source when reversed, so it returns the requested reversed
waveform immediately while Tracktion creates its playback proxy in the background. It does
not wait for the proxy or return stale forward peaks. Playback/export readiness remains
Tracktion's proxy readiness; waveform availability does not mean playback proxy readiness.
The source-view and take-view requests use the same processing flags.

MCP: existing `set_audio_clip` adds `transpose`, `reversed`, `polarity_inverted`, `channels`,
`pan`; new `clip_normalize` takes `clip_id`, `target_db`, `mode`. Snake-case tool arguments map
to the bridge fields above. The browser mock models normalization with a -12 dBFS demo peak
and deterministic illustrative waveforms; it does not decode/render audio assets.

### `file.save_text`
`{ suggestedName: string, extension: string, text: string }` opens an asynchronous desktop save dialog and returns `{ path }` or `{ cancelled: true }` in the normal response envelope. Export does not modify session revision/history. Extension is 1–16 alphanumeric characters (optional leading dot); UTF-8 text is limited to 16 MiB. The suffix is enforced. Existing project files may be replaced after dialog confirmation; outside the project, only new files in Documents/Desktop/Music are allowed. Canonical paths are checked to prevent junction traversal to system locations. Browser mock downloads a Blob. Headless `--test-inputs` supports an absolute `testPath` (empty/omitted means cancel); ordinary API callers cannot bypass the dialog.

## Project score and parts

The `score` field in `session.get` and incremental state contains `{ layout, tracks, order }`. Layout and track values are overrides. A project with no score preferences has `{ layout: {}, tracks: {}, order: [] }`. The score library resolves instrument guesses and defaults against the session.

| Method | Params | Result |
| --- | --- | --- |
| `score.get` | `{}` | Current score settings |
| `score.set_layout` | `{ patch: ScoreLayoutPatch }` | Updated score settings |
| `score.set_track` | `{ trackId, patch: ScoreTrackPatch \| null }` | Updated score settings |
| `score.reorder` | `{ trackIds: string[] }` in score order | Updated score settings |

The three setters follow the normal revision rules and create undo steps. A patch preserves absent fields and clears fields supplied as null. A null track patch clears the entire track override. `partLayout` is itself a layout patch. An empty order uses session order. Tracks omitted from an explicit order follow the listed tracks in session order. Track IDs in write requests must exist and order entries must be unique.

`ScoreLayoutPatch` supports `title`, `subtitle`, `composer`, and `arranger` up to 256 characters, `paper` (a4 or letter), `orientation` (portrait or landscape), all four `marginsMm` (5–40 mm), `staffSizeMm` (3–10 mm), `firstSystemIndentMm` (0–35 mm), `barsPerSystem` (1–32), `barNumbers` (-1 for system starts, 0 to hide, or 1–32 for every N bars), `pitch` (concert or written), and the booleans `showChords`, `showRehearsal`, `showTempo`, and `multiMeasureRests`.

`ScoreTrackPatch` supports `instrument` from the built-in instrument IDs in `ui/src/bridge/types.ts`, `included`, `group` (up to 80 characters), `groupSymbol` (none, bracket or brace), `connectBarlines`, `grid` (auto, 1/4, 1/8, 1/16, 1/32, 1/8T or 1/16T), `splitPitch` (0–127), `voiceThresholdBeats` (0–1), `partLayout`, and `drumMap`. A drum map is keyed by MIDI pitch (0–127). Each value has `{ position, head }`. Position counts half spaces from the bottom line (-6 through 14) and head is normal, x, diamond or triangle.

The layout field `instrumentNames` selects Chinese instrument names (`zh`, the default), English instrument names (`en`), or track names (`track`). A track's optional `name` (up to 128 characters) and `abbreviation` (up to 64) take precedence for that label. The full name is also used for the part.

### `font.outlines`

`{ text: string, family?: string, weight?: "regular" | "bold" }` returns `{ units, ascent, descent, glyphs }`. Keys in `glyphs` are decimal Unicode code points. A glyph is `[advance, minX, minY, maxX, maxY, path]` in font units, with positive y above the baseline. A space can have a positive advance, null bounds and an empty path. The Windows host returns 2,048 units per em. Each request accepts up to 4,096 distinct Unicode scalars. Unavailable code points are omitted.

When `family` is omitted, the host tries Microsoft YaHei UI, Microsoft YaHei, SimSun and Segoe UI Symbol in order, then uses Windows system font fallback. An explicit family (up to 128 characters) limits lookup to that family. The default weight is regular. Lookups are cached by family, weight and code point and preserve project revision and history. The browser mock validates the request and returns an empty glyph dictionary.

### `file.save_binary` and `file.save_score_batch`

`file.save_binary { suggestedName, extension: "pdf", base64 }` opens a native save chooser and returns `{ path }` or `{ cancelled: true }`. It validates PDF data and limits decoded files to 32 MiB. `file.save_score_batch { files }` opens one native folder chooser. Each entry is a binary PDF payload or a MusicXML payload with `{ suggestedName, extension: "musicxml", text }`. A batch accepts 1–128 files, up to 64 MiB decoded in total, with a 16 MiB limit per MusicXML file.

Batch filenames are sanitized and given authoritative suffixes. When a path already exists the writer tries ` (2)`, ` (3)` and subsequent suffixes. The result is `{ paths: string[] }` or `{ cancelled: true }`. If publication fails after staging, `{ paths, error }` identifies any completed files. Both commands preserve revision and history. Browser preview uses a Blob download for a single PDF and the File System Access directory picker for a batch. Headless `--test-inputs` accepts an absolute `testPath` inside its project. Ordinary API callers use the chooser through the UI bridge.

## Sample library and drum kits

Library commands operate on the workspace catalog. They leave the project revision, dirty state and undo history unchanged.

| Method | Params | Result |
| --- | --- | --- |
| `library.folders_get` | `{}` | `{folders: string[]}` |
| `library.folders_set` | `{folders: string[]}` with absolute directories | `{folders: string[]}` |
| `library.scan` | `{folders?: string[]}`. Defaults to configured folders | Job status with `jobId`, `kind: "library.scan"`, `running`, `progress`, `scanned` and `result` |
| `library.search` | `{query?, category?, pack?, kind?, bpmMin?, bpmMax?, key?, folder?, favorites?, sort?, limit?, offset?}` | `{total, items: LibraryItem[]}` with total before pagination |
| `library.categories` | `{}` | `{categories: [{category, count, packs: string[]}]}` |
| `library.preview` | `{path, on, syncToTempo?, gainDb?}`. Stop with `{on: false}` | `{active, durationSeconds, path?, synced?}` |
| `library.preview_status` | `{}` | `{active, path, durationSeconds}`. Inactive preview can return null path and duration |
| `library.favorite` | `{path, favorite: boolean}` | Updated `LibraryItem` |
| `library.tag` | `{path, tags: string[]}` | Updated `LibraryItem` |
| `drum.kit_from_library` | `{trackId, pack?, style?, seed?}` | `{trackId, instanceId, pack, seed, pads: [{note, category, path, pack, fallback}]}` |
| `drum.pad_candidates` | `{trackId, note, limit?, pack?}` | `{trackId, note, category, items: LibraryItem[]}` |
| `drum.pad_replace` | `{trackId, note, path}` | Updated drum rack snapshot |

Poll `jobs.get {jobId}` for library scan progress or call `jobs.cancel {jobId}`. A successful result contains `{ok, scanned, cached, updated, removed, skipped, total, unavailableFolders, elapsedSeconds}`. Cancelled jobs return `{ok: false, cancelled: true}` after the worker stops. A failed scan retains the previous index and returns `{ok: false, error}`.

A `LibraryItem` has `path` (absolute), `filename`, `pack`, `folder` (scan root), `category`, `kind` (`oneshot`, `loop` or `midi`), nullable `bpm` and `key`, `durationSeconds`, `sampleRate`, `channels`, `favorite` and `tags`. MIDI rows use zero for sample rate and channels. Categories are inferred from names and paths. Examples include `kick`, `snare`, `clap`, `hihat_closed`, `hihat_open`, `tom`, `crash`, `ride`, `cymbal`, `perc`, `808`, `bass`, `synth`, `keys`, `guitar`, `vocal`, `fx`, `fill`, `loop_drum`, `loop_melodic` and `other`. Minor keys use the suffix `m`. Major keys use the pitch name alone. Search uses case-insensitive text tokens, optional inclusive BPM bounds and the containing folder. `pack` matches the complete pack name without regard to case. `favorites: true` filters to favorites. Sort accepts `name` (default), `pack`, `bpm`, `duration` or `recent`. Omit `limit` for 100 results or specify 1–1000. `offset` defaults to zero.

Library preview shares the host preview output and can run while the project plays. MIDI files use a built-in tone and their tempo map. Starting a preview replaces the previous one. `gainDb` accepts −100 to +12 with a default of −12. With `syncToTempo` and a loop with a known BPM, the host time-stretches it at fixed pitch using the tempo at the playhead and reports the resulting duration. Use `library.preview_status` to detect EOF.

Drag audio onto an arrangement track with `audio.import {trackId, path, startBeat}`. The import copies the file to project Assets. Use `midi.import` with the indexed MIDI path and its existing import options. Use `drum.pad_set {trackId, note, path}` for an empty drum pad.

The kit command fills GM pads using indexed one-shots, selects a main pack when omitted and falls back across packs per category. `style` matches pack, filename or tag text. `seed` is a nonnegative integer. When a drum machine is absent the host installs it, replacing any existing instrument on that track. The complete operation is one project undo action. An unfilled slot reports `path: null, pack: null`. `fallback` marks a sample from outside the preferred pack. Candidates are the same category and list the current pad's pack or explicit preferred pack first. `limit` defaults to 50. Pad replacement preserves pad controls and is undoable. Rack pad snapshots can include `libraryPath`, `libraryPack` and `libraryCategory`.

## Per-track view height

`track.view {trackId, height}` or `track.view {trackIds, height}` returns `{height, updated}`. Set an integer pixel height from 24 through 400. Set `height: null` to clear the override and use the global track height. A track snapshot includes `height` only when set. The value persists with a project save, and the change leaves the dirty flag and undo history unchanged.

## MIDI recording input

New instrument tracks use `all_midi_in` (All MIDI Ins) by default. An explicitly disconnected input, or a missing assigned MIDI input on an armed track, makes `transport.record` return `errorCode: "no_midi_input"`. With All MIDI Ins, built-in chord sources can record even when an external keyboard is absent. `chordpads.trigger` and `chordpads.audition` capture notes emitted on the armed target track during a recording pass. The resulting notes are part of the recording undo action.


## MIDI clip controller lanes and note expression

- MIDI clips expose `controllers: Partial<Record<Lane, {beat, value}[]>>`. Lanes are `cc0` through `cc127`, `pitchbend`, `chanpressure` and `program`. Controller, pressure and program values are integers 0..127. Pitch bend is normalized to -1..1, with zero at the 14-bit centre value of 8192. Beats are relative to the clip start. Only lanes with points in view or held values at the start appear. Points use MIDI's held-value semantics, and snapshot generation keeps the original events. For a dense lane, the UI can select the visible beat interval by binary search and draw its per-pixel min/max in overview mode while retaining the full array for editing. The HTTP command body limit is 2 MiB. Dense captured events remain in project state regardless of the size of an edit request.
- `midi.cc_set {clipId, lane, points}` replaces a lane in one undo transaction. `midi.cc_clear {clipId, lane}` clears it. Points must lie in the closed interval from 0 to `lengthBeats`. Replacing a populated lane in a looping clip materializes the repetitions to honor the clip-relative edit. Moving and duplicating keep local positions, splitting carries a held value into the right side, and note quantization leaves controller lanes independent.
- `midi.note_expression_set {clipId, noteIndex, kind, points}` replaces one dimension on the note at the zero-based snapshot index. An empty array clears the dimension. The note's optional `expression` object has arrays keyed by `pitchbend`, `pressure`, or `timbre`. Beats are relative to the visible note start, bend values are signed semitones within the track range, and pressure and CC74 timbre use 0..127.
- `track.mpe {trackId, enabled, zone?: "lower", pitchBendRange?: number}` returns the track's `mpe` configuration. Lower-zone member channels are 2 through 16 and global clip controllers are on channel 1. The member bend range defaults to 48 semitones and accepts integer values from 1 to 96. An update without a range keeps the current value. Playback and offline renders share the same MIDI graph. This command controls playback configuration. Real-time MPE input and recording depend on the input device's existing Tracktion configuration.
- Tracktion allocates member channels per clip sequence and reuses a channel when all 15 members are occupied. Overlapping clip sequences can reuse member numbers at the raw MIDI output. The external plug-in path passes the source identifiers to Tracktion's MPE remapper.
