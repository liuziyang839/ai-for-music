#pragma once
#include "Session.h"
#include <atomic>

namespace afm {
class ControlServer final : private juce::Thread {
public:
    explicit ControlServer(Session&);
    ~ControlServer() override;
    bool ready() const { return listening; }
private:
    void run() override;
    Session& session;
    juce::StreamingSocket listener;
    juce::File endpoint;
    juce::String token;
    bool listening = false;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
};
}
