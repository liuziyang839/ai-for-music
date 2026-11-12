#pragma once
#include "Session.h"

namespace afm {
// Transient output smoothing is armed only by an in-process built-in latency
// change. It does not repair asynchronous PDC timing or add steady-state delay.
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
