#pragma once
#include "AnalysisTypes.h"
#include <array>

namespace afm::stems {
constexpr int sampleRate = 44100, segmentSamples = 485100;
using Stereo = std::array<std::vector<float>, 2>;
using Sources = std::array<Stereo, 4>; // drums, bass, other, vocals

// A session owns its runtime until every tensor/session has been destroyed.
// The worker supplies normalized stereo segments; this class has no devices.
class SCNet {
public:
    SCNet(const juce::File& applicationFolder, const juce::String& modelId, int threads = 2,
          const juce::String& provider = "auto");
    ~SCNet();
    void setThreads(int); // Both providers change between segments, never during Run.
    juce::var executionInfo() const;
    Sources segment(const Stereo&, const analysis::Progress&);
    double inferenceSeconds = 0, stftSeconds = 0, istftSeconds = 0;
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}
