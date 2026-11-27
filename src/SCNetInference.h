#pragma once
#include "AnalysisTypes.h"
#include <array>

namespace afm::stems {
constexpr int sampleRate = 44100, segmentSamples = 485100;
constexpr int vocalSegmentSamples = 352800;
using Stereo = std::array<std::vector<float>, 2>;
using Sources = std::array<Stereo, 4>; // drums, bass, other, vocals
juce::var modelInfo(const juce::File& applicationFolder, const juce::String& id);
juce::File modelFile(const juce::File& applicationFolder, const juce::File& storage, const juce::var& model);
bool modelPresent(const juce::File&, const juce::var& model);

// A session owns its runtime until every tensor/session has been destroyed.
// The worker supplies stereo segments with the preprocessing required by the selected model.
class SCNet {
public:
    SCNet(const juce::File& applicationFolder, const juce::String& modelId, int threads = 2,
          const juce::String& provider = "auto", const juce::File& modelStorage = {});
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
