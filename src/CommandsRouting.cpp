#include "Commands.h"

namespace afm {
using namespace juce;

static te::AuxReturnPlugin* returnInput(te::AudioTrack& track) {
    return track.pluginList.findFirstPluginOfType<te::AuxReturnPlugin>();
}

void prepareTrackOutputs(te::Edit& edit) {
    for (auto* track : te::getAudioTracks(edit)) {
        if (!track->state.hasProperty(outputRouteProperty)) {
            const auto* target = track->getOutput().getDestinationTrack();
            track->state.setProperty(outputRouteProperty, target ? target->itemID.toString() : "master", nullptr);
        }
    }
    syncTrackOutputs(edit);
}

void syncTrackOutputs(te::Edit& edit) {
    const auto tracks = te::getAudioTracks(edit);
    std::map<String, te::AudioTrack*> byId;
    for (auto* track : tracks) byId.emplace(track->itemID.toString(), track);
    const auto master = te::DeviceManager::getDefaultAudioOutDeviceName(false);
    auto deviceState = [](te::AudioTrack& track) { return track.getOutput().state.getChildWithName(te::IDs::DEVICE); };
    std::vector<std::pair<te::AudioTrack*, te::AudioTrack*>> routes;
    for (auto* track : tracks) {
        const auto id = track->state[outputRouteProperty].toString();
        const auto found = byId.find(id);
        auto* target = found != byId.end() && found->second != track ? found->second : nullptr;
        // Disconnect changing edges first so no intermediate graph can feed back.
        if (auto* current = track->getOutput().getDestinationTrack(); current && current != target)
            deviceState(*track).setProperty(te::IDs::name, master, nullptr);
        routes.emplace_back(track, target);
    }
    for (const auto& [track, target] : routes) {
        auto state = deviceState(*track);
        const auto name = target ? "track " + String(target->getAudioTrackNumber()) : master;
        // Tracktion serializes the destination's position. This property is
        // derived from our stable ID and stays outside the edit undo history.
        if (state[te::IDs::name].toString() != name) state.setProperty(te::IDs::name, name, nullptr);
        else if (track->getOutput().getDestinationTrack() != target) track->getOutput().updateOutput();
    }
}

int nextReturnBus(te::Edit& edit) {
    std::set<int> used;
    for (auto* track : te::getAudioTracks(edit)) {
        if (auto* input = returnInput(*track)) used.insert(input->busNumber.get());
        for (auto* plugin : track->pluginList)
            if (auto* send = dynamic_cast<te::AuxSendPlugin*>(plugin)) used.insert(send->getBusNumber());
    }
    for (int bus = 0; bus < 32; ++bus) if (!used.contains(bus)) return bus;
    throw std::runtime_error("This project already uses all 32 return buses");
}

void addReturnInput(te::AudioTrack& track, int bus) {
    auto input = track.edit.getPluginCache().createNewPlugin(te::AuxReturnPlugin::xmlTypeName, {});
    require(input != nullptr, "Could not create a return input");
    auto& receiver = static_cast<te::AuxReturnPlugin&>(*input);
    receiver.busNumber = bus;
    require(track.pluginList.insertPlugin(input->state, 0) != nullptr, "Could not insert the return input");
    // A return follows the soloed sources via their sends.
    track.setSoloIsolate(true);
}

void removeTrackRoutes(te::AudioTrack& removed) {
    auto* undo = &removed.edit.getUndoManager();
    const auto id = removed.itemID.toString();
    auto destination = removed.state[outputRouteProperty].toString();
    if (destination.isEmpty()) destination = "master";
    const auto* input = returnInput(removed);
    for (auto* track : te::getAudioTracks(removed.edit)) {
        if (track == &removed) continue;
        if (track->state[outputRouteProperty].toString() == id)
            track->state.setProperty(outputRouteProperty, destination, undo);
        if (input) {
            if (auto* send = track->getAuxSendPlugin(input->busNumber.get()))
                send->deleteFromParent();
        }
    }
}

te::AudioTrack* sendDestination(te::AuxSendPlugin& send) {
    for (auto* track : te::getAudioTracks(send.edit))
        if (auto* input = returnInput(*track); input && input->busNumber.get() == send.getBusNumber()) return track;
    return nullptr;
}

static bool isPreFader(te::AudioTrack& track, te::AuxSendPlugin& send) {
    return track.pluginList.indexOf(&send) < track.pluginList.indexOf(track.getVolumePlugin());
}

Array<var> sendSnapshot(te::AudioTrack& track) {
    Array<var> result;
    for (auto* plugin : track.pluginList) {
        if (auto* send = dynamic_cast<te::AuxSendPlugin*>(plugin)) {
            if (auto* target = sendDestination(*send)) {
                const auto level = (float)send->state.getProperty(staticSendProperty, send->gain->getCurrentExplicitValue());
                result.add(object({{"id", send->itemID.toString()}, {"returnId", target->itemID.toString()},
                    {"db", te::volumeFaderPositionToDB(level)}, {"preFader", isPreFader(track, *send)}, {"enabled", send->isEnabled()}}));
            }
        }
    }
    return result;
}

static bool feedsInto(te::AudioTrack& start, const te::AudioTrack& target) {
    std::vector<te::AudioTrack*> pending{&start};
    std::set<te::AudioTrack*> visited;
    while (!pending.empty()) {
        auto* current = pending.back();
        pending.pop_back();
        if (current == &target) return true;
        if (!visited.insert(current).second) continue;
        if (auto* destination = current->getOutput().getDestinationTrack()) pending.push_back(destination);
        for (auto* plugin : current->pluginList)
            if (auto* send = dynamic_cast<te::AuxSendPlugin*>(plugin))
                if (auto* destination = sendDestination(*send)) pending.push_back(destination);
    }
    return false;
}

var Session::executeRouting(const String& method, const var& p) {
    require(!edit->getTransport().isRecording(), "Stop recording before changing routing");
    auto* undo = &edit->getUndoManager();
    if (method == "routing.output_set") {
        const auto id = stringField(p, "outputId");
        auto* target = id == "master" ? nullptr : track(id);
        require(!target || isGroupTrack(*target), "Output must be the master or a group track");
        auto* ids = p["trackIds"].getArray();
        require(ids && !ids->isEmpty() && ids->size() <= 128, "trackIds must contain 1..128 track IDs");
        Array<te::AudioTrack*> sources;
        for (const auto& item : *ids) {
            require(item.isString(), "trackIds must contain track IDs");
            auto* source = track(item.toString());
            require(!target || !isReturnTrack(*source), "Return tracks output to the master");
            require(!target || !feedsInto(*target, *source), "This route would create a feedback loop");
            sources.addIfNotAlreadyThere(source);
        }
        for (auto* source : sources) source->state.setProperty(outputRouteProperty, id, undo);
        syncTrackOutputs(*edit);
        return true;
    }
    auto* source = track(stringField(p, "trackId"));
    auto* target = track(stringField(p, "returnId"));
    require(isReturnTrack(*target) && returnInput(*target), "Choose an existing return track");
    const auto bus = returnInput(*target)->busNumber.get();
    auto* send = source->getAuxSendPlugin(bus);
    if (method == "routing.send_remove") {
        require(send != nullptr, "Send not found");
        send->deleteFromParent();
        return true;
    }
    require(method == "routing.send_set", "Unknown routing method");
    require(!feedsInto(*target, *source), "This route would create a feedback loop");
    const bool preFader = p.hasProperty("preFader") ? boolField(p, "preFader") : send && isPreFader(*source, *send);
    const bool enabled = p.hasProperty("enabled") ? boolField(p, "enabled") : !send || send->isEnabled();
    const auto level = p.hasProperty("db") ? te::decibelsToVolumeFaderPosition((float)numberField(p, "db", -100, 6))
        : send ? (float)send->state.getProperty(staticSendProperty, send->gain->getCurrentExplicitValue())
               : te::decibelsToVolumeFaderPosition(-18.0f);
    auto& chain = source->pluginList;
    auto* anchor = preFader ? static_cast<te::Plugin*>(source->getVolumePlugin())
        : static_cast<te::Plugin*>(chain.findFirstPluginOfType<te::LevelMeterPlugin>());
    require(anchor != nullptr, "Could not find the channel fader and meter");
    if (send && p.hasProperty("db")) beginParameterEdit(*edit);
    if (!send) {
        require(chain.canInsertPlugin(), "The channel's plugin and send slots are full");
        auto instance = edit->getPluginCache().createNewPlugin(te::AuxSendPlugin::xmlTypeName, {});
        require(instance != nullptr, "Could not create a send");
        send = static_cast<te::AuxSendPlugin*>(instance.get());
        send->busNumber = bus;
        require(chain.insertPlugin(send->state, chain.indexOf(anchor)) != nullptr, "Could not insert the send");
    } else if (isPreFader(*source, *send) != preFader) {
        auto parent = send->state.getParent();
        const auto old = parent.indexOf(send->state);
        const auto end = parent.indexOf(anchor->state);
        parent.moveChild(old, old < end ? end - 1 : end, undo);
    }
    if (p.hasProperty("db") || !send->state.hasProperty(staticSendProperty)) {
        send->gain->setParameter(level, sendNotification);
        send->state.setProperty(staticSendProperty, level, undo);
    }
    if (send->isEnabled() != enabled) send->setEnabled(enabled);
    return object({{"sendId", send->itemID.toString()}});
}
}
