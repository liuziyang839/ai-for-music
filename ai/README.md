# AI for Music — MCP Server Reference

`ai/mcp_server.py` connects MCP-compatible AI assistants to a running **AI for Music** desktop session over `stdio` (using the official MCP Python SDK), providing structured tools to read song sections, harmony, tracks, and MIDI notes, and to apply version-checked, undoable edits in place.

---

## Connection & Security Model

1. Start the **AI for Music** desktop host first so it writes `.runtime/session.json` in the active workspace (containing a `127.0.0.1`-bound ephemeral port and per-session token).
2. Generate a ready-to-use local MCP client config from the repository root:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1
   ```
3. Merge the generated `ai/mcp-config.local.json` entry into your MCP client configuration.

### Example: Claude Code / Generic MCP Client (`.mcp.json`)

```json
{
  "mcpServers": {
    "ai-for-music": {
      "type": "stdio",
      "command": "python",
      "args": ["E:/Workplace/AI for music/AIForMusic-Dev/ai/mcp_server.py"],
      "timeout": 600000,
      "env": {
        "AI_FOR_MUSIC_ENDPOINT": "E:/Workplace/AI for music/.runtime/session.json"
      }
    }
  }
}
```

> The server automatically prepends the repository's `.tools/python` directory to `sys.path`. If running in a standalone Python environment, install dependencies via `python -m pip install -r ai/requirements.txt`.

---

## Conventions & Concurrency Semantics

- **Musical Time**: Positions and durations are expressed in **quarter-note beats** (`0.25` = one sixteenth note regardless of meter). Clip start beats are timeline-absolute; note start beats are clip-relative. Clip fades use milliseconds.
- **Pitch & Levels**: MIDI pitches accept integers `0..127` or scientific pitch names (`C4 = 60`, `F#3`, `Bb2`); velocity is `1..127` (default `100`). Track gain uses dB (`-100..12`), pan uses `-1..1`, and plugin parameters use normalized `0..1` values alongside physical metadata from `get_plugin_parameters`.
- **Optimistic Concurrency & Idempotency**: Every mutating command checks the project `revision` and carries a request UUID. On a `Project changed` conflict, the MCP layer refreshes state once and retries cleanly; on a transport drop, it retries with the identical UUID and revision so a lost reply never duplicates an edit.
- **Native Undo**: Standard arrangement, MIDI, routing, automation, and device mutations commit as single native undo steps in the DAW (`edit_history` supports `undo` / `redo`). Read-only queries, auditions, exports, and device preference updates do not increment `revision` or pollute the undo stack.

---

## Tool Reference by Domain

| Domain | Tools |
| --- | --- |
| **Session, Audio Devices & Recovery** | `get_project`, `get_clip_notes`, `convert_timeline`, `get_audio_devices`, `set_audio_device`, `play_test_tone`, `get_recovery_status`, `set_autosave`, `choose_recovery_version` |
| **Transport, Structure & Arrangement** | `transport`, `transport.metronome_target`, `edit_marker`, `navigate_marker`, `arrange_section`, `get_arrangement_chain`, `edit_arrangement_chain`, `audition_arrangement_chain`, `save_arrangement_project`, `edit_history`, `save_project`, `render_and_analyze` |
| **Scene Grid & Follow Actions** | `get_scene_grid`, `edit_scene_grid`, `trigger_scene`, `capture_scene_performance`, `scene.follow_set`, `scene.follow_seed` |
| **Harmony, Chord Pads & Session Players** | `project.key`, `get_harmony`, `edit_harmony`, `preview_harmony_part`, `generate_harmony_part`, `edit_harmony_part`, `audition_chord`, `stamp_chord`, `chordpads_get`, `chordpads_set`, `chordpads_suggest`, `chordpads_trigger`, `players.list`, `players.create`, `players.set`, `players.regenerate`, `players.convert`, `players.generate` |
| **Tracks, Versions, Macros, Racks & Modulators** | `add_track`, `delete_track`, `duplicate_track`, `update_track`, `track.enable`, `track.polarity`, `set_mix`, `get_track_versions`, `edit_track_versions`, `get_track_macros`, `edit_track_macros`, `get_track_articulations`, `set_track_articulations`, `get_clip_articulations`, `set_clip_articulation`, `get_track_racks`, `edit_track_racks`, `preview_rack_note`, `modulator_get`, `modulator_configure`, `modulator_remove`, `freeze_track`, `unfreeze_track`, `bounce_track_to_audio`, `get_track_render`, `cancel_track_render` |
| **Folders, VCA, Routing, Cue Mix & Automation** | `create_folder`, `add_tracks_to_folder`, `remove_tracks_from_folder`, `set_folder_collapsed`, `set_folder_type`, `delete_folder`, `create_vca`, `assign_vca`, `unassign_vca`, `set_vca_gain`, `delete_vca`, `combine_vca`, `set_track_output`, `set_send`, `remove_send`, `set_plugin_sidechain`, `set_instrument_outputs`, `cue.get`, `cue.add`, `cue.set`, `cue.remove`, `cue.send_set`, `cue.copy_main`, `cue.listen`, `render.cue`, `get_track_automation_mode`, `set_track_automation_mode`, `get_automation_params`, `write_automation` |
| **MIDI Clips, Musical Tools, Patterns & Logical Editor** | `import_midi`, `export_midi`, `create_midi_clip`, `set_midi_channel`, `write_notes`, `set_midi_step`, `move_clip`, `resize_clip`, `duplicate_clip`, `split_clip`, `clip.split`, `clip.merge`, `delete_clips`, `quantize`, `midi.quantize`, `midi.restore_timing`, `midi.groove_extract`, `midi.scale_quantize`, `midi.humanize`, `midi.legato`, `midi.velocity`, `midi.strum`, `midi.note_chance_set`, `arp.set`, `arp.render`, `pattern.get`, `pattern.save`, `pattern.lane_set`, `pattern.lane_remove`, `pattern.place`, `pattern.move_instance`, `pattern.duplicate_instance`, `pattern.trim_instance`, `pattern.remove_instance`, `pattern.make_unique`, `pattern.detach`, `pattern.remove`, `pattern.from_clips`, `midi_logical`, `midi_logical_presets`, `midi_logical_preset_save`, `midi_logical_preset_delete` |
| **Sampler, Drum Machine, Patterns & Grooves** | `get_sampler`, `load_sampler`, `get_drum_rack`, `list_builtin_drum_kits`, `load_builtin_drum_kit`, `activate_drum_outputs`, `set_drum_pad_send`, `edit_drum_pad`, `audition_drum_pad`, `get_drum_patterns`, `preview_drum_pattern`, `edit_drum_pattern`, `place_drum_pattern`, `get_grooves`, `preview_groove_capture`, `save_groove`, `edit_groove`, `preview_midi_groove`, `apply_midi_groove` |
| **Recording, Takes, Audio Editing, Warp & Transients** | `get_inputs`, `set_track_input`, `arm_track`, `record`, `import_audio`, `set_audio_clip`, `clip_normalize`, `preview_audio_crossfade`, `apply_audio_crossfade`, `get_audio_takes`, `add_audio_take`, `choose_audio_take`, `rename_audio_take`, `set_take_crossfade`, `audition_audio_take`, `stop_take_audition`, `get_midi_takes`, `edit_midi_take`, `preview_midi_recall`, `apply_midi_recall`, `get_audio_warp`, `edit_audio_warp`, `get_audio_transients`, `preview_transient_edit`, `apply_transient_edit` |
| **Plugins, Isolation, Telemetry, Presets & MIDI Learn** | `list_available_plugins`, `scan_plugins`, `get_plugin_scan_paths`, `set_plugin_scan_paths`, `add_plugin`, `control_plugin`, `get_plugin_parameters`, `set_plugin_parameters`, `get_plugin_state`, `set_plugin_state`, `read_plugin_isolation`, `set_plugin_isolation`, `reload_plugin`, `convert_plugin_to_native_vst2`, `get_builtin_plugin_telemetry`, `get_builtin_spectrum`, `reset_builtin_analysis`, `list_sound_presets`, `save_sound_preset`, `load_sound_preset`, `update_sound_preset`, `midi_map.list`, `midi_map.create`, `midi_map.update`, `midi_map.delete`, `midi_map.learn`, `midi_map.set_enabled` |
| **Audio Analysis, Smart Tempo, Stem Separation, Pitch/ARA & Mix Assistant** | `analysis.audio_to_midi`, `analysis.tempo`, `analysis.key`, `get_analysis_job`, `cancel_audio_analysis`, `analysis.apply_midi`, `analysis.apply_tempo`, `analysis.apply_key`, `tempo.detect_curve`, `tempo.adapt_to_clip`, `tempo.conform_clip`, `stems.separate`, `stems.models_status`, `stems.model_download`, `stems.status`, `stems.cancel`, `export_stems`, `get_stem_export`, `cancel_stem_export`, `pitch.analyze`, `pitch.get`, `pitch.edit`, `pitch.quantize`, `pitch.split`, `pitch.merge`, `pitch.reset`, `pitch.bounce`, `pitch.render`, `pitch.cancel`, `ara.plugins`, `ara.get`, `ara.enable`, `ara.disable`, `ara.editor`, `mix.analyze`, `mix.get_plan`, `mix.audition`, `mix.apply` |
| **Sample Library & TOMI Composition Plans** | `search_sample_library`, `get_sample_library`, `tomi_guide`, `tomi_validate`, `tomi_build`, `tomi_export`, `measure_structure_consistency`, `melody_skeleton`, `change_texture`, `transcribe_piano` |

---

## Common Workflow Examples

### 1. Inspect Sections & Edit a Section-Scoped MIDI Clip
1. Call `get_project` to inspect `markers` (e.g., locate `Chorus 2` beat bounds), `tracks`, and clip IDs.
2. Call `get_clip_notes(clip_id=...)` to inspect the existing notes inside the target clip.
3. Apply a scoped note edit in a single undo step via `write_notes`:
   ```json
   {
     "clip_id": "<target clip ID>",
     "replace": true,
     "notes": [
       {"pitch": "E2", "start_beat": 0.0, "length_beats": 0.75, "velocity": 100},
       {"pitch": "E2", "start_beat": 1.5, "length_beats": 0.5, "velocity": 92},
       {"pitch": "G2", "start_beat": 2.0, "length_beats": 1.0, "velocity": 98}
     ]
   }
   ```
4. Revert anytime with `edit_history(action="undo")`.

### 2. Built-in Instruments, Effects & Loudness Telemetry
- Insert built-in devices with `add_plugin(builtin_type=..., track_id=...)`:
  - Instruments: `afm_synth`, `afm_multisample`, `afm_drumsynth`, `afm_epiano`, `afm_organ`, `afm_physmod`, `afm_granular`, `4osc`, `afm_sampler`, `afm_drum_machine`, `drum_rack`
  - `afm_drumsynth` synthesises eight drums in real time (kick, snare, clap, closed/open hat, low/mid/high tom) on the General MIDI drum notes (36, 38, 39, 42, 46, 41, 45, 48; also 35, 40, 44, 43, 47, 50). Each drum has `<drum>Pitch` Hz, `Sweep` st, `SweepTime` ms, `Decay` ms (−60 dB point), `Tone` Hz (noise filter), `Noise` %, `Drive` dB, `Level` dB and `Pan` (ids such as `kickPitch`, `snareNoise`, `hatOpenDecay`, `tomLowTone`); globals `gain`, `velocity`, `choke` (closed hat cuts the open hat) and `tune`. 11 factory kits (808, 909, Trap, Techno …) via `list_sound_presets(query='鼓合成器', include_factory=True)`. Telemetry gives each drum's envelope level (`drumLevels`) and hit counts. Renders are repeatable sample for sample.
  - `afm_epiano` is a physical-model electric piano: `model` 0 = tine (electromagnetic pickup, like a Rhodes Mark I, keys E1–E7) or 1 = reed (electrostatic pickup, like a Wurlitzer 200A, keys A1–C7). `voicing` % sets the tine's or reed's rest offset from the pickup (a centred tine loses its fundamental), `bark` % how far a full-velocity strike swings into the pickup's nonlinearity, `bell` dB and `bellDecay` ms the second cantilever mode at 6.267 f0, `decay` s the fundamental's −60 dB time at middle C (halving every two octaves up), `release` ms the damper; `velocity` (hammer = v^s), `bass`/`treble` dB shelves at 200 Hz / 2 kHz, `drive` dB, `tremRate` Hz, `tremDepth` %, `tremMode` (0 stereo pan like the Suitcase, 1 level), `tune` cents, `gain` dB. Sustain pedal (CC 64) holds released keys. 10 factory sounds via `list_sound_presets(query='电钢琴', include_factory=True)`. Telemetry lists the sounding keys with their levels (`notes`) and the pedal.
  - `afm_physmod` is a physical model of plucked strings and struck bodies. `model` 0 = plucked string: an extended Karplus-Strong loop tuned exactly by an allpass, the fundamental decaying in `decay` s (T60 at middle C, halving every two octaves up), `damping` % making the upper harmonics die faster (loss filter (1 - S) + S z^-1), started from an ideal pluck at `position` % (harmonics k with k·position whole are missing) rounded by the pick's `hardness` %. `model` 1 = struck: modal synthesis of `material` 0 tuned bar 1:4:10 (marimba), 1 free bar (Euler-Bernoulli ratios), 2 Hemony bell, 3 circular membrane (Bessel zeros); a half-sine mallet of contact 0.5-8 ms set by `hardness`, `position` weights each mode by |sin(pi k p)|, mode T60 = decay · ratio^(-2·damping). Both: `body` % (resonances at 98/204/412 Hz), `release` ms, `velocity`, `tone` dB (2 kHz shelf), `spread` % (pans notes by pitch), `gain` dB, `tune` cents. 10 factory sounds via `list_sound_presets(query='物理建模', include_factory=True)`. Telemetry lists the sounding notes (`notes`) and the live scope.
  - `afm_granular` builds textures from clouds of grains. `source` 正弦/扫频/弦乐/人声/钟/风 are built in (root C4; the sweep is 130.81 * 8^u Hz at position u) and 导入 plays an audio file loaded with `load_granular_source(instance_id, path)` (mono, resampled, first 30 s, saved with the project, undoable). Grains of `size` ms are spawned `density` per second (intervals scaled by 1 + `jitter` * (u - 0.5)), Tukey-windowed with taper `shape` %, read around `position` % plus `scan` %/s of movement and `spray` % of random offset, played at 2^((note - 60 + `pitch`) / 12) with `detune` cents of random spread and panned within `spread` %; overlap is normalised by 1 / sqrt(density * size). `attack`/`release` ms, `velocity`, `tone` dB, `gain` dB. 10 factory sounds via `list_sound_presets(query='颗粒纹理', include_factory=True)`. Telemetry lists the sounding grains (`grains`: read head, rate, pan), the source overview and the imported file.
  - `afm_organ` models a Hammond B-3: 91 sine tonewheels at the real gear ratios (A = 440 Hz; other notes within a cent of equal temperament), 61 keys C2–C7 with the B-3 foldback, nine drawbars `db16` `db513` `db8` `db4` `db223` `db2` `db135` `db113` `db1` (0–8, 3 dB a step; organists' "888000000" order), single-trigger `perc` with `percHarmonic` (0 second, 1 third), `percDecay` ms (T60) and `percLevel` dB (the 1' drawbar is silent while it is on), `click` % (contact stagger and switching), `vibrato` (0 off, 1–3 V1–V3, 4–6 C1–C3: a 7 Hz scanner), `leakage` dB, `drive` dB (Leslie preamp) and a Leslie 122 model: `leslie` 0 off, 1 slow, 2 fast (horn 48/400 rpm, drum 40/340 rpm, 800 Hz crossover; mod wheel CC 1 ≥ 64 = fast), `hornRamp` and `drumRamp` s (90 % of a speed change), `width` degrees between the two microphones. 10 factory registrations via `list_sound_presets(query='音轮风琴', include_factory=True)`. Telemetry gives the held keys (`keysHeld`), the percussion envelope and the horn/drum speeds and angles.
  - `afm_synth` exposes ~250 parameters by ID (`a.table`, `f1.cutoff`, `env2.decay`, `lfo1.rate`, `m1.target` ...). Set them by value or by choice label, e.g. `set_plugin_parameters(values=[{parameter_id: 'f1.type', choice: '梯形低通'}, {parameter_id: 'f1.cutoff', value: 800}])`; 64 factory sounds are available as presets. `quality` = 高品质 2x runs the voices at twice the sample rate (less aliasing).
  - `afm_multisample` plays SFZ/SF2 instruments: `list_multisample_library(query='piano')`, then `load_multisample_instrument(instance_id, path, program=0)` (waits until loaded; `list_soundfont_presets(path)` for SF2 program indexes) and `get_multisample_instrument` for regions, keyswitches, problems and the key map. Its 29 parameters shape the playing style (`ampMode` 文件/自定义, `releaseScale`, `filter`, `brightness`, `velocity`, `pedal`, `releaseTriggers`, `roundRobin` ...); 16 factory styles are listed under `list_sound_presets(query='多采样')`.
  - `set_synth_wavetable(instance_id, oscillator='a', ...)` gives an oscillator its own wavetable: import audio (`path`, pitched resynthesis or Serum-style `windows`), raw single cycles (`cycles`), or AI-designed spectra (`harmonics` keyframes, e.g. `[[1, 0, .33], [1, .5, .5, .25]]`). Tables are band-limited, saved with the project and undoable; scan them with `a.position`.
  - `set_synth_fx_order(instance_id, order=['eq','dist','comp','chorus','phaser','delay','reverb'])` reorders the FX chain, which now includes a 3-band EQ (`eq.*`) and an OTT-style 3-band up/down compressor (`comp.*`).
  - `randomize_synth(instance_id, style='pad'|'bass'|..., amount=1, groups=[...], seed=)` makes a constrained, level-balanced random sound (or nudges the current one with a small amount).
  - `match_synth_sound(instance_id, path=...)` searches oscillators, filter, envelopes and FX so one held note resembles a recording (about 10 s; applied as one undo step), reporting the distance before and after.
  - `set_synth_tuning(instance_id, edo=19)` or `scala_text=` / `scala_path=` microtunes the synth (Scala .scl, any root note/frequency). The `mpe` parameter turns on MPE: channels 2-16 carry per-note pitch bend (`mpeBendRange`), pressure (源 触后) and CC74 slide (源 MPE 滑动).
  - `set_synth_lfo_shape(instance_id, lfo=1, points=[[0, 0], [.5, 1, .3], [1, 0]])` or `steps=[1, -1, .5, 0]` draws an LFO (breakpoints with bend, or a step sequence with optional glide). With `lfo1.mode = 单次` it is a multi-segment envelope (MSEG).
  - Sidechain: `set_plugin_sidechain` (one post-fader source) or `set_plugin_sidechain_sources` (up to 8 sources, each with detector gain and a pre/post-fader tap).
  - Latency: `get_latency_report` reads the whole signal chain: per-track plugin latency, sidechain waits, where buses/returns/the master align arrivals, the total (cross-checked with the running engine) and the audio device.
  - Monitoring: `get_monitor` / `set_monitor` control the main output's monitor section (stereo, mono, side, left, right, swap; level, dim, cut) and `set_monitor_reference` loads a reference song that plays in time with the transport, loudness-matched to the mix. Listening only: renders, exports, master meters and undo are untouched.
  - Mixer snapshots: `save_mixer_snapshot`, `list_mixer_snapshots`, `compare_mixer_snapshot`, `recall_mixer_snapshot` (all or only levels/pans/mutes/polarity/delay/sends/plugins, optionally for some channels; one undo step, automated values skipped) and `edit_mixer_snapshot`.
  - Channel tools: `listen_to_channel` (AFL/PFL listen on the monitor, nothing in the mix changes), `set_track_delay` (-250..+250 ms, part of the mix), `set_solo_safe`, and `match_eq` (learn a track's spectrum on an `afm_spectral_eq`, then fit its eight bands to a reference; the equaliser's `phase` parameter switches to linear phase).
  - Offline rendering for experiments: `ai/afm_fx.py` runs audio through the same built-in DSP without a host (`render`, `sweep`, `render_many`).
  - Effects & Meters: `afm_spectral_eq`, `afm_compressor`, `afm_multiband`, `afm_limiter`, `afm_gate`, `afm_deesser`, `afm_transient`, `afm_saturator`, `afm_imager`, `afm_reverb`, `afm_delay`, `afm_modulation`, `afm_utility`, `afm_dynamic_eq`, `afm_convolution` (load files with `load_impulse_response`), `afm_amp`, `afm_tape`, `afm_auto_filter`, `afm_tremolo`, `afm_lofi`, `afm_lufs`, `afm_spectrum`, `eq`, `compressor`, `reverb`, `delay`, `chorus`
- Read integrated/short-term LUFS, LRA, true peak, or EQ response curves via `get_builtin_plugin_telemetry(instance_id="master")` or `get_builtin_spectrum(instance_id=...)`.

### 3. Background Analysis, Stem Separation & White-Box Mix Solver
- **Audio Analysis & Smart Tempo**: Start isolated background workers with `analysis.audio_to_midi`, `analysis.tempo`, `analysis.key`, or `tempo.detect_curve(clip_id)`, poll `get_analysis_job(job_id)`, then commit explicitly (`analysis.apply_midi`, `tempo.adapt_to_clip`, `tempo.conform_clip`).
- **Stem Separation**: Call `stems.separate(clip_id, tier="fast"|"quality"|"vocals")`, poll `stems.status(job_id)`, and receive aligned child stem tracks inside an organizational folder as one undoable edit.
- **White-Box Mix Assistant**: Run `mix.analyze(goal="balanced", ceiling_dbtp=-1.0)`, inspect explainable parameter changes with `mix.get_plan()`, toggle click-free loudness-matched A/B auditioning with `mix.audition(mode="after")`, and commit selected `change_ids` via `mix.apply()`.

### 4. Whole-Song Arrangement from a TOMI Plan
- Call `tomi_guide()` for the plan format plus the project tempo, key and sample-library categories.
- Write a plan (Structure, Sections, Tracks, Clips, Transformations, Links) and check it with `tomi_validate(plan)`; fix every reported `errors[].path` and retry.
- `tomi_build(plan, bpm=120, key="A minor", dry_run=True)` shows the ranked sample and instrument choices; the same call without `dry_run` builds the song as **one undo step** (markers, tracks, linked section patterns, library audio).
- `tomi_export()` reads any project back as a TOMI plan and reports sections that share identical content. See [docs/tomi.md](../docs/tomi.md).

---

## Running MCP Tests

Run the mocked request-validation unit suite and live MCP SDK `stdio` handshake discovery check from the repository root:

```powershell
python -m unittest ai.test_mcp_tools -v
```

Full native command payloads and response schemas are documented in [docs/bridge-protocol.md](../docs/bridge-protocol.md).
