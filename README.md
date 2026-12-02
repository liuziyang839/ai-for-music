<p align="center">
  <img src="docs/assets/hero-banner.svg" alt="AI for Music — Native Windows DAW for Human-AI Co-Creation" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Windows%20x64-4f8fb8?style=flat-square&labelColor=2d2822" alt="Windows x64" />
  <img src="https://img.shields.io/badge/Engine-C%2B%2B20%20%C2%B7%20JUCE%20%C2%B7%20Tracktion-4f9c86?style=flat-square&labelColor=2d2822" alt="C++20 JUCE Tracktion" />
  <img src="https://img.shields.io/badge/MCP-251%20Typed%20Tools-bf5f3a?style=flat-square&labelColor=2d2822" alt="251 Typed MCP Tools" />
  <img src="https://img.shields.io/badge/Status-Research%20Prototype-c97b4f?style=flat-square&labelColor=2d2822" alt="Research Prototype" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0%20%2B%20Research%20Notice-7fa35a?style=flat-square&labelColor=2d2822" alt="License" /></a>
</p>

<p align="center">
  <strong>English</strong> · <a href="README.zh-CN.md">简体中文</a> · <a href="#section-scoped-humanai-editing">Live Workflow</a> · <a href="#system-architecture">Architecture</a> · <a href="ai/README.md">MCP Tool Catalog</a> · <a href="docs/README.md">Documentation</a>
</p>

---

**AI for Music** is a native Windows digital audio workstation (DAW) built to study and practice **controllable, reversible human–AI music arrangement and mixing**.

Rather than locking musicians into an opaque prompt-to-audio black box or a proprietary cloud subscription, the workstation exposes **251 typed Model Context Protocol (MCP) tools** directly over the same C++ command layer that powers its desktop interface. Users connect any MCP-capable assistant to read arrangement sections, tracks, MIDI notes, routing, and loudness telemetry—then apply localized, revision-checked edits that can be auditioned in context and reverted in a single native undo step.

> [!NOTE]
> **Early-Stage Prototype (Active Iteration)** — Initiated in November 2026 as a personal production environment and music-AI research testbed. Core audio/MIDI routing, out-of-process plugin isolation, full-path latency compensation, and the 251-tool MCP bridge are covered by automated regression suites, while several interactive editors, real-vocal workflows, and compositional models remain under active development (see [Roadmap](#research-direction--roadmap)).

---

## Section-Scoped Human–AI Editing

<p align="center">
  <img src="docs/screenshots/mcp-section-edit-demo.gif" alt="Section-scoped MCP bass edit in Chorus 2 with protected surrounding clips and one-step undo" width="100%" />
</p>

A representative closed-loop workflow verified on the local Release build: given an arrangement with `Chorus 1` and `Chorus 2`, an assistant calls `get_project` and `get_clip_notes` to locate the `Chorus 2` bass clip, shifts four off-beat note onsets (`[0, 1, 2, 3, 4, 5, 6, 7]` → `[0, 1.5, 2, 3.5, 4, 5.5, 6, 7.5]`) via `write_notes` while leaving `Chorus 1` and all harmony clips **100% untouched**, auditions the passage on the timeline, and restores the exact prior state in **one atomic `undo`**.

---

## Workbench Gallery

<table>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/workspace-overview.png"><img src="docs/screenshots/workspace-overview.png" alt="Multi-track timeline and piano roll" width="100%" /></a>
      <p align="center"><sub><strong>Arrangement &amp; Piano Roll</strong> — Section markers, earth-toned multi-track timeline, MIDI velocity/chance lanes, and dual-channel inspector.</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/mixer-overview.png"><img src="docs/screenshots/mixer-overview.png" alt="Console mixer, VCA groups, and AI mix entry" width="100%" /></a>
      <p align="center"><sub><strong>Console Mixer &amp; Routing</strong> — Inserts, sidechain badges, VCA groups, EBU Tech 3341 LUFS metering, and white-box AI mix solver entry.</sub></p>
    </td>
  </tr>
  <tr>
    <td width="50%" valign="top">
      <a href="docs/screenshots/song-analysis.png"><img src="docs/screenshots/song-analysis.png" alt="Beat This! and Chordino song analysis" width="100%" /></a>
      <p align="center"><sub><strong>Audio-to-Structure Analysis</strong> — Isolated <code>Beat This!</code> tempo/beat tracking and native <code>Chordino</code> chord candidates with Roman numerals.</sub></p>
    </td>
    <td width="50%" valign="top">
      <a href="docs/screenshots/score-engraving.png"><img src="docs/screenshots/score-engraving.png" alt="Full-project score engraving" width="100%" /></a>
      <p align="center"><sub><strong>Full Score &amp; Part Engraving</strong> — Real-time multi-staff page layout, transposing instruments, CJK typography, vector PDF &amp; MusicXML 4.0 export.</sub></p>
    </td>
  </tr>
</table>

---

## System Architecture

<p align="center">
  <img src="docs/assets/architecture.svg" alt="AI for Music System Architecture" width="100%" />
</p>

- **Single Source of Truth (`Session::request`)**: Desktop UI gestures (`WebView2`) and external MCP tool calls converge on the exact same native C++20 command layer and state snapshot model, eliminating behavioral drift between manual and automated editing.
- **Optimistic Concurrency & Native Reversibility**: Every mutating AI request carries stable object IDs, an idempotent `requestId`, and an `expectedRevision` guard—preventing stale context from mutating the wrong track or bar. Standard musical and mix mutations commit as single native undo transactions.
- **Strict Real-Time Audio Isolation**: The audio callback thread never performs network I/O, model inference, disk serialization, or plugin scanning. Heavy workloads (plugin scanning, `Beat This!` / `Chordino` / `Basic Pitch` inference, `SCNet` / `RoFormer` stem separation, white-box mix optimization, and stem rendering) execute in sandboxed worker subprocesses.

---

## Current Capabilities

### Arrangement, Recording & MIDI
- **Project Hub & Timeline**: Full-window project browser, templates, rotating version history, and verified `.zip` archiving; audio, instrument, drum, and nested organizational/summing folder tracks; range-selection editing, section markers, tempo ramps, and meter changes.
- **Piano Roll & Musical Tools**: Scale folding/snap, CC & MPE per-note expression lanes, non-destructive groove/swing quantization with original-timing recall, humanize, legato, strum, zero-latency pre-instrument arpeggiator, multi-lane patterns, and cross-clip MIDI Logical Editor.
- **Low-Latency I/O & Hardware**: ASIO (with 8-second subprocess pre-probing and automatic WASAPI fallback), independent 3-state input monitoring, count-in, loop/punch comping takes, MIDI Learn (`CC` / `CC14` / `NRPN`), and MCU control surface support.

### Audio Editing, Vocals & Notation
- **Non-Destructive Sample Editor**: Sample-level zoom, zero-crossing snap, gain/fade/LUFS normalization, pitch/time shifting, and offline rendering of live track DSP/VST chains into waveform selections.
- **Smart Tempo & Song Analysis**: Free-tempo audio/MIDI beat-curve detection and conform/adapt modes; integrated `Beat This! small0` beat tracking and native `Chordino` chord/key estimation with interactive candidate swapping.
- **Vocal Processing & Full Score**: Low-latency real-time **Pitch Tune** insert corrector, TD-PSOLA / Rubber Band offline vocal blob pitch editing, Celemony ARA 2.3.0 host support, and full-project vector **PDF / MusicXML 4.0** score & part engraving.

### Plugin Hosting, Built-In DSP & AI Toolchain
- **Sandboxed VST3 / 64-bit VST2 & Dynamic PDC**: Five plugin process-isolation strategies (in-process, per-instance, per-track, etc.) with crash recovery and one-click state reload, plus full-path dynamic plugin delay compensation across sends, buses, sidechains, and multi-output instruments.
- **Built-In Instruments & Metering**: 64-voice `afm_sampler`, synthesized 808/909 `afm_drum_machine`, zero-latency 8-band M/S `afm_spectral_eq`, LR4 `afm_multiband`, true-peak `afm_limiter`, sidechain `afm_gate`, ADAA oversampled `afm_saturator`, and EBU Tech 3341 `afm_lufs` & FFT spectrum analyzers.
- **AI Co-Creation Modules**: **251 typed MCP tools** ([full catalog](ai/README.md)), deterministic rule-based **AI Session Players** (Drums, Bass, Keys across 8 styles), 3-tier **Stem Separation** (`SCNet`, `SCNet-large`, on-demand `Kim Mel-Band RoFormer`), **Chord Assistant**, and an explainable **White-Box AI Mixing & Mastering Solver** with click-free loudness-matched A/B and blind X/Y auditioning.

---

## Research Direction & Roadmap

1. **Evaluating Explicit Edit Plans for Multi-Track Arrangement**
   Inspired by structured multi-track co-creation frameworks (such as [TOMI, ISMIR 2025](https://tomi-2025.github.io/)), this workstation serves as a controlled testbed for a concrete research question: *Given natural-language edit instructions like "tighten the bass rhythm in Chorus 2 while preserving existing harmony," does requiring an LLM to emit a structured edit plan (explicitly declaring target sections, tracks, permitted operations, and protected clips) prior to invoking MCP tools measurably reduce out-of-scope edits without degrading musical suitability?*
2. **Offline Vocal Pitch Editor Redesign (Next Scheduled Batch)**
   Upgrading the offline vocal editor toward Melodyne / VariAudio ergonomics: free 2D zoom, scale/chord rulers, click-to-audition blobs, direct multi-tool dragging (pitch center, drift/vibrato, formant, per-note gain & sibilance, timing), hand-drawn pitch curves, chord-track following, and real-singing evaluation benchmarks.
3. **Melody-Conditioned Harmonization & Reranking**
   Extending the [Chord Assistant](docs/chord-assistant-roadmap.md) with beam-search melody harmonization (weighting strong beats, long notes, and passing tones), tempo-synced in-place loop auditioning with partial bar locking, decoupled tension/surprise curves, and lightweight symbolic sequence rerankers.
4. **Target Source Separation, Audio Restoration & Semantic Retrieval**
   Benchmarking query-conditioned instrument separation (`FasTUSS`), low-bitrate restoration (`Apollo`), section segmentation (`SongFormer` / `MuQ`), and `CLAP` / `MuQ` "sound-alike" semantic sample search. See the full [Development Roadmap](docs/roadmap-2026-11-personal.md).

---

## Quick Start

### Prerequisites
- **OS**: Windows 10 / 11 x64
- **Toolchain**: Git, Python 3.12+, Node.js (with `npm`), and Microsoft Edge WebView2 Runtime

### 1. Bootstrap Dependencies
Clone the repository and run the bootstrap script to fetch the pinned Tracktion Engine / JUCE revisions, WebView2 SDK, and local CMake / Ninja / Python packages. To automatically provision a portable MSVC x64 compiler into `.tools/msvc`, review the Microsoft compiler license terms and pass `-AcceptCompilerLicense`:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\bootstrap.ps1 -AcceptCompilerLicense
```

### 2. Build Native Host & React UI
Compile the C++20 engine, stage ONNX runtime/models, and bundle the frontend into `app/`:

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build.ps1
```

### 3. Launch Workstation
Double-click `Start Music.vbs` in the repository root, or launch with an explicit workspace folder:

```powershell
.\app\AIForMusic.exe --workspace "E:\Workplace\AI for music"
```

---

## Connecting an MCP Client

The DAW writes a loopback-only session endpoint (`.runtime/session.json` with an ephemeral `127.0.0.1` port and per-launch token) whenever it runs.

1. Launch **AI for Music** and open or create a project.
2. Generate a machine-local MCP configuration file:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\mcp-config.ps1
   ```
3. Add the generated `ai-for-music` entry from `ai/mcp-config.local.json` to Claude Code, Codex, Cursor, or any MCP-compatible client:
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
4. Prompt your assistant to call `get_project` to inspect markers, tracks, and clips, then issue scoped arrangement or mix edits. Full schemas and examples are in [ai/README.md](ai/README.md).

---

## Repository Structure & Verification

```text
AIForMusic-Dev/
├── src/            # C++20 host, real-time audio graph, built-in DSP, command bus & loopback server
├── ui/             # React 18 + TypeScript desktop interface (mounted via WebView2)
├── ai/             # Official MCP Python SDK server exposing 251 typed tools
├── scripts/        # Dependency bootstrap, incremental build, asset verification & MCP config
├── tests/          # Sandboxed parallel & real-time regression suites
├── docs/           # Bridge protocol, subsystem designs, evaluation reports & roadmaps
├── DEVELOPMENT.md  # Detailed build flags, project container specification & testing rules
└── LICENSE         # GNU General Public License v3.0
```

Run the quick layered regression suite and MCP server unit tests:

```powershell
python tests/run_regressions.py --tier quick
python -m unittest ai.test_mcp_tools -v
```

---

## License & Research Data Notice

- **Source Code**: Project source code is licensed under the **[GNU General Public License v3.0](LICENSE)**, aligned with upstream GPLv3 dependencies including Tracktion Engine, Chordino, Rubber Band, and FST compatibility headers.
- **Third-Party Components & Non-Commercial Research Assets**: Complete upstream attributions, model weight grants, font licenses (SIL OFL 1.1), and dataset restrictions are documented in **[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)**. Note that the offline pitch-normalized chord progression transition tables (`ui/src/lib/chordStats.*.ts`) incorporate statistics from academic corpora carrying non-commercial terms (`CC BY-NC 4.0` / `CC BY-NC-SA 4.0`) and are provided strictly for personal and non-commercial academic research.
