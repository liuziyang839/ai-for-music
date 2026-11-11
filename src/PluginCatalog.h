#pragma once
#include <tracktion_engine/tracktion_engine.h>

namespace afm {
inline juce::StringArray pluginScanPaths(tracktion::Engine& engine) {
    auto& settings = engine.getPropertyStorage().getPropertiesFile();
    if (settings.containsKey("AFM_PLUGIN_SCAN_PATHS")) {
        juce::StringArray paths;
        const auto saved = juce::JSON::parse(settings.getValue("AFM_PLUGIN_SCAN_PATHS"));
        if (const auto* items = saved.getArray()) for (const auto& item : *items) paths.add(item.toString());
        return paths;
    }
    return {"C:\\Program Files\\Common Files\\VST3", "C:\\Program Files\\VSTPlugins",
        "C:\\Program Files\\Steinberg\\VstPlugins", "C:\\Program Files\\Common Files\\VST2"};
}
}
