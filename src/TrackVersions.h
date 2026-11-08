#pragma once
#include "Session.h"

namespace afm {
var trackVersionIndicator(te::AudioTrack&);
void unlinkDuplicatedTrackVersions(te::AudioTrack&);
std::vector<juce::ValueTree> inactiveVersionClips(const te::AudioTrack&);
}
