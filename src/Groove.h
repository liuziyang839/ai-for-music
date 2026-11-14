#pragma once
#include "Session.h"

namespace afm {
struct GrooveCell {
    double offset;
    std::optional<int> velocity;
};

struct GrooveMatch {
    double beat;
    double velocityDelta;
};

struct GrooveMap {
    double grid;
    std::vector<std::optional<GrooveCell>> cells;
    double meanVelocity;
    std::optional<GrooveMatch> match(double beat, double origin, double capture) const;
};

struct GrooveSettings {
    double timing, velocity, capture;
    bool fromBar;
    double origin(const te::Edit&, double clipStart) const;
};

GrooveMap readGroove(const te::Edit&, const String& id);
GrooveMap capturePlayerMidiGroove(te::MidiClip&, double grid, int steps);
GrooveSettings grooveSettings(const var&);
juce::Array<var> grooveSummaries(const te::Edit&);
}
