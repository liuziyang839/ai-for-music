#include "Commands.h"
#include "TrackMacros.h"
#include "DrumRack.h"

namespace afm {
using namespace juce;

var Session::executePlugins(const String& method, const var& p) {
    if (method == "plugins.list") {
        Array<var> list;
        for (const auto& d : engine.getPluginManager().knownPluginList.getTypes())
            list.add(object({{"id", d.createIdentifierString()}, {"name", d.name}, {"manufacturer", d.manufacturerName},
                {"instrument", d.isInstrument}, {"category", d.category}, {"version", d.version}, {"path", d.fileOrIdentifier}}));
        return list;
    }
    if (method == "plugin.load" || method == "plugin.builtin") {
        const bool newTrack = p.hasProperty("newTrack") && boolField(p, "newTrack");
        require(!newTrack || !p.hasProperty("trackId"), "Choose an existing or a new track");
        String id;
        te::AudioTrack* destination = nullptr;
        te::PluginList* list = nullptr;
        if (!newTrack) {
            id = stringField(p, "trackId");
            destination = id == "master" ? nullptr : track(id);
            require(!destination || !isFrozenTrack(*destination) || frozenSource(*destination)["mode"].toString() == "instrument",
                "Unfreeze the track before adding plugins");
            list = destination ? &destination->pluginList : &edit->getMasterPluginList();
        }
        const int pluginCount = list ? userPlugins(*list).size() : 0;
        int index = p.hasProperty("index") ? integerField(p, "index", 0, pluginCount) : pluginCount;
        te::Plugin::Ptr instance;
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
            require(xmlType != nullptr, "Unknown built-in plugin type");
            instance = edit->getPluginCache().createNewPlugin(xmlType, {});
        } else {
            auto pluginId = stringField(p, "pluginId");
            for (const auto& d : engine.getPluginManager().knownPluginList.getTypes())
                if (d.createIdentifierString() == pluginId)
                    instance = edit->getPluginCache().createNewPlugin(te::ExternalPlugin::xmlTypeName, d);
        }
        require(instance != nullptr, "Plugin unavailable; scan it first");
        if (isDrumRack(*instance) && !newTrack) {
            require(destination && !isMixerTrack(*destination), "Choose a track for the drum rack");
            for (auto* slot : userPlugins(*list))
                require(!displayedPlugin(*slot)->isSynth(), "Choose a track without an instrument for the drum rack");
        }
        if (newTrack) {
            auto args = object({{"name", p.hasProperty("name") ? stringField(p, "name") : instance->getName()},
                {"kind", instance->isSynth() ? "instrument" : "audio"}, {"instrument", false}});
            if (p.hasProperty("color")) args.getDynamicObject()->setProperty("color", p["color"]);
            id = execute("track.add", args)["trackId"].toString();
            list = &track(id)->pluginList;
        }
        if (instance->isSynth()) {
            require(!destination || !isFrozenTrack(*destination), "Unfreeze the track before adding an instrument");
            require(id == "master" || !isMixerTrack(*track(id)), "Mixer channels accept effects only");
            if (!p.hasProperty("index")) index = 0;
        }
        require(list->canInsertPlugin(), "The channel's plugin and send slots are full");
        require(list->insertPlugin(instance->state, pluginInsertIndex(*list, index)) != nullptr, "Could not insert the plugin");
        seedParameterState(*instance);
        return object({{"instanceId", instance->itemID.toString()}, {"name", instance->getName()}, {"trackId", id}});
    }
    te::Plugin::Ptr plug = plugin(stringField(p, "instanceId"));
    if (method == "plugin.parameters") {
        Array<var> list;
        for (auto* ap : plug->getAutomatableParameters()) {
            auto row = object({{"id", ap->paramID}, {"name", ap->getParameterName()}, {"label", ap->getLabel()},
                {"normalized", ap->getCurrentNormalisedValue()}, {"text", ap->getCurrentValueAsString()}});
            if (const auto macro = controllingMacro(*plug, ap->paramID); macro.isNotEmpty())
                row.getDynamicObject()->setProperty("macroId", macro);
            list.add(row);
        }
        return list;
    }
    if (method == "plugin.parameter_set") {
        require(!dynamic_cast<te::AuxSendPlugin*>(plug.get()), "Use routing.send_set to change a send");
        auto ap = plug->getAutomatableParameterByID(stringField(p, "parameterId"));
        require(ap != nullptr, "Parameter unavailable");
        require(controllingMacro(*plug, ap->paramID).isEmpty(), "This parameter is controlled by a track macro");
        auto value = (float)numberField(p, "normalized", 0, 1);
        beginParameterEdit(*edit);
        if (auto* ext = dynamic_cast<te::ExternalPlugin*>(plug.get()); ext && ap != ext->dryGain && ap != ext->wetGain) {
            // External parameters aren't attached to a CachedValue, unlike the
            // built-ins. Give their explicit values an undo action as well.
            const auto before = ap->getCurrentNormalisedValue();
            auto set = [plug, id = ap->paramID](float normalized) {
                if (auto parameter = plug->getAutomatableParameterByID(id)) {
                    parameter->parameterChangeGestureBegin(); parameter->setNormalisedParameter(normalized, sendNotification); parameter->parameterChangeGestureEnd();
                }
            };
            edit->getUndoManager().perform(new CallbackAction([set, value] { set(value); }, [set, before] { set(before); }));
        } else {
            ap->parameterChangeGestureBegin(); ap->setNormalisedParameter(value, sendNotification); ap->parameterChangeGestureEnd();
        }
        return object({{"normalized", ap->getCurrentNormalisedValue()}, {"text", ap->getCurrentValueAsString()}});
    }
    require(isUserPlugin(plug.get()) && !managedInstrumentRack(*plug), "Cannot modify a channel's fixed routing or mixer plugin");
    if (method == "plugin.remove") {
        if (auto* primary = instrumentRackForPlugin(*plug)) {
            require(!edit->getTransport().isRecording(), "Stop recording before changing routing");
            removeInstrumentRack(*primary);
        } else plug->deleteFromParent();
        return true;
    }
    if (method == "plugin.enable") { plug->setEnabled(boolField(p, "enabled")); return true; }
    if (method == "plugin.move") {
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
        require(!isDrumRack(*plug), "Open the drum rack in the Drum Patterns panel");
        if (auto* owner = dynamic_cast<te::AudioTrack*>(plug->getOwnerTrack()))
            require(!isFreezing(*owner), "Wait for the track freeze before opening this plugin");
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plug.get()))
            require(external->getLoadError().isEmpty(), external->getLoadError());
        require(isPluginReady(*plug), "Plugin is still loading");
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
