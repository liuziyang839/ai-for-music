#pragma once
#include "Session.h"
#include <atomic>
namespace afm::isolationGate {
extern std::atomic<int64_t> graphDeadline;
extern std::atomic<int64_t> calls, fallbacks, exits, missingInput;
juce::PluginDescription description();
void install(te::Engine&, bool remote);
int child(const juce::String& slot);
juce::var resources();
}
