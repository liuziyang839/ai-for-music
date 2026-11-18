#pragma once
#include <tracktion_engine/tracktion_engine.h>
#include <cstdint>

namespace afm {
inline constexpr auto pluginIsolationModeProperty = "AFM_ISOLATION_MODE";
inline constexpr auto pluginIsolationRoutingModeProperty = "AFM_ISOLATION_ROUTING_MODE";
void setPluginIsolationMode(juce::ValueTree, const juce::String&);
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
void setPluginEditorOwner(uintptr_t);
uintptr_t pluginEditorOwner();
// Captures the remote coherent recovery point only when it is safe to request native state.
void refreshPluginIsolationCache(tracktion::ExternalPlugin&);
}
