# Live parameter implementation plan

The goal is continuous playback control with one undo action per gesture.

- [x] Read DEVELOPMENT.md and bridge-protocol.md and trace control commits, parameter refresh and automation playback.
- [x] Add Tracktion non-writing Touch override in cmake/tracktion-live-parameters.patch and apply it from CMakeLists.txt.
- [x] Implement parameter.live begin/update/end/cancel in src/Session.cpp, retaining resolved owners and one CallbackAction at end.
- [x] Scope parameter undo refresh in src/Session.cpp and Commands*.cpp to the affected owner and defer refresh to undo/redo.
- [x] Wire Fader/Knob call sites and latest-value animation-frame scheduler, retaining local values through final sync.
- [x] Build with powershell -ExecutionPolicy Bypass -File scripts/build.ps1.
- [x] Run tests/test_fader_live.py and UI tests, inspect hosted captures and .runtime/fader-live.json.
- [x] Run requested isolation, sync, commands, webhost, PDC and VST2 regressions against the same executable.
- [x] Review git diff --check, commit logical native/UI/test groups and report measurements and remaining verification gaps.


Verification completed on executable SHA-256
`3a6d514bf4bca0b77f0007c7dac87ff7bb8ba4ced2498bde0ad285cbd7c87d3b`.
All five live-control cases, production WebView checks and requested regressions
passed under the permitted two existing PDC dynamic failures. Track macro
compatibility passed 34 checks. The instrumented original Session baseline and
current native request medians were 663.75 and 57.15 microseconds.
The authoritative local report is `.runtime/fader-live.json`.
