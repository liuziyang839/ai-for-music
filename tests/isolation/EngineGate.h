#pragma once
#include "../../src/Session.h"
#include <thread>
namespace afm {
class EngineGate final : private juce::Timer {
public:
    EngineGate(Session&, const juce::File& config);
    ~EngineGate() override;
private:
    void run();
    void timerCallback() override;
    Session& session;
    juce::var config, result;
    std::thread audio;
    double startAfter = 0;
    std::atomic<bool> stop{false}, done{false};
};
}
