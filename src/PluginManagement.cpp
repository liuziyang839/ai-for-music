#include "PluginManagement.h"
#include "Commands.h"
#include "PluginIsolation.h"

namespace afm {
using namespace juce;
namespace {
constexpr auto scanPrefix = "scan:";
constexpr int crashSuggestionThreshold = 3;

Array<var> load(te::Engine& engine) {
    const auto saved = JSON::parse(engine.getPropertyStorage().getPropertiesFile().getValue(pluginManagementSetting));
    if (auto* entries = saved.getArray()) return *entries;
    return {};
}

void store(te::Engine& engine, const Array<var>& entries) {
    auto& file = engine.getPropertyStorage().getPropertiesFile();
    file.setValue(pluginManagementSetting, JSON::toString(entries, true));
    require(file.saveIfNeeded(), "Could not save plugin manager settings");
}

String formatName(const PluginDescription& desc) {
    return desc.pluginFormatName == "VST" ? String("VST2") : desc.pluginFormatName;
}

var metadata(const PluginDescription& desc) {
    return object({{"key", desc.createIdentifierString()}, {"name", desc.name}, {"path", desc.fileOrIdentifier},
        {"format", formatName(desc)}, {"manufacturer", desc.manufacturerName}});
}

int indexFor(const Array<var>& entries, const String& key) {
    for (int i = 0; i < entries.size(); ++i)
        if (entries[i]["key"].toString() == key) return i;
    return -1;
}

String scanPathFor(const String& path) {
    if (!File::isAbsolutePath(path) || !path.endsWithIgnoreCase(".vst3")) return path;
    const File module(path);
    for (auto parent = module.getParentDirectory(); !parent.isRoot(); parent = parent.getParentDirectory())
        if (parent.hasFileExtension("vst3")) return parent.getFullPathName();
    return module.getFullPathName();
}

bool sameScanPath(const String& left, const String& right) {
    return scanPathFor(left).equalsIgnoreCase(scanPathFor(right));
}

var recordFor(const Array<var>& entries, const PluginDescription& desc) {
    const auto key = desc.createIdentifierString();
    const auto at = indexFor(entries, key);
    if (at >= 0 && entries[at]["state"].toString() == "blocked") return entries[at];
    for (const auto& row : entries) {
        const auto savedKey = row["key"].toString();
        const auto path = row["path"].toString();
        const bool fileFailure = savedKey.startsWith(scanPrefix) && sameScanPath(path, desc.fileOrIdentifier);
        const bool savedIdentity = desc.pluginFormatName.isEmpty() && (desc.uniqueId != 0 || desc.deprecatedUid != 0)
            && path.equalsIgnoreCase(desc.fileOrIdentifier) && desc.matchesIdentifierString(savedKey);
        if (fileFailure || savedIdentity) {
            if (row["state"].toString() == "blocked" || at < 0) return row;
        }
    }
    return at >= 0 ? entries[at] : var();
}

var withState(const var& row, const String& state, const String& reason, const String& error = {}) {
    auto result = var(row.getDynamicObject()->clone().release());
    auto* fields = result.getDynamicObject();
    fields->setProperty("state", state);
    fields->setProperty("reason", reason.isEmpty() ? var() : var(reason));
    fields->setProperty("scanError", error.isEmpty() ? var() : var(error));
    return result;
}

var describe(const PluginDescription& desc, const var& saved) {
    const auto crashCount = previousPluginCrashCount(desc);
    const auto at = lastPluginCrashAt(desc);
    auto state = saved["state"].toString();
    if (state.isEmpty()) state = "ok";
    auto reason = saved["reason"].toString();
    if (reason.isEmpty() && crashCount > 0) reason = "crashed";
    auto row = withState(metadata(desc), state, reason, saved["scanError"].toString());
    auto* fields = row.getDynamicObject();
    fields->setProperty("crashCount", crashCount);
    fields->setProperty("lastCrashAt", at > 0 ? var(at) : var());
    fields->setProperty("suggestBlock", state != "blocked" && crashCount >= crashSuggestionThreshold);
    return row;
}

var describeSaved(const var& saved) {
    auto row = var(saved.getDynamicObject()->clone().release());
    auto* fields = row.getDynamicObject();
    fields->setProperty("crashCount", 0);
    fields->setProperty("lastCrashAt", var());
    fields->setProperty("suggestBlock", false);
    return row;
}
}

bool isPluginBlocked(te::Engine& engine, const PluginDescription& desc) {
    return recordFor(load(engine), desc)["state"].toString() == "blocked";
}

bool isPluginBlocked(te::Engine& engine, const String& key) {
    const auto entries = load(engine);
    const auto index = indexFor(entries, key);
    return index >= 0 && entries[index]["state"].toString() == "blocked";
}

bool isPluginBlocked(const te::ExternalPlugin& plugin) {
    auto records = load(plugin.edit.engine);
    if (recordFor(records, plugin.desc)["state"].toString() == "blocked") return true;
    // Tracktion can substitute a catalog match for a missing binary. Respect
    // the original saved identity as well, even before the catalog is rebuilt.
    PluginDescription saved;
    saved.fileOrIdentifier = plugin.state[te::IDs::filename].toString();
    saved.uniqueId = (int)plugin.state[te::IDs::uniqueId].toString().getHexValue64();
    saved.deprecatedUid = (int)plugin.state[te::IDs::uid].toString().getHexValue64();
    return recordFor(records, saved)["state"].toString() == "blocked";
}

bool isPluginScanBlocked(te::Engine& engine, const String& path) {
    for (const auto& row : load(engine))
        if (row["state"].toString() == "blocked" && sameScanPath(row["path"].toString(), path)) return true;
    return false;
}

Array<PluginDescription> browseablePlugins(te::Engine& engine) {
    const auto records = load(engine);
    auto types = engine.getPluginManager().knownPluginList.getTypes();
    for (int i = types.size(); --i >= 0;) {
        const auto state = recordFor(records, types.getReference(i))["state"].toString();
        if (state == "hidden" || state == "blocked") types.remove(i);
    }
    return types;
}

Array<var> pluginManagerList(te::Engine& engine) {
    const auto records = load(engine);
    Array<var> rows;
    StringArray listed;
    for (const auto& desc : engine.getPluginManager().knownPluginList.getTypes()) {
        const auto saved = recordFor(records, desc);
        rows.add(describe(desc, saved));
        listed.add(desc.createIdentifierString());
    }
    for (const auto& row : records)
        if (!listed.contains(row["key"].toString())) rows.add(describeSaved(row));
    return rows;
}

var setPluginManagerState(te::Engine& engine, const String& key, const String& state) {
    require(state == "ok" || state == "hidden" || state == "blocked", "Plugin state must be ok, hidden or blocked");
    auto entries = load(engine);
    const auto index = indexFor(entries, key);
    for (const auto& desc : engine.getPluginManager().knownPluginList.getTypes()) {
        if (desc.createIdentifierString() != key) continue;
        auto row = withState(metadata(desc), state, state == "ok" ? "" : "user");
        if (index >= 0) entries.remove(index);
        if (state != "ok") entries.add(row);
        store(engine, entries);
        return describe(desc, row);
    }
    require(index >= 0, "Plugin catalog key not found");
    auto row = withState(entries[index], state, state == "ok" ? "" : "user");
    // Keep a path-only entry available for rescan even after the user unblocks it.
    entries.set(index, row);
    store(engine, entries);
    return describeSaved(row);
}

String pluginManagerPath(te::Engine& engine, const String& key) {
    for (const auto& desc : engine.getPluginManager().knownPluginList.getTypes())
        if (desc.createIdentifierString() == key) return scanPathFor(desc.fileOrIdentifier);
    const auto entries = load(engine);
    const auto index = indexFor(entries, key);
    require(index >= 0, "Plugin catalog key not found");
    return scanPathFor(entries[index]["path"].toString());
}

void updatePluginScanState(te::Engine& engine, const String& path, const String& rescanKey,
    bool success, const String& error) {
    auto entries = load(engine);
    if (success) {
        for (int i = entries.size(); --i >= 0;) {
            const auto& row = entries.getReference(i);
            const auto key = row["key"].toString();
            if (sameScanPath(row["path"].toString(), path)
                && (key == rescanKey || key.startsWith(scanPrefix) || row["reason"].toString() == "scan_failed"))
                entries.remove(i);
        }
    } else {
        auto recordFailure = [&](const var& row) {
            const auto key = row["key"].toString();
            const auto index = indexFor(entries, key);
            if (index >= 0 && key != rescanKey && entries[index]["reason"].toString() == "user"
                && entries[index]["state"].toString() == "blocked") return;
            auto failure = withState(row, "blocked", "scan_failed", error);
            if (index < 0) entries.add(failure); else entries.set(index, failure);
        };
        bool known = false;
        for (const auto& desc : engine.getPluginManager().knownPluginList.getTypes()) {
            if (!sameScanPath(desc.fileOrIdentifier, path)) continue;
            known = true;
            recordFailure(metadata(desc));
        }
        if (!known) {
            const File file(path);
            recordFailure(object({{"key", scanPrefix + path.toLowerCase()}, {"name", file.getFileNameWithoutExtension()},
                {"path", path}, {"format", file.hasFileExtension("dll") ? "VST2" : "VST3"}, {"manufacturer", ""}}));
        }
    }
    store(engine, entries);
}

void writePluginCatalog(te::Engine& engine, const File& file) {
    if (auto xml = engine.getPluginManager().knownPluginList.createXml()) {
        // Render children have private settings. Include only the effective
        // block policy in the workspace catalog they already receive.
        auto blocks = load(engine);
        for (int i = blocks.size(); --i >= 0;)
            if (blocks[i]["state"].toString() != "blocked") blocks.remove(i);
        if (!blocks.isEmpty()) xml->setAttribute(pluginManagementSetting, JSON::toString(blocks, true));
        TemporaryFile temp(file);
        if (xml->writeTo(temp.getFile())) temp.overwriteTargetFileWithTemporary();
    }
}

void readWorkerPluginCatalog(te::Engine& engine, const File& file, bool loadTypes) {
    if (auto xml = XmlDocument::parse(file)) {
        if (loadTypes) engine.getPluginManager().knownPluginList.recreateFromXml(*xml);
        if (xml->hasAttribute(pluginManagementSetting))
            engine.getPropertyStorage().getPropertiesFile().setValue(
                pluginManagementSetting, xml->getStringAttribute(pluginManagementSetting));
    }
}
}
