#include "Commands.h"
#include "RackZones.h"
#include <array>
#include <cstdint>

namespace afm {
using namespace juce;
namespace {
const Identifier zoneProperty("AFM_RACK_ZONES");

RackZoneRange parseRange(const var& config, const Identifier& key, int minimum) {
    if (!config.hasProperty(key)) return {minimum, 127};
    const auto& range = config[key];
    const int low = integerField(range, "low", minimum, 127);
    const int high = integerField(range, "high", low, 127);
    const int fadeIn = range.hasProperty("fadeIn") ? integerField(range, "fadeIn", 0, high - low) : 0;
    const int fadeOut = range.hasProperty("fadeOut") ? integerField(range, "fadeOut", 0, high - low) : 0;
    require(fadeIn + fadeOut <= high - low, "Zone fades must fit inside the range");
    return {low, high, fadeIn, fadeOut};
}

std::uint32_t pack(const RackZoneRange& r) noexcept {
    return (std::uint32_t)r.low | ((std::uint32_t)r.high << 7)
        | ((std::uint32_t)r.fadeIn << 14) | ((std::uint32_t)r.fadeOut << 21);
}

RackZoneRange unpack(std::uint32_t word) noexcept {
    return {int(word & 127), int((word >> 7) & 127), int((word >> 14) & 127), int((word >> 21) & 127)};
}

// MIDI 1 notes are matched by source, channel and input pitch. Keep both
// admitted and skipped note-ons so a skipped note-off cannot release a
// different note of the same pitch. There is no audio-thread allocation.
class HeldNotes {
public:
    static constexpr std::uint8_t skipped = 255;
    HeldNotes() { clear(); }

    void clear() noexcept {
        first.fill(end);
        last.fill(end);
        for (std::uint16_t i = 0; i < events.size(); ++i) events[i].next = i + 1;
        events.back().next = end;
        free = 0;
    }

    void clearChannel(int channel) noexcept {
        for (int note = 0; note < 128; ++note) {
            const auto key = index(channel, note);
            while (first[key] != end) {
                const auto current = first[key];
                first[key] = events[current].next;
                release(current);
            }
            last[key] = end;
        }
    }

    bool add(int channel, int note, te::MPESourceID source, std::uint8_t output) noexcept {
        if (free == end) return false;
        const auto key = index(channel, note);
        const auto current = free;
        free = events[current].next;
        events[current] = {source, end, output};
        if (last[key] == end) first[key] = current;
        else events[last[key]].next = current;
        last[key] = current;
        return true;
    }

    std::uint8_t take(int channel, int note, te::MPESourceID source) noexcept {
        const auto key = index(channel, note);
        auto previous = end;
        for (auto current = first[key]; current != end; current = events[current].next) {
            if (events[current].source != source) { previous = current; continue; }
            const auto output = events[current].output;
            if (previous == end) first[key] = events[current].next;
            else events[previous].next = events[current].next;
            if (last[key] == current) last[key] = previous;
            release(current);
            return output;
        }
        return skipped;
    }

    std::uint8_t sounding(int channel, int note, te::MPESourceID source) const noexcept {
        for (auto current = first[index(channel, note)]; current != end; current = events[current].next)
            if (events[current].source == source && events[current].output != skipped) return events[current].output;
        return skipped;
    }

private:
    static constexpr std::uint16_t end = 65535;
    struct Entry { te::MPESourceID source; std::uint16_t next; std::uint8_t output; };
    static int index(int channel, int note) noexcept { return (channel - 1) * 128 + note; }
    void release(std::uint16_t event) noexcept { events[event].next = free; free = event; }
    std::array<Entry, 8192> events{};
    std::array<std::uint16_t, 16 * 128> first{}, last{};
    std::uint16_t free = 0;
};

class RackMidiZone final : public te::Plugin {
public:
    explicit RackMidiZone(te::PluginCreationInfo info) : Plugin(info) {
        position = addParam("selection", "Rack selection", {0.0f, 1.0f});
        cacheSettings();
    }

    ~RackMidiZone() override { notifyListenersOfDeletion(); }

    static constexpr auto xmlTypeName = rackMidiZoneType;
    String getName() const override { return "Instrument branch MIDI zones"; }
    String getPluginType() override { return xmlTypeName; }
    String getSelectableDescription() override { return getName(); }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return false; }
    bool producesAudioWhenNoAudioInput() override { return false; }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }
    int getNumOutputChannelsGivenInputs(int) override { return 0; }
    BusLayout getBusses() const override { return {}; }
    void initialise(const te::PluginInitialisationInfo&) override {}
    void deinitialise() override { reset(); }
    void reset() override { panic.store(true); }
    void midiPanic() override { reset(); }

    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* midi = context.bufferForMidiMessages;
        if (!midi) return;
        if (panic.exchange(false) || midi->isAllNotesOff) notes.clear();
        const auto selected = jlimit(0, 127, roundToInt(position->getCurrentValue() * 127.0f));
        const auto zones = currentSettings();
        int kept = 0;
        for (int i = 0; i < midi->size(); ++i) {
            auto& message = (*midi)[i];
            if (!filter(message, zones, selected)) continue;
            if (kept != i) (*midi)[kept] = std::move(message);
            ++kept;
        }
        while (midi->size() > kept) midi->remove(midi->size() - 1);
    }

private:
    bool filter(te::MidiMessageWithSource& message, const RackZones& zones, int selected) {
        if (message.isArticulationKey) return true;
        const int channel = message.getChannel();
        if (message.isAllNotesOff() || message.isAllSoundOff()) {
            if (channel > 0) notes.clearChannel(channel);
            return true;
        }
        if (message.isNoteOn()) {
            const int pitch = message.getNoteNumber();
            const auto routed = zones.route(pitch, message.getVelocity(), selected);
            const auto output = routed.velocity == 0 ? HeldNotes::skipped : (std::uint8_t)routed.pitch;
            if (!notes.add(channel, pitch, message.mpeSourceID, output) || output == HeldNotes::skipped) return false;
            message.setNoteNumber(routed.pitch);
            message.setVelocity((float)routed.velocity / 127.0f);
        } else if (message.isNoteOff() || message.isAftertouch()) {
            const auto pitch = message.getNoteNumber();
            const auto output = message.isNoteOff() ? notes.take(channel, pitch, message.mpeSourceID)
                : notes.sounding(channel, pitch, message.mpeSourceID);
            if (output == HeldNotes::skipped) return false;
            message.setNoteNumber(output);
        }
        return true;
    }

    void valueTreePropertyChanged(ValueTree& changed, const Identifier& id) override {
        if (changed == state && id == zoneProperty) cacheSettings();
        Plugin::valueTreePropertyChanged(changed, id);
    }

    void cacheSettings() {
        const auto zones = storedRackZones(this);
        // Publish a coherent snapshot to the graph. The reader keeps its
        // previous snapshot if a settings edit overlaps this audio block.
        sequence.fetch_add(1);
        notesWord.store((std::uint64_t)pack(zones.keys) | ((std::uint64_t)pack(zones.velocity) << 28)
            | ((std::uint64_t)(zones.transpose + 48) << 56));
        selectorWord.store(pack(zones.selector));
        sequence.fetch_add(1);
    }

    RackZones currentSettings() noexcept {
        const auto first = sequence.load();
        if ((first & 1u) != 0) return cached;
        const auto word = notesWord.load();
        const auto selector = selectorWord.load();
        if (sequence.load() == first)
            cached = {unpack((std::uint32_t)word), unpack((std::uint32_t)(word >> 28)), unpack(selector), int(word >> 56) - 48};
        return cached;
    }

    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    te::AutomatableParameter::Ptr position;
    HeldNotes notes;
    RackZones cached;
    std::atomic<bool> panic{true};
    std::atomic<std::uint32_t> sequence{0}, selectorWord{0};
    std::atomic<std::uint64_t> notesWord{0};
};
}

float RackZoneRange::gain(int value) const noexcept {
    if (value < low || value > high) return 0.0f;
    const float in = fadeIn == 0 ? 1.0f : jmin(1.0f, float(value - low) / float(fadeIn));
    const float out = fadeOut == 0 ? 1.0f : jmin(1.0f, float(high - value) / float(fadeOut));
    return in * out;
}

RackNote RackZones::route(int pitch, int force, int position) const noexcept {
    const int shifted = pitch + transpose;
    if (!isPositiveAndBelow(shifted, 128)) return {};
    return {shifted, roundToInt(float(force) * keys.gain(pitch) * velocity.gain(force) * selector.gain(position))};
}

RackZones parseRackZones(const var& config) {
    require(config.isObject(), "Zone settings must be an object");
    return {parseRange(config, "keys", 0), parseRange(config, "velocity", 1), parseRange(config, "selector", 0),
        config.hasProperty("transpose") ? integerField(config, "transpose", -48, 48) : 0};
}

var describeRackZones(const RackZones& zones) {
    const auto range = [](const RackZoneRange& r) {
        return object({{"low", r.low}, {"high", r.high}, {"fadeIn", r.fadeIn}, {"fadeOut", r.fadeOut}});
    };
    return object({{"keys", range(zones.keys)}, {"velocity", range(zones.velocity)}, {"selector", range(zones.selector)},
        {"transpose", zones.transpose}});
}

RackZones storedRackZones(const te::Plugin* filter) {
    if (!filter || !filter->state.hasProperty(zoneProperty)) return {};
    try { return parseRackZones(JSON::parse(filter->state[zoneProperty].toString())); }
    catch (const std::exception&) { return {}; }
}

void setRackZones(te::Plugin& filter, const RackZones& zones) {
    filter.state.setProperty(zoneProperty, JSON::toString(describeRackZones(zones), true), &filter.edit.getUndoManager());
}

void registerRackMidiZone(te::Engine& engine) { engine.getPluginManager().createBuiltInType<RackMidiZone>(); }
}
