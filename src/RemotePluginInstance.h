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
struct GroupRoute {
    juce::String scope, grouping, key, instanceId;
    bool offline = false;
};
std::unique_ptr<juce::AudioPluginInstance> create(const juce::PluginDescription&, double, int, juce::String& error,
                                                  const GroupRoute& = {});
bool reloadGroup(juce::AudioPluginInstance&, const std::vector<juce::AudioPluginInstance*>&, juce::String& error);
int runChild(const juce::StringArray& args);
void beginBlock(double sampleRate, int frames);
// Host transport policy, including proxies currently disabled by the graph.
void setRecording(bool);
bool isRemote(juce::AudioPluginInstance*);
inline constexpr size_t maxTrackBatch = 64;
bool canBatchTrackPlugin(juce::AudioPluginInstance*);
bool processTrackChain(te::ExternalPlugin* const*, size_t, const te::PluginRenderContext&);
juce::var status(juce::AudioPluginInstance&);
void openEditor(juce::AudioPluginInstance&, uintptr_t owner);
void closeEditor(juce::AudioPluginInstance&);
void refreshStateCache(juce::AudioPluginInstance&);
bool captureCurrentState(juce::AudioPluginInstance&, juce::MemoryBlock&, std::vector<float>&, juce::String& error);
void flushParameterEvents(juce::AudioPluginInstance&);
}
