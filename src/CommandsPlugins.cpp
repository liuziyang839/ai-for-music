#include "Commands.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "DrumRack.h"
#include "BuiltinDynamics.h"
#include "BuiltinSynth.h"
#include "BuiltinMultisample.h"
#include "MultisampleDSP.h"
#include "BuiltinDrumSynth.h"
#include "DrumSynthDSP.h"
#include "BuiltinEPiano.h"
#include "EPianoDSP.h"
#include "BuiltinOrgan.h"
#include "OrganDSP.h"
#include "BuiltinPhysMod.h"
#include "PhysModDSP.h"
#include "BuiltinGranular.h"
#include "GranularDSP.h"
#include "SynthDSP.h"
#include "PitchTune.h"
#include "BuiltinAnalysis.h"
#include "BuiltinContinuity.h"
#include "ParallelRacks.h"
#include "PluginIsolation.h"
#include "RemotePluginInstance.h"
#include "RemotePluginRecovery.h"
#include "PluginArchitecture.h"
#include "PluginCatalog.h"
#include "PluginManagement.h"
#include "Vst2Migration.h"
#include "AraEdits.h"
#include "ChordPads.h"

namespace afm {
using namespace juce;

namespace {
String defaultIsolationGrouping(te::Engine& engine) {
    return engine.getPropertyStorage().getPropertiesFile().getValue(defaultPluginIsolationGroupingSetting, "format_default");
}

Array<var> isolationGroups(te::Edit& edit) {
    std::map<String, var> groups;
    for (auto* plugin : te::getAllPlugins(edit, true)) {
        auto* external = dynamic_cast<te::ExternalPlugin*>(plugin);
        if (!external || !remotePlugin::isRemote(external->getAudioPluginInstance())) continue;
        auto status = remotePlugin::status(*external->getAudioPluginInstance());
        auto group = status["group"];
        const auto id = group["id"].toString();
        auto [found, inserted] = groups.try_emplace(id, group);
        auto& entry = found->second;
        if (inserted) {
            entry.getDynamicObject()->setProperty("grouping", status["grouping"]);
            entry.getDynamicObject()->setProperty("instances", Array<var>{});
        }
        entry.getDynamicObject()->getProperty("instances").getArray()->add(object({
            {"instanceId", plugin->itemID.toString()}, {"name", plugin->getName()}, {"status", status["status"]}}));
    }
    Array<var> result;
    for (const auto& [id, group] : groups) result.add(group);
    return result;
}
}

var Session::executePlugins(const String& method, const var& p) {
    if ((method == "plugin.telemetry" || method == "plugin.analysis_reset") && p["instanceId"].toString() == "master") {
        require(builtinContinuity != nullptr, "Master measurement is unavailable");
        return method == "plugin.telemetry" ? builtinContinuity->masterStatistics() : builtinContinuity->resetMasterMeasurement();
    }
    if ((method == "plugin.load" || method == "plugin.builtin") && p.hasProperty("trackId") && p["trackId"].toString() != "master") {
        auto* target=track(p["trackId"].toString());
        require(!isVcaTrack(*target), String::fromUTF8("VCA 是电平控制轨，请在成员轨添加插件"));
        require(!isFolderTrack(*target) || isSummingFolder(*target), String::fromUTF8("请先将文件夹转换为汇总型，再添加插件"));
    }
    if (method == "plugin.isolation.status" && !p.hasProperty("instanceId"))
        return object({{"groups", isolationGroups(*edit)}, {"defaultIsolationGrouping", defaultIsolationGrouping(engine)}});
    if (method == "plugins.manager_list") return pluginManagerList(engine);
    if (method == "plugins.set_state") {
        auto row = setPluginManagerState(engine, stringField(p, "key"), stringField(p, "state"));
        writePluginCatalog(engine, root.getChildFile(".runtime/plugins.xml"));
        return row;
    }
    if (method == "plugins.settings" || method == "plugins.settings_set") {
        auto& settings = engine.getPropertyStorage().getPropertiesFile();
        if (method == "plugins.settings_set") {
            if (p.hasProperty("defaultIsolationGrouping")) {
                const auto grouping = stringField(p, "defaultIsolationGrouping");
                require(validPluginIsolationGrouping(grouping) || grouping == "format_default" || grouping == "in_process",
                    "Unknown default plugin isolation grouping");
                settings.setValue(defaultPluginIsolationGroupingSetting, grouping);
            }
            if (p.hasProperty("showAllFormats")) {
                require(p["showAllFormats"].isBool(), "showAllFormats must be a boolean");
            }
            if (p.hasProperty("paths")) {
                const auto* paths = p["paths"].getArray();
                require(paths && paths->size() <= 64, "Supply up to 64 absolute plugin scan paths");
                Array<var> validated;
                for (const auto& path : *paths) {
                    require(path.isString() && File::isAbsolutePath(path.toString()) && path.toString().length() <= 1024,
                        "Plugin scan paths must be absolute paths");
                    validated.add(File(path.toString()).getFullPathName());
                }
                settings.setValue("AFM_PLUGIN_SCAN_PATHS", JSON::toString(validated));
            }
            if (p.hasProperty("showAllFormats"))
                settings.setValue("AFM_PLUGIN_SHOW_ALL_FORMATS", (bool)p["showAllFormats"]);
            settings.saveIfNeeded();
        }
        Array<var> paths;
        for (const auto& path : pluginScanPaths(engine)) paths.add(path);
        return object({{"paths", paths}, {"defaultIsolationGrouping", defaultIsolationGrouping(engine)}, {"showAllFormats", settings.getBoolValue("AFM_PLUGIN_SHOW_ALL_FORMATS", false)}});
    }
    if (method == "plugins.list") {
        Array<var> list;
        const auto types = browseablePlugins(engine);
        const bool showAll = p.hasProperty("showAllFormats") ? (bool)p["showAllFormats"]
            : engine.getPropertyStorage().getPropertiesFile().getBoolValue("AFM_PLUGIN_SHOW_ALL_FORMATS", false);
        for (const auto& d : types) {
            String replacement;
            for (const auto& candidate : types) {
                const auto match = replacementMatch(d, candidate);
                if (match == "compatibility_uid") { replacement = candidate.createIdentifierString(); break; }
                if (replacement.isEmpty() && match == "vendor_name") replacement = candidate.createIdentifierString();
            }
            if (!showAll && replacement.isNotEmpty()) continue;
            auto row = object({{"id", d.createIdentifierString()}, {"name", d.name}, {"manufacturer", d.manufacturerName},
                {"instrument", d.isInstrument}, {"category", d.category}, {"version", d.version}, {"path", d.fileOrIdentifier},
                {"format", d.pluginFormatName == "VST" ? "VST2" : d.pluginFormatName},
                {"architecture", d.pluginFormatName == "VST" ? pluginBinaryBits(File(d.fileOrIdentifier)) : 64},
                {"defaultIsolationMode", d.pluginFormatName == "VST" ? "per_instance" : "in_process"}, {"ara", d.hasARAExtension},
                {"ara2", d.hasARAExtension && d.araHighestApiGeneration >= ARA::kARAAPIGeneration_2_0_Final},
                {"araLowestApiGeneration", d.araLowestApiGeneration}, {"araHighestApiGeneration", d.araHighestApiGeneration}});
            if (d.pluginFormatName == "VST" && d.numOutputChannels > 2)
                row.getDynamicObject()->setProperty("isolationWarning", String::fromUTF8(
                    "独立进程只提供主立体声输出；需要其他输出时，请在插件菜单切回主进程。"));
            if (replacement.isNotEmpty()) row.getDynamicObject()->setProperty("preferredPluginId", replacement);
            Array<var> alternatives;
            for (const auto& candidate : types) if (replacementMatch(candidate, d).isNotEmpty())
                alternatives.add(object({{"id", candidate.createIdentifierString()}, {"format", "VST2"}, {"match", replacementMatch(candidate, d)}}));
            if (!alternatives.isEmpty()) row.getDynamicObject()->setProperty("otherFormats", alternatives);
            const int previous = previousPluginCrashCount(d);
            if (previous > 0) {
                row.getDynamicObject()->setProperty("isolationSuggested", true);
                row.getDynamicObject()->setProperty("previousCrashCount", previous);
            }
            // Version-scoped acceptance exceptions are advisory. Loading still
            // uses the user's explicitly selected mode.
            if (d.name == "Kontakt" && d.version == "6.6.0")
                row.getDynamicObject()->setProperty("mainProcessReason", String::fromUTF8(
                    "Kontakt 6.6.0 的隔离布局可运行，音色发声与恢复尚未完成验收，建议保持在主进程运行。"));
            list.add(row);
        }
        return list;
    }
    if (method == "plugin.load" || method == "plugin.builtin") {
        const bool newTrack = p.hasProperty("newTrack") && boolField(p, "newTrack");
        const bool branchTarget = p.hasProperty("rackId") || p.hasProperty("branchId");
        require((int)newTrack + (int)p.hasProperty("trackId") + (int)branchTarget == 1, "Choose an existing track, a new track or a parallel branch");
        String id;
        te::AudioTrack* destination = nullptr;
        te::PluginList* list = nullptr;
        te::RackInstance* rack = nullptr;
        ParallelBranch branch;
        if (branchTarget) {
            rack = parallelRack(*plugin(stringField(p, "rackId")));
            require(rack != nullptr, "Parallel rack not found");
            require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(), "Stop playback before changing parallel routing");
            branch = findParallelBranch(*rack, stringField(p, "branchId"));
            destination = deviceOwnerTrack(*rack);
            require(!destination || (!isFrozenTrack(*destination) && !isFreezing(*destination)), "Unfreeze the track before changing parallel racks");
            id = destination ? destination->itemID.toString() : "master";
        } else if (!newTrack) {
            id = stringField(p, "trackId");
            destination = id == "master" ? nullptr : track(id);
            require(!destination || !isFrozenTrack(*destination) || frozenSource(*destination)["mode"].toString() == "instrument",
                "Unfreeze the track before adding plugins");
            list = destination ? &destination->pluginList : &edit->getMasterPluginList();
        }
        const int pluginCount = branchTarget ? branch.devices.size() : list ? userPlugins(*list).size() : 0;
        int index = p.hasProperty("index") ? integerField(p, "index", 0, pluginCount) : pluginCount;
        te::Plugin::Ptr instance;
        auto addTrackForPlugin = [&](const String& name, bool instrument) {
            auto args = object({{"name", p.hasProperty("name") ? stringField(p, "name") : name},
                {"kind", instrument ? "instrument" : "audio"}, {"instrument", false}});
            if (p.hasProperty("color")) args.getDynamicObject()->setProperty("color", p["color"]);
            id = execute("track.add", args)["trackId"].toString();
            list = &track(id)->pluginList;
        };
        if (method == "plugin.builtin") {
            auto type = p.hasProperty("type") ? stringField(p, "type") : "4osc";
            const char* xmlType = nullptr;
            if (type == "4osc") xmlType = te::FourOscPlugin::xmlTypeName;
            else if (type == "eq") xmlType = te::EqualiserPlugin::xmlTypeName;
            else if (type == "reverb") xmlType = te::ReverbPlugin::xmlTypeName;
            else if (type == "delay") xmlType = te::DelayPlugin::xmlTypeName;
            else if (type == "compressor") xmlType = te::CompressorPlugin::xmlTypeName;
            else if (type == "chorus") xmlType = te::ChorusPlugin::xmlTypeName;
            else if (type == drumRackType) xmlType = drumRackType;
            else if (type == samplerType) xmlType = samplerType;
            else if (type == drumMachineType) xmlType = drumMachineType;
            else if (isBuiltinAnalysisType(type)) xmlType = builtinAnalysisType(type);
            else if (type == pitchTuneType) xmlType = pitchTuneType;
            else if (isBuiltinSynthType(type)) xmlType = synth::typeName;
            else if (isBuiltinMultisampleType(type)) xmlType = multisample::typeName;
            else if (isBuiltinDrumSynthType(type)) xmlType = drumsynth::typeName;
            else if (isBuiltinEPianoType(type)) xmlType = epiano::typeName;
            else if (isBuiltinOrganType(type)) xmlType = organ::typeName;
            else if (isBuiltinPhysModType(type)) xmlType = physmod::typeName;
            else if (isBuiltinGranularType(type)) xmlType = granular::typeName;
            else if (isBuiltinDynamicsType(type)) {
                for (auto kind : builtin::allDynamicsKinds)
                    if (type == builtin::typeName(kind)) xmlType = builtin::typeName(kind);
            }
            require(xmlType != nullptr, "Unknown built-in plugin type");
            instance = edit->getPluginCache().createNewPlugin(xmlType, {});
        } else {
            auto pluginId = stringField(p, "pluginId");
            if (isPluginBlocked(engine, pluginId)) throw PluginBlocked{};
            for (const auto& d : engine.getPluginManager().knownPluginList.getTypes())
                if (d.createIdentifierString() == pluginId) {
                    if (isPluginBlocked(engine, d)) throw PluginBlocked{};
                    const auto preference = defaultIsolationGrouping(engine);
                    const auto defaultMode = preference == "format_default"
                        ? String(d.pluginFormatName == "VST" ? "per_instance" : "in_process")
                        : preference == "in_process" ? String("in_process") : String("per_instance");
                    const auto mode = p.hasProperty("isolationMode") ? stringField(p, "isolationMode") : defaultMode;
                    const auto grouping = p.hasProperty("isolationGrouping") ? stringField(p, "isolationGrouping")
                        : !p.hasProperty("isolationMode") && validPluginIsolationGrouping(preference) ? preference : String("instance");
                    require(mode == "in_process" || mode == "per_instance", "Unknown plugin isolation mode");
                    require(validPluginIsolationGrouping(grouping), "Unknown plugin isolation grouping");
                    require(mode == "per_instance" || !p.hasProperty("isolationGrouping"), "Grouping requires plugin isolation");
                    require(mode != "per_instance" || d.pluginFormatName == "VST3" || d.pluginFormatName == "VST", "Isolation supports VST2/VST3 plugins");
                    auto state = te::ExternalPlugin::create(engine, d);
                    setPluginIsolationMode(state, mode, grouping);
                    if (mode == "per_instance" && grouping == "track") {
                        if (newTrack) addTrackForPlugin(d.name, d.isInstrument);
                        state.setProperty(pluginIsolationTrackProperty, id, nullptr);
                    }
                    instance = edit->getPluginCache().createNewPlugin(state);
                }
        }
        require(instance != nullptr, "Plugin unavailable; scan it first");
        if (rack) {
            if (instance->isSynth() && !p.hasProperty("index")) index = 0;
            moveParallelDevice(*rack, *instance, branch.id(), index);
            seedParameterState(*instance);
            return object({{"instanceId", instance->itemID.toString()}, {"name", instance->getName()}, {"trackId", id}});
        }
        if (isDrumRack(*instance) && !newTrack) {
            require(destination && !isMixerTrack(*destination), "Choose a track for the drum rack");
            for (auto* slot : userPlugins(*list))
                require(!isInstrumentSlot(*slot), "Choose a track without an instrument for the drum rack");
        }
        if (newTrack && !list) addTrackForPlugin(instance->getName(), instance->isSynth());
        if (instance->isSynth()) {
            require(!isModernSampler(*instance) || id != "master", "Choose an instrument track for the sampler or drum machine");
            require(!destination || !isFrozenTrack(*destination), "Unfreeze the track before adding an instrument");
            require(id == "master" || !isMixerTrack(*track(id)), "Mixer channels accept effects only");
            if (!p.hasProperty("index")) index = 0;
        }
        require(list->canInsertPlugin(), "The channel's plugin and send slots are full");
        require(list->insertPlugin(instance->state, pluginInsertIndex(*list, index)) != nullptr, "Could not insert the plugin");
        seedParameterState(*instance);
        if (isDrumMachine(*instance)) executeDrumRack("drum.kit_load", object({{"trackId", id}, {"kit", 808}}));
        return object({{"instanceId", instance->itemID.toString()}, {"name", instance->getName()}, {"trackId", id}});
    }
    te::Plugin::Ptr plug = plugin(stringField(p, "instanceId"));
    if ((bool)plug->state["AFM_ARA_INSTANCE"]) {
        require(method != "plugin.isolation.reload", "Use ara.disable and ara.enable to reload a clip ARA processor");
        if (method == "plugin.enable") {
            if (boolField(p, "enabled")) return true;
            auto* owner = araClipForPlugin(*edit, plug->itemID.toString());
            require(owner != nullptr, "ARA clip is unavailable");
            return araCommand(*this, "ara.disable", object({{"clipId", owner->itemID.toString()}}));
        }
    }
    if (method == "plugin.convert_to_vst2") {
        auto* external = dynamic_cast<te::ExternalPlugin*>(plug.get());
        require(external && external->desc.name.containsIgnoreCase("Ildaeil"), "Select an Ildaeil wrapper to convert");
        require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(), "Stop playback and recording before conversion");
        require(!parallelRackForPlugin(*plug) && !instrumentRackForPlugin(*plug), "Convert wrappers on an ordinary track");
        if (auto* owner = deviceOwnerTrack(*plug)) require(!isFrozenTrack(*owner) && !isFreezing(*owner), "Unfreeze the track before conversion");
        refreshPluginIsolationCache(*external);
        MemoryBlock wrapped;
        if (auto* processor = external->getAudioPluginInstance()) processor->getStateInformation(wrapped);
        else require(wrapped.fromBase64Encoding(external->state[te::IDs::state].toString()), "Wrapper has no readable saved state");
        const auto source = extractWrappedVst2(wrapped);
        PluginDescription description; bool found = false;
        for (const auto& d : engine.getPluginManager().knownPluginList.getTypes())
            if (d.pluginFormatName == "VST" && d.uniqueId == source.uid && File(d.fileOrIdentifier) == source.binary) {
                description = d; found = true; break;
            }
        require(found, "Scan the embedded VST2 DLL before conversion: " + source.binary.getFullPathName());
        if (isPluginBlocked(engine, description)) throw PluginBlocked{};
        String error;
        auto candidate = remotePlugin::create(description, 48000, 512, error);
        require(candidate != nullptr, "Native VST2 validation failed: " + error);
        MemoryBlock bank;
        if (source.chunk.getSize() != 0) {
            bank = wrappedChunkBank(source);
            candidate->setStateInformation(bank.getData(), (int)bank.getSize());
        } else {
            require((int)source.parameters.size() == candidate->getParameters().size(), "Carla parameter state is incomplete for this VST2 version");
            for (const auto& [index, value] : source.parameters) {
                require(index < candidate->getParameters().size(), "Carla parameter index is out of range");
                candidate->getParameters()[index]->setValueNotifyingHost(value);
            }
            remotePlugin::refreshStateCache(*candidate);
            candidate->getStateInformation(bank);
        }
        require(remotePlugin::status(*candidate)["status"].toString() == "running", "Native VST2 rejected the embedded state");
        auto before = external->state.createCopy();
        before.setProperty(te::IDs::state, wrapped.toBase64Encoding(), nullptr);
        if (external->getAudioPluginInstance()) {
            if (auto old = before.getChildWithName("AFM_NATIVE_PARAMETERS"); old.isValid()) before.removeChild(old, nullptr);
            before.addChild(captureNativeParameters(*external), -1, nullptr);
        }
        const auto previousDescription = external->desc;
        auto after = before.createCopy();
        auto identity = te::ExternalPlugin::create(engine, description);
        for (int i=0;i<identity.getNumProperties();++i) {
            const auto key = identity.getPropertyName(i); after.setProperty(key, identity[key], nullptr);
        }
        after.setProperty(te::IDs::state, bank.toBase64Encoding(), nullptr);
        setPluginIsolationMode(after, "per_instance");
        after.setProperty(te::IDs::enabled, external->isEnabled() && source.active, nullptr);
        after.removeProperty(te::IDs::layout, nullptr);
        if (auto old = after.getChildWithName("AFM_NATIVE_PARAMETERS"); old.isValid()) after.removeChild(old, nullptr);
        // Curves with native targets are retained only when their identity is
        // provable. Host wet/dry automation keeps its original ID and curve.
        Array<var> mappings;
        for (auto* ap : external->getAutomatableParameters()) {
            if (ap == external->dryGain.get() || ap == external->wetGain.get()) continue;
            if (ap->getCurve().getNumPoints() == 0 && controllingMacro(*external, ap->paramID).isEmpty()
                && !edit->getParameterControlMappings().isParameterMapped(*ap)) continue;
            int target = -1;
            for (int i=0;i<candidate->getParameters().size();++i)
                if (catalogName(ap->getParameterName()) == catalogName(candidate->getParameters()[i]->getName(512))) {
                    require(target < 0, "Ambiguous native automation target: " + ap->getParameterName()); target = i;
                }
            require(target >= 0 && ap->paramID == String(target), "Wrapper automation cannot be mapped safely: " + ap->getParameterName());
            mappings.add(object({{"from", ap->paramID}, {"to", String(target)}}));
        }
        candidate.reset();
        auto replace = [this, keepAlive = plug](const ValueTree& next, const PluginDescription& desc) {
            auto* target = static_cast<te::ExternalPlugin*>(keepAlive.get());
            // Preserve curve handles, host IDs, position and controller bindings.
            for (const Identifier key : {te::IDs::uniqueId, te::IDs::uid, te::IDs::filename, te::IDs::name,
                    te::IDs::manufacturer, te::IDs::state, te::IDs::enabled, te::IDs::layout, Identifier(pluginIsolationModeProperty), Identifier(pluginIsolationRoutingModeProperty)}) {
                if (next.hasProperty(key)) target->state.setProperty(key, next[key], nullptr);
                else target->state.removeProperty(key, nullptr);
            }
            if (auto old = target->state.getChildWithName("AFM_NATIVE_PARAMETERS"); old.isValid()) target->state.removeChild(old, nullptr);
            if (auto values = next.getChildWithName("AFM_NATIVE_PARAMETERS"); values.isValid()) target->state.addChild(values.createCopy(), -1, nullptr);
            target->desc = desc;
            target->recreatePluginInstance();
            require(target->getAudioPluginInstance() != nullptr, "Converted plugin could not be loaded: " + target->getLoadError());
            restoreNativeParameterState(target);
            resetPluginCrashObservation(target->itemID.toString());
        };
        auto forward = [replace, before, after, description, previousDescription] {
            try { replace(after, description); }
            catch (...) { replace(before, previousDescription); throw; }
        };
        edit->getUndoManager().perform(new CallbackAction(forward, [replace, before, previousDescription] { replace(before, previousDescription); }));
        seedParameterState(*external);
        return object({{"instanceId", plug->itemID.toString()}, {"name", description.name}, {"format", "VST2"}, {"automationMappings", mappings}});
    }
    if (method.startsWith("plugin.isolation.")) {
        auto* external = dynamic_cast<te::ExternalPlugin*>(plug.get());
        require(external != nullptr, "Isolation is available for external VST2/VST3 plugins only");
        if (method == "plugin.isolation.status") {
            updatePluginCrashHistory(*external);
            auto result = pluginIsolationStatus(*external);
            if (result["group"].isObject()) {
                for (const auto& group : isolationGroups(*edit))
                    if (group["id"] == result["group"]["id"]) result.getDynamicObject()->setProperty("group", group);
            }
            return result;
        }
        auto* instance = external->getAudioPluginInstance();
        if (method == "plugin.isolation.reload") {
            if (isPluginBlocked(*external)) throw PluginBlocked{};
            if (!instance && effectivePluginIsolationMode(*external) == "per_instance") {
                require(!edit->getTransport().isRecording(),
                    "Initial isolated plugin load failed; stop recording before retrying this instance");
                // No proxy exists to restart after an initial factory failure.
                // Recreate the processor in the same plugin and preserve the saved
                // recovery chunk/parameter tree and the requested hosting mode.
                external->recreatePluginInstance();
                restoreNativeParameterState(external);
                require(external->getAudioPluginInstance() || external->isInitialisingAsync(),
                    "Initial isolated plugin load failed: " + external->getLoadError());
                external->changed();
                return pluginIsolationStatus(*external);
            }
            require(remotePlugin::isRemote(instance), "This plugin is running in the main process; enable plugin isolation before reloading");
            String error;
            require(reloadPluginIsolation(*external, error), error.isNotEmpty() ? error : "Could not reload isolated plugin");
            // Recovery is an operational action. It leaves transport, revision and undo untouched.
            updatePluginCrashHistory(*external);
            external->changed();
            return pluginIsolationStatus(*external);
        }
        if (method == "plugin.isolation.set") {
            const auto mode = stringField(p, "mode");
            const auto grouping = p.hasProperty("grouping") ? stringField(p, "grouping") : String("instance");
            require(validPluginIsolationGrouping(grouping), "Unknown plugin isolation grouping");
            require(mode == "per_instance" || !p.hasProperty("grouping"), "Grouping requires plugin isolation");
            if ((bool)external->state["AFM_ARA_INSTANCE"]) {
                require(mode == "in_process", "ARA plugins run in the main process");
                return pluginIsolationStatus(*external);
            }
            require(mode == "in_process" || mode == "per_instance", "Unknown plugin isolation mode");
            require(external->desc.pluginFormatName == "VST3" || external->desc.pluginFormatName == "VST", "Per-instance isolation supports VST2/VST3 plugins");
            require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(), "Stop playback and recording before changing plugin isolation mode");
            if (auto* owner = deviceOwnerTrack(*plug)) require(!isFrozenTrack(*owner) && !isFreezing(*owner), "Unfreeze the track before changing plugin isolation");
            const auto before = effectivePluginIsolationMode(*external);
            const auto previousGrouping = pluginIsolationGrouping(*external);
            if (before == mode && (mode == "in_process" || previousGrouping == grouping)) return pluginIsolationStatus(*external);
            if (isPluginBlocked(*external)) throw PluginBlocked{};
            auto checkpointWarning = std::make_shared<String>();
            auto switchMode = [this, keepAlive = plug, checkpointWarning](const String& next, const String& nextGrouping) {
                auto* target = static_cast<te::ExternalPlugin*>(keepAlive.get());
                // Only the hosting preference changes. Flush/recreate the processor in place,
                // retaining plugin ID, automation children, native identities and routing.
                recoveryExportPins.clear();
                // Validate without excluding the entire graph. A failed healthy
                // checkpoint still permits switching back using the accepted pair.
                refreshPluginIsolationCache(*target);
                if (auto* processor = target->getAudioPluginInstance()) {
                    *checkpointWarning = remotePlugin::isRemote(processor)
                        ? remotePlugin::status(*processor)["checkpointError"].toString() : String();
                    auto point = remotePlugin::pinRecoveryExport(*processor);
                    MemoryBlock chunk;
                    processor->getStateInformation(chunk);
                    if (chunk.getSize() > 0) target->state.setProperty(te::IDs::state, chunk.toBase64Encoding(), nullptr);
                    if (auto old = target->state.getChildWithName("AFM_NATIVE_PARAMETERS"); old.isValid()) target->state.removeChild(old, nullptr);
                    target->state.addChild(captureNativeParameters(*target), -1, nullptr);
                }
                const auto previousMode = target->state[pluginIsolationModeProperty];
                const auto previousRoutingMode = target->state[pluginIsolationRoutingModeProperty];
                const auto previousGrouping = target->state[pluginIsolationGroupingProperty];
                const auto previousTrack = target->state[pluginIsolationTrackProperty];
                if (nextGrouping == "track") {
                    auto* owner = deviceOwnerTrack(*target);
                    target->state.setProperty(pluginIsolationTrackProperty, owner ? owner->itemID.toString() : "master", nullptr);
                }
                setPluginIsolationMode(target->state, next, nextGrouping);
                target->recreatePluginInstance();
                resetPluginCrashObservation(target->itemID.toString());
                if (!target->getAudioPluginInstance() && !target->isInitialisingAsync()) {
                    const auto error = target->getLoadError();
                    for (const auto& [key, value] : {std::pair{pluginIsolationModeProperty, previousMode},
                                                          std::pair{pluginIsolationRoutingModeProperty, previousRoutingMode},
                                                          std::pair{pluginIsolationGroupingProperty, previousGrouping},
                                                          std::pair{pluginIsolationTrackProperty, previousTrack}}) {
                        if (value.isVoid()) target->state.removeProperty(key, nullptr);
                        else target->state.setProperty(key, value, nullptr);
                    }
                    target->recreatePluginInstance();
                    restoreNativeParameterState(target);
                    throw std::runtime_error(("Could not change plugin isolation: " + error).toStdString());
                }
                restoreNativeParameterState(target);
            };
            edit->getUndoManager().perform(new CallbackAction([switchMode, mode, grouping] { switchMode(mode, grouping); },
                [switchMode, before, previousGrouping] { switchMode(before, previousGrouping); }));
            auto result = pluginIsolationStatus(*external);
            if (checkpointWarning->isNotEmpty()) result.getDynamicObject()->setProperty("checkpointWarning", *checkpointWarning);
            return result;
        }
        throw std::runtime_error("Unknown isolation method: " + method.toStdString());
    }
    auto* parentRack = parallelRackForPlugin(*plug);
    auto* rack = parallelRack(*plug);
    if ((parentRack || rack) && method != "plugin.parameters" && method != "plugin.telemetry"
        && method != "plugin.analysis_subscribe" && method != "plugin.analysis_reset" && method != "plugin.pitch_tune_get") {
        if (auto* owner = deviceOwnerTrack(*plug))
            require(!isFreezing(*owner) && !isFrozenTrack(*owner), "Unfreeze the track before changing parallel racks");
        require(!edit->getTransport().isRecording(), "Stop recording before changing parallel racks");
    }
    if (method == "plugin.synth_wavetable") return builtinSynthWavetable(*plug, p, &edit->getUndoManager());
    if (method == "plugin.synth_lfo_shape") return builtinSynthLfoShape(*plug, p, &edit->getUndoManager());
    if (method == "plugin.synth_tuning") return builtinSynthTuning(*plug, p, &edit->getUndoManager());
    if (method == "plugin.synth_fx_order") return builtinSynthFxOrder(*plug, p, &edit->getUndoManager());
    if (method == "plugin.synth_randomize") return builtinSynthRandomize(*plug, p, &edit->getUndoManager());
    if (method == "plugin.synth_controls") return builtinSynthControls(*plug, p);
    if (method == "plugin.synth_match") return builtinSynthMatch(*plug, p, &edit->getUndoManager());
    if (method == "plugin.telemetry") {
        if (isPitchTune(*plug)) return pitchTuneTelemetry(*plug, p);
        if (isBuiltinSynth(*plug)) return builtinSynthStatistics(*plug, p);
        if (isBuiltinMultisample(*plug)) return builtinMultisampleStatistics(*plug, p);
        if (isBuiltinDrumSynth(*plug)) return builtinDrumSynthStatistics(*plug, p);
        if (isBuiltinEPiano(*plug)) return builtinEPianoStatistics(*plug, p);
        if (isBuiltinOrgan(*plug)) return builtinOrganStatistics(*plug, p);
        if (isBuiltinPhysMod(*plug)) return builtinPhysModStatistics(*plug, p);
        if (isBuiltinGranular(*plug)) return builtinGranularStatistics(*plug, p);
        if (isModernSampler(*plug)) return samplerStatistics(*plug, p);
        return isBuiltinAnalysis(*plug) ? builtinAnalysisStatistics(*plug) : builtinDynamicsStatistics(*plug);
    }
    if (method == "plugin.pitch_tune_get" || method == "plugin.pitch_tune_set_midi_source")
        return pitchTuneMidiSource(*plug, p, method == "plugin.pitch_tune_set_midi_source");
    if (method == "plugin.analysis_subscribe") return subscribeBuiltinAnalysis(*plug, p);
    if (method == "plugin.analysis_reset") return resetBuiltinAnalysis(*plug);
    if (method == "plugin.parameters") {
        auto* ownerTrack = deviceOwnerTrack(*plug);
        Array<var> list;
        for (auto* ap : plug->getAutomatableParameters()) {
            auto row = object({{"id", ap->paramID}, {"name", ap->getParameterName()}, {"label", ap->getLabel()},
                {"normalized", ap->getCurrentNormalisedValue()}, {"text", ap->getCurrentValueAsString()}, {"automated", ap->hasAutomationPoints()}});
            addBuiltinDynamicsParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinAnalysisParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addPitchTuneParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addSamplerParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinSynthParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinMultisampleParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinDrumSynthParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinEPianoParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinOrganParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinPhysModParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            addBuiltinGranularParameterMetadata(*plug, ap->paramID, *row.getDynamicObject());
            if (const auto macro = controllingMacro(*plug, ap->paramID); macro.isNotEmpty())
                row.getDynamicObject()->setProperty("macroId", macro);
            row.getDynamicObject()->setProperty("modulatorIds",
                ownerTrack ? modulatingModulatorIds(*ownerTrack, *plug, ap->paramID) : Array<var>{});
            list.add(row);
        }
        return list;
    }
    if (method == "plugin.parameter_set") {
        require(!parentRack || isUserPlugin(plug.get()), "Use rack.branch_set to change a branch mixer");
        require(!dynamic_cast<te::AuxSendPlugin*>(plug.get()), "Use routing.send_set to change a send");
        auto ap = plug->getAutomatableParameterByID(stringField(p, "parameterId"));
        require(ap != nullptr, "Parameter unavailable");
        require(controllingMacro(*plug, ap->paramID).isEmpty(), "This parameter is controlled by a track macro");
        auto value = (float)numberField(p, "normalized", 0, 1);
        beginParameterEdit(*edit, {}, plug.get());
        if (auto* ext = dynamic_cast<te::ExternalPlugin*>(plug.get()); ext && ap != ext->dryGain && ap != ext->wetGain) {
            // External parameters aren't attached to a CachedValue, unlike the
            // built-ins. Give their explicit values an undo action as well.
            const auto before = ap->valueRange.convertTo0to1(ap->getCurrentExplicitValue());
            const auto* araOwner = araClipForPlugin(*edit, plug->itemID.toString());
            const auto araId = araOwner ? araOwner->itemID.toString() : String();
            auto set = [this, plug, araId, id = ap->paramID](float normalized) {
                auto* target = plug.get();
                if (araId.isNotEmpty()) {
                    auto* owner = dynamic_cast<te::AudioClipBase*>(clip(araId));
                    auto proxy = owner ? owner->getARAProxy() : te::ARAFileReader::Ptr();
                    require(proxy && proxy->isValid(), "ARA parameter target is unavailable");
                    target = proxy->getPlugin();
                }
                if (auto parameter = target->getAutomatableParameterByID(id)) {
                    parameter->parameterChangeGestureBegin(); parameter->setNormalisedParameter(normalized, sendNotification); parameter->parameterChangeGestureEnd();
                    if (!edit->getTransport().isPlaying() && parameter->hasActiveModifierAssignments())
                        parameter->updateToFollowCurve(edit->getTransport().getPosition());
                }
            };
            edit->getUndoManager().perform(new CallbackAction([set, value] { set(value); }, [set, before] { set(before); }));
        } else {
            ap->parameterChangeGestureBegin(); ap->setNormalisedParameter(value, sendNotification); ap->parameterChangeGestureEnd();
            if (!edit->getTransport().isPlaying() && ap->hasActiveModifierAssignments())
                ap->updateToFollowCurve(edit->getTransport().getPosition());
        }
        return object({{"normalized", ap->getCurrentNormalisedValue()}, {"text", ap->getCurrentValueAsString()}, {"automated", ap->hasAutomationPoints()}});
    }
    require(isUserPlugin(plug.get()) && !managedInstrumentRack(*plug), "Cannot modify a channel's fixed routing or mixer plugin");
    if (method == "plugin.remove") {
        if (auto* owner = araClipForPlugin(*edit, plug->itemID.toString()))
            return araCommand(*this, "ara.disable", object({{"clipId", owner->itemID.toString()}}));
        if (auto* ownerTrack = deviceOwnerTrack(*plug))
            releaseTrackChordPads(*ownerTrack, false);
        if (rack) {
            require(!edit->getTransport().isPlaying(), "Stop playback before changing parallel routing");
            removeParallelRack(*rack);
        } else if (parentRack) removeParallelDevice(*parentRack, *plug);
        else if (auto* primary = instrumentRackForPlugin(*plug)) {
            require(!edit->getTransport().isRecording(), "Stop recording before changing routing");
            removeInstrumentRack(*primary);
        } else plug->deleteFromParent();
        return true;
    }
    if (method == "plugin.enable") {
        const bool en = boolField(p, "enabled");
        if (!en)
            if (auto* ownerTrack = deviceOwnerTrack(*plug))
                releaseTrackChordPads(*ownerTrack, false);
        plug->setEnabled(en);
        return true;
    }
    if (method == "plugin.move") {
        require(!(bool)plug->state["AFM_ARA_INSTANCE"], "ARA processors belong to their audio clip");
        require(!rack || !edit->getTransport().isPlaying(), "Stop playback before changing parallel routing");
        if (parentRack) {
            for (const auto& branch : parallelBranches(*parentRack)) if (branch.devices.contains(plug.get())) {
                moveParallelDevice(*parentRack, *plug, branch.id(), integerField(p, "index", 0, branch.devices.size() - 1));
                return true;
            }
            throw std::runtime_error("Parallel branch device not found");
        }
        auto* rack = instrumentRackForPlugin(*plug);
        te::Plugin* slot = rack ? rack : plug.get();
        auto* list = slot->getOwnerList();
        require(list != nullptr, "Plugin has no owner chain");
        auto users = userPlugins(*list);
        auto index = integerField(p, "index", 0, users.size() - 1);
        users.removeFirstMatchingValue(slot);
        // Move the ValueTree child in place; preserve plugin identity and editor state.
        auto parent = slot->state.getParent();
        int target;
        if (index < users.size()) target = parent.indexOf(users[index]->state);
        else {
            const int tail = pluginTailIndex(*list);
            target = tail < list->size() ? parent.indexOf((*list)[tail]->state) : parent.getNumChildren();
        }
        const int old = parent.indexOf(slot->state);
        if (target > old) --target;
        parent.moveChild(old, target, &edit->getUndoManager());
        return true;
    }
    if (method == "plugin.editor") {
        if (isBuiltinMultisample(*plug)) return object({{"instanceId", plug->itemID.toString()}, {"editor", "embedded"}});
        if (isBuiltinDrumSynth(*plug)) return object({{"instanceId", plug->itemID.toString()}, {"editor", "embedded"}});
        if (isBuiltinEPiano(*plug)) return object({{"instanceId", plug->itemID.toString()}, {"editor", "embedded"}});
        if (isBuiltinOrgan(*plug)) return object({{"instanceId", plug->itemID.toString()}, {"editor", "embedded"}});
        if (isBuiltinPhysMod(*plug)) return object({{"instanceId", plug->itemID.toString()}, {"editor", "embedded"}});
        if (isBuiltinGranular(*plug)) return object({{"instanceId", plug->itemID.toString()}, {"editor", "embedded"}});
        if (isBuiltinDynamics(*plug) || isBuiltinAnalysis(*plug) || isPitchTune(*plug) || isModernSampler(*plug) || isBuiltinSynth(*plug))
            return object({{"instanceId", plug->itemID.toString()}, {"editor", "embedded"}});
        require(!rack, "Open an individual plugin from the parallel rack's branch");
        require(!isDrumRack(*plug), "Open the drum rack in the Drum Patterns panel");
        if (auto* owner = deviceOwnerTrack(*plug))
            require(!isFreezing(*owner), "Wait for the track freeze before opening this plugin");
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plug.get()))
            require(external->getLoadError().isEmpty(), external->getLoadError());
        require(isPluginReady(*plug), "Plugin is still loading");
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plug.get())) {
            auto* instance = external->getAudioPluginInstance();
            if (remotePlugin::isRemote(instance)) {
                require(remotePlugin::status(*instance)["status"].toString() == "running", "Reload the isolated plugin before opening its editor");
                if (p.hasProperty("open") && !boolField(p, "open")) {
                    remotePlugin::closeEditor(*instance);
                    captureNativeParameterState();
                } else remotePlugin::openEditor(*instance, pluginEditorOwner());
                return true;
            }
        }
        auto& window = *plug->windowState;
        if (auto* existing = dynamic_cast<DocumentWindow*>(window.pluginWindow.get()))
            if (existing->isMinimised()) existing->setMinimised(false);
        window.showWindowExplicitly();
        require(window.isWindowShowing(), "Could not open the plugin window");
        return true;
    }
    throw std::runtime_error("Unknown plugin method: " + method.toStdString());
}
}
