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
// Product API. The development gate above intentionally retains its phase-0 ABI.
namespace afm::remotePlugin {
void configure(const juce::File& runtimeRoot);
std::unique_ptr<juce::AudioPluginInstance> create(const juce::PluginDescription&, double, int, juce::String& error);
int runChild(const juce::StringArray& args);
void beginBlock(double sampleRate, int frames);
// Host transport policy, including proxies currently disabled by the graph.
void setRecording(bool);
bool isRemote(juce::AudioPluginInstance*);
juce::var status(juce::AudioPluginInstance&);
bool reload(juce::AudioPluginInstance&, juce::String& error);
void openEditor(juce::AudioPluginInstance&, uintptr_t owner);
void closeEditor(juce::AudioPluginInstance&);
void refreshStateCache(juce::AudioPluginInstance&);
void flushParameterEvents(juce::AudioPluginInstance&);
}
