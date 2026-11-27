#pragma once
#include "AnalysisTypes.h"

namespace afm::analysis {
struct BeatOnset {
    double seconds = 0;
    double strength = 0;
    double bass = 0;
};

var tempoCurve(const Audio&, int beatsPerBar, double beatUnit, const Progress&, bool alignDownbeats = false);
var tempoCurve(const std::vector<BeatOnset>&, double duration, int beatsPerBar,
               double beatUnit, const Progress&);
}
