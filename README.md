<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="AI for Music — Windows DAW for Controllable Human-AI Music Production" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-4f8fb8?style=flat-square&labelColor=2d2822" alt="Windows x64" />
  <img src="https://img.shields.io/badge/Engine-C%2B%2B20%20%C2%B7%20JUCE%20%C2%B7%20Tracktion-4f9c86?style=flat-square&labelColor=2d2822" alt="C++20 JUCE Tracktion" />
  <img src="https://img.shields.io/badge/MCP-Structure--Aware%20%26%20Undoable-bf5f3a?style=flat-square&labelColor=2d2822" alt="MCP Structure-Aware & Undoable" />
  <img src="https://img.shields.io/badge/Status-Early%20Prototype-c97b4f?style=flat-square&labelColor=2d2822" alt="Early Prototype" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2B%20Research%20Notice-7fa35a?style=flat-square&labelColor=2d2822" alt="License" /></a>
</p>

<p align="center">
  <strong>English</strong> · <a href="README.zh-CN.md">简体中文</a> · <a href="#editing-in-place-with-ai">Live Workflow</a> · <a href="#system-architecture">Architecture</a> · <a href="ai/README.md">MCP Reference</a> · <a href="docs/README.md">Documentation</a>
</p>

---

**AI for Music** is a Windows digital audio workstation (DAW) built around a practical idea: **AI should work inside a multi-track project you can actually inspect and edit, rather than generating a finished audio file you cannot touch.**

Built with C++20, JUCE, and Tracktion Engine on the backend and React + TypeScript (WebView2) on the desktop, the host connects to external AI assistants over the Model Context Protocol (MCP) without bundling a proprietary model or subscription. Because the assistant and the desktop UI share the exact same project command layer, an AI can read song sections, chord progressions, tracks, and MIDI clips, modify a specific passage in place, let you hear the result immediately in context, and step back cleanly with a single undo if it misses the mark.

> [!NOTE]
> **Early-Stage Prototype** — Started in November 2026 for personal music production and music-AI research. Core audio/MIDI routing, plugin sandboxing, latency compensation, and MCP editing workflows are covered by automated regression tests, while several editors, real-vocal workflows, and accompaniment features are still actively evolving (see [Research Question & Roadmap](#research-question--roadmap)).

---

## Editing in Place with AI

<p align="center">
  <img src="docs/screenshots/mcp-section-edit-demo.gif" alt="Section-scoped bass edit in Chorus 2 with surrounding tracks preserved and one-step undo" width="100%" />
</p>

A concrete example verified on the local Release build: in an arrangement with `Chorus 1` and `Chorus 2`, an assistant inspects the project's section markers and tracks (`get_project` / `get_clip_notes`), tightens **only** the `Chorus 2` bassline into a syncopated pattern (`[0, 1, 2, 3, 4, 5, 6, 7]` → `[0, 1.5, 2, 3.5, 4, 5.5, 6, 7.5]`) while leaving `Chorus 1` and all harmony clips untouched, plays the section back on the timeline, and restores the original notes in **one undo step**.

---

## Workbench Views

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/workspace-overview.png"><img src="docs/screenshots/workspace-overview.png" alt="Multi-track timeline and piano roll" width="100%" /></a>
      <p align="center"><sub><strong>Timeline &amp; Piano Roll</strong> — Section markers, multi-track arrangement, MIDI velocity/chance lanes, and dual-channel inspector.</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/mixer-overview.png"><img src="docs/screenshots/mixer-overview.png" alt="Console mixer, VCA groups, and AI mix entry" width="100%" /></a>
      <p align="center"><sub><strong>Mixer &amp; Routing</strong> — Inserts, sidechain routing, VCA groups, LUFS loudness metering, and the white-box mix assistant.</sub></p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/song-analysis.png"><img src="docs/screenshots/song-analysis.png" alt="Beat This! and Chordino song analysis" width="100%" /></a>
      <p align="center"><sub><strong>Beat &amp; Chord Analysis</strong> — <code>Beat This!</code> tempo/beat tracking and native <code>Chordino</code> chord candidates with Roman numerals.</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/score-engraving.png"><img src="docs/screenshots/score-engraving.png" alt="Full-project score engraving" width="100%" /></a>
      <p align="center"><sub><strong>Full Score &amp; Parts</strong> — Multi-staff layout, transposing instruments, CJK text rendering, and vector PDF / MusicXML 4.0 export.</sub></p>
    </td>
  </tr>
</table>

---

## System Architecture

<p align="center">
  <img src="docs/assets/architecture.svg" alt="AI for Music System Architecture" width="100%" />
</p>

- **Shared UI & AI Command Layer (`Session::request`)**: Mouse edits in the desktop interface and tool calls from an MCP client go through the same C++ command handlers and state model, so manual work and AI edits never drift out of sync.
- **Version-Checked, Undoable Edits**: Every AI edit specifies stable track/clip IDs and checks the current project `revision`, preventing stale context from accidentally altering the wrong bar or track. Edits land directly in the host's native undo/redo history.
- **Uninterrupted Real-Time Audio**: The audio callback thread never touches disk, network sockets, or model inference. Plugin scanning, audio analysis (`Beat This!`, `Chordino`, `Basic Pitch`), stem separation (`SCNet`, `RoFormer`), mix analysis, and rendering all run in separate worker processes.

---

## What Works Today

### Arrangement, Recording & MIDI
- **Projects & Timeline**: Project Hub with templates, version history, and `.zip` archiving; audio, instrument, drum, and nested organizational/summing folder tracks; range selection, section markers, tempo curves, and meter changes.
- **Piano Roll & MIDI Editing**: Scale folding/snap, CC & MPE per-note lanes, groove/swing quantization with original-timing recall, humanize, legato, strum, pre-instrument arpeggiator, multi-lane patterns, and a rule-based MIDI Logical Editor.
- **Batch Editing & Snapping**: a multi-selection of clips or tracks across any tracks is edited in one request and one undo step: split, mute, transpose (audio pitch and MIDI together), gain, fades, normalize, series renames, duplicate/delete. Snapping offers an auto grid that follows zoom, triplet grids, and snapping to clip edges, markers, loop and playhead.
- **Audio I/O & Hardware**: ASIO (pre-probed in a child process with automatic fallback to WASAPI), 3-state input monitoring, count-in, loop/punch comping takes, MIDI Learn (`CC` / `CC14` / `NRPN`), and MCU control surface support.

### Audio, Vocals & Notation
- **Non-Destructive Sample Editor**: Sample-accurate zoom, zero-crossing snap, gain/fade/LUFS normalization, pitch/time shifting, and offline rendering of track effects into a selected waveform region.
- **Tempo & Song Analysis**: Free-tempo audio/MIDI beat-curve detection (Smart Tempo), plus integrated `Beat This!` beat tracking and native `Chordino` chord/key recognition with interactive candidate selection.
- **Vocals & Score Engraving**: Low-latency real-time **Pitch Tune** insert corrector, TD-PSOLA / Rubber Band offline vocal pitch editing, Celemony ARA 2.3.0 host support, and project-wide **PDF / MusicXML 4.0** score and part engraving.

### Plugins, Built-In DSP & AI Assistance
- **Isolated VST3 / 64-bit VST2 & Latency Compensation**: Five plugin process-isolation modes with crash recovery and state reload, paired with full-path dynamic plugin delay compensation (PDC) across sends, buses, sidechains, and multi-output instruments.
- **Mixer, Monitoring & Routing**: a monitor section on the main output (mono, side, L/R, swap, dim, cut, and a loudness-matched reference song that plays in time with the transport, never printed into renders), mixer snapshots that save, compare and partially recall a whole mix as one undo step, multi-source sidechains (up to 8 keys with per-source gain and pre/post-fader taps), and a signal-chain latency view showing each plugin's delay, the compensation each track receives, and the live round trip.
- **Built-In Instruments & Effects**: 64-voice sampler, synthesized 808/909 drum machine, 8-band M/S spectral EQ, multiband compressor, true-peak limiter, sidechain gate, oversampled saturator, and EBU Tech 3341 LUFS / FFT meters.
- **AI-Assisted Workflows**: Structured MCP interface covering arrangement, harmony, MIDI, plugins, routing, and rendering ([see MCP reference](ai/README.md)); rule-based **Session Players** (Drums, Bass, Keys); 3-tier **Stem Separation** (`SCNet`, `SCNet-large`, optional `Kim Mel-Band RoFormer`); **Chord Assistant**; and a **White-Box Mix Assistant** with loudness-matched A/B and blind X/Y listening.
- **Built-in Synthesizer**: a wavetable/virtual-analogue synth with three oscillators (10 morphing band-limited tables, 9 warp modes including sync, bend, FM and ring modulation, up to 16 unison voices), sub and noise generators, two filters (12/24 dB SVF, ladder, comb, formant) in series or parallel, three envelopes, four tempo-syncable LFOs, a 16-slot modulation matrix with an auxiliary source, four macros, and a reorderable FX chain (distortion, OTT-style 3-band compressor, 3-band EQ, chorus, phaser, delay, reverb); a high-quality mode runs the voices at twice the sample rate. All ~250 parameters use physical units, so AI clients can program it directly, generate constrained random sounds by style, or match a recording. "打开界面" opens it in its own draggable window; 64 factory sounds and 200+ offline DSP checks (tuning, aliasing, filter slopes, envelopes, voice handling, FX, randomisation and matching, stability, CPU) ship with it.
- **Built-in Multisample Player (SFZ / SF2)**: plays SFZ instruments (velocity layers, key ranges, round robin, release triggers with `rt_decay`, loops from the file or the WAV `smpl` chunk, per-region envelopes and filters, LFOs (`amplfo`/`pitchlfo`/`fillfo`) and pitch envelope, keyswitches, choke groups, note polyphony, sustain pedal, CC conditions, triggers and modulation, `#define`/`#include`) and SoundFont 2 presets (generator layering, loops, envelopes, filter, modulation/vibrato LFOs, modulation envelope to pitch, exclusive classes). Large WAV/FLAC/OGG libraries stream from disk, and instances that open the same file share its samples. The playing style (envelope override or scaling, filter, brightness, velocity response, pedal, release samples, round-robin mode) is set by parameters in physical units; unsupported opcodes are reported, never fatal. Put free libraries (e.g. Salamander Grand Piano, VSCO 2 CE, FluidR3 GM) under `.runtime/instruments` so `list_multisample_library` finds them. Over 100 offline checks (tuning, velocity law, envelopes, loops, filters, streaming, SF2 units, LFOs) ship with it.
- **Built-in Drum Synthesizer**: eight drums synthesised in real time — kick, snare, clap, closed and open hats, three toms — on the General MIDI drum notes. Every drum has pitch, pitch sweep (depth and time), decay, tone, noise, drive, level and pan in physical units; the closed hat chokes the open hat; renders repeat sample for sample. The window is a drum-machine front panel with a screen, knobs and a pad per drum; 11 factory kits (808, 909, Trap, Boom Bap, Techno …). Offline checks verify each model against its law (pitch sweep, T60 decay, filters, drive, 808 hat ratios, clap timing).
- **Built-in Electric Piano**: a physical model of the two classic electromechanical pianos — a hammer-struck tine with an electromagnetic pickup (like a Rhodes Mark I) or a steel reed with an electrostatic pickup (like a Wurlitzer 200A). Pickup offset and drive shape the tone from glassy to barking, the bell partial (the tine's second mode at 6.267 f0) has its own level and decay, decay times follow the pitch, the damper and sustain pedal behave like the real action; bass and treble, amp drive and a stereo-pan or level tremolo follow. 10 factory sounds (Stage, Suitcase, funk, bell, reed classics …). Offline checks verify every law against an independent computation (pickup harmonics, bell level and T60, decay scaling, shelves, drive, tremolo sample by sample, aliasing).
- **Built-in Tonewheel Organ**: a model of the Hammond B-3 — 91 sine tonewheels at the instrument's own gear ratios (A = 440 Hz, the rest within a cent of equal temperament), 61 keys with the B-3 foldback, nine drawbars in 3 dB steps, single-trigger second/third-harmonic percussion, key click from staggered contacts, the 7 Hz scanner vibrato/chorus (V1–C3), wheel leakage, preamp drive and a Leslie 122 rotary speaker (horn and drum at their slow/fast speeds with measured ramp times, Doppler, beam and two microphones; the mod wheel switches it to fast). The window has real drawbars, percussion tablets and a half-moon switch; 10 factory registrations (jazz 888, soul, gospel, rock …). Offline checks verify every law against an independent computation (wheel frequencies, foldback, drawbar levels, percussion, click, scanner, rotor rates, Doppler, ramps, drive, leakage).
- **Built-in Physical Model**: plucked strings and struck bodies synthesised from their physics. The string is an extended Karplus-Strong loop (Jaffe & Smith) tuned exactly by an allpass, plucked from an ideal triangle at the pluck position (the harmonics with a node there are missing) and rounded by the pick; its fundamental decays in the set T60 and the damping makes the upper harmonics die faster. The struck model rings a material's modes — a tuned 1:4:10 bar like a marimba, a free bar, a Hemony-tuned bell or a circular membrane — excited by a half-sine mallet whose contact time sets the brightness, weighted by the strike position. A body of three resonances, a treble shelf and pitch spread follow. 10 factory sounds (nylon and steel guitar, harp, harpsichord, plucked bass, marimba, vibraphone, glockenspiel, church bell, hand drum). Offline checks verify every law against an independent computation (tuning within half a cent, per-harmonic T60, pluck spectrum, mode ratios and levels, mallet spectrum, modal T60, body, shelf, spread).
- **Built-in Granular Texture**: clouds of short windowed grains read from a source — six built in (a sine, a C3→C6 sweep, detuned strings, a voice morphing through the vowels, a bell, wind) or your own audio file (mono mix, resampled, up to 30 s). Grains are spawned at a set density with optional timing jitter, Tukey-windowed (size and taper), read around a position that can scan through the source with random spray, played at the key's pitch with random detune and panned randomly within the spread; overlap is loudness-normalised (1/sqrt(density × size)). The window shows the source with the read window and the live grains, the grain timeline and the pitch/pan cloud. 10 factory sounds (string cloud, frozen voice, vowel drift, bell dust, glass grains, wind, rising sweep, deep meditation, stutter, sparse pointillism). Offline checks verify every law (timing, window, reading position and scan, pitch, detune range, constant-power spread, normalisation, imported-audio resampling, envelope, shelf, polyphony, grain cap).
- **Built-in Mixing Suite**: spectral EQ, dynamic EQ, compressor, multiband compressor, limiter, gate, de-esser, transient shaper, saturator, stereo imager, tempo-synced delay, chorus/flanger/phaser, auto filter, tremolo/auto-pan, lo-fi, guitar amp, tape/vinyl, utility, an FDN reverb and a convolution reverb (built-in rooms or your own impulse responses), all with parameters in physical units (dB, ms, Hz, %, s). AI clients can set them by value (`threshold = -18`) and read their gain reduction, correlation and loudness telemetry; offline DSP acceptance tests check each one against its documented formula. For experiments, [`ai/afm_fx.py`](ai/afm_fx.py) renders audio through the same DSP from Python without starting the host, including parameter sweeps.

### Song Structure & Research Models
- **TOMI Composition Plans** ([docs](docs/tomi.md)): an independent implementation of the TOMI format (He, Xia & Wang, ISMIR 2025) — sections × tracks × clips × transformations. An AI client writes the plan over MCP; the host validates it, builds the whole song as **one undoable step** (rolled back entirely on any error), and reads an existing project back into TOMI. Audio clips are chosen by ranked sample-library search, not random draws; a TOMI dock view shows the structure. The structure-consistency metric (ILS) is computed per bar, so its numbers are not directly comparable with the paper.
- **Melody Skeleton**: Ziyu Wang's melody-reduction algorithm (from the whole-song generation work, ICLR 2024; MIT) reduces a selected melody to its skeleton; on the five official POP909 examples the output matches the reference note for note.
- **Poly-Dis Texture Change**: keeps the chords and rewrites the accompaniment texture with Poly-Dis (Wang et al., ISMIR 2020, MIT), from the chord track or inside TOMI builds.
- **Music-JEPA Piano Transcription** ([docs](docs/music-jepa.md)): solo-piano recordings to MIDI with velocity and sustain pedal (Music-JEPA, Wang, Fang & LeCun 2026, MIT code). Smart Tempo can then make the bar lines follow the recording, so the transcription reads as a score.
- These are early integrations: the plumbing is tested, but the musical quality of TOMI-generated songs is still rough.

---

## Research Question & Roadmap

1. **Do Explicit Edit Plans Reduce Out-of-Scope Edits in Multi-Track Arrangement?**
   [TOMI (ISMIR 2025)](https://tomi-2025.github.io/) organizes songs around clips, sections, tracks, and transformations, and its plan format now runs inside the host (see above). With it I want to test a concrete question on existing arrangements: *for instructions like "change only the Chorus 2 bass rhythm while keeping the original harmony," does asking a model to first write down an explicit edit plan (target section, target track, allowed edits, and clips to keep intact) before calling MCP tools reduce unintended edits to other tracks or bars compared with direct tool calls?*
2. **Offline Vocal Pitch Editor Redesign (Next Batch)**
   Rebuilding the offline vocal pitch workspace toward Melodyne / VariAudio usability: smooth 2D zoom, scale/chord pitch rulers, click-to-audition notes, direct dragging tools for pitch center, drift/vibrato, formant, note gain/sibilance, and timing, plus evaluation on real vocal recordings.
3. **Melody-to-Chord Harmonization**
   Expanding the [Chord Assistant](docs/chord-assistant-roadmap.md) to harmonize selected MIDI melodies (accounting for strong beats, note durations, and passing tones), audition progressions in sync with the project tempo map while locking chosen bars, and control harmonic tension vs. surprise independently.
4. **Target Instrument Separation & Semantic Sample Search**
   Evaluating query-based instrument separation (`FasTUSS`), low-bitrate audio restoration (`Apollo`), structural segmentation (`SongFormer` / `MuQ`), and `CLAP` / `MuQ` "find similar sound" sample retrieval. See the full [Roadmap](docs/roadmap-2026-11-personal.md).

---

## Getting Started

### Requirements
- **OS**: Windows 10 / 11 x64
- **Tools**: Git, Python 3.12+, Node.js (with `npm`), and Microsoft Edge WebView2 Runtime

### 1. Bootstrap Dependencies
Clone the repository and run the bootstrap script to fetch pinned Tracktion Engine / JUCE revisions, the WebView2 SDK, and local build/Python packages. If you do not have a local MSVC setup, review the Microsoft compiler license terms and add `-AcceptCompilerLicense` to download a portable compiler into `.tools/msvc`:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\bootstrap.ps1 -AcceptCompilerLicense
```

### 2. Build
Compile the native C++20 host, stage runtime assets, and build the React UI into `app/`:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1
```

### 3. Run
Double-click `Start Music.vbs` in the repository root, or start from PowerShell with a workspace folder:

```powershell
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

---

## Connecting an AI Assistant (MCP)

While running, the DAW writes a local session file (`.runtime/session.json`) containing a `127.0.0.1` port and a one-time session token.

1. Start **AI for Music** and open or create a project.
2. Generate a local MCP config file from the repository root:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1
   ```
3. Add the `ai-for-music` server entry from `ai/mcp-config.local.json` to Claude Code, Codex, Cursor, or another MCP client:
   ```json
   {
     "mcpServers": {
       "ai-for-music": {
         "command": "python",
         "args": ["<repo-root>\\ai\\mcp_server.py"],
         "env": {
           "AI_FOR_MUSIC_ENDPOINT": "<workspace-path>\\.runtime\\session.json"
         }
       }
     }
   }
   ```
4. Ask the assistant to inspect the current project (`get_project`) and edit a specific section or track. Tool conventions and examples are in [ai/README.md](ai/README.md).

---

## Project Layout & Tests

```text
AIForMusic-Dev/
├── src/            # C++20 host, real-time audio graph, built-in DSP, command layer & local RPC
├── ui/             # React 18 + TypeScript desktop interface (WebView2)
├── ai/             # Python MCP server & structured tool definitions
├── scripts/        # Bootstrap, incremental build, asset checks & MCP config scripts
├── tests/          # Sandboxed parallel & real-time audio regression suites
├── docs/           # Bridge protocol, subsystem notes, evaluation reports & roadmaps
├── DEVELOPMENT.md  # Build flags, project file format & testing conventions
└── LICENSE         # GNU General Public License v3.0
```

Run the quick regression suite and MCP server tests:

```powershell
python tests/run_regressions.py --tier quick
python -m unittest ai.test_mcp_tools -v
```

---

## License & Research Data Notice

- **Source Code**: Licensed under the **[GNU General Public License v3.0](LICENSE)**, consistent with upstream GPLv3 dependencies including Tracktion Engine, Chordino, Rubber Band, and FST compatibility headers.
- **Third-Party Notices & Research-Only Tables**: Upstream attributions, model licenses, score fonts (SIL OFL 1.1), and dataset terms are listed in **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**. The offline pitch-normalized chord transition tables (`ui/src/lib/chordStats.*.ts`) include statistics derived from academic corpora under non-commercial terms (`CC BY-NC 4.0` / `CC BY-NC-SA 4.0`) and are intended strictly for personal and non-commercial academic research.
