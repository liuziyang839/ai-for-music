#pragma once
#include "Session.h"

namespace afm {
inline constexpr auto drumRackType = "drum_rack";
inline const juce::Identifier drumPadType("AFM_DRUM_PAD");
inline constexpr int drumPadLimit = 32;
inline constexpr int drumPadMinFrames = 32;
inline constexpr int drumRackMaxFrames = 16 * 1024 * 1024;
inline constexpr double drumPadMaxSeconds = 30.0;

void registerDrumRack(te::Engine&);
bool isDrumRack(const te::Plugin&);
var drumRackSnapshot(te::AudioTrack&);
}
