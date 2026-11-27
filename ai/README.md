AI for Music exposes typed tools through the official MCP Python SDK over stdio.

AI session players add six typed tools (`players.list`, `players.create`,
`players.set`, `players.regenerate`, `players.convert`, `players.generate`),
Smart Tempo adds three typed tools (`tempo.detect_curve`, `tempo.adapt_to_clip`,
`tempo.conform_clip`), and the white-box AI Mixing & Mastering Assistant adds five
typed tools (`track.polarity`, `mix.analyze`, `mix.get_plan`, `mix.audition`,
`mix.apply`), bringing the typed MCP catalog to 211 entries (all unit tests + live
host bridge verified). Compact `get_project` summaries conditionally include
`polarity_inverted` on tracks/`master`, `mix_audition` when active, and `player` (`kind`, `style`,
`complexity`, `energy`) for linked session-player clips. Pitch bounds (`low`, `high`)
accept MIDI integers `0..127` or note names (`E1`, `C4`), and `pieces` accepts both
snake_case (`closed_hat`, `open_hat`) and camelCase (`closedHat`, `openHat`).
See [the bridge protocol](../docs/bridge-protocol.md#ai-session-players) and
[player acceptance](../docs/ai-players.md).

The release-host realtime investigation adds no MCP tools. SCNet separation adds
three tools, bringing the catalog to 197 entries. Private `test.realtime.start/get` are available only with
`--headless --test-inputs --test-latency`, without enabling MIDI injection.
`AFM_MESSAGE_THREAD_TRACE=1` attributes slow native message tasks;
`AFM_CONTROL_TIMING=1` adds host TCP phase timestamps and
`AFM_CLIENT_TIMING=1` adds client phase durations for diagnosis. These optional
envelope fields do not change typed tool results or project revisions.
See [the private protocol](../docs/bridge-protocol.md#private-realtime-diagnostics)
and [timing evidence](../docs/realtime-output-observation.md#p2-前置发布版诊断与绝对延迟).

Audio-analysis tools use owned native background workers. `analysis.audio_to_midi`
accepts `clip_id`, `mode="melody"|"harmony"|"drums"` (default melody),
`pitch_bends=False` and harmony-only `sensitivity=0.5` (range 0..1).
Higher sensitivity retains more weak/short notes. The default uses tuned
onset/frame thresholds .5/.3, a 4-frame duration cutoff (events must be longer,
at least about 58 ms), and onset-aware harmonic filtering with independent raw
onset support .65. Frozen synthetic short-note acceptance includes sixteenths,
triplets, grace notes and dense overlapping voices. Per-timbre F1 remains >= .80
and short-note recall >= .90; grace-note false positives remain a limitation.
`analysis.tempo(clip_id)` and `analysis.key(clip_id)` return
read-only background job IDs. Poll `get_analysis_job(job_id)`; cancel with
`cancel_audio_analysis(job_id)`. Apply explicitly with `analysis.apply_midi(job_id)`,
`analysis.apply_tempo(job_id,candidate=0,action="project"|"stretch")`, or
`analysis.apply_key(job_id,candidate=0)`. Applications use shared revisions and one
undo transaction, rejecting changed source/project and duplicates. Tuning and
held-out synthetic metrics, official comparison scope and full regression evidence
are recorded in [analysis status](../docs/audio-analysis.md).

Vocal editing adds ten typed tools. Start with `pitch.analyze(clip_id)`, poll
`get_analysis_job(job_id)`, then inspect `pitch.get(clip_id)` for source-relative
blobs, curves, cache readiness and material warnings. `pitch.edit` accepts blob IDs,
absolute transpose cents, drift strength 0–1, vibrato scale 0–2, formant semitones,
preservation and target times in source-file seconds. `pitch.quantize` uses the
project scale with strength 0–1. `pitch.split`, `pitch.merge`, `pitch.reset`,
`pitch.bounce`, `pitch.render` and `pitch.cancel` share native history/jobs.
Reset without IDs applies to every blob. A gesture is one edit command and one undo
step. Edits save immediately while the prior complete cache plays. Background
completion updates the managed cache. Solidification creates a new asset.
ARA provides five typed tools. `ara.plugins()`
returns scanned ARA-capable VST3 IDs, versions and SDK metadata. `ara.get(clip_id)`
reads binding, source access, reported analysis and actual submitted regions.
`ara.enable(clip_id,plugin_id)` and `ara.disable(clip_id)` each use one history
step. `ara.editor(clip_id,visible)` opens or closes the editor. Hosted instances
run in the main process and expose the existing parameter tools through their
returned `instanceId`. State includes both ARA document and processor archives.

Six automated host groups pass. Independent factory inspection confirms that
Pro 9.1.0.5 provides ARA 1.0. The scanner's class-name mismatch is fixed and
`list_available_plugins(show_all_formats=True)` reports ARA and ARA2 capability separately. Clip hosting requires
ARA2. Auto-Tune and Melodyne each retain four pending real-plugin checks because
the installed targets provide no ARA2 extension. Reports use passed=null with
pending status and a reason. The verified host is approved for commit.
See [design and current verification](../docs/vocal-pitch-editing.md).
Start the native DAW first so it writes `.runtime/session.json`. The server adds
the repository's `.tools/python` dependency directory to Python's search path;
use a real Python executable to launch it. For a separate environment, install
`python -m pip install -r ai/requirements.txt`.

The tools are:

## Sampler and drum machine

Stage C passes 20 feature groups, including production UI drags, five automation modes, MIDI Learn, save/reopen and realtime pressure, and has been accepted and committed after review. The original P1 run reached 28/29 groups: its end-to-end MIDI fine comparison passed 7/10 for current versus 5/10 for the independently built baseline (median difference 0.75 ms, identical p95). That known test defect is replaced by host-internal timing with median +1 ms/p95 +2 ms gates; the original 40 ms output checks remain. PDC aligns 44/46 cases with the two authorized dynamic exceptions. Historical evidence and binary hashes are retained in `.runtime/builtin-plugins.json`; see `docs/realtime-output-observation.md` for measurement roles.

`add_plugin(builtin_type="afm_sampler", new_track_name="Sampler")` and `afm_drum_machine` create instruments. `load_sampler(source, revision=None)` imports project Assets into an existing `instance_id`, a `track_id`, or a new track when both are omitted. Source fields include an absolute `path`, `mode` (`classic`, `one_shot`, `slice`), optional root/note/slot/zone and `replace_all`. Slice analysis uses `sensitivity` and `gap_ms`. Loading onto an ordinary instrument track replaces its instrument in one undo transaction. `get_sampler(instance_id)` exposes source files, waveform peaks, detected roots and key/velocity zones. Use `get_plugin_parameters` and `set_plugin_parameters` for physical ranges and normalized automation controls.

`list_builtin_drum_kits()` lists program-synthesized 808/909 kits. `load_builtin_drum_kit(track_id, kit, revision=None)` loads either kit. `activate_drum_outputs(track_id, revision=None)` creates the existing managed output mixer channels. `set_drum_pad_send(track_id, note, return_track_id, db, revision=None)` sends one pad through its output mixer channel. `edit_drum_pad` accepts root, mode, slot and RackZones settings. Pattern drafts accept `seed`, and each step accepts `probability` from 0 to 1. Save/open and preset tools include embedded sampler assets. Structural pad/kit/sample edits require stopped transport.

## Equaliser and meters

`add_plugin` accepts `afm_spectral_eq`, `afm_lufs` and `afm_spectrum`, including the master and parallel branches. Read physical ranges and persistent IDs with `get_plugin_parameters`, then use normalized `set_plugin_parameters`. The equaliser has eight `b1.*`–`b8.*` bands and reports zero latency. New factory sounds are included by `list_sound_presets(include_factory=True)`.

`get_builtin_plugin_telemetry(instance_id)` returns EQ response curves or momentary, short-term, integrated LUFS, LRA, true peak and recent history. Use `instance_id="master"` for final output loudness. `get_builtin_spectrum(instance_id)` acquires a temporary FFT subscription, waits for a new frame and releases the subscription. It returns stereo or M/S average and peak-hold arrays, calibrated peak frequency/level, bin width and `status` with `ready` or `waiting_for_audio`. Frozen spectra retain their existing frame. FFT processing stops after all subscriptions close.

`reset_builtin_analysis(instance_id)` clears integrated/LRA statistics, maxima, history and spectrum peak hold. It accepts `master` and preserves project revision. The LUFS factory targets are −14, −16 and −23. EQ uses minimum phase with a frequency clamp at 0.49 of sample rate. Linear phase is unimplemented. The native protocol and measured scope are documented in DEVELOPMENT.md and the bridge protocol.

Stage B passes 14 feature groups and all 28 P1 regression groups after correcting a post-measurement MIDI stop revision race in the fixture. PDC aligns 42/44 cases with the two authorized dynamic exceptions. True peak uses the signed +0.2/−0.4 dB limits in EBU Tech 3341 (2023), section 2.9 Table 1 cases 15–23, printed page 9. All 27 generated signals pass. Meter events carry a 256-point logarithmic display grid, while direct telemetry and MCP retain every FFT bin. EQ XY gestures commit frequency and gain as one undo action. [EBU Tech 3341](https://tech.ebu.ch/docs/tech/tech3341.pdf)

## Built-in dynamics

`add_plugin` accepts `builtin_type="afm_limiter"`, `"afm_gate"`, `"afm_saturator"` and `"afm_multiband"` on audio/instrument tracks, parallel branches, new tracks and `track_id="master"`. These effects run in process. Read their IDs and parameter ranges with `get_plugin_parameters`, then use `set_plugin_parameters` with normalized values. All settings support the host automation modes and MIDI Learn.

`get_builtin_plugin_telemetry(instance_id)` reads reported sample latency, four per-band gain-reduction values and upward gain in dB. The new gate and multiband accept the existing sidechain routing tool. Limiter lookahead, optional gate lookahead and saturation oversampling contribute to PDC. The default gate and multiband are zero latency, and saturation with oversampling off is zero latency.

`list_sound_presets(include_factory=True)` includes the generated Chinese factory sounds. Apply them with `load_sound_preset` and save edited sounds using the existing library tools. The multiband presets include “OTT 风格”. Calling the existing list tool with its default arguments retains the user-library query.

These devices render in the React device chain with detachable application-internal panels. Native `plugin.editor` returns an embedded-editor descriptor for the frontend. Stage A acceptance and all regression results are recorded in `.runtime/builtin-plugins.json`.

The resumed stage A implementation passes all 13 feature groups. All five saturation curves at 44.1/48 kHz and +12/+24/+36 dB exceed the unchanged 20 dB alias gate (minimum 31.857 dB). The music-signal true-peak mean reduction penalty is at most 0.232 dB against the 0.5 dB gate. Wet/dry phase, complete native wrapper cost and continuous-play latency changes are now covered. The complete regression/commit gate and subsequent stages are recorded in the report.

The original full replay failed the existing fader `realtime` round-trip gate (<1600 frames). The continuation retains the failed report and adds structured measurement diagnostics. Ten consecutive repeats pass, followed by ten alternating runs each of an independently built HEAD `82adf0b` and the current build, all passing. Round-trip median and p95 differences are 0.250 ms and 0.104 ms, meeting the user's environmental-flake policy.

The continuation satisfies all 27 regression groups under the user's environmental retry policy. The raw full replay and later fader failures remain in the report with their actual values and exit codes. Each failing timing metric meets ten same-build repeats and ten alternating runs per build. The MIDI replay passes at MIDI/fader medians of 13/14.75 ms. All nine UI suites, 117 MCP tests, four deterministic observation tests and the UI build pass. PDC aligns 39/41 cases, with only the two allowed dynamic exceptions and all ten built-in cases aligned.

## MIDI editing tools

The catalog includes the native names `midi.quantize`, `midi.restore_timing`, `midi.groove_extract`, `midi.scale_quantize`, `project.key`, `midi.humanize`, `midi.legato`, `midi.velocity`, `midi.strum`, `clip.merge`, `clip.split`, `arp.set` and `arp.render`. Each mutation uses one native undo transaction. The established `quantize` and `split_clip` names remain available.

`quantize(clip_id, grid, strength=1)` retains its original defaults. Optional arguments are `grid_type`, `swing`, `capture_range`, `capture_mode`, `ends`, `random_ticks`, `seed`, `from_original`, `groove_id` and `note_indices`. Grid types are straight, triplet, dotted and project bar. Swing uses 0.5–0.75, capture_range uses quarter-note beats, and random_ticks uses 1/960 beat per tick. Capture selects notes by onset distance to the chosen grid. Set ends to `end` or `length` to quantize releases or durations. `from_original=True` recomputes from the first saved pre-quantization timing. `midi.restore_timing` restores that timing after repeated edits and save/reopen.

`midi.groove_extract(source)` accepts the existing typed `GrooveCapture` input. Use MIDI note indices or audio transient hits with a source version. Pass the returned groove ID as quantize's groove_id. The existing preview/save/apply groove tools remain available.

`project.key` queries with no settings, sets the project root/mode/fold/snap, or targets a clip override with clip_id. `inherit=True` releases that override. Reference settings are `reference_mode="auto"|"selected"|"off"` and reference_track_ids. `midi.scale_quantize` accepts optional root/mode and note_indices, otherwise uses the effective clip/project scale. Equal-distance pitch ties choose the lower MIDI note.

`midi.humanize` accepts symmetric `time`, `velocity`, `length` ranges, `time_unit="ticks"|"ms"`, seed and note_indices. `midi.legato` optionally takes length_beats for fixed length. `midi.velocity` supports fixed, ramp and scale modes, with value/end or centre/factor. `midi.strum` takes ticks per neighbouring pitch and direction up/down. Omitted note_indices means all visible notes.

`clip.merge` accepts clip_ids on one track and an optional name. It expands MIDI loops and retains rests, muted notes, channels, CC and bend. `clip.split` accepts beat, a start_beat/end_beat range, or no position to use the playhead.

`arp.set` queries with track_id alone and updates enabled, mode, rate, rate_type, gate, octaves, swing, latch, sync, rate_hz, velocity, fixed_velocity and seed. Rate is in quarter-note beats when sync is true and Hz otherwise. The pre-instrument processor reports zero latency. Tracks without an arpeggiator have no processor, and disabled arpeggiators are omitted from the audio graph. Stopped audition anchors its advancing sample clock at the current playhead and follows subsequent tempo changes. `arp.render` takes track_id and optional clip_ids/range/name while stopped. It copies the instrument track, disables the copy's arpeggiator, writes a new MIDI clip and mutes source clips in one undo step. Render timing uses the current audio sample rate. Native parameter details and snapshot fields are in [the bridge protocol](../docs/bridge-protocol.md).

The typed catalog contains 171 tools after stage C. MIDI feature acceptance and complete regression results are retained in `.runtime/midi-tools.json`.

The current run passes six feature groups in both default and test builds, all 13 native-named editing tools through the official SDK, 117 MCP tests and all 29 regression groups. MIDI realtime passed two consecutive ten-pair replays after the initial full-run latency failure, with final MIDI/fader medians of 10.5/13.5 ms under the unchanged fader-plus-1-ms gate. Stopped audition after tempo changes is sample-exact. The two specified dynamic PDC failures remain allowed. Full attempts and coverage limits are recorded in `.runtime/midi-tools.json`.

MIDI Learn uses callback-side atomic live publication and source-time message-thread automation/undo. Gate evidence, ten paired latency measurements and baseline/fixed Write timing comparisons are in `.runtime/midi-learn.json`. The UI mapping shortcut is Ctrl+Shift+M; Ctrl+M retains add-marker.

The six new tool names are `midi_map.list`, `midi_map.create`, `midi_map.update`, `midi_map.delete`, `midi_map.learn`, `midi_map.set_enabled`. List exposes project/global rows, conflicts, missing targets and pickup direction. Create takes a typed `mapping` with `source`, `target`, and optional behavior. Update takes `mapping_id` and typed `changes`; delete/enabled take `mapping_id`. Learn takes a target and optional options, or `cancel:true`; poll list after moving the controller and 250 ms idle. Normal mutations fetch/retry the current revision using the existing MCP boundary.

Sources support CC, CC14, NRPN, pitch bend, channel pressure and notes, per port/channel, with three relative CC encodings. Targets use native stable IDs or focus indexes 0–7 (sends 0–1). Defaults are project scope, Pickup, consumed input, dB-linear volume, 500 ms gesture timeout. Options include min/max, inversion, log curve, jump/scaling, toggle/momentary/trigger, forward to track, enabled and scope. Ambiguous relative movements can be overridden manually. Project matches override globals; missing targets remain listed and can recover after undo. Test injection/capture is never registered as MCP tools. The typed catalog contains 163 tools.

The controller settings page provides editable global `eight_knobs_transport` and `eight_faders` templates. Their rows use the same six MIDI tools; `bank.gain {index:0..7}` addresses the current bank's eight tracks. MCU input/output selection and extender configuration use the native `midi_controller.*` settings API, not additional MCP tools. MCU runtime bindings stay outside user mapping rows; touch signals use direct begin/end and motor feedback is suppressed while touched. Capture/latency evidence remains in `.runtime/midi-learn.json`; physical MCU hardware is unverified.

Stage B validation passes 9/9 MCU/template cases, 10/10 Stage A replay cases and all 23 regression groups, including 112 MCP tests and seven UI suites. Only the two explicitly allowed PDC dynamic-transition failures remain. Default-OFF and normal-startup injection guards pass. The previous VCA failure was proved to be block-RMS observation aliasing using the retained audio; sample-level deadline matching preserves the 40 ms gate and independent RMS checks. See [the diagnosis](../docs/realtime-output-observation.md).

| Area | Tools |
| --- | --- |
| Read | `get_project`, `get_clip_notes`, `convert_timeline` |
| Audio devices | `get_audio_devices`, `set_audio_device`, `play_test_tone` |
| Crash recovery | `get_recovery_status`, `set_autosave`, `choose_recovery_version` |
| Transport | `transport` with `play`, `stop`, `seek`, `set_loop`, `set_punch`, `set_midi_cycle`, `set_tempo`, `remove_tempo_point`, `set_tempo_map`, `set_time_signature`, `remove_time_signature`, `set_metronome` |
| Song structure | `edit_marker`, `navigate_marker`, `arrange_section` |
| Playback orders | `get_arrangement_chain`, `edit_arrangement_chain`, `audition_arrangement_chain`, `save_arrangement_project` |
| Scenes | `get_scene_grid`, `edit_scene_grid`, `trigger_scene`, `capture_scene_performance` |
| Harmony | `get_harmony`, `edit_harmony`, `preview_harmony_part`, `generate_harmony_part`, `edit_harmony_part`, `audition_chord`, `stamp_chord` |
| AI session players | `players.list`, `players.create`, `players.set`, `players.regenerate`, `players.convert`, `players.generate` |
| AI mixing & mastering | `track.polarity`, `mix.analyze`, `mix.get_plan`, `mix.audition`, `mix.apply` |
| Drum rack and patterns | `get_drum_rack`, `edit_drum_pad`, `audition_drum_pad`, `get_drum_patterns`, `preview_drum_pattern`, `edit_drum_pattern`, `place_drum_pattern` |
| Tracks | `add_track`, `delete_track`, `duplicate_track`, `update_track`, `set_mix` |
| Routing | `set_track_output`, `set_send`, `remove_send`, `set_plugin_sidechain`, `set_instrument_outputs` |
| MIDI / clips | `create_midi_clip`, `write_notes`, `set_midi_step`, `set_midi_channel`, `move_clip`, `resize_clip`, `duplicate_clip`, `split_clip`, `delete_clips`, `quantize` |
| File exchange | `import_midi`, `export_midi`; `render_and_analyze` and `export_stems` accept WAV/FLAC, sample rate and bit depth |
| Audio | `import_audio`, `set_audio_clip`, `preview_audio_crossfade`, `apply_audio_crossfade`, `render_and_analyze`, `export_stems`, `get_stem_export`, `cancel_stem_export` |
| Audio Warp | `get_audio_warp`, `edit_audio_warp` |
| Audio transients and slice-to-pads | `get_audio_transients`, `preview_transient_edit`, `apply_transient_edit` |
| Project grooves | `get_grooves`, `preview_groove_capture`, `save_groove`, `edit_groove`, `preview_midi_groove`, `apply_midi_groove` |
| Freeze and bounce | `freeze_track`, `unfreeze_track`, `bounce_track_to_audio`, `get_track_render`, `cancel_track_render` |
| Plugins | `list_available_plugins`, `scan_plugins`, `add_plugin`, `control_plugin`, `get_plugin_parameters`, `set_plugin_parameters`, `get_plugin_state`, `set_plugin_state` |
| Sound presets | `list_sound_presets`, `save_sound_preset`, `load_sound_preset`, `update_sound_preset` |
| Automation | `get_automation_params`, `write_automation` |
| Recording | `get_inputs`, `set_track_input`, `arm_track`, `record` |
| Audio takes | `get_audio_takes`, `add_audio_take`, `choose_audio_take`, `rename_audio_take`, `set_take_crossfade`, `audition_audio_take`, `stop_take_audition` |
| Project / history | `edit_history` (`undo` / `redo`), `save_project` |

Use `get_audio_devices` to inspect backends, output/input names, latency and whether
the current output appears virtual. `set_audio_device` accepts optional
`device_type`, `output`, `input`, `sample_rate` and `buffer_size`; `input=""` disables
capture. Selection persists in engine preferences and restores the prior device
if opening fails. `play_test_tone(seconds=1, frequency=440)` starts a soft sine on
the current output independently of the edit and transport. These operations do
not change the project revision or undo history. Native tests pass an isolated
`--settings-dir`; `AFM_SETTINGS_DIR` is also supported, with the flag taking precedence.

`import_midi(path, start_beat=0, adopt_tempo=False, adopt_time_signatures=False)`
imports PPQ type-0/1 files as instrument tracks in one undo action. Adopting a map
replaces it from the insertion beat onward. `export_midi(scope="project")` also
accepts track scope with track_id or clips scope with clip_ids; paths are optional
and must be new `.mid` files. Export retains absolute beats and full tempo/meter
maps without changing project revision/history. Ramps are sampled at 1/16 beat.
`render_and_analyze` and `export_stems` accept `format="wav"|"flac"`, sample_rate
44100/48000/96000, and bit_depth 24/32. FLAC is 24-bit PCM; WAV 32 is floating
point. Omitted stem bit depth chooses WAV 32 or FLAC 24. MP3 is not bundled.

Every musical position and duration is in **quarter-note beats**. A sixteenth note
is `0.25` beats, regardless of the time signature. Clip positions are absolute;
note starts are relative to the clip. Clip fade lengths are in milliseconds.
Gain uses dB (`-100..12`), pan uses `-1..1`,
and plugin values use normalized `0..1`. MIDI notes accept pitches `0..127` or
names such as `C4`, `F#3`, `Bb2`; **C4 = 60**. Velocity is `1..127`, default `100`.
The advertised schemas describe every argument and validate ranges before edits.

Use `set_audio_clip` for a single fade. Send `fade_in_ms` or `fade_in_end_beat`
to control its length, and `fade_in_curve` to select a shape. The fade-out fields
work the same way. To join two audio clips on one track, call
`preview_audio_crossfade` with their IDs, an optional `length_ms` and a `curve`
of `linear` or `equal_power`. Check the returned span and whether it was capped
by the source audio. Pass the same settings and the preview's `revision` to
`apply_audio_crossfade`. One undo restores both edges and fade settings.

Use `get_audio_transients` on a visible audio clip to find source attack times.
It waits briefly for background analysis and returns the source version,
timeline positions and relative strengths. Select the desired `source_seconds`
and send a `command` with `mode: "slice"`, `mode: "quantize"` or `mode: "pads"` to
`preview_transient_edit`. For grid correction specify `grid` in quarter-note
beats and optional `strength` from 0 to 1. Apply the same command with the
preview's `revision` and `source_version`. The operation is a single undo step.

In pads mode, preview up to 31 cut points, with optional `first_note` (36 by
default) and `mute_source` (true by default). The preview gives the MIDI mapping,
timeline beats and sample frames. Apply while stopped, then poll
`get_track_render(job_id)`. Success returns the new drum track, editable MIDI
clip and managed WAV folder. Audition with `audition_drum_pad`. Use
`cancel_track_render(job_id)` while the job is running.

Use `preview_groove_capture` with a MIDI clip ID, name and base grid. Optional
`note_indices` refer to the order returned by `get_clip_notes`. For audio,
pass `audio.source_version` and `audio.hits` from `get_audio_transients`.
Each hit has `source_seconds` and may include its measured `strength`.
Save the reviewed source with `save_groove` and the preview revision.

For MIDI, give `preview_midi_groove` a template ID and one or more targets.
Choose timing, velocity, capture range and clip or bar phase. Use the same
command and the returned revision with `apply_midi_groove` for one undoable
edit. To apply the template to audio, pass `mode: "groove"` and `groove_id`
to the transient preview and apply tools. The reviewed source version and
project revision are required for the audio apply.

Example arguments for `transport`:

```json
{"command": {"action": "set_loop", "enabled": true, "start_beat": 0, "end_beat": 16}}
```

Use `get_project` to read the project's `markers`, `time_signatures` and
`current_meter`. Use `edit_marker` to create, update or remove a point or
range. `navigate_marker(action="loop", marker_id=...)` loops the named range.
For `action="jump"`, pass a marker ID or `direction="previous"` / `"next"`.
Use `marker_id` as the range argument to `render_and_analyze` or `export_stems`.
Use `arrange_section` to move a range and close its original gap, or insert
an independent copy. `before_beat` refers to the arrangement before the edit.
Request `preview: true` to see the new position, splits and affected lanes.
To apply that preview, send its revision as `preview_revision`. The edit is
one undo step and returns the resulting marker.

```json
{"marker_id": "<range marker ID>", "operation": "copy", "before_beat": 64, "preview": true}
```

Use `edit_arrangement_chain` with `action: "save"` to save named alternatives
with ordered `marker_id` and `repeats` steps. Read the expanded timing and
revision with `get_arrangement_chain`. To replace an existing order, pass its
`chain_id` and the revision used to plan the edit. `audition_arrangement_chain`
can start at a zero-based occurrence or stop. Pass `chain_id` to
`render_and_analyze` or `export_stems`, or use `save_arrangement_project` for a
separate editable copy with its own audio assets.

Use `get_scene_grid` for stable row, track and clip IDs. Create a row with
`edit_scene_grid` and `action: "save"`. Use `action: "cell"` with a
`source_clip_id` to copy a clip or `midi_length_beats` to create an empty
MIDI cell. Edit the resulting clip with `write_notes` or `set_audio_clip`.
A scene edit can use the exact revision from the grid read.

Use `trigger_scene` with `action: "launch"` and a scene ID to play the row.
Supply a track ID to play a single cell. Choose `bar`, `beat`, `half` or
`immediate`. `stop` silences launched cells, and `return` restores the
timeline source. Both can target one track or the entire grid.

With the timeline loop off, call `capture_scene_performance` with `begin`,
trigger clips, and then `end`. Stop transport before calling `write` to
place the actual played runs as editable clips. Supply a clear `start_beat`
or omit it to append. `discard` clears an unwanted pending take.

Use `get_harmony` to read both lanes, chord qualities, scales and the project
revision. `edit_harmony` replaces the supplied lanes as a single undo step.
Keep existing chord IDs to edit their entries. Pitch classes accept numbers
0–11 or names such as `C`, `F#` and `Bb`. To create a four-beat Cmaj7/E and
set C major at beat zero, use the following arguments with the current revision.

```json
{
  "revision": 7,
  "chords": [{"start_beat": 0, "end_beat": 4, "root": "C", "quality": "major7", "bass": "E"}],
  "keys": [{"beat": 0, "root": "C", "scale": "major"}]
}
```

Call `preview_harmony_part` with a `part` containing a range and style
(`chords`, `bass` or `arp`). It returns the exact clip-local notes and the
revision. Give the same part, revision and a vacant instrument track interval
to `generate_harmony_part`. Generated MIDI follows chord edits by default.
`edit_harmony_part` can configure the pattern or detach it for manual edits.
`audition_chord` sounds a voicing through an instrument track. `stamp_chord`
adds regular MIDI notes at a clip-local beat.

Use `add_plugin` with `builtin_type: "drum_rack"` and a `new_track_name`.
Use `edit_drum_pad` with the new track ID, a MIDI note and a command such
as `{"action": "set", "path": "D:/Samples/Kick.wav"}`. The sampler copies
the file into the project. Read settings with `get_drum_rack` and test
the sound with `audition_drum_pad`.

Supply a named draft to `preview_drum_pattern`. The following arguments
preview a one-bar rhythm with an independently repeating hi-hat row.

```json
{
  "pattern": {
    "name": "Groove",
    "step_count": 16,
    "step_beats": 0.25,
    "swing": 0.12,
    "lanes": [
      {"note": 36, "steps": [{"index": 0}, {"index": 8, "velocity": 90}]},
      {"note": 42, "cycle": 3, "steps": [{"index": 1, "repeats": 2, "velocity": 72}]}
    ]
  }
}
```

Save the same draft as an `edit_drum_pattern` command with `action: "save"`
and the preview revision. Use the returned pattern ID in `place_drum_pattern`
with a destination such as `{"kind": "timeline", "start_beat": 0}` or
`{"kind": "scene", "scene_id": "<scene ID>"}`. Use `clone` with a clip ID to
make that placement unique, or `detach` to edit its individual notes.

Pass `beat` with `set_time_signature` to start a new meter at a position, or
omit it to edit the opening signature. `from_beat` moves an existing change.

Read `tempo_map` and `current_bpm` in `get_project`. The original `bpm`
field is the opening tempo. Each point sets BPM and the transition to the
following point. With `set_tempo`, omit `beat` to edit the opening tempo,
or supply `from_beat` and `beat` to move a point. `set_tempo_map` validates
and applies the entire map as one undoable edit.
`end_bpm` gives a linear ramp an independent endpoint before a jump. Omit
it when creating a point to ramp to the following point's BPM. When editing,
pass `null` to return to that behavior.

```json
{"command": {"action": "set_tempo_map", "points": [
  {"beat": 0, "bpm": 104, "transition": "step"},
  {"beat": 16, "bpm": 104, "transition": "linear"},
  {"beat": 24, "bpm": 128, "transition": "step"}
]}}
```

Call `convert_timeline` with `{"positions": {"beats": [16, 20, 24]}}`
or supply `seconds` in place of `beats`. Each result contains its beat,
elapsed seconds and instantaneous BPM.

Call `get_audio_warp(clip_id=..., waveform_points=256)` to read the original
waveform, visible source bounds, anchors and current revision. To calculate
the project beat of an anchor, add `target_beat` to `start_beat - offset_beats`.
`edit_audio_warp` accepts `enable` with optional `source_bpm`, `disable`, or
`replace_anchors` with the revision and complete anchor list. The example
sets the middle anchor at target beat 3.5 for a four-second source.

```json
{"clip_id": "<audio clip ID>", "command": {"action": "replace_anchors", "revision": 17, "anchors": [
  {"source_seconds": 0, "target_beat": 0},
  {"source_seconds": 1.65, "target_beat": 3.5},
  {"source_seconds": 4, "target_beat": 8}
]}}
```

```json
{"command": {"action": "create", "name": "Chorus", "start_beat": 32, "end_beat": 48}}
```

Example arguments for `create_midi_clip`:

```json
{
  "track_id": "<track ID from get_project>",
  "start_beat": 0,
  "length_beats": 4,
  "name": "Melody",
  "notes": [{"pitch": "C4", "start_beat": 0, "length_beats": 1, "velocity": 96}]
}
```

Use `add_track` with `kind: "group"` or `kind: "return"` to create mixer channels.
`get_project` shows each track's `output_id` and sends. `set_track_output` accepts several
source track IDs in one undoable edit. Use the return's track ID with `set_send`.
To automate its level, look for the `send:<sendId>` parameter in `get_automation_params`.

For `add_plugin`, supply exactly one of `plugin_id` (from the scanned catalog) or
`builtin_type` (`4osc`, `eq`, `reverb`, `delay`, `compressor`, `chorus`). Use
`track_id` for an existing track or `new_track_name` to insert on a new track in
one undoable action. `control_plugin` takes `instance_id` and a command
such as `{"action":"set_enabled","enabled":false}`, `{"action":"open_editor"}`
or `{"action":"remove"}`. Master supports gain/pan and external VST3 loading;
mute/solo require a regular track ID.

Use `list_sound_presets(query="pluck", favorite_only=True)` to search the same
sound library as the desktop and check plugin dependencies. Save a plugin sound
with `save_sound_preset(name="Soft Pluck", kind="device", instance_id=...)`.
For `kind="effects"` or `kind="track"`, supply `track_id` instead.
`load_sound_preset(preset_id=..., instance_id=...)` recalls the saved sound on a
compatible instance with its automation and routing intact. Use `new_track=True`
to create a track with the saved devices, or use `track_id` to apply to a track.
Effects append by default. Set `replace_effects=True` to replace that chain.
Each load is one undoable edit. `update_sound_preset` renames or stars a library entry.

`transport(command={"action":"set_midi_cycle","mode":"takes"})` saves the
project's loop recording mode. Use `overdub` to hear and layer previous passes.
`get_project` reports the mode and the MIDI take count on each recorded clip.
Use `get_midi_takes(clip_id=...)` to inspect each pass and the chosen beat spans.

Use `preview_midi_recall(track_id=...)` to find a monitored track's recent
unrecorded MIDI. The preview returns selectable performances, proposed beat
ranges, note and control counts, and overlaps. A stopped performance can be
previewed at an explicit `anchor_beat`. Pass the `preview_id` and `revision`
from the same result to `apply_midi_recall`. This writes new clips in one undo
step and preserves multiple loop passes as editable takes.

`get_track_versions(track_id=..., version_id=...)` previews the selected
arrangement version, including its clip IDs, absolute beat ranges and related
tracks. Pass its `revision` to `edit_track_versions` with a typed action.
`create` uses `track_ids`, `name` and `source` (`copy` or `empty`).
`activate` accepts several `{track_id, version_id}` targets as one undoable
switch. Use the related entries to switch a group or return each track to its
source version. `copy_clips` uses the inactive `version_id` and selected
`clip_ids` to bring material into the current version at the reviewed positions.

Use `get_track_macros(track_id=...)` for named knobs and their mapped plugin
parameters. `edit_track_macros` uses the returned revision. Configure a knob
with `mappings` containing `instance_id`, `parameter_id`, `from_value`,
`to_value` and optional `curve`. Use `set` with a `macro_id` and a normalized
`value`. Use the discovered `automation_param` with `write_automation` to
move the knob on the timeline. `capture_variation` and `recall_variation` save
and restore whole banks of stored positions.

`get_track_racks` lists the racks on a track, their branches, native plugin IDs,
and automation targets. Use its revision with `edit_track_racks` to create a rack,
add or remove a branch, move a device, or change the mix. For example, create an
`instrument` rack with the original synth in `instance_ids`, add a second branch,
then call `add_plugin` with `branch: {rack_id, branch_id}` and the second synth.
Use `control_plugin` with an individual device ID to open its original editor.
Track and effects sound presets can carry the branch layout to another project.

For instrument layers, use `edit_track_racks` with `zones_set`. Each row takes a
`branch_id` and `zone` with optional `keys`, `velocity`, `selector` ranges and
`transpose`. Each range has `low`, `high` and optional `fade_in` and `fade_out`.
`preview_rack_note` returns the destination layers, pitch, and adjusted velocity.
Use `selector_set` with an integer position from 0 to 127, or pass the discovered
`selector.param` to `write_automation` with normalized values from 0 to 1.

`edit_midi_take` supports `choose`, `rename`, `audition` and `stop_audition`.
For `choose` and `audition`, omit both bounds to use the available recording or
pass both `start_beat` and `end_beat` in absolute project beats.

The server reads the latest revision for each native mutation and assigns a fresh
UUID. A `Project changed` response triggers one state refresh and one new logical
attempt. A transport failure triggers one retry with the **same ID, parameters
and revision**, so a lost reply cannot duplicate a successful edit. Note additions
are rebuilt from the refreshed clip on conflict. Other host errors are reported.
If both transport attempts fail, inspect the project before repeating the tool:
the native host may already have applied the request.

`update_track`, `set_mix` and `set_plugin_parameters` can issue several native
requests because the bridge has no batch command for these operations. Each has
its own revision check and undo transaction. Inputs are validated first, and a
later failure reports the number of completed changes. `write_notes` and
`delete_clips` each use one native transaction.

`scan_plugins` starts a scan job: `.vst3` and `.dll` paths select a single plugin, other
paths select a folder, and omission selects configured VST2/VST3 folders. Inspect
`get_project.jobs` for running/recent job results (scan failures show a count and
the first ten failures). `render_and_analyze` defaults to beat 0 through the last
clip, polls `jobs.get` for up to five minutes, and returns a WAV path plus
`peak_dbfs` and `rms_dbfs`. Silent audio uses the JSON string `"-inf"`. A timeout
reports the existing job ID; it does not submit another render. Network I/O runs
off the MCP event loop so discovery and other requests remain responsive.

`get_plugin_scan_paths` reads configured folders; `set_plugin_scan_paths(paths=[...])`
replaces them without changing the project. Empty disables default folder scanning.
Catalog rows expose `format`, `architecture`, `defaultIsolationMode` and optional
`isolationWarning`. Native VST2 defaults to per-instance isolation; VST3 retains
its main-process default. Unsupported DLLs are rejected without loading.
The catalog prefers VST3 by compatibility CID, then normalized vendor/name.
`list_available_plugins(show_all_formats=True)` overrides filtering;
`set_plugin_scan_paths(show_all_formats=True)` persists the preference without changing paths.
`convert_plugin_to_native_vst2(instance_id=...)` explicitly converts one recognized
Ildaeil/Carla VST2 state after its DLL is scanned. Stop playback first. The operation
retains the instance ID, position, bypass and safely mapped automation and supports undo.
Unknown/multiple plugins or unmapped state return a reason without replacement.

`export_stems(mode="mix_stems")` queues time-aligned stereo WAVs for the channels
feeding the master, including groups and returns. `mode="tracks"` queues the
individual source tracks with their inserts, levels and automation. Both modes
accept optional track IDs, start and end beats, sample rate (44100, 48000 or 96000),
bit depth (24-bit PCM or 32-bit float), and a tail when the range reaches the
last clip. By default the batch includes a separate full master reference.
Poll `get_stem_export(job_id)` for progress, the published folder and file paths.
`cancel_stem_export(job_id)` discards an unfinished batch.

Use `transport` with `set_loop`, then arm an audio track and call `record` to
capture cycle takes. The loop must be at least two seconds. When recording
stops, `get_project` reports take stacks. `get_audio_takes` lists the source
files, each take's available absolute beat range and the currently chosen
sections. `choose_audio_take` applies a range in one reversible edit.
`audition_audio_take` plays a source on the local audio device while transport
is stopped, independently of the project mix and undo history.

For automatic punch recording, set the markers with `transport` and
`set_punch`, then call `record` on armed audio or instrument tracks. This
command sets one bar of playback on either side of beats 16–18.

```json
{"command": {"action": "set_punch", "enabled": true, "start_beat": 16, "end_beat": 18, "pre_roll_bars": 1, "post_roll_bars": 1, "count_in": true, "midi_mode": "replace"}}
```

`midi_mode="replace"` keeps the original and punch as MIDI takes when one
compatible clip covers the range. Use `midi_mode="layer"` to keep a separate
MIDI clip. `get_midi_takes` reports the actual captured bounds and distinguishes
the original, punch and cycle takes. `get_project` reports the settings and
phase. The edit commits at punch-out even when the transport continues playing
for post-roll. One undo restores the arrangement before the pass.

`freeze_track` renders a stopped, disarmed track while preserving its clips and
devices inside the project. Choose `mode="instrument"` to leave following effects
live, or use `pre_fader` to commit the inserts as well. `unfreeze_track` restores
the original editable track. `bounce_track_to_audio` creates an editable audio
track, optionally restricted by both beat bounds. A whole-track bounce defaults
to muting the source. The new track copies live mix controls and sends.
Poll `get_track_render(job_id)` for the published track, clip, and WAV. Use
`cancel_track_render(job_id)` before publication. A project change before the
job finishes prevents a stale bounce or freeze from modifying the project.

`get_project` shows `sidechain_channels` and `sidechain_source_track_id` on
supported inserts. Use `set_plugin_sidechain(instance_id, source_track_id)`
to route a post-fader detector signal, or pass `null` as the source to clear
the route. Set the effect's own external detector mode with
`get_plugin_parameters` and `set_plugin_parameters` when its controls require it.

`get_project` lists available `output_buses` for VST3 instruments. Use
`set_instrument_outputs(instance_id, bus_indices)` to enable the chosen
additional buses, or pass an empty list to disable them and keep their mixer
settings. The result includes receiving track IDs. Use `set_midi_channel` or
the optional `midi_channel` on `create_midi_clip` to address instrument parts.

For Claude Desktop, merge this entry into the file opened by **Settings →
Developer → Edit Config** (usually `%APPDATA%\Claude\claude_desktop_config.json`
on Windows), then fully restart Claude Desktop. Adjust these absolute paths for
your checkout and Python installation. See the [MCP local server guide](https://modelcontextprotocol.io/docs/develop/connect-local-servers).

```json
{
  "mcpServers": {
    "ai-for-music": {
      "command": "E:/Tools/Python/python.exe",
      "args": ["D:/Workplace/AI for Music/ai/mcp_server.py"],
      "env": {
        "AI_FOR_MUSIC_ENDPOINT": "D:/Workplace/AI for Music/.runtime/session.json"
      }
    }
  }
}
```

For Claude Code, use this project `.mcp.json` configuration and check the
connection with `/mcp`. The per-server timeout leaves room for five-minute
renders and connection retries. See [Claude Code's MCP configuration and timeouts](https://code.claude.com/docs/en/mcp).

```json
{
  "mcpServers": {
    "ai-for-music": {
      "type": "stdio",
      "command": "E:/Tools/Python/python.exe",
      "args": ["D:/Workplace/AI for Music/ai/mcp_server.py"],
      "timeout": 600000,
      "env": {
        "AI_FOR_MUSIC_ENDPOINT": "D:/Workplace/AI for Music/.runtime/session.json"
      }
    }
  }
}
```

The endpoint environment variable is optional; the default is the repository's
`.runtime/session.json`. `HostClient` reads authentication from that file.
`ai/client.py` retains its existing `request` / `call` API and response envelopes.
The old MCP names (`edit_project`, `get_session`, `list_plugins`, `get_job`) have
been replaced by the typed catalog. Consumers of those names must migrate.
Run the mocked unit tests and real SDK stdio discovery test from the repo root:

```powershell
python -m unittest ai.test_mcp_tools -v
```

Tests use `HostClient` mocks for request shapes, validation, conflicts, lost
replies, concurrent-note preservation, batch failures and render jobs. The stdio
test launches the actual server, completes the MCP handshake, discovers the 211
tools and checks a validation error without needing a running DAW. Native audio
rendering and the new bridge commands require a built host and are not exercised
by this suite.

P1 automation mode tools: `get_track_automation_mode(track_id)`
and `set_track_automation_mode(mode, track_ids=None, all_tracks=False, glide_ms=None)`.
Choose exactly one of track_ids or all_tracks=True; stop playback before setting.
`get_automation_params` includes each parameter's mode, writing state, writable flag and restriction message.
`write_automation` remains explicit whole-curve replacement. Read is the default;
Off skips curves, Touch writes until release, Latch until stop after first touch,
Write throughout playback. Latch/Write keep their saved mode after stopping.
Glide defaults to 50 ms and one completed playback pass is one curve undo step.

Native plugin-origin edits use source playhead timestamps, including isolated
VST3/VST2 gestures. Native acceptance covers delayed delivery at the 10 ms bound.

## Folder tools

`create_folder(name, track_ids, folder_type, parent_id)` creates an organizational or summing folder. `add_tracks_to_folder` and `remove_tracks_from_folder` move complete subtrees. `set_folder_collapsed` controls arranger/mixer visibility. `set_folder_type` converts routing, restoring original outputs when members leave summing ancestry. Remove folder plugins before converting to organizational. `delete_folder(folder_id, mode)` requires `keep_tracks` or `delete_tracks`. Each mutation is one undo step. `get_project` includes `folder_id`, `folder_depth`, folder type, collapsed state and direct children.

Folder move/duplicate uses the track commands and includes descendants. Folder freeze is rejected, freeze individual members. Track stems skip folder headers. Selecting an organizational folder expands eligible descendants. Mix stems treat top-level summing folders as buses.

## VCA tools

`create_vca(name, track_ids)` returns `vca_id`. `assign_vca` and `unassign_vca` accept a VCA ID and track IDs, including folder and VCA heads. `set_vca_gain(vca_id, db)` changes the control offset. `delete_vca` releases control and preserves tracks. `combine_vca` requires stopped playback and writes lost control curves into member gain envelopes before removing the VCA. All six commands use the existing revision, retry and undo boundary.

VCA offsets span silence (`-100`) through +12 dB per controller. The aggregate of controllers, ancestors and combined envelopes is capped at +24 dB in a hidden, zero-latency member gain processor with 15 ms smoothing. Member faders retain their +6 dB maximum. Pre-fader sends retain their original signal, and post-fader sends follow VCA gain. `get_project` reports `vca_gain_limited` alongside effective gain when the aggregate reaches its limit.

Use normal track automation-mode tools and the `volume` automation target for VCA automation. `get_project` includes VCA direct members, resolved controllers and effective gain. Combine envelopes appear as `vca:<envelopeId>` member targets. Multiple distinct VCA ancestors add once in dB, while member faders retain their own values. The six folder tools and six VCA tools bring the typed tool catalog to 143 entries before the six MIDI Learn tools (149 total).


### Audio stem separation

`stems.separate(clip_id, mode=None, quality="fast", lossless=True, tier=None)` returns a job ID.
Modes are four, vocals (vocals + accompaniment), and instrumental (accompaniment only).
The fast and quality tiers use bundled SCNet INT8 and SCNet-large INT8. The vocals tier
uses Kim Mel-Band RoFormer and defaults to vocals mode. Legacy `quality="high"` still selects
SCNet-large when tier is omitted. Use `stems.models_status()` for model sizes and availability,
and explicitly call `stems.model_download(id)` to download or resume an optional model.
Poll `stems.status(job_id)` for separation and download progress, or `stems.cancel(job_id)`.
Completion creates managed Assets and aligned child tracks in an organizational folder, preserves
clip fades/gain, and mutes the original clip in one undo transaction. Cancellation/failure leaves
no partial result; changed source/project is rejected. Lossless assigns the residual to other or
accompaniment. Training-data restrictions are distinct from the explicitly MIT pretrained weights.
See [SCNet design, sources and gates](../docs/stem-separation.md).

### Smart Tempo

`tempo.detect_curve(clip_id, beats_per_bar=None)` starts a read-only isolated worker job for
visible audio or MIDI clips and returns `{jobId}`; poll with `get_analysis_job(job_id)` or cancel
with `cancel_audio_analysis(job_id)`. `tempo.adapt_to_clip(clip_id, job_id=None, other_content="time")`
writes integrated per-beat tempo intervals and a meter anchor at the first detected downbeat in one
undo transaction while preserving absolute playback timing of the source and other clips by default
(`other_content="bars"` uses timeline beat remapping). `tempo.conform_clip(clip_id, job_id=None, target_beat=None)`
conforms audio clips through pitch-preserving Warp anchors and MIDI clips through piecewise beat
mapping in one undo transaction.

### White-box AI Mixing & Mastering Assistant

`track.polarity(track_id, inverted)` toggles 180-degree polarity inversion on any audio/instrument/group/folder
track or `"master"` in one undo transaction. `mix.analyze(goal="balanced", ceiling_dbtp=-1.0, target_loudness_lufs=None, ...)`
starts an isolated `--mix-worker` subprocess that renders post-insert/pre-fader stems plus the return/bus
residual, runs ITU-R BS.1770-4 / EBU R128 loudness & 4x oversampled true-peak diagnostics, Kick–808 event-gated
sub-120 Hz phase alignment, directional cross-track masking analysis, persistent narrowband resonance detection,
and a deterministic multi-objective white-box coordinate/Powell solver with 70%/30% fit/holdout generalization
pruning. Poll `mix.get_plan(job_id=None)` for diagnostics and explainable `changes`, audition with static
loudness-matched 15 ms crossfade via `mix.audition(mode="before"|"after"|"reference"|"off", loudness_match=True)`,
and commit all or selected `change_ids` onto native mixer controls and built-in DSP plugins in a single undo
transaction with `mix.apply(job_id=None, change_ids=None)` (stale plans after project edits are rejected).
Combined with Smart Tempo and AI session players, the typed catalog contains 211 entries.

### MIDI Logical Editor (Transform)

`midi_logical(targets, mode=None, conditions=None, actions=None, preset_name=None, preview=False, seed=0)` filters and transforms notes across 1–128 MIDI clips in one undo step (`select`, `transform`, `delete`, `copy`), or previews matched indices, transformed visible notes, and clamped note counts when `preview=True` without changing `revision` or undo history. `midi_logical_presets()`, `midi_logical_preset_save(name, preset)`, and `midi_logical_preset_delete(name)` manage the 14 built-in Chinese factory presets and up to 200 cross-project user presets.
