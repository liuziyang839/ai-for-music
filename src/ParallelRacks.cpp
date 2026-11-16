#include "Commands.h"
#include "ParallelRacks.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "DrumRack.h"
#include <algorithm>

namespace afm {
using namespace juce;
namespace {
const Identifier kindProperty("AFM_PARALLEL_KIND"), branchKey("AFM_BRANCH_KEY"), branchName("AFM_BRANCH_NAME");
const Identifier branchMute("AFM_BRANCH_MUTE"), branchSolo("AFM_BRANCH_SOLO"), branchRole("AFM_BRANCH_ROLE");
const Identifier branchOrder("AFM_BRANCH_ORDER");
const Identifier selectorMarker("AFM_RACK_SELECTOR");
constexpr int maxBranches = 8, maxBranchDevices = 16, maxRackDevices = 32;

String rackName(const var& p, const String& fallback = {}) {
    const auto name = p.hasProperty("name") ? stringField(p, "name").trim() : fallback;
    require(name.isNotEmpty() && name.length() <= 80 && !name.containsAnyOf("\r\n\t"), "Use a single-line name of 1 to 80 characters");
    return name;
}

struct Ports { int inputs, outputs; };
Ports mainPorts(te::Plugin& device) {
    if (auto* external = dynamic_cast<te::ExternalPlugin*>(&device)) {
        if (auto* instance = external->getAudioPluginInstance())
            return {instance->getMainBusNumInputChannels(), instance->getMainBusNumOutputChannels()};
    }
    StringArray inputs, outputs;
    device.getChannelNames(&inputs, &outputs);
    return {inputs.size(), outputs.size()};
}

void setMix(te::VolumeAndPanPlugin& mix, float db, float pan) {
    auto* undo = &mix.edit.getUndoManager();
    mix.setVolumeDb(db);
    mix.setPan(pan);
    mix.state.setProperty("AFM_STATIC_VOLUME", mix.volParam->getCurrentExplicitValue(), undo);
    mix.state.setProperty("AFM_STATIC_PAN", mix.panParam->getCurrentExplicitValue(), undo);
}

void refreshGates(te::RackInstance& rack) {
    const auto branches = parallelBranches(rack);
    const bool solo = std::any_of(branches.begin(), branches.end(), [](const auto& b) { return b.solo(); });
    for (const auto& branch : branches) {
        const bool audible = solo ? branch.solo() : !branch.muted();
        const float value = audible ? te::decibelsToVolumeFaderPosition(0.0f) : 0.0f;
        if (branch.gate && branch.gate->volParam->getCurrentExplicitValue() != value) branch.gate->setSliderPos(value);
    }
}

te::RackInstance& insertInstance(te::PluginList& list, int slot, ValueTree state) {
    auto instance = list.insertPlugin(state, slot);
    auto* rack = dynamic_cast<te::RackInstance*>(instance.get());
    require(rack && rack->type, "Could not insert the parallel rack");
    return *rack;
}

ParallelBranch branchContaining(te::RackInstance& rack, te::Plugin& device) {
    for (const auto& branch : parallelBranches(rack))
        if (branch.devices.contains(&device)) return branch;
    return {};
}

void requireStopped(te::Edit& edit) {
    require(!edit.getTransport().isPlaying() && !edit.getTransport().isRecording(), "Stop playback before changing parallel routing");
}

te::MacroParameter& addRackSelector(te::RackInstance& rack) {
    auto& list = rack.type->getMacroParameterListForWriting();
    list.remapOnTempoChange = true;
    auto* selector = list.createMacroParameter();
    require(selector != nullptr, "Could not create the rack selector");
    auto* undo = &rack.edit.getUndoManager();
    selector->state.setProperty(selectorMarker, true, undo);
    // Keep the stored knob position separate from its effective automation.
    selector->state.setProperty("AFM_TRACK_MACRO", true, undo);
    selector->macroName = String::fromUTF8("链选择");
    selector->defaultValue = 0.0f;
    selector->value = 0.0f;
    selector->updateFromAttachedValue();
    return *selector;
}

te::Plugin* addZoneFilter(te::RackInstance& rack, te::MacroParameter& selector, const var& key) {
    auto device = rack.edit.getPluginCache().createNewPlugin(rackMidiZoneType, {});
    require(device != nullptr, "Could not create the branch MIDI filter");
    device->state.setProperty(branchRole, "zones", nullptr);
    device->state.setProperty(branchKey, key, nullptr);
    require(rack.type->addPlugin(device, { .12f, .5f }, false), "Could not attach the branch MIDI filter");
    auto parameter = device->getAutomatableParameterByID("selection");
    require(parameter && parameter->addModifier(selector, 1.0f, 0.0f, 0.0f, true), "Could not connect the rack selector");
    return device.get();
}

te::MacroParameter& ensureRackZones(te::RackInstance& rack) {
    if (auto* selector = rackSelector(rack)) return *selector;
    // Older parallel-rack projects retain transparent routing until the first
    // explicit zone edit or selector change.
    requireStopped(rack.edit);
    auto& selector = addRackSelector(rack);
    for (const auto& branch : parallelBranches(rack)) addZoneFilter(rack, selector, branch.mix->state[branchKey]);
    rebuildParallelRack(rack);
    return selector;
}
}

String ParallelBranch::id() const { return mix->itemID.toString(); }
String ParallelBranch::name() const { return mix->state[branchName].toString(); }
bool ParallelBranch::muted() const { return (bool)mix->state[branchMute]; }
bool ParallelBranch::solo() const { return (bool)mix->state[branchSolo]; }

te::RackInstance* parallelRack(te::Plugin& plugin) {
    auto* rack = dynamic_cast<te::RackInstance*>(&plugin);
    return rack && rack->type && rack->type->state.hasProperty(kindProperty) ? rack : nullptr;
}

String parallelRackKind(const te::RackInstance& rack) { return rack.type->state[kindProperty].toString(); }

te::MacroParameter* rackSelector(te::RackInstance& rack) {
    for (auto selector : rack.type->getMacroParameters())
        if ((bool)selector->state[selectorMarker]) return selector;
    return nullptr;
}

String rackSelectorTarget(const te::RackInstance& rack) { return "rack:" + rack.itemID.toString() + ":selector"; }

te::RackInstance* parallelRackForPlugin(te::Plugin& device) {
    if (!isParallelRackMember(device)) return nullptr;
    auto rack = device.edit.getRackList().findRackContaining(device);
    return rack && rack->state.hasProperty(kindProperty) ? te::getRackInstancesInEditForType(*rack).getFirst() : nullptr;
}

bool isParallelRackMember(const te::Plugin& device) {
    return device.isInRack() && device.state.hasProperty(branchKey);
}

te::AudioTrack* deviceOwnerTrack(te::Plugin& device) {
    if (auto* rack = parallelRackForPlugin(device)) return dynamic_cast<te::AudioTrack*>(rack->getOwnerTrack());
    if (auto* rack = instrumentRackForPlugin(device)) return dynamic_cast<te::AudioTrack*>(rack->getOwnerTrack());
    return dynamic_cast<te::AudioTrack*>(device.getOwnerTrack());
}

bool isInstrumentSlot(te::Plugin& slot) {
    if (auto* rack = parallelRack(slot)) return parallelRackKind(*rack) == "instrument";
    if (auto* device = displayedPlugin(slot)) return device->isSynth();
    return false;
}

std::vector<ParallelBranch> parallelBranches(te::RackInstance& rack) {
    std::vector<ParallelBranch> result;
    std::map<String, size_t> indices;
    const auto devices = rack.type->getPlugins();
    for (auto* device : devices) if (device->state[branchRole].toString() == "mix") {
        if (auto* mix = dynamic_cast<te::VolumeAndPanPlugin*>(device)) {
            indices.emplace(device->state[branchKey].toString(), result.size());
            result.push_back({mix});
        }
    }
    for (auto* device : devices) {
        const auto row = indices.find(device->state[branchKey].toString());
        if (row == indices.end()) continue;
        auto& branch = result[row->second];
        const auto role = device->state[branchRole].toString();
        if (role == "gate") branch.gate = dynamic_cast<te::VolumeAndPanPlugin*>(device);
        else if (role == "zones") branch.filter = device;
        else if (role.isEmpty()) branch.devices.add(device);
    }
    for (auto& branch : result)
        std::stable_sort(branch.devices.begin(), branch.devices.end(), [](auto* a, auto* b) {
            return (int)a->state[branchOrder] < (int)b->state[branchOrder];
        });
    return result;
}

juce::Array<te::Plugin*> soundDevices(te::AudioTrack& track) {
    Array<te::Plugin*> result;
    for (auto* slot : userPlugins(track.pluginList)) {
        if (auto* rack = parallelRack(*slot)) {
            for (const auto& branch : parallelBranches(*rack)) result.addArray(branch.devices);
        } else if (auto* device = displayedPlugin(*slot)) result.add(device);
    }
    return result;
}

ParallelBranch findParallelBranch(te::RackInstance& rack, const String& branchId) {
    for (auto branch : parallelBranches(rack)) if (branch.id() == branchId) return branch;
    throw std::runtime_error("Parallel branch not found");
}

te::RackInstance& insertParallelRack(te::PluginList& list, int slot, const String& kind, const String& name) {
    require(list.canInsertPlugin(), "The channel's plugin and send slots are full");
    auto type = list.getEdit().getRackList().addNewRack();
    require(type != nullptr, "Could not create the parallel routing graph");
    type->state.setProperty(kindProperty, kind, type->getUndoManager());
    type->rackName = name;
    auto& rack = insertInstance(list, slot, te::RackInstance::create(*type));
    rack.setNumInputChannels(kind == "effect" ? 2 : 0);
    rack.setNumOutputChannels(2);
    if (kind == "instrument") addRackSelector(rack);
    return rack;
}

ParallelBranch addParallelBranch(te::RackInstance& rack, const String& name, float db, float pan, bool muted, bool solo) {
    require(parallelBranches(rack).size() < maxBranches, "This rack already has 8 branches");
    const auto key = Uuid().toString();
    auto add = [&](const char* role) {
        auto device = rack.edit.getPluginCache().createNewPlugin(te::VolumeAndPanPlugin::xmlTypeName, {});
        auto* volume = dynamic_cast<te::VolumeAndPanPlugin*>(device.get());
        require(volume != nullptr, "Could not create a branch mixer");
        volume->state.setProperty(branchRole, role, nullptr);
        volume->state.setProperty(branchKey, key, nullptr);
        volume->setPanLaw(te::PanLawLinear);
        require(rack.type->addPlugin(device, { .8f, .5f }, false), "Could not add the branch mixer");
        return volume;
    };
    auto* mix = add("mix");
    auto* gate = add("gate");
    auto* undo = &rack.edit.getUndoManager();
    mix->state.setProperty(branchName, name, undo);
    mix->state.setProperty(branchMute, muted, undo);
    mix->state.setProperty(branchSolo, solo, undo);
    setMix(*mix, db, pan);
    auto* selector = rackSelector(rack);
    auto* filter = selector ? addZoneFilter(rack, *selector, key) : nullptr;
    return {mix, gate, {}, filter};
}

void validateParallelDevices(const String& kind, const juce::Array<te::Plugin*>& devices) {
    require(devices.size() <= maxBranchDevices, "A branch holds up to 16 devices");
    for (int i = 0; i < devices.size(); ++i) {
        auto& device = *devices[i];
        require(isUserPlugin(&device) && !dynamic_cast<te::RackInstance*>(&device) && !isDrumRack(device)
            && te::RackType::isPluginAllowed(&device), "Choose a plugin that can run in a parallel branch");
        require(isPluginReady(device), "Wait for the plugin to finish loading");
        require(!device.getSidechainSourceID().isValid(), "Disconnect the external sidechain before moving this device");
        const auto ports = mainPorts(device);
        if (device.isSynth()) {
            require(kind == "instrument" && i == 0, "An instrument branch has one instrument before its effects");
            require(ports.outputs == 1 || ports.outputs == 2, "Choose an instrument with a mono or stereo main output");
        } else require(ports.inputs == 2 && ports.outputs == 2, "Parallel effects need a stereo main input and output");
    }
}

void setParallelDevices(te::RackInstance& rack, const ParallelBranch& branch, const juce::Array<te::Plugin*>& devices) {
    auto* undo = &rack.edit.getUndoManager();
    for (int i = 0; i < devices.size(); ++i) {
        auto* device = devices[i];
        if (!rack.type->getPlugins().contains(device))
            require(rack.type->addPlugin(device, { .4f, .5f }, false), "Could not move the plugin into the rack");
        device->state.setProperty(branchKey, branch.mix->state[branchKey], undo);
        device->state.setProperty(branchOrder, i, undo);
    }
}

void rebuildParallelRack(te::RackInstance& rack) {
    auto& type = *rack.type;
    auto* undo = &rack.edit.getUndoManager();
    for (int i = type.state.getNumChildren(); --i >= 0;)
        if (auto child = type.state.getChild(i); child.hasType(te::IDs::CONNECTION)) type.state.removeChild(child, undo);
    auto wire = [&](te::EditItemID source, int from, te::EditItemID target, int to) {
        require(type.addConnection(source, from, target, to), "Could not connect the parallel routing graph");
    };
    const bool effect = parallelRackKind(rack) == "effect";
    // Pass the original MIDI onwards once. Branch audio is summed independently.
    wire({}, 0, {}, 0);
    for (const auto& branch : parallelBranches(rack)) {
        require(branch.gate != nullptr, "Parallel branch mixer is missing");
        te::EditItemID source;
        int outputs = effect ? 2 : 0;
        if (branch.filter) {
            wire({}, 0, branch.filter->itemID, 0);
            source = branch.filter->itemID;
        }
        auto audio = [&](te::EditItemID target) {
            if (outputs > 0) {
                wire(source, 1, target, 1);
                wire(source, outputs, target, 2);
            }
        };
        for (auto* device : branch.devices) {
            wire(source, 0, device->itemID, 0);
            if (!device->isSynth()) audio(device->itemID);
            source = device->itemID;
            outputs = device->isSynth() ? mainPorts(*device).outputs : 2;
        }
        if (outputs == 0) continue;
        audio(branch.mix->itemID);
        for (int channel = 1; channel <= 2; ++channel) {
            wire(branch.mix->itemID, channel, branch.gate->itemID, channel);
            wire(branch.gate->itemID, channel, {}, channel);
        }
    }
    refreshGates(rack);
}

void removeParallelRack(te::RackInstance& rack) {
    const auto type = rack.type;
    for (auto* device : type->getPlugins()) device->hideWindowForShutdown();
    rack.edit.getRackList().removeRackType(type);
}

void removeTrackParallelRacks(te::AudioTrack& track) {
    for (auto* slot : userPlugins(track.pluginList))
        if (auto* rack = parallelRack(*slot)) {
            requireStopped(track.edit);
            removeParallelRack(*rack);
        }
    for (const auto& child : frozenSource(track)) if (child.hasType(te::IDs::PLUGIN)) {
        auto type = track.edit.getRackList().getRackTypeForID(te::EditItemID::fromProperty(child, te::IDs::rackType));
        if (type && type->state.hasProperty(kindProperty)) track.edit.getRackList().removeRackType(type);
    }
}

void duplicateParallelRacks(te::AudioTrack& original, te::AudioTrack& duplicate) {
    const auto archived = frozenSource(original);
    require(!archived.isValid() || std::none_of(archived.begin(), archived.end(),
        [](const auto& child) { return child.hasType(te::IDs::PLUGIN) && child[te::IDs::type].toString() == te::RackInstance::xmlTypeName; }),
        "Unfreeze this rack before duplicating its track");
    for (auto* slot : duplicate.pluginList.getPlugins()) if (auto* rack = parallelRack(*slot)) {
        auto state = rack->state.createCopy();
        auto type = duplicate.edit.getRackList().duplicateRack(*rack->type);
        require(type != nullptr, "Could not duplicate the parallel rack");
        remapRackMacroSources(original, duplicate, type->getPlugins());
        remapRackModulatorSources(original, duplicate, type->getPlugins());
        state.removeProperty(te::IDs::id, nullptr);
        state.setProperty(te::IDs::rackType, type->itemID.toString(), nullptr);
        const int position = duplicate.pluginList.indexOf(rack);
        rack->deleteFromParent();
        insertInstance(duplicate.pluginList, position, state);
    }
}

void removeParallelDevice(te::RackInstance& rack, te::Plugin& device) {
    requireStopped(rack.edit);
    require(branchContaining(rack, device).mix != nullptr, "Choose a device in the parallel rack");
    device.deleteFromParent();
    rebuildParallelRack(rack);
}

void moveParallelDevice(te::RackInstance& rack, te::Plugin& device, const String& branchId, int index) {
    requireStopped(rack.edit);
    auto branch = findParallelBranch(rack, branchId);
    auto previous = branchContaining(rack, device);
    require(previous.mix || !device.state.getParent().isValid() || (device.getOwnerList() && device.getOwnerList() == rack.getOwnerList()),
        "Choose a device on this track or in this rack");
    auto ordered = branch.devices;
    ordered.removeFirstMatchingValue(&device);
    require(index >= 0 && index <= ordered.size(), "Invalid branch device position");
    ordered.insert(index, &device);
    validateParallelDevices(parallelRackKind(rack), ordered);
    if (!previous.mix) {
        int count = 1;
        for (const auto& entry : parallelBranches(rack)) count += entry.devices.size();
        require(count <= maxRackDevices, "This rack already has 32 devices");
    }
    if (previous.mix && previous.mix != branch.mix) {
        previous.devices.removeFirstMatchingValue(&device);
        setParallelDevices(rack, previous, previous.devices);
    }
    setParallelDevices(rack, branch, ordered);
    rebuildParallelRack(rack);
}

var Session::executeParallelRacks(const String& method, const var& p) {
    if (method == "rack.create") {
        requireStopped(*edit);
        const auto id = stringField(p, "trackId");
        auto* owner = track(id);
        require(!isFrozenTrack(*owner) && !isFreezing(*owner), "Unfreeze the track before changing parallel racks");
        auto& list = owner->pluginList;
        const auto kind = stringField(p, "kind");
        require(kind == "effect" || (kind == "instrument" && !isMixerTrack(*owner)), "Choose an audio effect rack or a track for layered instruments");
        const auto name = rackName(p, kind == "instrument" ? String::fromUTF8("音源分层") : String::fromUTF8("并联效果"));
        const auto slots = userPlugins(list);
        Array<te::Plugin*> wrapped;
        int index = p.hasProperty("index") ? integerField(p, "index", 0, slots.size()) : kind == "instrument" ? 0 : slots.size();
        if (p.hasProperty("instanceIds")) {
            auto* ids = p["instanceIds"].getArray();
            require(ids && !ids->isEmpty() && ids->size() <= maxBranchDevices, "Choose up to 16 adjacent devices to group");
            for (const auto& entry : *ids) {
                require(entry.isString(), "Invalid device ID");
                auto* device = plugin(entry.toString());
                const int position = slots.indexOf(device);
                require(position >= 0, "Choose devices in the track's main chain");
                if (wrapped.isEmpty()) index = position;
                require(position == index + wrapped.size(), "Choose adjacent devices in their chain order");
                wrapped.add(device);
            }
        }
        if (kind == "instrument")
            for (auto* slot : slots) require(!isInstrumentSlot(*slot) || wrapped.contains(slot), "Group the current instrument into the rack first");
        validateParallelDevices(kind, wrapped);
        if (kind == "instrument" && !wrapped.isEmpty()) require(wrapped[0]->isSynth(), "Select the instrument before its effects");
        const auto position = pluginInsertIndex(list, index);
        te::Plugin::Array held;
        for (auto* device : wrapped) held.add(device);
        captureNativeParameterState(true);
        // Leave room for a rack when grouping a fully populated track.
        for (auto* device : held) device->removeFromParent();
        auto& rack = insertParallelRack(list, position, kind, name);
        auto branch = addParallelBranch(rack, kind == "instrument" ? String::fromUTF8("音源 1")
            : wrapped.isEmpty() ? String::fromUTF8("干声") : String::fromUTF8("处理 1"), 0, 0, false, false);
        setParallelDevices(rack, branch, wrapped);
        rebuildParallelRack(rack);
        for (auto* device : held) queueNativeParameterRestore(*device);
        return object({{"rackId", rack.itemID.toString()}, {"branchId", branch.id()}});
    }

    auto* rack = parallelRack(*plugin(stringField(p, "rackId")));
    require(rack != nullptr, "Parallel rack not found");
    auto* owner = dynamic_cast<te::AudioTrack*>(rack->getOwnerTrack());
    require(!p.hasProperty("trackId") || (owner && owner->itemID.toString() == stringField(p, "trackId")), "Parallel rack is not on this track");
    if (method == "rack.preview_note") {
        require(parallelRackKind(*rack) == "instrument", "Choose an instrument rack");
        const int pitch = integerField(p, "pitch", 0, 127);
        const int velocity = integerField(p, "velocity", 1, 127);
        const auto* selector = rackSelector(*rack);
        const int position = p.hasProperty("position") ? integerField(p, "position", 0, 127)
            : selector ? roundToInt(selector->getCurrentValue() * 127.0f) : 0;
        const auto branches = parallelBranches(*rack);
        const bool solo = std::any_of(branches.begin(), branches.end(), [](const auto& branch) { return branch.solo(); });
        Array<var> routes;
        for (const auto& branch : branches) {
            const auto note = storedRackZones(branch.filter).route(pitch, velocity, position);
            routes.add(object({{"branchId", branch.id()}, {"name", branch.name()}, {"accepted", note.velocity > 0},
                {"pitch", note.velocity > 0 ? var(note.pitch) : var()}, {"velocity", note.velocity},
                {"audible", rack->isEnabled() && (solo ? branch.solo() : !branch.muted()) && note.velocity > 0
                    && !branch.devices.isEmpty() && branch.devices[0]->isSynth() && branch.devices[0]->isEnabled()}}));
        }
        return object({{"rackId", rack->itemID.toString()}, {"position", position}, {"routes", routes}, {"revision", revision}});
    }
    require(!owner || (!isFrozenTrack(*owner) && !isFreezing(*owner)), "Unfreeze the track before changing parallel racks");
    require(!edit->getTransport().isRecording(), "Stop recording before changing parallel racks");
    if (method == "rack.zones_set") {
        require(parallelRackKind(*rack) == "instrument", "Choose an instrument rack");
        auto* rows = p["zones"].getArray();
        require(rows && !rows->isEmpty() && rows->size() <= maxBranches, "Choose one to eight branch zones");
        std::map<String, RackZones> settings;
        for (const auto& row : *rows) {
            const auto id = findParallelBranch(*rack, stringField(row, "branchId")).id();
            require(settings.emplace(id, parseRackZones(row["zone"])).second, "A branch can appear only once");
        }
        ensureRackZones(*rack);
        for (const auto& branch : parallelBranches(*rack))
            if (auto entry = settings.find(branch.id()); entry != settings.end()) {
                require(branch.filter != nullptr, "The branch MIDI filter is missing");
                setRackZones(*branch.filter, entry->second);
            }
        return true;
    }
    if (method == "rack.selector_set") {
        require(parallelRackKind(*rack) == "instrument", "Choose an instrument rack");
        const int position = integerField(p, "position", 0, 127);
        auto& selector = ensureRackZones(*rack);
        require(!selector.hasAutomationPoints(), "Edit the rack selector automation to change its position");
        beginParameterEdit(*edit);
        selector.value = (float)position / 127.0f;
        selector.updateFromAttachedValue();
        return true;
    }
    if (method == "rack.remove") {
        requireStopped(*edit);
        removeParallelRack(*rack);
        return true;
    }
    if (method == "rack.rename") {
        rack->type->rackName = rackName(p);
        return true;
    }
    if (method == "rack.branch_add") {
        requireStopped(*edit);
        const bool effect = parallelRackKind(*rack) == "effect";
        auto branch = addParallelBranch(*rack, rackName(p, String::fromUTF8(effect ? "支路 " : "音源 ") + String((int)parallelBranches(*rack).size() + 1)),
            0, 0, p.hasProperty("muted") ? boolField(p, "muted") : effect, false);
        rebuildParallelRack(*rack);
        return object({{"branchId", branch.id()}});
    }
    auto branch = findParallelBranch(*rack, stringField(p, "branchId"));
    if (method == "rack.branch_set") {
        const auto name = rackName(p, branch.name());
        const auto db = p.hasProperty("gainDb") ? (float)numberField(p, "gainDb", -100, 6) : staticGain(branch.mix);
        const auto pan = p.hasProperty("pan") ? (float)numberField(p, "pan", -1, 1) : staticPan(branch.mix);
        const bool muted = p.hasProperty("muted") ? boolField(p, "muted") : branch.muted();
        const bool solo = p.hasProperty("solo") ? boolField(p, "solo") : branch.solo();
        require(!p.hasProperty("gainDb") || !branch.mix->volParam->hasAutomationPoints(), "Edit the branch gain automation to change its level");
        require(!p.hasProperty("pan") || !branch.mix->panParam->hasAutomationPoints(), "Edit the branch pan automation to change its balance");
        beginParameterEdit(*edit, {}, p.hasProperty("muted") || p.hasProperty("solo") ? nullptr : branch.mix);
        auto* undo = &edit->getUndoManager();
        branch.mix->state.setProperty(branchName, name, undo);
        branch.mix->state.setProperty(branchMute, muted, undo);
        branch.mix->state.setProperty(branchSolo, solo, undo);
        if (p.hasProperty("gainDb")) {
            branch.mix->setVolumeDb(db);
            branch.mix->state.setProperty("AFM_STATIC_VOLUME", branch.mix->volParam->getCurrentExplicitValue(), undo);
        }
        if (p.hasProperty("pan")) {
            branch.mix->setPan(pan);
            branch.mix->state.setProperty("AFM_STATIC_PAN", branch.mix->panParam->getCurrentExplicitValue(), undo);
        }
        refreshGates(*rack);
        return true;
    }
    requireStopped(*edit);
    if (method == "rack.branch_remove") {
        require(parallelBranches(*rack).size() > 1, "Keep one branch or remove the whole rack");
        for (auto* device : branch.devices) device->deleteFromParent();
        branch.mix->deleteFromParent();
        if (branch.gate) branch.gate->deleteFromParent();
        if (branch.filter) branch.filter->deleteFromParent();
        rebuildParallelRack(*rack);
        return true;
    }
    require(method == "rack.device_move", "Unknown parallel rack command");
    auto* device = plugin(stringField(p, "instanceId"));
    const int count = branch.devices.size() - int(branch.devices.contains(device));
    const int index = p.hasProperty("index") ? integerField(p, "index", 0, count) : device->isSynth() ? 0 : count;
    const bool fromTrack = !device->isInRack();
    if (fromTrack) captureNativeParameterState(true);
    moveParallelDevice(*rack, *device, branch.id(), index);
    if (fromTrack) queueNativeParameterRestore(*device);
    return true;
}
}
