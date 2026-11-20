#pragma once
#include <stdexcept>

namespace afm {
inline constexpr auto allMidiInputId = "all_midi_in";
struct NoMidiInput : std::runtime_error { using std::runtime_error::runtime_error; };
}
