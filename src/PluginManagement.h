#pragma once
#include <tracktion_engine/tracktion_engine.h>

namespace afm {
struct PluginBlocked {};
inline constexpr auto pluginManagementSetting = "AFM_PLUGIN_MANAGER_STATES";

bool isPluginBlocked(tracktion::Engine&, const juce::PluginDescription&);
bool isPluginBlocked(tracktion::Engine&, const juce::String& key);
bool isPluginBlocked(const tracktion::ExternalPlugin&);
bool isPluginScanBlocked(tracktion::Engine&, const juce::String& path);
juce::Array<juce::PluginDescription> browseablePlugins(tracktion::Engine&);
juce::Array<juce::var> pluginManagerList(tracktion::Engine&);
juce::var setPluginManagerState(tracktion::Engine&, const juce::String& key, const juce::String& state);
juce::String pluginManagerPath(tracktion::Engine&, const juce::String& key);
void updatePluginScanState(tracktion::Engine&, const juce::String& path, const juce::String& rescanKey,
    bool success, const juce::String& error);
void writePluginCatalog(tracktion::Engine&, const juce::File&);
void readWorkerPluginCatalog(tracktion::Engine&, const juce::File&, bool loadTypes = true);
}
