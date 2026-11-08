#pragma once
#include "Session.h"

namespace afm {
inline constexpr auto drumRackType = "drum_rack";
inline const juce::Identifier drumPadType("AFM_DRUM_PAD");

void registerDrumRack(te::Engine&);
bool isDrumRack(const te::Plugin&);
var drumRackSnapshot(te::AudioTrack&);
}
