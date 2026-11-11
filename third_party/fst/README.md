# FST compatibility definitions

These files are **not the Steinberg VST2 SDK**. No original Steinberg VST2 SDK
has been downloaded or bundled for this integration.

Upstream: IOhannes m zmölnig / IEM, [Free Studio Technology](https://git.iem.at/zmoelnig/FST).
Version: 0.177.0, commit `647af068765b75867e3a28b4dd8991ab9ed47f7c`.
License: GPL-3.0-or-later; see `LICENSE` and the retained header notice.
Original `fst/fst.h` SHA-256:
`3f80cd097ee36545c6605171157842f2b9d6eec07afc3a8c60e21ad5e73c23da`.

The two small `aeffect.h` / `aeffectx.h` entry headers are AFM adapters for JUCE's
include layout. AFM modifies `fst.h`: public callback/dispatcher numbers, MIDI
and time-info layout, pin-property reserved storage, fixed array capacities,
effect flags and trailing storage, and string capacities. The adapter contains
Windows 64-bit ABI size/offset assertions. Unsupported upstream constants remain
marked as unknown; their placeholder values must not be advertised as implemented.

Cross-check source for public opcodes, MIDI and time-info member order:
[LMMS VeSTige `include/aeffectx.h`](https://github.com/LMMS/lmms/blob/f2a4cd24de5ab61c12d706d8d8fed0b731963467/include/aeffectx.h),
commit `f2a4cd24de5ab61c12d706d8d8fed0b731963467`, copyright 2006 Javier Serrano Polo,
GPL-2.0-or-later. The combined compatibility layer is distributed under
GPL-3.0-or-later. Local corrections are identified here rather than represented
as unmodified upstream behavior. See `../../docs/vst2-hosting.md` for limitations.
