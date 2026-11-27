#include "Commands.h"
#include "MultiPattern.h"
#include "AiPlayers.h"
#include "PluginIsolation.h"
#include "RemotePluginInstance.h"
#include "AutomationModes.h"
#include "Modulators.h"
#include "TrackFolders.h"
#include "VcaControls.h"
#include "MidiMapping.h"
#include "MidiControllers.h"

namespace afm {
using namespace juce;
namespace {
// var objects compare by address. Compare only dirty entities, without serialising.
bool equalState(const var& a, const var& b) {
    if (auto* x = a.getDynamicObject()) {
        auto* y = b.getDynamicObject();
        if (x == y) return true;
        if (!y || x->getProperties().size() != y->getProperties().size()) return false;
        for (const auto& p : x->getProperties())
            if (!y->hasProperty(p.name) || !equalState(p.value, y->getProperty(p.name))) return false;
        return true;
    }
    if (auto* x = a.getArray()) {
        auto* y = b.getArray();
        if (x == y) return true;
        if (!y || x->size() != y->size()) return false;
        for (int i = 0; i < x->size(); ++i) if (!equalState((*x)[i], (*y)[i])) return false;
        return true;
    }
    return a == b;
}
void omitTelemetry(var& state) {
    for (const auto* key : {"positionSeconds", "positionBeats", "meter", "currentBpm", "chainPlayback", "scenePlayback"})
        state.getDynamicObject()->removeProperty(key);
}
bool updateEntity(var& cached, var next) {
    // Versions are output metadata and must not affect content equality.
    auto content = cached.isObject() ? var(cached.getDynamicObject()->clone().release()) : var();
    if (content.isObject()) content.getDynamicObject()->removeProperty("version");
    if (equalState(content, next)) return false;
    next.getDynamicObject()->setProperty("version", cached.isObject() ? (int64)cached["version"] + 1 : int64(1));
    cached = std::move(next);
    return true;
}
}

void Session::detachStateListeners() {
    aiPlayers.reset();
    for (const auto& [id, upload] : sampleUploads) upload.file.deleteFile();
    sampleUploads.clear();
    automationModes.reset();
    for (auto& [id, gestures] : liveGestures)
        for (auto& gesture : gestures) {
            if (gesture.assignment) applyModulatorDepthAssignment(*gesture.assignment, gesture.parameter.get(), gesture.before);
            else gesture.parameter->setLiveParameter(gesture.before, false);
        }
    liveGestures.clear();
    drumSaveBurst = {};
    remotePlugin::setRecording(false);
    recoveryExportPins.clear();
    pendingIsolationReloads.clear();
    if (observedState.isValid()) {
        observedState.removeListener(this);
        if (edit) edit->getUndoManager().removeChangeListener(this);
    }
    engine.getDeviceManager().deviceManager.removeChangeListener(this);
    engine.getDeviceManager().removeChangeListener(this);
    for (auto* plugin : observedPlugins) plugin->removeSelectableListener(this);
    observedPlugins.clear();
    observedState = {};
}
void Session::attachStateListeners() {
    aiPlayers = std::make_unique<AiPlayers>(*this);
    syncFolderControls(*edit);
    syncVcaMuteSolo(*edit);
    refreshVcaControls(*edit);
    automationModes = std::make_unique<AutomationModes>(*this);
    isolationInitialHistoryPending = true;
    observedState = edit->state;
    observedState.addListener(this);
    edit->getUndoManager().addChangeListener(this);
    engine.getDeviceManager().deviceManager.addChangeListener(this);
    engine.getDeviceManager().addChangeListener(this);
    syncReset = syncTopology = syncHeaderDirty = syncPluginsDirty = syncGlobalsDirty = true;
    dirtyTracks.clear(); dirtyClips.clear(); dirtyClipLists.clear();
    syncTracks.clear(); syncClips.clear(); syncEnds.clear(); syncTrackOrder.clear();
    syncHeader = var(); syncLastPatch = var(); syncSourceStamp = var();
    for (auto plugin : te::getAllPlugins(*edit, true)) {
        if (observedPlugins.insert(plugin).second) plugin->addSelectableListener(this);
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plugin)) updatePluginCrashHistory(*external);
    }
}
void Session::changeListenerCallback(ChangeBroadcaster* source) {
    const juce::MessageManager::ScopedTaskObservation task("listener.change");
    syncHeaderDirty = true;
    if(edit && source==&edit->getTransport())updateSeparationPolicy();
    if (midiMapping && (source == &engine.getDeviceManager() || source == &engine.getDeviceManager().deviceManager)) {
        midiMapping->refreshInputs();
        if (midiControllers) midiControllers->refresh();
    }
}
void Session::updatePluginCrashHistory(te::ExternalPlugin& source) {
    if (!edit || &source.edit != edit.get() || !notePluginIsolationChange(source)) return;
    // A crash changes local per-plugin history for every instance of that binary.
    // Invalidate those instances once on the event, without polling tracks per tick.
    for (auto plugin : te::getAllPlugins(*edit, true))
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plugin);
            external && external->desc.createIdentifierString() == source.desc.createIdentifierString())
            markStateDirty(external->state);
    const auto state = pluginIsolationStatus(source);
    const auto id = source.itemID.toString();
    if (!(bool)state["autoReloadBlocked"])
        pendingIsolationReloads.try_emplace(id, source.getAudioPluginInstance());
}
void Session::collectIsolationReloads() {
    if (requestActive || !edit || pendingIsolationReloads.empty()) return;
    const ScopedValueSetter<bool> operation(requestActive, true);
    auto pending = std::move(pendingIsolationReloads);
    pendingIsolationReloads.clear();
    for (const auto& [id, failedInstance] : pending) {
        te::ExternalPlugin* target = nullptr;
        for (auto plugin : te::getAllPlugins(*edit, true))
            if (plugin->itemID.toString() == id) target = dynamic_cast<te::ExternalPlugin*>(plugin);
        if (!target || target->getAudioPluginInstance() != failedInstance) continue;
        const auto current = pluginIsolationStatus(*target);
        if ((bool)current["autoReloadBlocked"] || current["status"].toString() == "running"
            || current["status"].toString() == "loading") continue;
        String error;
        reloadPluginIsolation(*target, error);
        target->changed();
    }
}
void Session::selectableObjectChanged(te::Selectable* item) {
    const juce::MessageManager::ScopedTaskObservation task("listener.selectable");
    if (auto* plugin = dynamic_cast<te::Plugin*>(item)) {
        if (!edit || &plugin->edit != edit.get()) return;
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plugin)) updatePluginCrashHistory(*external);
        for (const auto& [id, gestures] : liveGestures)
            for (const auto& gesture : gestures) if (gesture.owner.get() == plugin) return;
        markStateDirty(plugin->state);
    }
}
void Session::selectableObjectAboutToBeDeleted(te::Selectable* item) {
    // Selectable destruction can occur after the Plugin derived destructor.
    for (auto it = observedPlugins.begin(); it != observedPlugins.end(); ++it)
        if (static_cast<te::Selectable*>(*it) == item) { observedPlugins.erase(it); break; }
}
void Session::markStateDirty(ValueTree node, bool structure) {
    const auto tracks = te::getAudioTracks(*edit);
    if (std::any_of(tracks.begin(), tracks.end(), [](auto* t) { return isVcaTrack(*t); }))
        for (auto* t : tracks) dirtyTracks.insert(t->itemID.toString());
    for (auto* t : te::getAudioTracks(*edit)) if (isFolderTrack(*t)) dirtyTracks.insert(t->itemID.toString());
    for (auto state = node; state.isValid(); state = state.getParent()) {
        if (state.hasType(te::IDs::CLIPSLOTS)) syncGlobalsDirty = syncHeaderDirty = true;
        if (state.hasType(te::IDs::PLUGIN) && state[te::IDs::type].toString() == cueSendPluginType)
            syncGlobalsDirty = syncHeaderDirty = true;
        if (te::Clip::isClipState(state)) {
            dirtyClips.insert(state[te::IDs::id].toString());
            // Scene cells are embedded in the global scene library, rather than
            // the arrangement clip list.
            for (auto parent = state.getParent(); parent.isValid(); parent = parent.getParent())
                if (parent.hasType(te::IDs::CLIPSLOTS)) syncGlobalsDirty = syncHeaderDirty = true;
            // Inactive track versions also contribute to linked-pattern counts.
            if (!state.getParent().hasType(te::IDs::TRACK)) syncGlobalsDirty = syncHeaderDirty = true;
            return;
        }
        if (state.hasType(te::IDs::TRACK)) {
            const auto id = state[te::IDs::id].toString();
            dirtyTracks.insert(id);
            if (structure) { dirtyClipLists.insert(id); syncGlobalsDirty = syncHeaderDirty = true; }
            return;
        }
    }
    syncHeaderDirty = true;
    syncGlobalsDirty = true;
    if (structure && node == observedState) syncTopology = true;
    // Tempo alters every clip's beat coordinates; racks may be shared by tracks.
    auto branch = node;
    while (branch.getParent().isValid() && branch.getParent() != observedState) branch = branch.getParent();
    if (branch.hasType(te::IDs::TEMPOSEQUENCE) || branch.hasType(te::IDs::RACKS)) {
        for (const auto& [id, unused] : syncTracks) dirtyTracks.insert(id);
        for (const auto& [id, unused] : syncClips) dirtyClips.insert(id);
    }
}
void Session::valueTreePropertyChanged(ValueTree& state, const Identifier& property) {
    const juce::MessageManager::ScopedTaskObservation task("listener.property");
    // Engine bookkeeping and live playhead are telemetry, not project state.
    if (state == observedState && (property == te::IDs::lastSignificantChange || property == te::IDs::modifiedBy)) return;
    if (state.hasType(te::IDs::TRANSPORT) && property == te::IDs::position) return;
    if (state.hasType(te::IDs::TRACK) && (property == Identifier("AFM_INPUT_MONITOR")
        || property == Identifier("AFM_ARMED") || property == Identifier("AFM_INPUT")))
        edit->restartPlayback();
    if (property == Identifier("AFM_DRUM_PATTERN_ID") || property == patternProperty || property == patternInstanceProperty)
        syncGlobalsDirty = syncHeaderDirty = true;
    if (state.hasType(te::IDs::TRACK) && property == Identifier("AFM_ARTICULATIONS")) {
        if (auto track = syncTracks.find(state[te::IDs::id].toString()); track != syncTracks.end())
            for (const auto& clipId : track->second.clipOrder) dirtyClips.insert(clipId.toString());
        syncGlobalsDirty = syncHeaderDirty = true; // scene articulation lanes inherit the same map
    }
    if (state.hasType(te::IDs::CLICKTRACK) || state.hasType("CUE") || state.hasType("AFM_CUES"))
        cueListen = syncCueMixRealtime(*edit, cueListen);
    markStateDirty(state);
}
void Session::valueTreeChildAdded(ValueTree& parent, ValueTree& child) {
    const juce::MessageManager::ScopedTaskObservation task("listener.child_added");
    if (child.hasType(te::IDs::PLUGIN) || child.hasType(te::IDs::TRACK)) syncPluginsDirty = true;
    if (child.hasType("AFM_CUES") || child.hasType("CUE")
        || (child.hasType(te::IDs::PLUGIN) && child[te::IDs::type].toString() == cueSendPluginType)) {
        cueListen = syncCueMixRealtime(*edit, cueListen);
        syncGlobalsDirty = syncHeaderDirty = true;
    }
    if (aiPlayers && (child.hasType(playerType) || child.getChildWithName(playerType).isValid())) aiPlayers->hasPlayers = true;
    markStateDirty(parent, true);
    if (te::Clip::isClipState(child)) dirtyClips.insert(child[te::IDs::id].toString());
}
void Session::valueTreeChildRemoved(ValueTree& parent, ValueTree& child, int) {
    const juce::MessageManager::ScopedTaskObservation task("listener.child_removed");
    if (child.hasType(te::IDs::PLUGIN) || child.hasType(te::IDs::TRACK)) syncPluginsDirty = true;
    if (child.hasType("AFM_CUES") || child.hasType("CUE") || child.hasType(te::IDs::TRACK)
        || (child.hasType(te::IDs::PLUGIN) && child[te::IDs::type].toString() == cueSendPluginType)) {
        cueListen = syncCueMixRealtime(*edit, cueListen);
        syncGlobalsDirty = syncHeaderDirty = true;
    }
    markStateDirty(parent, true);
}
void Session::valueTreeChildOrderChanged(ValueTree& parent, int, int) {
    const juce::MessageManager::ScopedTaskObservation task("listener.child_order");
    if (parent.hasType(te::IDs::TRACK) || parent.hasType("AFM_CUES")) {
        cueListen = syncCueMixRealtime(*edit, cueListen);
        syncGlobalsDirty = syncHeaderDirty = true;
    }
    markStateDirty(parent, true);
}

void Session::pollStateSources() {
    if (!edit) return;
    // Bounded non-ValueTree sources: at most ten jobs, one recovery writer and
    // transport/audition flags. No track/clip/note traversal and no JSON here.
    Array<var> statuses;
    for (const auto& job : jobs) statuses.add(object({{"id", job->id}, {"done", job->collected}, {"result", job->result}}));
    const auto& transport = edit->getTransport();
    auto stamp = object({{"jobs", statuses}, {"recovery", recoveryStatus()}, {"notice", recordingNotice},
        {"playing", transport.isPlaying()}, {"recording", transport.isRecording()},
        {"takePreview", takePreview.isPlaying()}, {"midiPreview", midiTakePreview.has_value()},
        {"mixAudition", mixAuditionSnapshot()}, {"cueListen", cueListen},
        {"presets", presetLibraryRevision}, {"endpoint", aiEndpoint}});
    if (!equalState(stamp, syncSourceStamp)) { syncSourceStamp = stamp; syncHeaderDirty = true; }
}

var Session::syncState(int64 baseRevision) {
    const juce::MessageManager::ScopedTaskObservation task("state.sync");
    const ScopedValueSetter<bool> operation(requestActive, true);
    jassert(MessageManager::getInstance()->isThisTheMessageThread());
    pollStateSources();
    const bool reset = syncReset;
    if (!reset && !syncTopology && !syncHeaderDirty && !syncPluginsDirty && dirtyTracks.empty()
        && dirtyClips.empty() && dirtyClipLists.empty() && syncedCommandRevision == revision && baseRevision == syncRevision)
        return object({{"kind", "unchanged"}, {"revision", syncRevision}});
    if (syncedCommandRevision != revision) syncHeaderDirty = true;
    std::set<String> membershipCandidates;
    if (syncTopology) {
        Array<var> order;
        std::set<String> live;
        int index = 0;
        for (auto* t : te::getAudioTracks(*edit)) {
            const auto id = t->itemID.toString();
            live.insert(id); order.add(id);
            auto& cached = syncTracks[id];
            if (!cached.value.isObject() || cached.index != index) dirtyTracks.insert(id);
            if (!cached.value.isObject()) dirtyClipLists.insert(id);
            cached.source = t; cached.index = index++;
        }
        for (auto it = syncTracks.begin(); it != syncTracks.end();) {
            if (!live.count(it->first)) {
                for (const auto& clipId : it->second.clipOrder) membershipCandidates.insert(clipId.toString());
                dirtyClipLists.insert(it->first); it = syncTracks.erase(it);
            }
            else ++it;
        }
        syncTrackOrder = std::move(order);
        syncTopology = false;
    }
    if (syncPluginsDirty) {
        for (auto plugin : te::getAllPlugins(*edit, true))
            if (observedPlugins.insert(plugin).second) plugin->addSelectableListener(this);
        syncPluginsDirty = false;
    }
    Array<var> removedTracks, removedClips, clipOrders, changedTracks, changedClips;
    std::set<String> relocatedClips;
    std::map<String, std::set<String>> memberships;
    // Membership is revisited only for tracks whose clip list changed.
    for (const auto& id : dirtyClipLists) {
        auto& live = memberships[id];
        Array<var> order;
        auto found = syncTracks.find(id);
        if (found != syncTracks.end()) {
            for (const auto& clipId : found->second.clipOrder) membershipCandidates.insert(clipId.toString());
            for (auto* c : found->second.source->getClips()) {
                const auto clipId = c->itemID.toString();
                live.insert(clipId); order.add(clipId);
                auto& cached = syncClips[clipId];
                if (cached.value.isObject() && cached.trackId != id) relocatedClips.insert(clipId);
                if (!cached.value.isObject() || cached.trackId != id) dirtyClips.insert(clipId);
                cached.source = c; cached.trackId = id;
            }
            if (found->second.clipOrder != order || reset) {
                found->second.clipOrder = order;
                clipOrders.add(object({{"trackId", id}, {"clipIds", order}}));
            }
        } else removedTracks.add(id);
    }
    // Only prior members of changed owners can have disappeared. Moving a clip
    // has already updated its owner above, so it is not reported as a deletion.
    for (const auto& id : membershipCandidates) {
        auto it = syncClips.find(id); if (it == syncClips.end()) continue;
        const auto owner = memberships.find(it->second.trackId);
        if (owner != memberships.end() && !owner->second.count(id)) {
            if (it->second.value.isObject()) {
                const auto end = syncEnds.find(it->second.end); if (end != syncEnds.end()) syncEnds.erase(end);
            }
            removedClips.add(id); syncClips.erase(it);
        }
    }
    for (const auto& id : dirtyTracks) {
        auto found = syncTracks.find(id); if (found == syncTracks.end()) continue;
        if (updateEntity(found->second.value, describeTrack(*found->second.source, found->second.index)))
            changedTracks.add(found->second.value);
    }
    for (const auto& id : dirtyClips) {
        auto found = syncClips.find(id); if (found == syncClips.end()) continue;
        auto& cached = found->second;
        if (cached.value.isObject()) { const auto end = syncEnds.find(cached.end); if (end != syncEnds.end()) syncEnds.erase(end); }
        cached.end = timeBeat(*edit, cached.source->getPosition().getEnd()); syncEnds.insert(cached.end);
        if (updateEntity(cached.value, describeClip(*cached.source, this)) || relocatedClips.count(id))
            changedClips.add(object({{"trackId", cached.trackId}, {"clip", cached.value}}));
    }
    var fields = object({});
    if (syncHeaderDirty || !dirtyClips.empty() || !dirtyClipLists.empty()) {
        auto next = snapshotHeader(syncEnds.empty() ? 0.0 : *syncEnds.rbegin(), true);
        omitTelemetry(next);
        for (const auto& p : next.getDynamicObject()->getProperties())
            if (!equalState(syncHeader[p.name], p.value)) fields.getDynamicObject()->setProperty(p.name, p.value);
        syncHeader = next;
    }
    const bool orderChanged = reset || !equalState(syncLastPatch["_trackOrder"], var(syncTrackOrder));
    if (reset || fields.getDynamicObject()->getProperties().size() || !changedTracks.isEmpty() || !changedClips.isEmpty()
        || !removedTracks.isEmpty() || !removedClips.isEmpty() || !clipOrders.isEmpty() || orderChanged) {
        auto patch = object({{"baseRevision", syncRevision}, {"revision", syncRevision + 1}, {"fields", fields},
            {"tracks", changedTracks}, {"clips", changedClips}, {"removedTrackIds", removedTracks},
            {"removedClipIds", removedClips}, {"clipOrder", clipOrders}});
        if (orderChanged) patch.getDynamicObject()->setProperty("trackOrder", syncTrackOrder);
        patch.getDynamicObject()->setProperty("_trackOrder", syncTrackOrder);
        syncLastPatch = patch; ++syncRevision;
    }
    syncReset = syncHeaderDirty = syncGlobalsDirty = false; syncedCommandRevision = revision;
    dirtyTracks.clear(); dirtyClips.clear(); dirtyClipLists.clear();
    if (baseRevision == syncRevision) return object({{"kind", "unchanged"}, {"revision", syncRevision}});
    if (!reset && baseRevision >= 0 && baseRevision == (int64)syncLastPatch["baseRevision"]) {
        auto patch = var(syncLastPatch.getDynamicObject()->clone().release()); patch.getDynamicObject()->removeProperty("_trackOrder");
        return object({{"kind", "patch"}, {"state", patch}});
    }
    Array<var> tracks;
    for (const auto& id : syncTrackOrder) {
        const auto& t = syncTracks.at(id.toString());
        auto row = var(t.value.getDynamicObject()->clone().release()); Array<var> clips;
        for (const auto& clipId : t.clipOrder) clips.add(syncClips.at(clipId.toString()).value);
        row.getDynamicObject()->setProperty("clips", clips); tracks.add(row);
    }
    auto full = var(syncHeader.getDynamicObject()->clone().release());
    full.getDynamicObject()->setProperty("tracks", tracks);
    full.getDynamicObject()->setProperty("syncRevision", syncRevision);
    return object({{"kind", "full"}, {"state", full}});
}
}
