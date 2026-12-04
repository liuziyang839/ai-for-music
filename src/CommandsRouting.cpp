#include "Commands.h"
#include "TrackFolders.h"
#include "BuiltinDynamics.h"
#include "Modulators.h"
#include <tracktion_graph/tracktion_graph.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestUtilities.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestNodes.h>
#include <tracktion_engine/playback/graph/tracktion_ChannelRemappingNode.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>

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

bool prepareOfflineAudioProxies(te::Edit& edit) {
    // Source and time-stretch proxies must finish while the message loop can dispatch
    // AudioClipBase timers; RenderTask runs synchronously and cannot service them itself.
    bool pending = false;
    auto& afm = edit.engine.getAudioFileManager();
    auto prepareClip = [&](te::Clip* item) {
        auto* audio = dynamic_cast<te::AudioClipBase*>(item);
        if (!audio) return;
        if (audio->getIsReversed()) {
            const auto before = audio->getAudioFile();
            if (!before.getFile().existsAsFile()) afm.validateFile(before, true);
            audio->updateSourceFile();
            const auto ready = audio->getAudioFile();
            if (!ready.getFile().existsAsFile() || !ready.isValid()) {
                pending = true;
                return;
            }
        }
        if (audio->canUseProxy() && (audio->getAudioFile().isValid() || audio->requiresRenderingSource())) {
            audio->beginRenderingNewProxyIfNeeded();
            const auto playFile = audio->getPlaybackFile();
            if (!playFile.isNull()) {
                if (afm.proxyGenerator.isProxyBeingGenerated(playFile)) {
                    pending = true;
                    return;
                }
                if (!playFile.getFile().existsAsFile() || !playFile.isValid())
                    afm.validateFile(playFile, true);
                if ((!playFile.getFile().existsAsFile() || !playFile.isValid()) && audio->isGeneratingPlaybackFile())
                    pending = true;
            }
        }
    };
    for (auto* track : te::getAudioTracks(edit)) {
        for (auto* item : track->getClips()) prepareClip(item);
        for (auto* slot : track->getClipSlotList().getClipSlots())
            if (auto* item = slot->getClip()) prepareClip(item);
    }
    pending |= edit.engine.getRenderManager().getNumJobs() > 0;
    return pending;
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

int sidechainChannels(te::Plugin& plugin) {
    if (isBuiltinDynamics(plugin)) return builtinDynamicsSidechainChannels(plugin);
    if (dynamic_cast<te::CompressorPlugin*>(&plugin)) return 1;
    auto* external = dynamic_cast<te::ExternalPlugin*>(&plugin);
    if (!external || plugin.isSynth() || !isPluginReady(plugin)) return 0;
    auto* instance = external->getAudioPluginInstance();
    if (instance->getMainBusNumInputChannels() != 2 || instance->getMainBusNumOutputChannels() != 2) return 0;
    for (int bus = 1; bus < instance->getBusCount(true); ++bus) {
        const auto channels = instance->getChannelCountOfBus(true, bus);
        if (channels != 0) return channels <= 2 ? channels : 0;
    }
    return 0;
}

static void setSidechainSource(te::Plugin& plugin, te::EditItemID source) {
    plugin.setSidechainSourceID(source);
    if (auto* compressor = dynamic_cast<te::CompressorPlugin*>(&plugin))
        compressor->useSidechainTrigger = source.isValid();
}

// ---------------- extended sidechain (several sources, gain, pre/post-fader) ----------------
static const Identifier extendedSidechainType{"AFM_SIDECHAIN"}, extendedSourceType{"SOURCE"};
std::vector<SidechainSource> extendedSidechainSources(const te::Plugin& plugin) {
    std::vector<SidechainSource> sources;
    for (const auto& child : plugin.state.getChildWithName(extendedSidechainType))
        if (child.hasType(extendedSourceType))
            sources.push_back({te::EditItemID::fromVar(child["track"]), (float)(double)child.getProperty("gainDb", 0.0),
                               (bool)child.getProperty("preFader", false)});
    return sources;
}
Array<var> sidechainSourcesJson(te::Plugin& plugin) {
    Array<var> rows;
    for (const auto& source : extendedSidechainSources(plugin))
        rows.add(object({{"trackId", source.track.toString()}, {"gainDb", source.gainDb}, {"preFader", source.preFader}}));
    if (rows.isEmpty() && plugin.getSidechainSourceID().isValid())
        rows.add(object({{"trackId", plugin.getSidechainSourceID().toString()}, {"gainDb", 0.0}, {"preFader", false}}));
    return rows;
}
static void setExtendedSidechain(te::Plugin& plugin, const std::vector<SidechainSource>& sources, UndoManager* undo) {
    if (auto old = plugin.state.getChildWithName(extendedSidechainType); old.isValid()) plugin.state.removeChild(old, undo);
    if (sources.empty()) return;
    ValueTree tree(extendedSidechainType);
    for (const auto& source : sources)
        tree.appendChild(ValueTree(extendedSourceType, {{"track", source.track.toString()}, {"gainDb", source.gainDb},
                                                        {"preFader", source.preFader}}), nullptr);
    plugin.state.appendChild(tree, undo);
}
namespace {
// Bus IDs distinct from Tracktion's own sidechain and the modulator buses.
int extendedBusId(te::EditItemID track, bool preFader) {
    const size_t magic = preFader ? 0x5343505245ull : 0x5343504f5354ull;   // "SCPRE" / "SCPOST"
    auto h = magic;
    tracktion::hash_combine(h, track.getRawID());
    return (int)h;
}
bool isExtendedSource(te::AudioTrack& track, bool preFader) {
    for (auto* plugin : track.edit.getPluginCache().getPlugins())
        for (const auto& source : extendedSidechainSources(*plugin))
            if (source.track == track.itemID && source.preFader == preFader) return true;
    return false;
}
}
void installSidechainEngineHooks() {
    te::EditNodeBuilder::usesExtendedSidechain = [](te::Plugin& plugin) {
        return plugin.state.getChildWithName(extendedSidechainType).getNumChildren() > 0;
    };
    te::EditNodeBuilder::createExtendedSidechainInputNode = [](te::Plugin& plugin, std::unique_ptr<tracktion::graph::Node> node)
        -> std::unique_ptr<tracktion::graph::Node> {
        // Same wiring rule as the engine: wires from source channels 0-1 carry the plugin's own track,
        // higher source channels carry the detector, here the gain-weighted sum of every source.
        te::ChannelMap direct;
        std::vector<std::pair<int, int>> detectorWires;
        for (int i = 0; i < plugin.getNumWires(); ++i)
            if (auto* wire = plugin.getWire(i)) {
                const int from = wire->sourceChannelIndex, to = wire->destChannelIndex;
                if (from < 2) direct.entries.push_back({from, to});
                else detectorWires.emplace_back(from - 2, to);
            }
        std::vector<std::unique_ptr<tracktion::graph::Node>> inputs;
        if (node) inputs.push_back(direct.isIdentity() ? std::move(node) : tracktion::graph::makeNode<te::ChannelRemappingNode>(std::move(node), direct));
        const auto sources = extendedSidechainSources(plugin);
        for (size_t k = 0; k < sources.size(); ++k) {
            auto hash = (size_t)plugin.itemID.getRawID();
            tracktion::hash_combine(hash, k);
            auto ret = tracktion::graph::makeNode<tracktion::graph::ReturnNode>(extendedBusId(sources[k].track, sources[k].preFader), hash);
            te::ChannelMap map;
            const auto gain = juce::Decibels::decibelsToGain(sources[k].gainDb);
            for (const auto& [from, to] : detectorWires) map.entries.push_back({from, to, gain});
            inputs.push_back(tracktion::graph::makeNode<te::ChannelRemappingNode>(std::move(ret), std::move(map)));
        }
        if (inputs.size() == 1) return std::move(inputs.front());
        return tracktion::graph::makeNode<tracktion::graph::SummingNode>(std::move(inputs));
    };
    te::EditNodeBuilder::createPostFaderSidechainSendNode = [](te::AudioTrack& track, std::unique_ptr<tracktion::graph::Node> node)
        -> std::unique_ptr<tracktion::graph::Node> {
        if (!node || !isExtendedSource(track, false)) return node;
        return tracktion::graph::makeNode<te::SendNode>(std::move(node), extendedBusId(track.itemID, false));
    };
    // Pre-fader taps go where the engine calls the pre-fader hook (just before the volume plugin);
    // keep whatever the modulators installed there.
    auto previous = te::EditNodeBuilder::createPreFaderTrackModulatorNode;
    te::EditNodeBuilder::createPreFaderTrackModulatorNode = [previous](te::AudioTrack& track, std::unique_ptr<tracktion::graph::Node> node,
            tracktion::graph::PlayHeadState& playHead, const te::CreateNodeParams& params) -> std::unique_ptr<tracktion::graph::Node> {
        if (previous) node = previous(track, std::move(node), playHead, params);
        if (!node || !isExtendedSource(track, true)) return node;
        return tracktion::graph::makeNode<te::SendNode>(std::move(node), extendedBusId(track.itemID, true));
    };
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
    for (auto* plugin : te::getAllPlugins(removed.edit, true)) {
        if (plugin->getSidechainSourceID() == removed.itemID) setSidechainSource(*plugin, {});
        auto extra = extendedSidechainSources(*plugin);
        if (std::erase_if(extra, [&](const SidechainSource& s) { return s.track == removed.itemID; }) > 0) {
            setExtendedSidechain(*plugin, extra, undo);
            if (auto* compressor = dynamic_cast<te::CompressorPlugin*>(plugin)) compressor->useSidechainTrigger = !extra.empty();
        }
    }
    removeModulatorRoutesToTrack(removed);
    for (auto* track : te::getAudioTracks(removed.edit)) if (auto archive = frozenSource(*track); archive.isValid())
        for (auto child : archive)
            if (child.hasType(te::IDs::PLUGIN) && te::EditItemID::fromVar(child[te::IDs::sidechainSourceID]) == removed.itemID) {
                child.removeProperty(te::IDs::sidechainSourceID, undo);
                child.removeProperty(te::IDs::sidechainTrigger, undo);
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
                    {"automated", send->gain->hasAutomationPoints()}, {"db", te::volumeFaderPositionToDB(level)}, {"preFader", isPreFader(track, *send)}, {"enabled", send->isEnabled()}}));
            }
        }
    }
    return result;
}

static bool feedsInto(te::AudioTrack& start, const te::AudioTrack& target) {
    std::multimap<te::EditItemID, te::AudioTrack*> sidechains;
    for (auto* track : te::getAudioTracks(start.edit)) {
        for (auto* plugin : track->pluginList) {
            if (auto source = plugin->getSidechainSourceID(); source.isValid()) sidechains.emplace(source, track);
            for (const auto& extra : extendedSidechainSources(*plugin)) sidechains.emplace(extra.track, track);
        }
        if (auto archive = frozenSource(*track); archive.isValid())
            for (const auto& child : archive) if (child.hasType(te::IDs::PLUGIN))
                if (auto source = te::EditItemID::fromVar(child[te::IDs::sidechainSourceID]); source.isValid())
                    sidechains.emplace(source, track);
    }
    for (const auto& [src, dst] : modulatorSidechainEdges(start.edit))
        sidechains.emplace(src, dst);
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
        const auto [first, last] = sidechains.equal_range(current->itemID);
        for (auto edge = first; edge != last; ++edge) pending.push_back(edge->second);
    }
    return false;
}

var Session::executeRouting(const String& method, const var& p) {
    require(!edit->getTransport().isRecording(), "Stop recording before changing routing");
    if (method == "routing.instrument_outputs_set") return setInstrumentOutputs(p);
    auto* undo = &edit->getUndoManager();
    if (method == "routing.sidechain_set") {
        auto* effect = plugin(stringField(p, "instanceId"));
        const bool master = edit->getMasterPluginList().indexOf(effect) >= 0;
        auto* owner = master ? nullptr : dynamic_cast<te::AudioTrack*>(effect->getOwnerTrack());
        require(isUserPlugin(effect) && !effect->isSynth() && (master || (owner && owner->pluginList.indexOf(effect) >= 0)),
            "Choose an insert effect on an audio, instrument, group, return or master channel");
        if (p.hasProperty("sources")) {
            // Several sources, each with gain (dB) and a pre- or post-fader tap.
            const auto* list = p["sources"].getArray();
            require(list != nullptr && list->size() <= 8, "sources must be a list of up to 8 {trackId, gainDb, preFader}");
            std::vector<SidechainSource> sources;
            for (const auto& item : *list) {
                require(item.isObject(), "Each source must be {trackId, gainDb, preFader}");
                auto* source = track(stringField(item, "trackId"));
                const auto gain = item.hasProperty("gainDb") ? (double)item["gainDb"] : 0.0;
                require(std::isfinite(gain) && gain >= -48 && gain <= 12, "gainDb must be -48..12");
                require(!owner || source != owner, "A track cannot key its own effect");
                require(!owner || !feedsInto(*owner, *source), "This route would create a feedback loop");
                for (const auto& existing : sources) require(existing.track != source->itemID || existing.preFader != (bool)item.getProperty("preFader", false),
                                                             "Each source track and tap may appear once");
                sources.push_back({source->itemID, (float)gain, (bool)item.getProperty("preFader", false)});
            }
            if (!sources.empty()) {
                const auto channels = sidechainChannels(*effect);
                require(channels > 0, "This plugin does not have a supported sidechain input");
                if (auto wires = effect->state.getChildWithName(te::IDs::SIDECHAINCONNECTIONS); wires.isValid())
                    effect->state.removeChild(wires, undo);
                effect->makeConnection(0, 0, undo);
                effect->makeConnection(1, 1, undo);
                effect->makeConnection(2, 2, undo);
                effect->makeConnection(3, channels == 1 ? 2 : 3, undo);
            }
            setSidechainSource(*effect, {});
            setExtendedSidechain(*effect, sources, undo);
            if (auto* compressor = dynamic_cast<te::CompressorPlugin*>(effect)) compressor->useSidechainTrigger = !sources.empty();
            edit->restartPlayback();
            return object({{"instanceId", effect->itemID.toString()},
                {"sourceTrackId", sources.empty() ? var() : var(sources.front().track.toString())}, {"sources", sidechainSourcesJson(*effect)}});
        }
        require(p.hasProperty("sourceTrackId"), "sourceTrackId is required (use null to disconnect)");
        const auto& field = p["sourceTrackId"];
        te::AudioTrack* source = field.isVoid() ? nullptr : track(stringField(p, "sourceTrackId"));
        setExtendedSidechain(*effect, {}, undo);   // the simple form replaces any extended routing
        if (source) {
            const auto channels = sidechainChannels(*effect);
            require(channels > 0, "This plugin does not have a supported sidechain input");
            require(!owner || !feedsInto(*owner, *source), "This route would create a feedback loop");
            if (!effect->getSidechainSourceID().isValid() || effect->getNumWires() == 0) {
                // The first pair carries the programme signal. Only the next
                // input bus receives the detector signal from the source track.
                if (auto wires = effect->state.getChildWithName(te::IDs::SIDECHAINCONNECTIONS); wires.isValid())
                    effect->state.removeChild(wires, undo);
                effect->makeConnection(0, 0, undo);
                effect->makeConnection(1, 1, undo);
                effect->makeConnection(2, 2, undo);
                effect->makeConnection(3, channels == 1 ? 2 : 3, undo);
            }
        }
        setSidechainSource(*effect, source ? source->itemID : te::EditItemID{});
        return object({{"instanceId", effect->itemID.toString()}, {"sourceTrackId", source ? var(source->itemID.toString()) : var()},
            {"sources", sidechainSourcesJson(*effect)}});
    }
    if (method == "routing.output_set") {
        const auto id = stringField(p, "outputId");
        auto* target = id == "master" ? nullptr : track(id);
        require(!target || isGroupTrack(*target) || isSummingFolder(*target), "Output must be the master, group or summing folder");
        auto* ids = p["trackIds"].getArray();
        require(ids && !ids->isEmpty() && ids->size() <= 128, "trackIds must contain 1..128 track IDs");
        Array<te::AudioTrack*> sources;
        for (const auto& item : *ids) {
            require(item.isString(), "trackIds must contain track IDs");
            auto* source = track(item.toString());
            require(!isVcaTrack(*source), String::fromUTF8("VCA 通过成员分配控制电平"));
            require(!insideSummingFolder(*source), String::fromUTF8("请先移出汇总型文件夹再更改输出"));
            require(!target || !isReturnTrack(*source), "Return tracks output to the master");
            require(!target || !feedsInto(*target, *source), "This route would create a feedback loop");
            sources.addIfNotAlreadyThere(source);
        }
        for (auto* source : sources) source->state.setProperty(outputRouteProperty, id, undo);
        syncTrackOutputs(*edit);
        return true;
    }
    auto* source = track(stringField(p, "trackId"));
    require(!isVcaTrack(*source), String::fromUTF8("请在 VCA 成员轨上设置发送"));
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
    if (send && p.hasProperty("db")) beginParameterEdit(*edit, {}, send);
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
