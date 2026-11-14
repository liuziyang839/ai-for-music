#pragma once
#include "Session.h"

namespace afm {
struct WarpAnchor {
    double sourceSeconds, targetBeat;
    bool operator==(const WarpAnchor&) const = default;
};
using WarpMap = std::vector<WarpAnchor>;
inline constexpr int maxWarpAnchors = 4098;

inline juce::ValueTree warpState(const te::Clip& clip) {
    return clip.state.getChildWithName(te::IDs::AFM_WARP);
}
WarpMap readWarp(const juce::ValueTree&);
String warpEligibility(const te::Clip&);
bool warpSegmentFits(WarpAnchor from, WarpAnchor to, double sampleRate);
double warpBeatAtSource(const WarpMap&, double sourceSeconds);
double warpSourceAtBeat(const WarpMap&, double targetBeat);
te::TimeDuration warpOffsetAt(const te::Edit&, te::TimePosition start, double offsetBeats);
}
