#include "Commands.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "ParallelRacks.h"
#include "AutomationModes.h"
#include "VcaControls.h"
#include <algorithm>
#include <limits>
#include <set>

namespace afm {
using namespace juce;

std::vector<AutomationTarget> automationTargets(te::AudioTrack& track) {
    std::vector<AutomationTarget> targets;
    if (auto* volume = track.getVolumePlugin()) {
        targets.push_back({"volume", "Volume", volume->volParam.get()});
        if (isVcaTrack(track)) return targets;
        targets.push_back({"pan", "Pan", volume->panParam.get()});
    }
    for (auto macro : trackMacros(track))
        targets.push_back({"macro:" + macro->paramID, String::fromUTF8("宏控 · ") + macro->getParameterName(), macro});
    addModulatorAutomationTargets(track, targets);
    for (auto* plugin : track.pluginList) {
        if (auto* send = dynamic_cast<te::AuxSendPlugin*>(plugin)) {
            if (auto* destination = sendDestination(*send))
                targets.push_back({"send:" + send->itemID.toString(), "Send to " + destination->getName(), send->gain.get()});
        }
    }
    addCueAutomationTargets(track, targets);
    for (auto* slot : userPlugins(track.pluginList)) if (auto* rack = parallelRack(*slot)) {
        if (auto* selector = rackSelector(*rack))
            targets.push_back({rackSelectorTarget(*rack), rack->getName() + String::fromUTF8(" · 链选择"), selector});
        for (const auto& branch : parallelBranches(*rack)) {
            const auto label = rack->getName() + " / " + branch.name() + String::fromUTF8(" · ");
            targets.push_back({branch.id() + ":" + branch.mix->volParam->paramID, label + String::fromUTF8("音量"), branch.mix->volParam.get()});
            targets.push_back({branch.id() + ":" + branch.mix->panParam->paramID, label + String::fromUTF8("声像"), branch.mix->panParam.get()});
        }
    }
    for (auto* plugin : soundDevices(track))
        for (auto* parameter : plugin->getAutomatableParameters())
            targets.push_back({plugin->itemID.toString() + ":" + parameter->paramID,
                plugin->getName() + String::fromUTF8(" · ") + parameter->getParameterName(), parameter});
    addVcaAutomationTargets(track, targets);
    return targets;
}

Array<var> automationSnapshot(te::AudioTrack& track) {
    Array<var> lanes;
    for (const auto& target : automationTargets(track)) {
        auto& curve = target.parameter->getCurve();
        if (curve.getNumPoints() == 0) continue;
        Array<var> points;
        const auto& range = target.parameter->valueRange;
        for (int i = 0; i < curve.getNumPoints(); ++i) {
            auto point = object({{"beat", timeBeat(track.edit, curve.getPointTime(i))},
                {"value", range.convertTo0to1(curve.getPointValue(i))}, {"curve", curve.getPointCurve(i)}});
            if (const auto window = te::AutomationCurve::SegmentWindow::read(curve.state.getChild(i)))
                point.getDynamicObject()->setProperty("curveWindow", object({{"start", window->start}, {"end", window->end},
                    {"from", range.convertTo0to1(window->from)}, {"to", range.convertTo0to1(window->to)}}));
            points.add(point);
        }
        // valueText is optional. Live values stream separately; keep afm_state stable.
        lanes.add(object({{"param", target.param}, {"name", target.name}, {"points", points}}));
    }
    return lanes;
}

var Session::executeAutomation(const String& method, const var& p) {
    if (method == "track.automation_mode") {
        Array<te::AudioTrack*> tracks;
        if ((bool)p["all"]) tracks = te::getAudioTracks(*edit);
        else if (auto* ids = p["trackIds"].getArray()) {
            require(!ids->isEmpty() && ids->size() <= 512, "trackIds must contain 1 to 512 tracks");
            for (const auto& id : *ids) tracks.addIfNotAlreadyThere(track(id.toString()));
        } else tracks.add(track(stringField(p, "trackId")));
        const auto mode = p.hasProperty("mode") ? stringField(p, "mode") : String();
        require(mode.isEmpty() || mode == "off" || mode == "read" || mode == "touch" || mode == "latch" || mode == "write", "Unknown automation mode");
        require(!edit->getTransport().isPlaying() || mode.isEmpty(), String::fromUTF8("停止播放后再切换自动化模式"));
        const double glideMs = p.hasProperty("glideMs") ? numberField(p, "glideMs", 1, 2000) : (double)edit->state.getProperty("AFM_AUTOMATION_GLIDE_MS", 50.0);
        if (mode.isNotEmpty()) beginParameterEdit(*edit);
        if (p.hasProperty("glideMs")) edit->state.setProperty("AFM_AUTOMATION_GLIDE_MS", glideMs, &edit->getUndoManager());
        Array<var> list;
        for (auto* t : tracks) {
            if (mode.isNotEmpty()) {
                t->state.setProperty("AFM_AUTOMATION_MODE", mode, &edit->getUndoManager());
                releaseVcaEnvelopeReadModes(*t);
            }
            list.add(object({{"trackId", t->itemID.toString()}, {"mode", automationMode(*t)}, {"glideMs", glideMs}}));
        }
        if (automationModes) automationModes->refresh();
        return list;
    }
    auto* t = track(stringField(p, "trackId"));
    auto targets = automationTargets(*t);
    if (method == "automation.params") {
        Array<var> list;
        for (const auto& target : targets) {
            const bool frozenMacro = isFrozenTrack(*t) && dynamic_cast<te::MacroParameter*>(target.parameter);
            const bool frozenMod = isFrozenTrack(*t) && isModulatorAutomationParam(*target.parameter);
            const bool mapped = target.parameter->getPlugin()
                && controllingMacro(*target.parameter->getPlugin(), target.parameter->paramID).isNotEmpty();
            list.add(object({{"param", target.param}, {"name", target.name}, {"mode", automationMode(*t)},
                {"writing", target.parameter->isCurrentlyRecording()},
                {"writable", !frozenMacro && !frozenMod && !mapped},
                {"restriction", frozenMacro ? String::fromUTF8("请先解冻轨道再编辑宏")
                    : frozenMod ? String::fromUTF8("请先解冻轨道再编辑调制器")
                    : mapped ? String::fromUTF8("此参数由宏控制，请使用对应宏") : String()},
                {"value", target.parameter->getCurrentNormalisedValue()},
                {"valueText", target.parameter->getCurrentValueAsString()}}));
            if (list.size() == 400) break;
        }
        return list;
    }
    const bool set = method == "automation.set";
    const bool batch = method == "automation.point_curve_batch";
    require(set || batch || method == "automation.point_curve", "Unknown automation method");
    auto id = stringField(p, "param");
    auto found = std::find_if(targets.begin(), targets.end(), [&](const auto& target) { return target.param == id; });
    require(found != targets.end(), "Automation parameter unavailable on this track");
    auto& parameter = *found->parameter;
    auto& curve = parameter.getCurve();
    struct Point { double beat; float value, curve; };
    std::vector<Point> values;
    std::vector<std::pair<int, float>> changes;
    if (!set) {
        require(!edit->getTransport().isRecording(), "Stop recording before editing automation curves");
        const Array<var> single{p};
        const auto* entries = batch ? p["points"].getArray() : &single;
        require(entries && !entries->isEmpty() && entries->size() <= 10000,
                "Curve updates require 1 to 10000 points");
        std::set<int> seen;
        for (const auto& entry : *entries) {
            const auto index = integerField(entry, "index", 0, curve.getNumPoints() - 2);
            require(seen.insert(index).second, "Automation point indices must be unique");
            changes.emplace_back(index, (float)numberField(entry, "curve", -1, 1));
        }
    } else {
        auto* points = p["points"].getArray();
        require(points != nullptr && points->size() <= 10000, "points must be an array of at most 10000 points");
        for (const auto& point : *points) {
            require(point.isObject(), "Each automation point must be an object");
            auto beat = numberField(point, "beat", 0, std::numeric_limits<double>::max());
            auto value = (float)numberField(point, "value", 0, 1);
            require(std::isfinite(beatTime(*edit, beat).inSeconds()), "Automation beat cannot be represented");
            const auto shape = point.hasProperty("curve") ? (float)numberField(point, "curve", -1, 1) : 0.0f;
            values.push_back({beat, value, shape});
        }
        std::stable_sort(values.begin(), values.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    }
    auto* macro = dynamic_cast<te::MacroParameter*>(&parameter);
    const bool modParam = isModulatorAutomationParam(parameter);
    if (auto* plugin = parameter.getPlugin())
        require(controllingMacro(*plugin, parameter.paramID).isEmpty(), String::fromUTF8("This parameter is controlled by a track macro；请使用对应宏"));
    if (macro) require(!isFrozenTrack(*t) && !isFreezing(*t), String::fromUTF8("Unfreeze the track before editing macros；请先解冻轨道再编辑宏"));
    if (modParam) require(!isFrozenTrack(*t) && !isFreezing(*t), String::fromUTF8("Unfreeze the track before editing modulators；请先解冻轨道再编辑调制器"));
    const auto current = parameter.getCurrentValue();
    auto* undo = &edit->getUndoManager();
    beginParameterEdit(*edit);
    if (id.startsWith("vca:"))
        parameter.getPlugin()->state.removeProperty("AFM_VCA_BAKED_READ", undo);
    if (!set) {
        for (const auto& [index, shape] : changes) {
            curve.setCurveValue(index, shape, undo);
            auto node = curve.state.getChild(index);
            for (const auto* field : {"AFM_SEGMENT_START", "AFM_SEGMENT_END", "AFM_SEGMENT_FROM", "AFM_SEGMENT_TO"})
                node.removeProperty(field, undo);
        }
        parameter.updateStream();
        return true;
    }
    curve.clear(undo);
    curve.bypass.setValue(false, undo);
    for (const auto& [beat, value, shape] : values)
        curve.addPoint(beatTime(*edit, beat), parameter.valueRange.convertFrom0to1(value), shape, undo);
    if (values.empty() && macro) {
        macro->value = current;
        macro->updateFromAttachedValue();
    } else if (values.empty() && modParam) {
        parameter.setParameter(current, sendNotification);
    } else if (values.empty()) {
        // External parameters have no attached CachedValue, so preserve their
        // explicit value with an action as well as the curve's ValueTree undo.
        const auto before = parameter.getCurrentExplicitValue();
        // Keep the owner alive too: undo history can outlive a removed track
        // or plugin, and AutomatableParameter refers back to that owner.
        te::Plugin::Ptr owner(parameter.getPlugin());
        auto set = [owner, id = parameter.paramID](float value) {
            if (auto p = owner->getAutomatableParameterByID(id)) p->setParameter(value, sendNotification);
        };
        undo->perform(new CallbackAction(
            [set, current] { set(current); }, [set, before] { set(before); }));
        if (id == "volume" || id == "pan")
            parameter.getPlugin()->state.setProperty(id == "volume" ? "AFM_STATIC_VOLUME" : "AFM_STATIC_PAN", current, undo);
        else if (auto* mix = dynamic_cast<te::VolumeAndPanPlugin*>(owner.get()); mix && parallelRackForPlugin(*mix))
            mix->state.setProperty(mix->volParam.get() == &parameter ? "AFM_STATIC_VOLUME" : "AFM_STATIC_PAN", current, undo);
        else if (dynamic_cast<te::AuxSendPlugin*>(owner.get()))
            owner->state.setProperty(staticSendProperty, current, undo);
    }
    edit->getAutomationRecordManager().setReadingAutomation(true);
    parameter.updateStream();
    if (macro && !edit->getTransport().isPlaying()) {
        const auto cursor = edit->getTransport().getPosition();
        macro->updateToFollowCurve(cursor);
        for (auto* target : te::getAllParametersBeingModifiedBy(*edit, *macro)) target->updateToFollowCurve(cursor);
    }
    return true;
}
}
