#include "PitchTune.h"
#include "PitchTuneDSP.h"
#include "BuiltinContinuity.h"
#include "Harmony.h"

namespace afm {
namespace {
using namespace juce;
using namespace pitchTune;
const Identifier midiSourceProperty("AFM_PITCH_TUNE_MIDI_SOURCE");

template<class Value>
struct Change {
    double seconds;
    Value value;
};

template<class Value>
Value atTime(const std::vector<Change<Value>>& changes, double seconds, double& next) noexcept {
    const auto after = std::upper_bound(changes.begin(), changes.end(), seconds,
        [](double time, const auto& change) { return time < change.seconds; });
    if (after != changes.end()) next = std::min(next, after->seconds);
    return after == changes.begin() ? Value{} : std::prev(after)->value;
}

struct Timeline {
    std::vector<Change<uint16_t>> keys, chords;
    std::vector<Change<std::bitset<128>>> midi;
};

// Each side owns a private buffer. The atomic exchange transfers the middle
// buffer and its dirty bit together. Vector lifetimes and allocations stay on
// the writer side even if the audio callback runs during publication.
class TimelineExchange {
public:
    void publish(Timeline value) {
        slots[size_t(front)] = std::move(value);
        front = middle.exchange(front | dirty) & indexMask;
    }

    const Timeline& consume() noexcept {
        if (middle.load() & dirty) back = middle.exchange(back) & indexMask;
        return slots[size_t(back)];
    }

private:
    static constexpr int dirty = 4, indexMask = 3;
    static_assert(std::atomic<int>::is_always_lock_free);
    std::array<Timeline, 3> slots;
    std::atomic<int> middle{1};
    int front = 0, back = 2;
};

Timeline makeTimeline(te::Edit& edit, te::EditItemID source) {
    Timeline result;
    const auto harmony = readHarmony(edit);
    const auto seconds = [&](double beat) { return beatTime(edit, beat).inSeconds(); };
    for (const auto& key : harmony.keys)
        result.keys.push_back({seconds(key.beat), scaleMask(key.root, scaleIndex(key.scale.toRawUTF8()))});
    for (const auto& chord : harmony.chords) {
        uint16_t mask = 0;
        for (const int note : harmonyTones(chord)) mask |= uint16_t(1 << note);
        result.chords.push_back({seconds(chord.start), mask});
        result.chords.push_back({seconds(chord.end), 0});
    }
    auto* track = source.isValid() ? te::findAudioTrackForID(edit, source) : nullptr;
    if (!track || isMixerTrack(*track)) return result;
    struct Edge { double at; int pitch, delta; };
    std::vector<Edge> events;
    for (auto* item : track->getClips()) {
        auto* clip = dynamic_cast<te::MidiClip*>(item);
        if (!clip || clip->isMuted()) continue;
        const auto clipRange = clip->getPosition();
        for (const auto* note : clip->getSequenceLooped().getNotes()) {
            if (note->isMute()) continue;
            const auto first = std::max(clipRange.getStart(), note->getEditStartTime(*clip));
            const auto end = std::min(clipRange.getEnd(), note->getEditEndTime(*clip));
            if (end <= first) continue;
            const auto pitch = note->getNoteNumber();
            events.push_back({first.inSeconds(), pitch, 1});
            events.push_back({end.inSeconds(), pitch, -1});
        }
    }
    std::sort(events.begin(), events.end(), [](const Edge& a, const Edge& b) { return a.at < b.at; });
    std::array<int, 128> counts{};
    std::bitset<128> held;
    for (size_t i = 0; i < events.size();) {
        const auto time = events[i].at;
        const auto before = held;
        do {
            const auto& event = events[i++];
            counts[size_t(event.pitch)] += event.delta;
            held.set(size_t(event.pitch), counts[size_t(event.pitch)] > 0);
        } while (i < events.size() && events[i].at == time);
        if (held != before) result.midi.push_back({time, held});
    }
    return result;
}

Array<var> noteArray(uint16_t mask) {
    Array<var> result;
    for (int i = 0; i < 12; ++i) if (mask & (1 << i)) result.add(i);
    return result;
}

var nullableMidi(float pitch) { return pitch < 0 ? var{} : var(double(pitch)); }

var describePoint(const Point& point) {
    return object({{"sequence", (int64)point.sequence}, {"seconds", point.seconds},
        {"inputMidi", nullableMidi(point.inputMidi)}, {"confidence", point.confidence},
        {"targetMidi", nullableMidi(point.targetMidi)}, {"correctionCents", point.correctionCents},
        {"activeNotes", noteArray(point.notes)}});
}

class PitchTunePlugin final : public te::Plugin, private Timer {
public:
    static inline constexpr auto xmlTypeName = pitchTuneType;

    explicit PitchTunePlugin(te::PluginCreationInfo info) : Plugin(info) {
        parameters.reserve(parameterCount);
        for (const auto& spec : specs()) {
            const auto options = StringArray::fromTokens(spec.choices, "|", "");
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [options, spec](float value) {
                    if (!options.isEmpty()) return options[jlimit(0, options.size() - 1, roundToInt(value))];
                    return String(value, spec.step >= 1 ? 0 : 2) + (String(spec.unit).isEmpty() ? "" : " " + String(spec.unit));
                });
        }
        edit.state.addListener(&timelineListener);
        startTimerHz(30);
    }

    ~PitchTunePlugin() override {
        stopTimer();
        edit.state.removeListener(&timelineListener);
        notifyListenersOfDeletion();
        parameters.clear();
    }

    String getName() const override { return String::fromUTF8("音高修正"); }
    String getPluginType() override { return pitchTuneType; }
    String getVendor() override { return "AI for Music"; }
    String getSelectableDescription() override { return getName(); }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return false; }
    bool canBeAddedToClip() override { return false; }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }

    double getLatencySeconds() override {
        const auto rate = preparedRate.load(std::memory_order_relaxed);
        return latencySamples(rate, quality()) / rate;
    }

    void initialise(const te::PluginInitialisationInfo& info) override {
        dsp.prepare(info.sampleRate);
        preparedRate.store(info.sampleRate, std::memory_order_relaxed);
        lastQuality = quality();
        refreshTimeline();
        prepared = true;
    }

    void deinitialise() override { prepared = false; }
    void reset() override { resetPending.store(true, std::memory_order_relaxed); }

    void restorePluginStateFromValueTree(const ValueTree& from) override {
        for (auto& parameter : parameters) parameter.setFromValueTree(from);
        if (from.hasProperty(midiSourceProperty)) state.setProperty(midiSourceProperty, from[midiSourceProperty], nullptr);
        else state.removeProperty(midiSourceProperty, nullptr);
        timelineDirty.store(true, std::memory_order_relaxed);
    }

    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* audio = context.destBuffer;
        if (!audio || audio->getNumChannels() == 0) return;
        const auto rate = preparedRate.load(std::memory_order_relaxed);
        const auto start = context.editTime.getStart().inSeconds();
        const bool moving = context.isPlaying || context.isRendering || context.isScrubbing;
        if (resetPending.exchange(false, std::memory_order_relaxed)
            || (moving && (!wasMoving || std::abs(start - expected) > 1.5 / rate))) dsp.reset(std::llround(start * rate));
        wasMoving = moving;
        expected = start + context.bufferNumSamples / rate;
        Values configuration{};
        for (size_t i = 0; i < configuration.size(); ++i) configuration[i] = parameters[i].getCurrentValue();
        const auto& map = timeline.consume();
        auto* left = audio->getWritePointer(0, context.bufferStartSample);
        auto* right = audio->getNumChannels() > 1 ? audio->getWritePointer(1, context.bufferStartSample) : nullptr;
        const bool enabled = isEnabled();
        for (int offset = 0; offset < context.bufferNumSamples;) {
            const auto at = start + (moving ? offset / rate : 0);
            double next = std::numeric_limits<double>::infinity();
            Targets targets;
            const int source = roundToInt(configuration[scaleSource]);
            if (source == 1 || source == 2) targets.key = atTime(map.keys, at + .1 / rate, next);
            if (source == 2) targets.chord = atTime(map.chords, at + .1 / rate, next);
            if (source == 3) targets.midi = atTime(map.midi, at + .1 / rate, next);
            auto frames = context.bufferNumSamples - offset;
            if (moving && next < at + frames / rate) frames = std::max(1, (int)std::ceil((next - at) * rate - .1));
            dsp.process(left + offset, right ? right + offset : nullptr, frames, configuration, targets, at, enabled);
            offset += frames;
        }
    }

    var statistics(const var& request) const {
        const auto& history = dsp.history();
        const auto latest = history.latest();
        const auto cursor = request.hasProperty("afterSequence") ? numberField(request, "afterSequence", 0, 9007199254740991.0) : 0;
        require(std::floor(cursor) == cursor, "Expected an integer afterSequence");
        const auto after = uint64_t(cursor);
        const auto first = latest > History::capacity ? latest - History::capacity + 1 : uint64_t{1};
        uint64_t delivered = std::min(after, latest);
        juce::Array<var> rows;
        const bool truncated = after > latest || (after != 0 && after + 1 < first);
        const auto from = after > latest ? first : std::max(first, after + 1);
        for (auto sequence = from; sequence <= latest; ++sequence) {
            Point point;
            if (!history.read(sequence, point)) break;
            rows.add(describePoint(point));
            delivered = sequence;
        }
        Point current;
        if (latest > 0) history.read(latest, current);
        auto result = describePoint(current);
        auto& fields = *result.getDynamicObject();
        const auto rate = preparedRate.load(std::memory_order_relaxed);
        fields.setProperty("instanceId", itemID.toString());
        fields.setProperty("type", pitchTuneType);
        fields.setProperty("sampleRate", rate);
        fields.setProperty("latencySamples", latencySamples(rate, quality()));
        fields.setProperty("nextSequence", (int64)delivered);
        fields.setProperty("truncated", truncated);
        fields.setProperty("history", rows);
        return result;
    }

    var midiSource(const var& request, bool set) {
        if (set) {
            const auto& value = request["trackId"];
            require(request.hasProperty("trackId") && (value.isVoid() || value.isString()), "Choose a MIDI track or null");
            if (value.isString()) {
                auto* track = te::findAudioTrackForID(edit, te::EditItemID::fromString(value.toString()));
                require(track && !isMixerTrack(*track), "Choose a track with MIDI clips");
                state.setProperty(midiSourceProperty, track->itemID.toString(), getUndoManager());
            } else state.removeProperty(midiSourceProperty, getUndoManager());
            refreshTimeline();
        }
        const auto id = state[midiSourceProperty].toString();
        return object({{"instanceId", itemID.toString()}, {"trackId", id.isEmpty() ? var{} : var(id)}});
    }

private:
    bool quality() const noexcept { return parameters[latencyMode].getCurrentValue() >= .5f; }

    void refreshTimeline() {
        timelineDirty.store(false, std::memory_order_relaxed);
        timeline.publish(makeTimeline(edit, te::EditItemID::fromString(state[midiSourceProperty].toString())));
    }

    void timerCallback() override {
        if (timelineDirty.load(std::memory_order_relaxed)) refreshTimeline();
        const bool next = quality();
        if (prepared && next != lastQuality) {
            lastQuality = next;
            requestBuiltinLatencyChange(edit);
        }
    }

    void timelinePropertyChanged(ValueTree& tree, const Identifier& property) {
        if (tree == state && property == midiSourceProperty) timelineDirty.store(true, std::memory_order_relaxed);
        if (tree.hasType(te::IDs::PLUGIN) || tree.hasType("AUTOMATIONCURVE")) return;
        for (auto item = tree; item.isValid(); item = item.getParent()) {
            if (item.hasType("AFM_HARMONY") || item.hasType(te::IDs::TEMPOSEQUENCE) || item.hasType(te::IDs::MIDICLIP)) {
                timelineDirty.store(true, std::memory_order_relaxed);
                return;
            }
        }
    }

    void structureChanged(ValueTree& parent, ValueTree& child) {
        if (child.hasType(te::IDs::TRACK) || child.hasType(te::IDs::MIDICLIP) || child.hasType("AFM_HARMONY"))
            timelineDirty.store(true, std::memory_order_relaxed);
        timelinePropertyChanged(parent, {});
    }

    struct TimelineListener : ValueTree::Listener {
        explicit TimelineListener(PitchTunePlugin& plugin) : owner(plugin) {}
        void valueTreePropertyChanged(ValueTree& tree, const Identifier& property) override { owner.timelinePropertyChanged(tree, property); }
        void valueTreeChildAdded(ValueTree& parent, ValueTree& child) override { owner.structureChanged(parent, child); }
        void valueTreeChildRemoved(ValueTree& parent, ValueTree& child, int) override { owner.structureChanged(parent, child); }
        PitchTunePlugin& owner;
    } timelineListener{*this};

    std::vector<te::ParameterWithStateValue> parameters;
    DSP dsp;
    TimelineExchange timeline;
    std::atomic<double> preparedRate{48000};
    std::atomic<bool> resetPending{false}, timelineDirty{true};
    bool prepared = false, lastQuality = false, wasMoving = false;
    double expected = 0;
};

PitchTunePlugin& pitchTunePlugin(te::Plugin& plugin) {
    auto* tune = dynamic_cast<PitchTunePlugin*>(&plugin);
    require(tune, "Choose an AI for Music Pitch Tune device");
    return *tune;
}
}

void registerPitchTune(te::Engine& engine) { engine.getPluginManager().createBuiltInType<PitchTunePlugin>(); }
bool isPitchTune(const te::Plugin& plugin) { return dynamic_cast<const PitchTunePlugin*>(&plugin) != nullptr; }
var pitchTuneTelemetry(te::Plugin& plugin, const var& p) { return pitchTunePlugin(plugin).statistics(p); }
var pitchTuneMidiSource(te::Plugin& plugin, const var& p, bool set) { return pitchTunePlugin(plugin).midiSource(p, set); }

void storePitchTunePresetRouting(te::Plugin& plugin, juce::ValueTree& sound) {
    if (plugin.state.hasProperty(midiSourceProperty)) sound.setProperty(midiSourceProperty, plugin.state[midiSourceProperty], nullptr);
}

void restorePitchTunePresetRouting(te::Plugin& plugin, const juce::ValueTree& sound, juce::UndoManager& undo) {
    const auto value = sound[midiSourceProperty];
    require(!sound.hasProperty(midiSourceProperty) || (value.isString() && value.toString().length() <= 24
        && te::EditItemID::fromString(value.toString()).isValid()), "Invalid Pitch Tune preset routing");
    if (value.isString()) plugin.state.setProperty(midiSourceProperty, value, &undo);
    else plugin.state.removeProperty(midiSourceProperty, &undo);
}

void addPitchTuneParameterMetadata(te::Plugin& plugin, const String& id, juce::DynamicObject& row) {
    if (!isPitchTune(plugin)) return;
    for (const auto& spec : pitchTune::specs()) if (id == spec.id) {
        row.setProperty("minimum", spec.minimum);
        row.setProperty("maximum", spec.maximum);
        row.setProperty("defaultValue", spec.initial);
        row.setProperty("step", spec.step);
        row.setProperty("unit", spec.unit);
        juce::Array<var> options;
        for (const auto& option : juce::StringArray::fromTokens(spec.choices, "|", "")) options.add(option);
        row.setProperty("choices", options);
        return;
    }
}
}
