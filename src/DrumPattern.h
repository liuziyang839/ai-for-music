#pragma once
#include "Session.h"

namespace afm {
inline const juce::Identifier drumPatternProperty("AFM_DRUM_PATTERN_ID");

juce::Array<var> drumPatternsSnapshot(te::Edit&);
void refreshVersionDrumPattern(te::MidiClip&);
}
