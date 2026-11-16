#include "Commands.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "ParallelRacks.h"
#include <charconv>

namespace afm {
using namespace juce;
namespace {
const Identifier managed("AFM_TRACK_MACRO"), absolute("AFM_ABSOLUTE");
const Identifier variationsType("AFM_MACRO_VARIATIONS"), variationType("AFM_MACRO_VARIATION");
const Identifier bankType("AFM_MACRO_BANK"), presetMacroType("AFM_MACRO_PRESET"), presetMapType("AFM_MACRO_MAP");
const Identifier key("key");
constexpr int maxMacros = 16, maxMappings = 32, maxVariations = 32;

ValueTree assignments(const te::Plugin& plugin) { return plugin.state.getChildWithName(te::IDs::MODIFIERASSIGNMENTS); }
bool isMapping(const ValueTree& state) { return state.hasType(te::IDs::MACRO) && (bool)state[absolute]; }

String curveName(float curve) { return curve > .001f ? "ease_in" : curve < -.001f ? "ease_out" : "linear"; }
float curveValue(const String& name) {
    require(name == "linear" || name == "ease_in" || name == "ease_out", "Unknown macro mapping curve");
    return name == "ease_in" ? .4f : name == "ease_out" ? -.4f : 0.0f;
}

String nameField(const var& params) {
    const auto name = stringField(params, "name").trim();
    require(name.isNotEmpty() && name.length() <= 80 && !name.containsAnyOf("\r\n\t"), "Use a single-line name of 1 to 80 characters");
    return name;
}

struct Target {
    te::Plugin::Ptr device;
    te::AutomatableParameter::Ptr parameter;
    float from, to, curve;
};

te::MacroParameter::Ptr findMacro(te::AudioTrack& track, const String& id) {
    for (auto macro : trackMacros(track)) if (macro->paramID == id) return macro;
    return {};
}

te::MacroParameter& addMacro(te::AudioTrack& track, const String& name, float value) {
    auto* plugin = track.getVolumePlugin();
    require(plugin != nullptr, "Track macro controls are unavailable");
    auto& list = plugin->getMacroParameterListForWriting();
    list.remapOnTempoChange = true;
    auto* macro = list.createMacroParameter();
    require(macro != nullptr, "Could not create the macro");
    auto* undo = &track.edit.getUndoManager();
    macro->state.setProperty(managed, true, undo);
    macro->macroName = name;
    macro->defaultValue = value;
    macro->value = value;
    macro->updateFromAttachedValue();
    return *macro;
}

void setValue(te::MacroParameter& macro, float value, te::AudioTrack& track) {
    macro.value = value;
    macro.updateFromAttachedValue();
    if (!track.edit.getTransport().isPlaying() && macro.hasActiveModifierAssignments())
        macro.updateToFollowCurve(track.edit.getTransport().getPosition());
    // Preserve synchronous stopped control without refreshing unrelated plugins.
    for (auto* device : soundDevices(track)) refreshMappedParameters(*device);
}

void attach(te::MacroParameter& macro, const Target& target) {
    auto assignment = target.parameter->addModifier(macro, target.to - target.from, target.from, target.curve, true);
    require(assignment && isMapping(assignment->state), "Could not bind the macro parameter");
    target.parameter->updateToFollowCurve(macro.edit.getTransport().getPosition());
}

std::function<void()> refreshUnmappedCurves(te::AudioTrack& track, const String& macroId, const std::vector<Target>& targets = {}) {
    std::vector<std::pair<te::Plugin::Ptr, String>> affected;
    auto add = [&](te::Plugin* device, const te::AutomatableParameter* parameter) {
        if (!parameter || !parameter->hasAutomationPoints()) return;
        const std::pair<te::Plugin::Ptr, String> target{device, parameter->paramID};
        if (std::find(affected.begin(), affected.end(), target) == affected.end()) affected.push_back(target);
    };
    for (const auto& target : targets) add(target.device.get(), target.parameter.get());
    if (macroId.isNotEmpty())
        for (auto* device : soundDevices(track)) for (const auto& mapping : assignments(*device))
            if (isMapping(mapping) && mapping[te::IDs::source].toString() == macroId)
                add(device, device->getAutomatableParameterByID(mapping[te::IDs::paramID].toString()).get());
    if (affected.empty()) return {};
    return [&edit = track.edit, affected = std::move(affected)] {
        auto& transport = edit.getTransport();
        if (transport.isPlaying()) return;
        // A removed mapping exposes the target's own curve. Evaluate it after
        // restoring attached values so undo and redo show the sound at the cursor.
        for (const auto& [device, id] : affected)
            if (controllingMacro(*device, id).isEmpty())
                if (auto parameter = device->getAutomatableParameterByID(id))
                    parameter->updateToFollowCurve(transport.getPosition());
    };
}

void removeMappings(te::AudioTrack& track, te::MacroParameter& macro, const std::vector<Target>& retained = {}) {
    auto& undo = track.edit.getUndoManager();
    const auto cursor = track.edit.getTransport().getPosition();
    for (auto* device : soundDevices(track)) {
        auto tree = assignments(*device);
        for (int i = tree.getNumChildren(); --i >= 0;) {
            auto mapping = tree.getChild(i);
            if (!isMapping(mapping) || mapping[te::IDs::source].toString() != macro.paramID) continue;
            const auto id = mapping[te::IDs::paramID].toString();
            auto parameter = device->getAutomatableParameterByID(id);
            const bool remapping = std::any_of(retained.begin(), retained.end(),
                [&](const auto& t) { return t.device.get() == device && t.parameter->paramID == id; });
            const auto heard = parameter ? parameter->getCurrentValue() : 0.0f;
            const auto base = parameter ? parameter->getCurrentExplicitValue() : 0.0f;
            tree.removeChild(mapping, &undo);
            if (!parameter) continue;
            parameter->updateToFollowCurve(cursor);
            if (!remapping && !parameter->hasAutomationPoints()) {
                // Removing a mapping leaves the last audible setting on the
                // device. Undo restores its previous base and the mapping.
                auto set = [owner = te::Plugin::Ptr(device), id, cursor](float value) {
                    if (auto p = owner->getAutomatableParameterByID(id)) {
                        p->updateToFollowCurve(cursor);
                        p->setParameter(value, sendNotification);
                    }
                };
                undo.perform(new CallbackAction([set, heard] { set(heard); }, [set, base] { set(base); }));
            }
        }
    }
}

std::vector<Target> readTargets(te::AudioTrack& track, const var& data, const String& currentMacro) {
    const auto* rows = data.getArray();
    require(rows && rows->size() <= maxMappings, "Use an array of up to 32 macro mappings");
    const auto slots = soundDevices(track);
    std::vector<Target> result;
    std::set<std::pair<String, String>> seen;
    for (const auto& row : *rows) {
        const auto deviceId = stringField(row, "instanceId"), id = stringField(row, "parameterId");
        require(seen.emplace(deviceId, id).second, "A parameter can appear only once in a macro");
        auto it = std::find_if(slots.begin(), slots.end(), [&](auto* device) { return device->itemID.toString() == deviceId; });
        require(it != slots.end() && isPluginReady(**it), "Choose a ready device on this track");
        auto* device = *it;
        auto parameter = device->getAutomatableParameterByID(id);
        require(parameter != nullptr, "Plugin parameter unavailable");
        for (const auto& assignment : assignments(*device))
            if (assignment[te::IDs::paramID].toString() == id)
                require(isMapping(assignment) && assignment[te::IDs::source].toString() == currentMacro,
                    "This parameter already has a controller mapping");
        const auto curve = row.hasProperty("curve") ? stringField(row, "curve") : String("linear");
        result.push_back({device, parameter, (float)numberField(row, "from", 0, 1), (float)numberField(row, "to", 0, 1), curveValue(curve)});
    }
    return result;
}

var describe(te::AudioTrack& track) {
    const auto slots = soundDevices(track);
    const auto macros = trackMacros(track);
    Array<var> rows, variations;
    for (auto macro : macros) {
        Array<var> maps;
        for (auto* device : slots) for (const auto& mapping : assignments(*device)) {
            if (!isMapping(mapping) || mapping[te::IDs::source].toString() != macro->paramID) continue;
            const auto id = mapping[te::IDs::paramID].toString();
            const auto parameter = device->getAutomatableParameterByID(id);
            const double from = mapping[te::IDs::offset];
            maps.add(object({{"instanceId", device->itemID.toString()}, {"device", device->getName()},
                {"parameterId", id}, {"name", parameter ? parameter->getParameterName() : id},
                {"from", jlimit(0.0, 1.0, from)}, {"to", jlimit(0.0, 1.0, from + (double)mapping[te::IDs::value])},
                {"curve", curveName((float)mapping[te::IDs::curve])},
                {"available", parameter != nullptr && isPluginReady(*device)},
                {"valueText", parameter ? parameter->getCurrentValueAsString() : String()}}));
        }
        rows.add(object({{"id", macro->paramID}, {"name", macro->getParameterName()}, {"value", macro->getCurrentNormalisedValue()},
            {"base", (float)macro->value}, {"default", (float)macro->defaultValue}, {"automated", macro->hasAutomationPoints()},
            {"automationParam", "macro:" + macro->paramID}, {"modulatorIds", modulatingModulatorIdsForMacro(track, macro->paramID)},
            {"mappings", maps}}));
    }
    for (const auto& row : track.state.getChildWithName(variationsType)) {
        int matched = 0;
        for (const auto& item : row) if (findMacro(track, item[te::IDs::targetID].toString())) ++matched;
        variations.add(object({{"id", row[key]}, {"name", row[te::IDs::name]}, {"macros", matched}}));
    }
    return object({{"trackId", track.itemID.toString()}, {"macros", rows}, {"variations", variations}, {"editable", !isFrozenTrack(track)}});
}

float storedValue(const ValueTree& state, const Identifier& property) {
    const auto text = state[property].toString().toStdString();
    float value = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(value) && value >= 0 && value <= 1,
        "Invalid macro preset value");
    return value;
}

Target presetTarget(const ValueTree& mapping, const te::Plugin::Array& plugins) {
    const int slot = (int)mapping.getProperty("slot", -1);
    require(slot >= 0 && slot < plugins.size(), "Macro preset references an unavailable device");
    auto plugin = plugins[slot];
    auto parameter = plugin->getAutomatableParameterByID(mapping[te::IDs::paramID].toString());
    require(parameter != nullptr, "Macro preset references an unavailable parameter");
    return {plugin, parameter, storedValue(mapping, "from"), storedValue(mapping, "to"), curveValue(mapping["shape"].toString())};
}
}

ReferenceCountedArray<te::MacroParameter> trackMacros(te::AudioTrack& track) {
    ReferenceCountedArray<te::MacroParameter> result;
    if (auto* volume = track.getVolumePlugin())
        for (auto macro : volume->getMacroParameters())
            if ((bool)macro->state[managed]) result.add(macro);
    return result;
}

String controllingMacro(const te::Plugin& device, const String& paramId) {
    for (const auto& row : assignments(device))
        if (isMapping(row) && row[te::IDs::paramID].toString() == paramId) return row[te::IDs::source].toString();
    return {};
}

void refreshMacroValues(te::Plugin& plugin) {
    for (auto macro : plugin.getMacroParameters())
        if ((bool)macro->state[managed]) macro->updateFromAttachedValue();
}

void refreshMappedParameters(te::Plugin& plugin) {
    auto& transport = plugin.edit.getTransport();
    if (transport.isPlaying()) return;
    const auto time = transport.getPosition();
    for (const auto& row : assignments(plugin))
        if (isMapping(row))
            if (auto p = plugin.getAutomatableParameterByID(row[te::IDs::paramID].toString())) p->updateToFollowCurve(time);
}

var Session::executeTrackMacros(const String& method, const var& p) {
    auto* t = track(stringField(p, "trackId"));
    if (method == "macro.get") {
        auto result = describe(*t);
        result.getDynamicObject()->setProperty("revision", revision);
        return result;
    }
    require(!isFrozenTrack(*t) && !isFreezing(*t), "Unfreeze the track before editing macros");
    auto& transport = edit->getTransport();
    require(!transport.isRecording(), "Stop recording before editing macros");
    if (method == "macro.configure" || method == "macro.remove")
        require(!transport.isPlaying(), "Stop playback before changing macro mappings");
    auto& undo = edit->getUndoManager();
    if (method == "macro.set") {
        auto macro = findMacro(*t, stringField(p, "macroId"));
        require(macro != nullptr, "Track macro not found");
        const auto value = (float)numberField(p, "value", 0, 1);
        beginParameterEdit(*edit);
        setValue(*macro, value, *t);
        return object({{"macroId", macro->paramID}, {"value", value}});
    }
    if (method == "macro.configure" || method == "macro.remove") {
        const auto id = p.hasProperty("macroId") ? stringField(p, "macroId") : String();
        auto macro = findMacro(*t, id);
        require(id.isEmpty() || macro != nullptr, "Track macro not found");
        if (method == "macro.remove") {
            require(macro != nullptr, "Track macro not found");
            auto refresh = refreshUnmappedCurves(*t, id);
            beginParameterEdit(*edit, refresh);
            removeMacroModulatorAssignments(*t, id);
            removeMappings(*t, *macro);
            t->getVolumePlugin()->getMacroParameterList()->removeMacroParameter(*macro);
            endParameterEdit(*edit, std::move(refresh));
            return true;
        }
        require(macro != nullptr || trackMacros(*t).size() < maxMacros, "This track already has 16 macros");
        const auto name = p.hasProperty("name") || !macro ? nameField(p) : macro->getParameterName();
        for (auto m : trackMacros(*t))
            require(m == macro.get() || !name.equalsIgnoreCase(m->getParameterName()), "A track macro already has this name");
        const auto value = p.hasProperty("value") ? (float)numberField(p, "value", 0, 1) : macro ? (float)macro->value : .5f;
        const auto targets = p.hasProperty("mappings") ? readTargets(*t, p["mappings"], id) : std::vector<Target>{};
        auto refresh = p.hasProperty("mappings") ? refreshUnmappedCurves(*t, id, targets) : std::function<void()>{};
        beginParameterEdit(*edit, refresh);
        if (!macro) macro = &addMacro(*t, name, value);
        else {
            macro->macroName = name;
            if (p.hasProperty("mappings")) removeMappings(*t, *macro, targets);
            setValue(*macro, value, *t);
        }
        for (const auto& target : targets) attach(*macro, target);
        endParameterEdit(*edit, std::move(refresh));
        return object({{"macroId", macro->paramID}});
    }

    auto library = t->state.getChildWithName(variationsType);
    const auto id = p.hasProperty("variationId") ? stringField(p, "variationId") : String();
    auto item = library.getChildWithProperty(key, id);
    require(id.isEmpty() || item.isValid(), "Macro variation not found");
    if (method == "macro.capture_variation") {
        const auto name = nameField(p);
        const auto macros = trackMacros(*t);
        require(!macros.isEmpty(), "Create a macro before saving its positions");
        require(item.isValid() || library.getNumChildren() < maxVariations, "This track already has 32 macro variations");
        for (const auto& row : library)
            require(row == item || !name.equalsIgnoreCase(row[te::IDs::name].toString()), "A macro variation already has this name");
        const auto savedId = id.isEmpty() ? Uuid().toString() : id;
        auto row = te::createValueTree(variationType, key, savedId, te::IDs::name, name);
        for (auto m : macros) row.addChild(te::createValueTree("POSITION", te::IDs::targetID, m->paramID, te::IDs::value, (float)m->value), -1, nullptr);
        library = t->state.getOrCreateChildWithName(variationsType, &undo);
        const auto index = library.indexOf(item);
        if (item.isValid()) library.removeChild(item, &undo);
        library.addChild(row, index, &undo);
        return object({{"variationId", savedId}});
    }
    require(item.isValid(), "Macro variation not found");
    if (method == "macro.delete_variation") {
        library.removeChild(item, &undo);
        return true;
    }
    require(method == "macro.recall_variation", "Unknown macro command");
    std::vector<std::pair<te::MacroParameter::Ptr, float>> values;
    for (const auto& pos : item)
        if (auto macro = findMacro(*t, pos[te::IDs::targetID].toString()))
            values.emplace_back(macro, storedValue(pos, te::IDs::value));
    require(!values.empty(), "This variation has no matching macros");
    beginParameterEdit(*edit);
    for (const auto& [macro, value] : values) setValue(*macro, value, *t);
    return object({{"variationId", id}, {"macros", (int)values.size()}});
}

ValueTree saveMacroBank(te::AudioTrack& track) {
    ValueTree bank(bankType);
    const auto slots = soundDevices(track);
    for (auto m : trackMacros(track)) {
        auto row = te::createValueTree(presetMacroType, key, m->paramID, te::IDs::name, m->getParameterName(),
            te::IDs::value, (float)m->value, te::IDs::defaultValue, (float)m->defaultValue);
        for (int slot = 0; slot < slots.size(); ++slot) for (const auto& map : assignments(*slots[slot])) {
            if (!isMapping(map) || map[te::IDs::source].toString() != m->paramID) continue;
            const double from = map[te::IDs::offset];
            row.addChild(te::createValueTree(presetMapType, "slot", slot, te::IDs::paramID, map[te::IDs::paramID],
                "from", jlimit(0.0, 1.0, from), "to", jlimit(0.0, 1.0, from + (double)map[te::IDs::value]),
                "shape", curveName((float)map[te::IDs::curve])), -1, nullptr);
        }
        bank.addChild(row, -1, nullptr);
    }
    if (auto variations = track.state.getChildWithName(variationsType); variations.isValid())
        bank.addChild(variations.createCopy(), -1, nullptr);
    return bank;
}

void validateMacroBank(const ValueTree& bank, const te::Plugin::Array& plugins) {
    if (!bank.isValid()) return;
    require(bank.getNumChildren() <= maxMacros + 1, "Invalid macro bank size");
    std::set<String> ids, names;
    std::set<std::pair<te::Plugin*, String>> targets;
    for (const auto& row : bank) {
        if (row.hasType(variationsType)) {
            require(row.getNumChildren() <= maxVariations, "Invalid macro variation bank");
            for (const auto& variation : row) {
                require(variation.hasType(variationType) && variation.getNumChildren() <= maxMacros, "Invalid macro variation");
                for (const auto& pos : variation) storedValue(pos, te::IDs::value);
            }
            continue;
        }
        require(row.hasType(presetMacroType) && row.getNumChildren() <= maxMappings
            && row[key].toString().isNotEmpty() && ids.insert(row[key].toString()).second, "Invalid macro preset");
        const auto name = nameField(object({{"name", row[te::IDs::name]}}));
        require(names.insert(name.toLowerCase()).second, "Duplicate macro preset name");
        storedValue(row, te::IDs::value);
        storedValue(row, te::IDs::defaultValue);
        for (const auto& mapping : row) {
            require(mapping.hasType(presetMapType), "Invalid macro preset mapping");
            const auto target = presetTarget(mapping, plugins);
            require(targets.emplace(target.device.get(), target.parameter->paramID).second, "Duplicate macro preset mapping");
        }
    }
    require(ids.size() <= maxMacros, "Invalid macro bank size");
}

void loadMacroBank(te::AudioTrack& track, const ValueTree& bank, const te::Plugin::Array& plugins) {
    if (!bank.isValid()) return;
    auto* undo = &track.edit.getUndoManager();
    if (auto previous = track.state.getChildWithName(variationsType); previous.isValid()) track.state.removeChild(previous, undo);
    std::map<String, String> ids;
    for (const auto& row : bank) if (row.hasType(presetMacroType)) {
        auto& macro = addMacro(track, row[te::IDs::name].toString(), storedValue(row, te::IDs::value));
        macro.defaultValue = storedValue(row, te::IDs::defaultValue);
        ids.emplace(row[key].toString(), macro.paramID);
        for (const auto& mapping : row) attach(macro, presetTarget(mapping, plugins));
    }
    if (auto source = bank.getChildWithName(variationsType); source.isValid()) {
        auto dest = track.state.getOrCreateChildWithName(variationsType, undo);
        for (const auto& row : source) {
            auto copy = te::createValueTree(variationType, key, Uuid().toString(), te::IDs::name, row[te::IDs::name]);
            for (const auto& pos : row)
                if (auto found = ids.find(pos[te::IDs::targetID].toString()); found != ids.end())
                    copy.addChild(te::createValueTree("POSITION", te::IDs::targetID, found->second, te::IDs::value, pos[te::IDs::value]), -1, nullptr);
            if (copy.getNumChildren() != 0) dest.addChild(copy, -1, undo);
        }
    }
}

void remapRackMacroSources(te::AudioTrack& original, te::AudioTrack& duplicate, const juce::Array<te::Plugin*>& plugins) {
    const auto source = trackMacros(original), destination = trackMacros(duplicate);
    if (source.isEmpty()) return;
    require(source.size() == destination.size(), "Could not copy the track macro bank");
    auto* undo = &duplicate.edit.getUndoManager();
    for (auto* plugin : plugins) {
        auto tree = assignments(*plugin);
        for (int i = 0; i < tree.getNumChildren(); ++i) {
            auto mapping = tree.getChild(i);
            if (!isMapping(mapping)) continue;
            for (int index = 0; index < source.size(); ++index)
                if (mapping[te::IDs::source].toString() == source[index]->paramID) {
                    auto copy = mapping.createCopy();
                    copy.setProperty(te::IDs::source, destination[index]->paramID, nullptr);
                    tree.removeChild(mapping, undo);
                    tree.addChild(copy, i, undo);
                    break;
                }
        }
    }
}
}
