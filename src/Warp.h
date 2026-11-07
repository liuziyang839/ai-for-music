#pragma once
#include "Session.h"

namespace afm {
struct WarpAnchor {
    double sourceSeconds, targetBeat;
    bool operator==(const WarpAnchor&) const = default;
};
using WarpMap = std::vector<WarpAnchor>;

inline juce::ValueTree warpState(const te::Clip& clip) {
    return clip.state.getChildWithName(te::IDs::AFM_WARP);
}
WarpMap readWarp(const juce::ValueTree&);
double warpBeatAtSource(const WarpMap&, double sourceSeconds);
double warpSourceAtBeat(const WarpMap&, double targetBeat);
te::TimeDuration warpOffsetAt(const te::Edit&, te::TimePosition start, double offsetBeats);
}
