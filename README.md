<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="AI for Music — Windows DAW for Controllable Human-AI Music Production" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-4f8fb8?style=flat-square&labelColor=2d2822" alt="Windows x64" />
  <img src="https://img.shields.io/badge/Engine-C%2B%2B20%20%C2%B7%20JUCE%20%C2%B7%20Tracktion-4f9c86?style=flat-square&labelColor=2d2822" alt="C++20 JUCE Tracktion" />
  <img src="https://img.shields.io/badge/UI-React%20%C2%B7%20WebView2-6a8fc4?style=flat-square&labelColor=2d2822" alt="React WebView2" />
  <img src="https://img.shields.io/badge/MCP-Structure--Aware%20%26%20Undoable-bf5f3a?style=flat-square&labelColor=2d2822" alt="MCP Structure-Aware & Undoable" />
  <img src="https://img.shields.io/badge/Status-Early%20Prototype-c97b4f?style=flat-square&labelColor=2d2822" alt="Early Prototype" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2B%20Research%20Notice-7fa35a?style=flat-square&labelColor=2d2822" alt="License" /></a>
</p>

<p align="center">
  <strong>English</strong> · <a href="README.zh-CN.md">简体中文</a> ·
  <a href="#-a-tour">Tour</a> · <a href="#-feature-reference">Features</a> · <a href="#-getting-started">Getting Started</a> ·
  <a href="#-connecting-an-ai-assistant-mcp">MCP</a> · <a href="ai/README.md">MCP Reference</a> · <a href="docs/README.md">Docs</a>
</p>

---

**AI for Music** is a Windows digital audio workstation built around one idea: **AI should work inside a multi-track project you can inspect and edit — not hand you a finished audio file you cannot touch.**

The engine is C++20 on JUCE and Tracktion Engine; the interface is React + TypeScript in WebView2. External AI assistants connect over the **Model Context Protocol (MCP)** and drive the *same* command layer as the mouse, so an assistant can read your sections, chords, tracks and MIDI, change one passage in place, play it back in context — and you take it back with a single undo.

<p align="center">
  <a href="docs/screenshots/overview.webp"><img src="docs/screenshots/overview.webp" alt="The arranger with track headers, clips, the inspector and the chord assistant" width="100%" /></a>
  <br /><sub>The arranger: Logic-style track headers, clips, the inspector with a channel strip, and the chord assistant docked below.</sub>
</p>

<table>
  <tr>
    <td width="33%" valign="top"><strong>🎛️ A complete studio</strong><br /><sub>Arrange, record, edit MIDI and audio, mix with 20+ built-in effects, play seven built-in instruments, engrave scores.</sub></td>
    <td width="33%" valign="top"><strong>🤖 AI in the loop, not in charge</strong><br /><sub>Every AI edit names its tracks and clips, checks the project revision and lands in the normal undo history.</sub></td>
    <td width="33%" valign="top"><strong>🎼 From chords to a song</strong><br /><sub>Chord ideas, voice-led audition, then one click writes bass, keys, drums, pads and a melody that follow them.</sub></td>
  </tr>
</table>

> [!NOTE]
> **Early prototype** — started in November 2026 for personal music production and music-AI research. Audio/MIDI routing, plugin sandboxing, latency compensation, the built-in DSP and the MCP editing workflows are covered by automated regression tests; several editors and the generation features are still evolving.

---

## 🧭 A Tour

### AI that edits in place

<p align="center">
  <img src="docs/screenshots/mcp-section-edit-demo.gif" alt="Section-scoped bass edit in Chorus 2 with surrounding tracks preserved and one-step undo" width="100%" />
</p>

Verified on the Release build: in an arrangement with `Chorus 1` and `Chorus 2`, an assistant reads the section markers and tracks (`get_project`, `get_clip_notes`), tightens **only** the `Chorus 2` bass into a syncopated pattern while `Chorus 1` and the harmony stay untouched, plays the section back — and the original notes return in **one undo step**.

### From chords to an arrangement

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/arrange-song.webp"><img src="docs/screenshots/arrange-song.webp" alt="Arrange a whole song from the chords" width="100%" /></a>
      <p align="center"><sub><strong>Arrange a whole song</strong> — pick a genre and the parts; the host creates the tracks with fitting built-in sounds and writes every part over your chords.</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/arrange-part.webp"><img src="docs/screenshots/arrange-part.webp" alt="Write one part for a track" width="100%" /></a>
      <p align="center"><sub><strong>Or one part for one track</strong> — 9 parts × dozens of styles, the 57-pattern accompaniment library (POP909-derived and rule-written), AI players for bass, keys and drums.</sub></p>
    </td>
  </tr>
</table>

The chords can come from the chord track **or be recognised from an imported chord MIDI clip**. Twelve genres (pop, ballad, rock, R&B, lo-fi, house, trap, funk, jazz, bossa nova, reggae, cinematic) set a style and swing for every part; the lead-melody writer puts chord tones on strong beats, walks the scale between them and repeats a two-bar motif as A A′ B A. The **chord assistant** above it suggests the next chord, continues progressions in several flavours, auditions them voice-led through the track's own instrument, and keeps an undoable sketch with version history.

### Seven built-in instruments

<p align="center">
  <a href="docs/screenshots/synth-window.webp"><img src="docs/screenshots/synth-window.webp" alt="The built-in wavetable synthesizer window" width="100%" /></a>
  <br /><sub><strong>AFM Synthesizer</strong> — three wavetable oscillators with two warps each, sub and noise (with live spectrum), two filters, four envelopes, six LFOs, eight macros, a modulation matrix, an arpeggiator and an FX rack. The displays follow the notes you play, even with the transport stopped.</sub>
</p>

<table>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/epiano.webp" alt="Electric piano" width="100%" /><p align="center"><sub><strong>Electric piano</strong> — physical model of tine (Rhodes-like) and reed (Wurlitzer-like) pianos.</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/organ.webp" alt="Tonewheel organ" width="100%" /><p align="center"><sub><strong>Tonewheel organ</strong> — 91 tonewheels, nine drawbars, percussion, scanner vibrato and a Leslie 122.</sub></p></td>
  </tr>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/physmod.webp" alt="Physical model" width="100%" /><p align="center"><sub><strong>Physical model</strong> — plucked strings (Karplus-Strong) and struck bars, bells and membranes.</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/granular.webp" alt="Granular texture" width="100%" /><p align="center"><sub><strong>Granular texture</strong> — grain clouds from built-in sources or your own audio.</sub></p></td>
  </tr>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/drumsynth.webp" alt="Drum synthesizer" width="100%" /><p align="center"><sub><strong>Drum synthesizer</strong> — eight synthesised drums on the GM notes, 11 kits.</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/synth-dock.webp" alt="Synth in the device dock" width="100%" /><p align="center"><sub><strong>Docked or windowed</strong> — every instrument has the same design in the device dock and in its own window. Plus an SFZ/SF2 multisample player and a sampler.</sub></p></td>
  </tr>
</table>

### A mixing suite in physical units

<table>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/eq.webp" alt="Spectral EQ" width="100%" /><p align="center"><sub><strong>EQ</strong> — big-display workflow with M/S bands, output gain and meter; linear-phase and match EQ.</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/multiband.webp" alt="Multiband compressor" width="100%" /><p align="center"><sub><strong>Multiband compressor</strong> — upward and downward per band, zero-latency crossovers.</sub></p></td>
  </tr>
  <tr>
    <td width="50%" valign="top"><img src="docs/screenshots/reverb.webp" alt="Reverb" width="100%" /><p align="center"><sub><strong>Reverb</strong> — hall, room, chamber and plate; early reflections, diffusion, freeze and ducking.</sub></p></td>
    <td width="50%" valign="top"><img src="docs/screenshots/convolution.webp" alt="Convolution reverb" width="100%" /><p align="center"><sub><strong>Convolution reverb</strong> — built-in spaces or your own impulse responses.</sub></p></td>
  </tr>
</table>

<table>
  <tr>
    <td width="45%" valign="top">
      <a href="docs/screenshots/mixer.webp"><img src="docs/screenshots/mixer.webp" alt="Mixer" width="100%" /></a>
      <p align="center"><sub><strong>Mixer</strong> — inserts, sends, VCAs, track delay, solo safe, snapshots, a monitor section and LUFS metering.</sub></p>
    </td>
    <td width="55%" valign="top">
      <a href="docs/screenshots/drum-sequencer.webp"><img src="docs/screenshots/drum-sequencer.webp" alt="Drum sequencer" width="100%" /></a>
      <p align="center"><sub><strong>Drum sequencer</strong> — rows follow every drum the instrument has mapped; velocity, per-row rate and shared patterns.</sub></p>
    </td>
  </tr>
</table>

### Analysis and notation

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/song-analysis.png"><img src="docs/screenshots/song-analysis.png" alt="Beat This! and Chordino song analysis" width="100%" /></a>
      <p align="center"><sub><strong>Beat &amp; chord analysis</strong> — <code>Beat This!</code> beat tracking and native <code>Chordino</code> chord candidates with Roman numerals.</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/score-engraving.png"><img src="docs/screenshots/score-engraving.png" alt="Full-project score engraving" width="100%" /></a>
      <p align="center"><sub><strong>Score &amp; parts</strong> — multi-staff layout, transposing instruments and vector PDF / MusicXML 4.0 export.</sub></p>
    </td>
  </tr>
</table>

---

## 🧩 Feature Reference

### Arrange, record, edit
- **Projects & timeline** — Project Hub with templates, versions and `.zip` archives; audio, instrument, drum, folder and summing tracks; section markers, tempo curves, meter changes; Logic/Cubase-style track headers with a resizable header column.
- **Recording** — record straight onto the selected track (it is armed for the take with its default input, like Logic), live input meters, the take's waveform and MIDI notes drawn while recording, count-in, loop/punch comping, MIDI recall, ASIO with WASAPI fallback, MIDI Learn (`CC` / `CC14` / `NRPN`) and MCU control surfaces.
- **MIDI editing** — scale folding, CC and MPE lanes, groove quantise with recall, humanise, legato, strum, arpeggiator, step input, patterns and a rule-based Logical Editor; **copy/paste** of notes and clips across tracks (pasting notes on an empty track creates a clip of the right length).
- **Batch editing & snapping** — split, mute, transpose, gain, fades, normalise, rename or duplicate any multi-selection in one undo step; adaptive and triplet grids, snapping to clip edges, markers, loop and playhead.
- **Audio** — non-destructive sample editor, Smart Tempo (free-tempo beat curves), stem separation (`SCNet`, `SCNet-large`, `Kim Mel-Band RoFormer`), real-time **Pitch Tune** and offline vocal pitch editing, Celemony ARA 2.3.

### Compose with chords
- **Chord assistant** — next-chord ideas grouped by function (diatonic, borrowed, secondary dominants, modulation), progression continuations, 10 style families, voice-led audition through the track instrument, any accompaniment pattern, a lockable sketch with undo and version history, chord pads you can play from the computer keyboard.
- **Arrange from chords** — 12 genres × 9 parts (bass, keys, guitar, strings, pad, pluck, arp, lead melody, drums), dozens of styles, the 57-pattern accompaniment library, AI session players, chords from the chord track or recognised from a MIDI clip, and a whole-song mode.
- **Session players** — rule-based drummer, bassist and keyboardist that follow chords and sections, with complexity/energy control.

### Instruments & effects
All built-in devices use physical units (dB, ms, Hz, %, s), so AI clients can set them by value, and each one ships with offline DSP acceptance tests that check it against its documented law.

<details>
<summary><strong>Built-in instruments (7)</strong></summary>

- **Synthesizer** — three wavetable oscillators (morphing band-limited tables, two warp stages each: sync, bend, FM, ring…), up to 16 unison voices, sub and noise (live spectrum), two filters (SVF, ladder, comb, formant) in series or parallel, four envelopes, six tempo-syncable LFOs with delay and smoothing, eight macros, a modulation matrix, velocity/note curves, portamento with curve and legato-only mode, a 7-mode arpeggiator and a reorderable FX chain; a high-quality mode runs voices at twice the sample rate. 64+ factory sounds and 200+ offline checks.
- **Electric piano** — tine with electromagnetic pickup or reed with electrostatic pickup; pickup offset and drive, bell partial, pitch-dependent decay, damper and pedal, amp and tremolo. 10 sounds.
- **Tonewheel organ** — 91 tonewheels at the B-3 gear ratios, 61 keys with foldback, nine drawbars, percussion, key click, scanner vibrato/chorus V1–C3, leakage, drive and a Leslie 122 with measured ramps and Doppler. 10 registrations.
- **Physical model** — extended Karplus-Strong strings tuned by allpass with pluck position and pick shape; modal bars, bells and membranes struck by a half-sine mallet; body resonances. 10 sounds.
- **Granular texture** — Tukey-windowed grains with density, jitter, position scan, spray, detune and spread, loudness-normalised overlap; six built-in sources or your own audio. 10 sounds.
- **Drum synthesizer** — kick, snare, clap, hats and toms with pitch sweep, decay, tone, noise and drive; 11 kits.
- **Multisample player & sampler** — SFZ (velocity layers, round robin, release triggers, loops, LFOs, keyswitches, choke groups, CC conditions…) and SoundFont 2, streamed from disk; plus a drum-rack sampler with reverse and velocity-to-cutoff.
</details>

<details>
<summary><strong>Built-in effects (20+)</strong></summary>

Spectral EQ (M/S, linear phase, match EQ, output meter), dynamic EQ, compressor, multiband compressor, limiter (true peak), gate, de-esser, transient shaper, saturator, stereo imager, tempo-synced delay, chorus/flanger/phaser, auto filter, tremolo/auto-pan, lo-fi, guitar amp, tape/vinyl, utility, FDN reverb (hall/room/chamber/plate, early reflections, diffusion, freeze, ducking) and convolution reverb, EBU R128 / LUFS and FFT meters. [`ai/afm_fx.py`](ai/afm_fx.py) renders audio through the same DSP from Python without the host.
</details>

- **Third-party plugins** — VST3 and 64-bit VST2 in five process-isolation modes with crash recovery, full-path plugin delay compensation, and a generic parameter panel in the house style with search, grouping and pinned favourites.
- **Mixing** — sidechains with up to eight sources (per-source gain, pre/post fader), a signal-chain latency view, mixer snapshots, a monitor section with a loudness-matched reference, and a white-box mix assistant with A/B and blind X/Y listening.

### Research models
- **TOMI composition plans** ([docs](docs/tomi.md)) — an independent implementation of TOMI (He, Xia & Wang, ISMIR 2025): an AI client writes sections × tracks × clips × transformations, the host builds the song as one undoable step and reads projects back into TOMI.
- **Melody skeleton** (Ziyu Wang, ICLR 2024), **Poly-Dis texture change** (ISMIR 2020) and **Music-JEPA piano transcription** ([docs](docs/music-jepa.md)) with velocity and pedal.

---

## 🏗️ System Architecture

<p align="center">
  <img src="docs/assets/architecture.svg" alt="AI for Music System Architecture" width="100%" />
</p>

- **One command layer (`Session::request`)** — mouse edits and MCP tool calls run the same C++ handlers, so manual and AI work never drift apart.
- **Version-checked, undoable edits** — AI edits name stable track/clip IDs and the project `revision`; stale context cannot touch the wrong bar.
- **A real-time thread that never waits** — no disk, sockets or inference on the audio thread; scanning, analysis, separation and rendering run in worker processes.

---

## 🔬 Research Question & Roadmap

1. **Do explicit edit plans reduce out-of-scope edits?** For instructions like *"change only the Chorus 2 bass rhythm and keep the harmony,"* does having the model write an explicit plan (target section, target track, allowed edits, clips to keep) before calling MCP tools reduce collateral edits compared with direct tool calls? TOMI plans now run inside the host to test this.
2. **Vocal pitch editor** toward Melodyne / VariAudio usability, evaluated on real vocals.
3. **Melody harmonisation** in the chord assistant, with locked bars and independent tension/surprise control.
4. **Target-instrument separation and semantic sample search** (`FasTUSS`, `Apollo`, `SongFormer` / `MuQ`, `CLAP`). See the full [roadmap](docs/roadmap-2026-11-personal.md).

---

## 🚀 Getting Started

**Requirements:** Windows 10/11 x64, Git, Python 3.12+, Node.js with `npm`, Microsoft Edge WebView2 Runtime.

```powershell
# 1. Fetch pinned Tracktion Engine / JUCE, the WebView2 SDK and local tools
#    (-AcceptCompilerLicense downloads a portable MSVC into .tools/msvc after you review its terms)
powershell -ExecutionPolicy Bypass -File .\scripts\bootstrap.ps1 -AcceptCompilerLicense

# 2. Build the host and the UI into app/
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1

# 3. Run (or double-click "Start Music.vbs")
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

## 🔌 Connecting an AI Assistant (MCP)

While running, the DAW writes `.runtime/session.json` with a `127.0.0.1` port and a one-time token.

1. Start **AI for Music** and open a project.
2. Generate a local MCP config: `powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1`
3. Add the `ai-for-music` entry from `ai/mcp-config.local.json` to Claude Code, Codex, Cursor or another MCP client:
   ```json
   {
     "mcpServers": {
       "ai-for-music": {
         "command": "python",
         "args": ["<repo-root>\\ai\\mcp_server.py"],
         "env": { "AI_FOR_MUSIC_ENDPOINT": "<workspace-path>\\.runtime\\session.json" }
       }
     }
   }
   ```
4. Ask the assistant to inspect the project (`get_project`) and edit a specific section or track. Conventions and examples: [ai/README.md](ai/README.md).

## 📁 Project Layout & Tests

```text
AIForMusic-Dev/
├── src/            # C++20 host: audio graph, built-in DSP, command layer, local RPC
├── ui/             # React 18 + TypeScript interface (WebView2)
├── ai/             # Python MCP server and tool definitions
├── scripts/        # bootstrap, incremental build, MCP config
├── tests/          # sandboxed regression and real-time audio suites
└── docs/           # protocol, subsystem notes, evaluations, roadmaps
```

```powershell
python tests/run_regressions.py --tier quick
python -m unittest ai.test_mcp_tools -v
```

## 📜 License & Research Data Notice

- **Source code** — [GNU GPL v3.0](LICENSE), consistent with GPLv3 dependencies (Tracktion Engine, Chordino, Rubber Band, FST headers).
- **Third-party notices & research-only data** — attributions, model licenses, score fonts (SIL OFL 1.1) and dataset terms are in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The chord transition tables (`ui/src/lib/chordStats.*.ts`) include statistics derived from corpora under non-commercial terms (`CC BY-NC 4.0` / `CC BY-NC-SA 4.0`) and are for personal and non-commercial research only.
