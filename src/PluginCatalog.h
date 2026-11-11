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

inline juce::String catalogName(juce::String text) {
    return text.toLowerCase().retainCharacters("abcdefghijklmnopqrstuvwxyz0123456789");
}
inline juce::String compatibilityId(const juce::PluginDescription& vst2) {
    // Canonical VST3 component CID (before Windows GUID byte swapping).
    auto hex = juce::String::toHexString((juce::uint32)vst2.uniqueId).paddedLeft('0', 8);
    auto name = vst2.name.toLowerCase().toUTF8();
    juce::String tail;
    for (int i = 0; i < 9; ++i)
        tail += juce::String::toHexString((unsigned int)(unsigned char)(i < name.sizeInBytes() - 1 ? name[i] : 0)).paddedLeft('0', 2);
    return ("565354" + hex + tail).toUpperCase();
}
inline int cidHash(const juce::String& cid) {
    if (cid.length() != 32) return 0;
    juce::uint32 hash = 0;
    for (int i = 0; i < 32; i += 8)
        hash = hash * 31 + (juce::uint32)cid.substring(i, i + 8).getHexValue64();
    return (int)hash;
}
inline juce::String replacementMatch(const juce::PluginDescription& old, const juce::PluginDescription& next) {
    if (old.pluginFormatName != "VST" || next.pluginFormatName != "VST3" || old.isInstrument != next.isInstrument) return {};
    const auto cid = compatibilityId(old);
    if (cidHash(cid) == next.uniqueId) return "compatibility_uid";
    // moduleinfo declares replacements independently of names and manufacturers.
    auto bundle = juce::File(next.fileOrIdentifier);
    while (!bundle.isDirectory() || !bundle.hasFileExtension("vst3")) {
        const auto parent = bundle.getParentDirectory();
        if (parent == bundle) break;
        bundle = parent;
    }
    const auto info = bundle.hasFileExtension("vst3") && bundle.isDirectory()
        ? juce::JSON::parse(bundle.getChildFile("Contents/Resources/moduleinfo.json")) : juce::var();
    if (const auto* mappings = info["Compatibility"].getArray()) for (const auto& mapping : *mappings) {
        if (cidHash(mapping["New"].toString()) != next.uniqueId) continue;
        if (const auto* ids = mapping["Old"].getArray()) for (const auto& id : *ids)
            if (id.toString().equalsIgnoreCase(cid)) return "compatibility_uid";
    }
    const auto vendor = catalogName(old.manufacturerName), name = catalogName(old.name);
    if (vendor.isNotEmpty() && name.isNotEmpty() && vendor == catalogName(next.manufacturerName) && name == catalogName(next.name))
        return "vendor_name";
    return {};
}
}
