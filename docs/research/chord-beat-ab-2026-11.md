# Song analysis A/B, November 2026

## Evaluation design

The candidates receive the same decoded WAV per excerpt. All native
analysis and rendering run headless with hardware MIDI disabled. CPU
measurements use the lane's global realtime lock on an Intel Core i7-10700KF.
Native elapsed times include decoding and all requested song lanes.

| Dataset | Audio and references | License |
|---|---|---|
| GuitarSet 1.1.0 | CC release mono microphone WAVs. One deterministic hash-selected excerpt per guitarist, style and accompaniment or solo role. Use `beat_position` timing and the semi-automatic, manually checked chord annotation. Exclude the two accompaniment takes named in the upstream timing issue. | CC BY 4.0. [Dataset](https://zenodo.org/records/3371780), [timing issue](https://github.com/marl/GuitarSet/issues/5) |
| POP909 controlled renders | 32-beat accompaniment arrangements of 001, 020 and 073 using the MIDI-aligned chord progression. Explicit beat and downbeat accents render through the built-in 4OSC and 808. Step tempo varies from 106 to 122 BPM. Read truth times from the tempo map used for the render. | MIT repository. The underlying compositions have separate rights. [POP909](https://github.com/music-x-lab/POP909-Dataset) |
| POP909 original MIDI render | 180 seconds of track 001, all three released MIDI parts through 4OSC. The accompanying MIDI labels provide the beat and chord reference. The dataset's beat and chord annotations are algorithmically derived. | MIT repository. The underlying compositions have separate rights. [Dataset paper](https://arxiv.org/abs/2008.07142) |

GuitarSet is among the datasets used to train Beat This! small0, so its
scores measure behavior on this dataset without establishing held-out
generalization for that model. The POP909 renders test a different audio
distribution. Smart Tempo is seeded with the scored excerpt's time
signature, as the host supplies the project's current meter.
[Beat This! paper and training datasets](https://zenodo.org/record/14877491/files/000107.pdf)

Beat and downbeat F-measure use the mir_eval 70 ms cutoff. CMLt and AMLt
are continuity scores over the supplied beat sequences. Beat measures
are track macro-averages. Chord measures are duration-weighted root,
majmin, MIREX, sevenths and tetrads scores over comparable intervals.
Segmentation uses mir_eval's bidirectional segmentation score averaged
across tracks. Unlabeled gaps are filled with `N`. Chordino note names
and slash basses are converted to Harte labels before scoring.

## Results

The scored set contains 60 GuitarSet recordings, three controlled POP909
renders and one 180-second original MIDI render.

| Dataset | Beat tracker | Beat F | Downbeat F | CMLt | AMLt |
|---|---|---:|---:|---:|---:|
| GuitarSet | Smart Tempo | .4688 | .1398 | .0981 | .2108 |
| GuitarSet | Beat This! small0, native ONNX | .7311 | .6285 | .5050 | .5831 |
| GuitarSet | Beat This! small0, PyTorch | .7306 | .6242 | .5064 | .5885 |
| GuitarSet | madmom RNN + DBN | .6154 | .4223 | .4438 | .6512 |
| POP909 controlled | Smart Tempo | .3333 | .2500 | .4583 | .4583 |
| POP909 controlled | Beat This! small0, native ONNX | .9583 | .8941 | .6366 | .6366 |
| POP909 controlled | Beat This! small0, PyTorch | .9583 | .8941 | .6366 | .6366 |
| POP909 controlled | madmom RNN + DBN | .9949 | .9804 | .9899 | .9899 |
| POP909 original | Smart Tempo | .2966 | .1152 | .0163 | .0163 |
| POP909 original | Beat This! small0, native ONNX | .9515 | .9926 | .6519 | .6519 |
| POP909 original | Beat This! small0, PyTorch | .9515 | .9926 | .6519 | .6519 |
| POP909 original | madmom RNN + DBN | .9925 | .9926 | .9852 | .9852 |

Beat This! small0 is the `analysis.song` default. Its native beat F
exceeded Smart Tempo on all three sets and its overall downbeat F rose
from .1446 to .6466, a gain of .5020. The FP32 export occupies 10,818,654
bytes and is checked by SHA-256 on load. Complete song analysis on the
180-second POP909 render took 12.475 s on CPU with Beat This! and
8.001 s with the onset-based path. The measured budget was 30 s.
madmom's 25.259 s on that render measures its Python rhythm stage alone.

| Dataset | Chord recognizer | Root | Majmin | MIREX | Sevenths | Tetrads | Segmentation |
|---|---|---:|---:|---:|---:|---:|---:|
| GuitarSet | Chordino | .4968 | .5166 | .5166 | .4394 | .3107 | .7214 |
| GuitarSet | madmom DeepChroma + CRF | .4757 | .4996 | .4521 | .3940 | .2735 | .7229 |
| GuitarSet | BTC large vocabulary | .4576 | .4903 | .4649 | .4284 | .3005 | .6845 |
| GuitarSet | Native spectral chroma | .3394 | .2908 | .2731 | .2569 | .1979 | .5383 |
| POP909 controlled | Chordino | .9351 | .9404 | .8921 | .8653 | .8209 | .9381 |
| POP909 controlled | madmom DeepChroma + CRF | .8753 | .8823 | .8370 | .8823 | .8370 | .8766 |
| POP909 controlled | BTC large vocabulary | .8263 | .8101 | .7685 | .7925 | .7518 | .8880 |
| POP909 controlled | Native spectral chroma | .9733 | .9702 | .9712 | .9506 | .9526 | .9712 |
| POP909 original | Chordino | .8797 | .8731 | .8504 | .8387 | .8138 | .8558 |
| POP909 original | madmom DeepChroma + CRF | .8165 | .8127 | .7886 | .8127 | .7886 | .8143 |
| POP909 original | BTC large vocabulary | .7591 | .7588 | .7363 | .7588 | .7363 | .8320 |
| POP909 original | Native spectral chroma | .8679 | .7719 | .7490 | .7719 | .7490 | .8633 |

The chord promotion gate requires real-recording majmin of at least .75
and a result above Chordino. Chordino led GuitarSet at .5166. All three
challengers fell below the gate. The application uses native spectral
chroma as a provisional chord preview with editable candidates and
explicit application. It ships without a separate chord checkpoint.

## Smart Tempo compatibility

The standalone `tempo.detect_curve` keeps the onset tracker and its
snapshot schema. A replacement also has to satisfy its existing exact
pulse-count requirement, 10 ms median error, 25 ms p95 error and
downbeat phase check. Twelve piano fixtures from the existing suite
covered six tempo patterns in two phases. The incumbent passed 12/12.
Beat This! peak picking passed 0/12, internal-gap interpolation passed
0/12 and interpolation plus snapping to a nearby incumbent onset
passed 1/12. These are replacement qualification results.

The unified song apply path interpolates consistent internal gaps and
extends a consistent bar phase while building the project grid. The
controlled POP909 001 end-to-end check measured 20.26 ms maximum barline
error and .9568 majmin after application. The same-input parity fixture
measured 100% native C++ versus NumPy chord label agreement and less than
0.001 ms maximum native ONNX versus PyTorch beat and downbeat difference.

## Reproduction

The offline environment uses a Python 3.12 venv under `.runtime/`,
PyTorch and TorchAudio 2.6.0 CPU, beat-this 1.1.0, ONNX Runtime 1.23.2,
mir_eval 0.8.2, and the revisions in [Third-party notices](../../THIRD_PARTY_NOTICES.md).
The application uses its original app-local ONNX Runtime and native C++.

1. Put the GuitarSet annotation and mono mic ZIPs in `.runtime/chord-beat-eval/`.
   The Zenodo MD5 values are `b39b78e63d3446f2e54ddb7a54df9b10` and
   `275966d6610ac34999b58426beb119c3`.
2. Put the original Beat This! checkpoint at `small0.ckpt` and the pinned BTC
   checkout at `btc/`. Install the pinned madmom checkout with its models
   submodule in the evaluation venv. Extract Sonic Annotator 1.7 Windows x64 to
   `sonic/` and copy the x64 Chordino plug-in and dictionary to `vamp/`.
3. Put `NNN.mid`, `beat_midi.txt` and `chord_midi.txt` in
   `pop909/NNN/` for tracks 001, 020 and 073.
4. Run the following from the lane worktree with its native build.

```powershell
python tests/eval/export_song_models.py .runtime/chord-beat-eval/small0.ckpt .runtime/chord-beat-eval/beat-this-small0.onnx
python tests/eval/render_pop909.py
python tests/eval/chord_beat.py --exe app/AIForMusic.exe
python tests/eval/qualify_smart_tempo.py
python tests/test_chord_beat.py --checkpoint .runtime/chord-beat-eval/small0.ckpt --pop909-index .runtime/chord-beat-eval/pop909-fixtures.json
```

Per-excerpt scores and timings are written to
`.runtime/chord-beat-eval/ab-native.json`. Reference predictions and
native worker outputs are retained beside that report.
