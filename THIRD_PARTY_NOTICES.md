# Third-party notices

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
pitch/formant gates. R3 and Signalsmith retain their failed results. ARA has not
started. See [the comparison and acceptance evidence](docs/vocal-pitch-editing.md).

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
