#pragma once
#include <juce_data_structures/juce_data_structures.h>
#include <future>

namespace afm {
// Owns one project's lock for the entire edit lifetime. Only the message thread
// touches this object; the worker receives a detached ValueTree and file path.
class ProjectRecovery {
public:
    explicit ProjectRecovery(const juce::File& project);
    ~ProjectRecovery();
    void write(juce::ValueTree, int historyLimit);
    void poll();
    void wait();
    void saved();
    juce::File snapshot, marker;
    bool pending = false, crashed = false, writing = false, edited = false;
    juce::String error;
private:
    juce::InterProcessLock lock;
    std::future<juce::String> worker;
    juce::ValueTree lastSnapshot;
};
}
