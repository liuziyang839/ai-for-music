# Third-party notices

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
