#pragma once
#include "Session.h"

namespace afm {
bool hasArticulationMap(const te::MidiClip&);
bool hasArticulationMarkers(const te::MidiList&);
juce::Array<var> articulationMap(const te::AudioTrack&);
var articulationLane(const te::MidiClip&);
juce::MidiMessageSequence articulationPlayback(juce::MidiMessageSequence, const te::MidiList&, te::MidiClip&);
}
