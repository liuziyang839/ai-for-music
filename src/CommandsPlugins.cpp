#include "Commands.h"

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
        auto id = stringField(p, "trackId");
        auto& list = id == "master" ? edit->getMasterPluginList() : track(id)->pluginList;
        int index = p.hasProperty("index") ? integerField(p, "index", 0, userPlugins(list).size()) : userPlugins(list).size();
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
            require(xmlType != nullptr, "Unknown built-in plugin type");
            instance = edit->getPluginCache().createNewPlugin(xmlType, {});
        } else {
            auto pluginId = stringField(p, "pluginId");
            for (const auto& d : engine.getPluginManager().knownPluginList.getTypes())
                if (d.createIdentifierString() == pluginId)
                    instance = edit->getPluginCache().createNewPlugin(te::ExternalPlugin::xmlTypeName, d);
        }
        require(instance != nullptr, "Plugin unavailable; scan it first");
        if (!p.hasProperty("index") && instance->isSynth()) index = 0;
        list.insertPlugin(instance, pluginInsertIndex(list, index), nullptr);
        seedParameterState(*instance);
        return object({{"instanceId", instance->itemID.toString()}, {"name", instance->getName()}});
    }
    te::Plugin::Ptr plug = plugin(stringField(p, "instanceId"));
    if (method == "plugin.parameters") {
        Array<var> list;
        for (auto* ap : plug->getAutomatableParameters())
            list.add(object({{"id", ap->paramID}, {"name", ap->getParameterName()}, {"label", ap->getLabel()},
                {"normalized", ap->getCurrentNormalisedValue()}, {"text", ap->getCurrentValueAsString()}}));
        return list;
    }
    if (method == "plugin.parameter_set") {
        auto ap = plug->getAutomatableParameterByID(stringField(p, "parameterId"));
        require(ap != nullptr, "Parameter unavailable");
        auto value = (float)numberField(p, "normalized", 0, 1);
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
    require(isUserPlugin(plug.get()), "Cannot modify a fixed volume or level meter plugin");
    if (method == "plugin.remove") { plug->deleteFromParent(); return true; }
    if (method == "plugin.enable") { plug->setEnabled(boolField(p, "enabled")); return true; }
    if (method == "plugin.move") {
        auto* list = plug->getOwnerList();
        require(list != nullptr, "Plugin has no owner chain");
        auto users = userPlugins(*list);
        auto index = integerField(p, "index", 0, users.size() - 1);
        users.removeFirstMatchingValue(plug.get());
        // Move the ValueTree child in place; preserve plugin identity and editor state.
        auto parent = plug->state.getParent();
        int target;
        if (index < users.size()) target = parent.indexOf(users[index]->state);
        else {
            target = parent.getNumChildren();
            for (auto* item : *list) if (!isUserPlugin(item)) { target = parent.indexOf(item->state); break; }
        }
        const int old = parent.indexOf(plug->state);
        if (target > old) --target;
        parent.moveChild(old, target, &edit->getUndoManager());
        return true;
    }
    if (method == "plugin.editor") { plug->windowState->showWindowExplicitly(); return true; }
    throw std::runtime_error("Unknown plugin method: " + method.toStdString());
}
}
