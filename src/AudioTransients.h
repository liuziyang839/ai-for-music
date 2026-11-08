#pragma once
#include "Session.h"

namespace afm {
class TransientAnalysis {
public:
    TransientAnalysis();
    ~TransientAnalysis();
    var inspect(const juce::File&, double rate, juce::int64 first, juce::int64 end, double sensitivity, double gapMs);

private:
    struct Run;
    std::deque<std::shared_ptr<Run>> runs;
    juce::ThreadPool worker{1};
};
}
