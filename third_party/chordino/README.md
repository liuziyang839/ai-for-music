# Chordino / NNLS Chroma

These sources come from [c4dm/nnls-chroma at 4c5f214](https://github.com/c4dm/nnls-chroma/tree/4c5f214a75cb354f8d8c933e161377c5b4d83713).
Matthias Mauch and Queen Mary University of London distribute Chordino
under the GNU GPL version 2 or later. See [COPYING](COPYING).

- `nnls.c` and `nnls.h` are the upstream Lawson–Hanson solver translation.
- `chromamethods.cpp` and `chromamethods.h` retain the numerical helpers
  and chroma windows. The external dictionary loader and Boost dependencies
  have been removed. `src/ChordinoDSP.cpp` generates Chordino's built-in
  dictionary and runs the native FFT, NNLS and HMM stages.
