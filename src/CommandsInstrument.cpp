#include "Commands.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "ParallelRacks.h"
#include "DrumRack.h"
#include <algorithm>

namespace afm {
using namespace juce;

static constexpr auto rackProperty = "AFM_INSTRUMENT_OUTPUTS";

struct OutputBus {
    int index, pin, channels;
    String name;
};

static std::vector<OutputBus> availableBuses(te::Plugin& plugin) {
    if (isDrumMachine(plugin)) {
        std::vector<OutputBus> outputs;
        for (int slot = 0; slot < 32; ++slot) outputs.push_back({slot, slot * 2 + 1, 2, "Pad " + String(slot + 1)});
        return outputs;
    }
    auto* external = dynamic_cast<te::ExternalPlugin*>(&plugin);
    if (!external || !plugin.isSynth() || !isPluginReady(plugin)) return {};
    auto* instance = external->getAudioPluginInstance();
    const auto main = instance->getMainBusNumOutputChannels();
    if (main < 1 || main > 2) return {};
    std::vector<OutputBus> outputs;
    int pin = 1; // Tracktion's rack pin 0 carries MIDI.
    for (int index = 0; index < instance->getBusCount(false); ++index) {
        auto* bus = instance->getBus(false, index);
        const auto channels = bus->getNumberOfChannels();
        if ((channels == 1 || channels == 2) && pin + channels - 1 <= 64) {
            const auto name = bus->getName();
            outputs.push_back({index, pin, channels, name.isNotEmpty() ? name : "Out " + String(index + 1)});
        }
        pin += channels;
    }
    return outputs;
}

te::RackInstance* managedInstrumentRack(te::Plugin& plugin) {
    auto* rack = dynamic_cast<te::RackInstance*>(&plugin);
    return rack && rack->type && (bool)rack->type->state[rackProperty] ? rack : nullptr;
}

static te::RackInstance* outputSlot(te::AudioTrack& track) {
    for (auto* plugin : track.pluginList)
        if (isInstrumentOutputSlot(*plugin)) return managedInstrumentRack(*plugin);
    return nullptr;
}

te::RackInstance* instrumentRackForPlugin(te::Plugin& plugin) {
    if (!plugin.isInRack()) return nullptr;
    auto type = plugin.edit.getRackList().findRackContaining(plugin);
    if (!type || !(bool)type->state[rackProperty]) return nullptr;
    for (auto* track : te::getAudioTracks(plugin.edit))
        for (auto* slot : track->pluginList)
            if (auto* rack = managedInstrumentRack(*slot); rack && rack->type == type && !isInstrumentOutputSlot(*rack))
                return rack;
    return nullptr;
}

te::Plugin* displayedPlugin(te::Plugin& slot) {
    if (auto* rack = managedInstrumentRack(slot)) return rack->type->getPlugins().getFirst();
    return &slot;
}

using Receiver = std::pair<te::AudioTrack*, te::RackInstance*>;

static std::map<int, Receiver> receiversFor(te::RackInstance& primary) {
    std::map<int, Receiver> receivers;
    for (auto* track : te::getAudioTracks(primary.edit))
        if (auto* receiver = outputSlot(*track); receiver && receiver->type == primary.type)
            receivers.emplace((int)receiver->state[instrumentBusProperty], Receiver{track, receiver});
    return receivers;
}

Array<var> instrumentOutputBuses(te::Plugin& plugin, te::Plugin& slot) {
    Array<var> result;
    const auto buses = availableBuses(plugin);
    if (buses.empty()) return result;
    auto* owner = dynamic_cast<te::AudioTrack*>(slot.getOwnerTrack());
    if (!owner) return result;
    auto* rack = managedInstrumentRack(slot);
    auto receivers = rack ? receiversFor(*rack) : std::map<int, Receiver>{};
    for (const auto& bus : buses) {
        auto found = receivers.find(bus.index);
        auto* track = bus.index == 0 ? owner : found != receivers.end() ? found->second.first : nullptr;
        result.add(object({{"index", bus.index}, {"name", bus.name}, {"channels", bus.channels},
            {"trackId", track ? var(track->itemID.toString()) : var()},
            {"enabled", bus.index == 0 || (found != receivers.end() && found->second.second->isEnabled())}}));
    }
    return result;
}

var instrumentOutputSource(te::AudioTrack& track) {
    if (auto* slot = outputSlot(track))
        return object({{"trackId", slot->getSidechainSourceID().toString()}, {"busIndex", (int)slot->state[instrumentBusProperty]},
            {"enabled", slot->isEnabled()}});
    if (auto archive = frozenSource(track); archive.hasProperty(freezeGroupProperty))
        for (const auto& slot : archive)
            if (slot.hasProperty(instrumentBusProperty))
                return object({{"trackId", te::EditItemID::fromVar(slot[te::IDs::sidechainSourceID]).toString()},
                    {"busIndex", (int)slot[instrumentBusProperty]}, {"enabled", true}});
    return {};
}

bool activeInstrumentOutput(te::AudioTrack& track) {
    return (bool)instrumentOutputSource(track)["enabled"];
}

static te::RackInstance* insertRack(te::PluginList& chain, ValueTree state, int index) {
    auto instance = chain.insertPlugin(state, index);
    auto* rack = dynamic_cast<te::RackInstance*>(instance.get());
    require(rack != nullptr, "Could not insert the instrument output connection");
    return rack;
}

void removeInstrumentRack(te::RackInstance& primary) {
    auto type = primary.type;
    for (auto* plugin : type->getPlugins()) plugin->hideWindowForShutdown();
    primary.edit.getRackList().removeRackType(type);
}

void duplicateInstrumentRacks(te::AudioTrack& original, te::AudioTrack& duplicate) {
    for (auto* plugin : duplicate.pluginList.getPlugins()) {
        auto* existing = managedInstrumentRack(*plugin);
        if (!existing) continue;
        if (isInstrumentOutputSlot(*existing)) {
            existing->deleteFromParent();
            continue;
        }
        auto copy = duplicate.edit.getRackList().duplicateRack(*existing->type);
        require(copy != nullptr, "Could not duplicate the instrument instance");
        remapRackMacroSources(original, duplicate, copy->getPlugins());
        remapRackModulatorSources(original, duplicate, copy->getPlugins());
        auto state = te::RackInstance::create(*copy);
        const int index = duplicate.pluginList.indexOf(existing);
        const int inputs = existing->getNumInputChannels();
        const int left = existing->getOutputMapping(0), right = existing->getOutputMapping(1);
        existing->deleteFromParent();
        auto* primary = insertRack(duplicate.pluginList, state, index);
        primary->setNumInputChannels(inputs);
        primary->setOutputMapping(0, left);
        primary->setOutputMapping(1, right);
    }
}

var Session::setInstrumentOutputs(const var& p) {
    te::Plugin::Ptr instrument = plugin(stringField(p, "instanceId"));
    require(!parallelRackForPlugin(*instrument), "Use a track insert to activate additional instrument outputs");
    auto* primary = instrumentRackForPlugin(*instrument);
    auto* owner = dynamic_cast<te::AudioTrack*>((primary ? primary : instrument.get())->getOwnerTrack());
    const auto buses = availableBuses(*instrument);
    require(owner && !isMixerTrack(*owner) && buses.size() > 1, "Choose a ready instrument with additional mono or stereo outputs");
    auto* indices = p["busIndices"].getArray();
    require(indices && indices->size() <= 64, "busIndices must be an array of additional output indices");
    std::set<int> selected;
    for (const auto& item : *indices) {
        require(item.isInt() && (int)item > 0, "Choose an additional instrument output");
        require(std::any_of(buses.begin(), buses.end(), [&](const auto& bus) { return bus.index == (int)item; }),
            "Instrument output is unavailable");
        selected.insert((int)item);
    }
    auto receivers = primary ? receiversFor(*primary) : std::map<int, Receiver>{};
    int toCreate = 0;
    for (int index : selected) if (!receivers.contains(index)) ++toCreate;
    auto tracks = te::getAudioTracks(*edit);
    require(tracks.size() + toCreate <= 512, "Project track limit reached");
    if (!primary && selected.empty())
        return object({{"instanceId", instrument->itemID.toString()}, {"outputBuses", instrumentOutputBuses(*instrument, *instrument)}});
    if (!primary) {
        const auto position = owner->pluginList.indexOf(instrument.get());
        require(position >= 0, "Choose an instrument insert on a track");
        captureNativeParameterState();
        te::Plugin::Array plugins;
        plugins.add(instrument);
        auto rack = te::RackType::createTypeToWrapPlugins(plugins, *edit);
        require(rack && rack->getPlugins().contains(instrument.get()), "Could not share the instrument with its outputs");
        rack->state.setProperty(rackProperty, true, &edit->getUndoManager());
        primary = insertRack(owner->pluginList, te::RackInstance::create(*rack), position);
        primary->setNumInputChannels(jmin(2, rack->getInputNames().size() - 1));
        primary->setOutputMapping(0, buses.front().pin);
        primary->setOutputMapping(1, buses.front().pin + buses.front().channels - 1);
    }
    for (const auto& [index, receiver] : receivers)
        if (receiver.second->isEnabled() != selected.contains(index)) receiver.second->setEnabled(selected.contains(index));

    int insertIndex = tracks.indexOf(owner) + 1;
    for (const auto& bus : buses) {
        if (!selected.contains(bus.index) || receivers.contains(bus.index)) continue;
        auto created = execute("track.add", object({{"name", instrument->getName() + " / " + bus.name},
            {"kind", "audio"}, {"index", insertIndex++}}));
        auto* output = track(created["trackId"].toString());
        output->state.setProperty("AFM_KIND", "instrument_output", &edit->getUndoManager());
        execute("track.gain", object({{"trackId", output->itemID.toString()}, {"db", 0}}));
        auto state = te::RackInstance::create(*primary->type);
        state.setProperty(instrumentBusProperty, bus.index, nullptr);
        auto* receiver = insertRack(output->pluginList, state, 0);
        receiver->setNumInputChannels(0);
        receiver->setOutputMapping(0, bus.pin);
        receiver->setOutputMapping(1, bus.pin + bus.channels - 1);
        // The native dependency keeps the owner's MIDI playing when this output
        // is soloed. The rack carries audio; there is no detector on the receiver.
        receiver->setSidechainSourceID(owner->itemID);
    }
    return object({{"instanceId", instrument->itemID.toString()}, {"outputBuses", instrumentOutputBuses(*instrument, *primary)}});
}
}
