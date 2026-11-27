#pragma once
#include "Session.h"

namespace afm {
// Built-in latency changes and sample-render publication can arm a brief
// output guard for the graph replacement, with no steady-state delay.
class BuiltinContinuity final : private te::TransportControl::Listener, private juce::Timer {
public:
    explicit BuiltinContinuity(te::Edit&);
    ~BuiltinContinuity() override;
    void arm();
    var masterStatistics() const;
    var resetMasterMeasurement();
private:
    void playbackContextChanged() override;
    void timerCallback() override;
    te::Edit& edit;
    struct OutputState;
    std::map<te::OutputDevice*, std::shared_ptr<OutputState>> outputs;
    class OutputNode;
};
void requestBuiltinLatencyChange(te::Edit&);
}
