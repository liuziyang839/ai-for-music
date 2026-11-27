#pragma once
#include <tracktion_engine/tracktion_engine.h>
#include <cstdint>

namespace afm {
inline constexpr auto pluginIsolationModeProperty = "AFM_ISOLATION_MODE";
inline constexpr auto pluginIsolationRoutingModeProperty = "AFM_ISOLATION_ROUTING_MODE";
inline constexpr auto pluginIsolationGroupingProperty = "AFM_ISOLATION_GROUPING";
inline constexpr auto pluginIsolationTrackProperty = "AFM_ISOLATION_TRACK";
inline constexpr auto defaultPluginIsolationGroupingSetting = "AFM_PLUGIN_DEFAULT_ISOLATION_GROUPING";
bool validPluginIsolationGrouping(const juce::String&);
juce::String pluginIsolationGrouping(const tracktion::ExternalPlugin&);
void setPluginIsolationMode(juce::ValueTree, const juce::String&, const juce::String& grouping = "instance");
bool reloadPluginIsolation(tracktion::ExternalPlugin&, juce::String& error);
juce::String effectivePluginIsolationMode(const tracktion::ExternalPlugin&);
std::shared_ptr<void> createNativePluginCallContext(tracktion::ExternalPlugin&);
void* enterNativePluginCall(void*) noexcept;
void leaveNativePluginCall(void*) noexcept;
void installPluginIsolation(tracktion::Engine&, const juce::File& runtimeRoot);
juce::PluginDescription isolatedCreationDescription(tracktion::ExternalPlugin&, const juce::PluginDescription&);
juce::var pluginIsolationStatus(tracktion::ExternalPlugin&);
bool notePluginIsolationChange(tracktion::ExternalPlugin&);
void resetPluginCrashObservation(const juce::String& instanceId);
int previousPluginCrashCount(const juce::PluginDescription&);
juce::int64 lastPluginCrashAt(const juce::PluginDescription&);
void setPluginEditorOwner(uintptr_t);
uintptr_t pluginEditorOwner();
// Captures the remote coherent recovery point only when it is safe to request native state.
void refreshPluginIsolationCache(tracktion::ExternalPlugin&);
}
