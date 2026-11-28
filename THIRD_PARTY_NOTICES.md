# Third-party notices

## SCNet GPU inference

The optional SCNet GPU worker uses Microsoft's pinned ONNX Runtime DirectML
1.23.0 package (MIT, source commit `0b2c4ac474a32ed700fd75435fb180ddfbbb4af6`)
and its Microsoft.AI.DirectML 1.15.4 dependency. **DirectML.dll uses the Microsoft
DirectML software license, separately from the MIT execution provider.** Those
terms permit redistribution in qualifying Windows/Xbox applications. Complete
license texts and third-party notices are in [third_party/inference](third_party/inference/)
and copied into the development application's `licenses` folder.

The x64 DLLs are `onnxruntime.dll` (17,201,208 bytes),
`onnxruntime_providers_shared.dll` (22,048 bytes), and `DirectML.dll`
(18,527,776 bytes), 35,751,032 bytes total. Official NuGet URLs, package hashes,
and individual DLL hashes are pinned in [models/manifest.json](models/manifest.json).
These DLLs live in `inference/directml/`; the existing CPU ORT 1.23.2 runtime
and Basic Pitch remain separate. No graphics driver or system software is installed.
GPU creation, execution, or invalid-output failures release the GPU session and
restart the complete task on the CPU, discarding partial GPU accumulation.

## Message-thread diagnostics

`cmake/juce-message-thread-observer.patch` modifies the existing pinned JUCE
message manager, timer and Win32 dispatch sources to call an optional project
observer. It is applied locally by CMake; existing JUCE license terms and notices
continue to apply. The diagnostic writer, capture writer and native gain-clock
extensions are project code. This change adds no downloaded runtime, model or
third-party package. See [diagnostic implementation](docs/message-thread-diagnostics.md).

## Vocal pitch rendering

The native pitch worker uses project-written TD-PSOLA with the shared pYIN tracker.
The polyphonic/noisy fallback uses official Rubber Band 4.0.0 R3, GPL-2.0-or-later.
The benchmark also compares the existing MIT Signalsmith Stretch 1.3.2 bundle.
Exact source URLs, archive/header/tree SHA-256 values and complete license texts
are in [third_party/pitch](third_party/pitch/). The Rubber Band source archive hash
is `e664875bd4c34990bce0df20a13bba70b2174ed454804732dcc552e537eb5784`.
It uses its official self-contained compilation unit; no external FFT/resampler
packages were installed. The build copies complete license texts into the development
application and Settings About displays them. PSOLA passes all fifteen synthetic
pitch/formant gates. R3 and Signalsmith retain their failed results.
See [the comparison and acceptance evidence](docs/vocal-pitch-editing.md).

## ARA 2 host and reference fixture

Celemony's official ARA SDK release `releases/2.3.0` is pinned to the revisions below.
The SDK/API/library use Apache-2.0. Complete licenses, the SDK NOTICE, exact source
URLs, archive byte counts and SHA-256 values are in [third_party/ara](third_party/ara/).

| Part | Full commit | Source archive SHA-256 |
|---|---|---|
| ARA_SDK | 0005c532bb03eb210e7bb490329fc6d7ba1792c7 | 24b693f89a353ed008e70c18bd934c2520df22ac578ee2236a3f68abf98df2e4 |
| ARA_API | 65ec5c43b943a48cb5446f448a0492db6af8534b | 3729436772bd333ee5859320d7593259ce9572e1b920b60e019061ff8da70615 |
| ARA_Library | d18a6a5e489816316be84a9de0eaf7307bc1abe4 | 1ce49de46dad4f95b62102600183ee03a3dc3187b3be54b5596a88c52aabdc65 |

Integration uses the existing JUCE ARA host utilities and pinned Tracktion
document/source/region code. Local patches retain headless factory module
lifetime, add source/analysis/region diagnostics, and capture processor/native
state with the document archive. Existing JUCE and Tracktion licenses apply.

The test-only VST3 wrapper uses the existing JUCE `ARAPluginDemo.h` at commit
`7ff644f65d7daa1428c34b9738ebb5c449dc9172`, header SHA-256
`6cf72496e11304b4865cd9fa1267dc9da6a5b7f6e1e761c2db0239aeeebb0a13`.
Its full ISC notice is copied to `third_party/ara/JUCE-ARA-Example-NOTICE.txt`.
The wrapper adds a gain control and momentary document-edit control for automated
state-recovery checks. SDK and fixture notices are copied into the development
application. Settings About displays the SDK notices. Independent factory probing
uses these SDK interfaces and Win32 without JUCE detection. The local JUCE patch
matches factory plugInName for differing class names and records API generations.
Pro 9.1.0.5 provides legacy ARA 1.0. Auto-Tune and Melodyne ARA2 acceptance remains
pending because the installed commercial targets expose no ARA2 extension.
[Official Celemony SDK](https://github.com/Celemony/ARA_SDK)

## Local audio analysis

ONNX Runtime 1.23.2 (Microsoft, MIT) is loaded only by the native analysis worker.
Spotify Basic Pitch 0.4.0 / ICASSP 2022 (Spotify AB, Apache-2.0) supplies the
bundled ONNX graph. Fixed official source URLs, byte lengths and SHA-256 hashes
are in [the model manifest](models/manifest.json). Full license and notice texts
are in [third_party/inference](third_party/inference/); the build copies them to
the development application's `licenses/` directory and Settings → About displays
them. Algorithm, execution and validation details: [audio analysis](docs/audio-analysis.md).

Native note-decoder thresholds and onset-aware harmonic filtering are local
adaptations, including the rapid-note default selected in November 2026. The
unchanged model and its license retain the same hashes and attribution.

## Native VST2 compatibility headers

`third_party/fst/pluginterfaces/vst2.x/fst.h` is based on Free Studio Technology
0.177.0, IOhannes m zmölnig / IEM, commit
`647af068765b75867e3a28b4dd8991ab9ed47f7c`, GPL-3.0-or-later.
The complete license is in `third_party/fst/LICENSE`.

Public interface corrections were cross-checked with LMMS VeSTige,
`include/aeffectx.h`, Javier Serrano Polo (2006), GPL-2.0-or-later,
commit `f2a4cd24de5ab61c12d706d8d8fed0b731963467`.
The modified layer is GPL-3.0-or-later. Detailed provenance and local changes:
[FST notice](third_party/fst/README.md).

This is a reverse-engineered compatibility layer, **not the Steinberg VST2 SDK**.
No original Steinberg VST2 SDK is included. Existing Tracktion, JUCE, WebView2 and
other dependencies retain their own upstream notices and license terms.

## SCNet stem-separation evaluation

SCNet and SCNet-large pretrained weights are MIT, expressly granted by the
author on 2026-07-17, including redistribution of ONNX conversions:
https://github.com/starrytong/SCNet/issues/35#issuecomment-4999873539
Copyright (c) 2024 starrytong. Full MIT text is in
`third_party/scnet/SCNet-LICENSE.txt` and the two model LICENSE files.

The selected INT8 exports are by audiojs, with fixed revisions, URLs, byte counts
and SHA-256 in `models/manifest.json`. Converter source revision
`3ef9c0469766ddf98592a80338435ac8f4a693a9` uses MIT (Copyright Dmitry Iv);
its prefatory dedication expressly does not alter the material license.
Full converter license and attribution NOTICE are retained in `third_party/scnet/`.
The checkpoint release implementation is ZFTurbo/Music-Source-Separation-Training,
revision `84b1eac0887756b4f1a9d7a1ff49105939749ed2` (MIT), credited there.

Training data MUSDB18-HQ has research/educational-use restrictions, including
commercial-use restrictions without rights-holder permission:
https://zenodo.org/records/3338373 . Those dataset terms are distinct from the
author's explicit MIT grant for the released pretrained weights. No dataset is
included or downloaded by this implementation. See the model cards and retained
provenance for the unresolved downstream reach of dataset terms.

### Stem separation research

The M2-1 comparison uses local research assets. The candidate checkpoints and
audio datasets are outside the application bundle.

| Asset | License and provenance |
|---|---|
| MUSDB18-HQ | Educational use. Commercial use requires the copyright holders' express permission. [Zenodo 3338373](https://zenodo.org/records/3338373) |
| MUSDB18 7-second excerpts | Derived from the original MUSDB18 tracks, which retain their individual rights. [Zenodo 3270814](https://zenodo.org/records/3270814), [SigSep track and rights overview](https://github.com/sigsep/website/blob/master/content/datasets/musdb.md) |
| Kim Mel-Band RoFormer | The author labels the checkpoint MIT at the pinned model revision. [KimberleyJSN model card](https://huggingface.co/KimberleyJSN/melbandroformer/blob/ac9b0614ab3cd7f77219e18ba494dfd93956c348/README.md) |
| Kim Mel-Band RoFormer ONNX | Optional 464,050,097-byte audiojs conversion with float16 weights and float32 inference. The published conversion is MIT. Its training data is unspecified in the source model card. [Conversion and attribution](https://huggingface.co/audiojs/mel-roformer/blob/c1aba02c00a0bee852d6754fe6ede8164f90a4b3/README.md), [MIT license](https://huggingface.co/audiojs/mel-roformer/blob/c1aba02c00a0bee852d6754fe6ede8164f90a4b3/LICENSE) |
| BS-RoFormer viperx 1297 | The public UVR release provides the checkpoint. A separate weight license could not be verified. [UVR release](https://github.com/TRvlvr/model_repo/releases/tag/all_public_uvr_models) |
| BS-RoFormer four-stem (`model_bs_roformer_ep_17_sdr_9.6568.ckpt`) | ZFTurbo explicitly identifies this checkpoint as MIT and identifies MUSDB18-HQ as training data. [Author's grant](https://github.com/ZFTurbo/Music-Source-Separation-Training/issues/254#issuecomment-5914058767) |
| HTDemucs-ft and HTDemucs 6s | Demucs 4.0.1 code is MIT. The maintainer's statement about pretrained weights limits them to scientific use. An explicit weight grant for these v4 checkpoints could not be verified. [Code license](https://github.com/facebookresearch/demucs/blob/e976d93ecc3865e5757426930257e200846a520a/LICENSE), [Maintainer's statement](https://github.com/facebookresearch/demucs/issues/327#issuecomment-1134828611) |
| BS PolarFormer and SCNet XL IHF | The checkpoints are publicly listed. An explicit weight license for either specific release asset could not be verified. [BS PolarFormer license discussion](https://github.com/ZFTurbo/Music-Source-Separation-Training/issues/259), [SCNet XL IHF license discussion](https://github.com/ZFTurbo/Music-Source-Separation-Training/issues/245) |
| MSST Python reference | MIT at `1f700c386e0dd763fe0a57242bb9420dce987354`. [Source license](https://github.com/ZFTurbo/Music-Source-Separation-Training/blob/1f700c386e0dd763fe0a57242bb9420dce987354/LICENSE) |
| PyTorch and fast-bss-eval | BSD-3-Clause for PyTorch and MIT for fast-bss-eval. Used by the offline reference evaluation. [PyTorch license](https://github.com/pytorch/pytorch/blob/v2.6.0/LICENSE), [fast-bss-eval license](https://github.com/fakufaku/fast_bss_eval/blob/v0.1.4/LICENSE) |

## Score engraving (VexFlow)

The score editor draws notation with VexFlow 5.2.0 (`vexflow` on npm, pinned exactly in
`ui/package.json`), MIT License; the full text is in [third_party/vexflow/LICENSE](third_party/vexflow/LICENSE).
The `vexflow/bravura` entry embeds two fonts as data URIs: Bravura (Steinberg Media
Technologies GmbH) and Academico (VexFlow's text font), both under the SIL Open Font
License 1.1. The fonts are used unmodified and are only loaded when the score tab opens.

## LAME 3.100

The host links the LAME C MP3 encoder under the GNU Lesser General Public
License, version 2 or later. The pinned upstream release archive is available
from the Debian source mirror at
https://deb.debian.org/debian/pool/main/l/lame/lame_3.100.orig.tar.gz
(SHA-256 `ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e`).
See `third_party/lame/LAME-LICENSE.txt` and `third_party/lame/LAME-LGPL.txt`.

## Song beat and chord analysis

| Component | License and provenance |
|---|---|
| Beat This! small0 | CPJKU reference code and released model, MIT. Copyright (c) 2024 Institute of Computational Perception, JKU Linz, Austria. The bundled FP32 ONNX conversion is pinned by source and output SHA-256 in `models/manifest.json`. The upstream author discusses training-song rights separately. [Source and license](https://github.com/CPJKU/beat_this/tree/ad7974846029835307ba19a3d5cefbf40b243041), [author discussion](https://github.com/CPJKU/beat_this/issues/18), [retained license](third_party/inference/Beat-This-LICENSE.txt) |
| madmom RNN + DBN, DeepChroma + CRF and CNN + CRF | Offline comparison uses BSD-3-Clause code at `27f032e8947204902c675e5e341a3faf5dc86dae` and CC BY-NC-SA 4.0 pretrained models at `7e3dc1b0cad499792767074d03c38b194b9b0a79`. [Code license](https://github.com/CPJKU/madmom/blob/27f032e8947204902c675e5e341a3faf5dc86dae/LICENSE), [models license](https://github.com/CPJKU/madmom_models/blob/7e3dc1b0cad499792767074d03c38b194b9b0a79/LICENSE) |
| Chordino / NNLS Chroma | Native worker adaptation of Matthias Mauch and Queen Mary University of London's Chordino, GPL-2.0-or-later. Pinned source `4c5f214a75cb354f8d8c933e161377c5b4d83713`. The application compiles the vendored log-frequency, whitening and note-dictionary helpers and the Lawson–Hanson NNLS solver. The native adaptation uses JUCE FFT, the built-in chord profiles and the upstream Viterbi transition model. The community Windows x64 Vamp build and Sonic Annotator 1.7 run only for offline reference evaluation. [Pinned upstream source](https://github.com/c4dm/nnls-chroma/tree/4c5f214a75cb354f8d8c933e161377c5b4d83713), [GPL text](third_party/chordino/COPYING), [Windows reference build](https://github.com/jotapemj/nnls-chroma-win64/tree/v1.1-win64), [Sonic Annotator](https://github.com/sonic-visualiser/sonic-annotator/tree/sonic-annotator-1.7) |
| BTC large vocabulary | Offline comparison uses the MIT repository and the included pretrained checkpoint at `2682317be668032e6e4b269ded36adaa2ad57df0`. Copyright (c) 2019 Jonggwon Park. [Source, license and weights](https://github.com/jayg996/BTC-ISMIR19/tree/2682317be668032e6e4b269ded36adaa2ad57df0) |
| GuitarSet 1.1.0 | CC BY 4.0. Qingyang Xi, Rachel M. Bittner, Johan Pauwels, Xuzhou Ye and Juan P. Bello. Evaluation uses the released mono microphone recordings and timing/chord annotations. [Zenodo 3371780](https://zenodo.org/records/3371780) |
| POP909 | The source repository carries MIT. Arrangements are based on existing compositions whose underlying rights are separate. MIDI excerpts and annotations are used for local offline rendering and metrics. [Dataset repository](https://github.com/music-x-lab/POP909-Dataset), [dataset paper](https://arxiv.org/abs/2008.07142) |
| mir_eval, PyTorch, TorchAudio, librosa | Offline metric, export and reference tools. [mir_eval MIT](https://github.com/mir-evaluation/mir_eval/blob/0.8.2/LICENSE), [PyTorch BSD-3-Clause](https://github.com/pytorch/pytorch/blob/v2.6.0/LICENSE), [TorchAudio BSD-2-Clause](https://github.com/pytorch/audio/blob/v2.6.0/LICENSE), [librosa ISC](https://github.com/librosa/librosa/blob/0.11.0/LICENSE.md) |

## Real-time Pitch Tune evaluation

| Component | License and provenance |
|---|---|
| Vocadito | CC BY 4.0. Rachel M. Bittner, Katherine Pasalo, Juan José Bosch, Gabriel Meseguer-Brocal and David Rubinstein. The 40 released recordings and F0 annotations are used for offline evaluation. The archive has MD5 `dea40fd18f14d899643c4ba221b33a46`. [Dataset](https://doi.org/10.5281/zenodo.5578807), [paper](https://arxiv.org/abs/2110.05580), [license](https://creativecommons.org/licenses/by/4.0/) |
| SwiftF0 0.3.0 | MIT, Copyright (c) 2025-2026 Lars Nieradzik. The upstream ONNX graph (135,090 bytes, SHA-256 `6385e8c2ebc3872e82c9ff5946228de44cd3be77a750ea53698b7dbfe94b0a22`) is extracted from the pinned PyPI wheel to `.runtime/` for independent offline measurement and native bounded-lookahead trials. [Official release and license](https://github.com/lars76/swift-f0/tree/v0.3.0), [published wheel](https://pypi.org/project/swift-f0/0.3.0/#files) |
| NumPy, SoundFile and libsndfile | Local offline evaluation only. [NumPy BSD-3-Clause](https://github.com/numpy/numpy/blob/main/LICENSE.txt), [SoundFile BSD-3-Clause](https://github.com/bastibe/python-soundfile/blob/master/LICENSE), [libsndfile LGPL-2.1-or-later](https://github.com/libsndfile/libsndfile/blob/master/COPYING) |

The native detector and shifter are original code informed by the published
YIN and pitch-synchronous waveform processing methods. [YIN paper](https://doi.org/10.1121/1.1458024),
[PSOLA paper](https://doi.org/10.1016/0167-6393(90)90021-Z).
