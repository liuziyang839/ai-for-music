#pragma once
#include "Commands.h"

namespace afm {
inline constexpr double timelineEpsilon = 1.0e-8;
inline constexpr double midiTick = 1.0 / 960.0;
inline constexpr int maxTimelinePoints = 512;

struct TempoPoint {
    double beat, bpm;
    float curve;
    std::optional<double> endBpm;
    bool operator==(const TempoPoint&) const = default;
};

struct MeterPoint {
    double beat;
    int numerator, denominator;
    bool triplets;
    bool operator==(const MeterPoint&) const = default;
    double barLength() const { return 4.0 * numerator / denominator; }
};

std::vector<TempoPoint> readTempoPoints(const te::TempoSequence&);
std::vector<MeterPoint> readMeterPoints(const te::TempoSequence&);
te::tempo::Sequence makeTempoSequence(const std::vector<TempoPoint>&, const std::vector<MeterPoint>&);
void replaceTempoPoints(te::Edit&, const std::vector<TempoPoint>&);
void replaceMeterPoints(te::Edit&, const std::vector<MeterPoint>&);

struct ChainOccurrence {
    String markerId, name;
    double sourceStart, sourceEnd;
    int step, repeat;
};

var compileChainTimeline(te::Edit&, const std::vector<ChainOccurrence>&, bool apply);
}
