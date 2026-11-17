#include "Arpeggiator.h"
#include "Commands.h"
#include <array>
#include <random>

namespace afm {
using namespace juce;
namespace {
const Identifier settingsProperty("AFM_ARP");
const StringArray modes{"up", "down", "up_down", "played", "random", "chord"};
struct Settings {
    bool enabled = false, latch = false, sync = true, fixed = false;
    int mode = 0, octaves = 1, velocity = 100, rateType = 0;
    double rate = .25, rateHz = 8, gate = .8, swing = .5;
    uint32_t seed = 0;
    double step() const { return rate * (rateType == 1 ? 2.0 / 3.0 : rateType == 2 ? 1.5 : 1.0); }
};
var describe(const Settings& s) {
    return object({{"enabled", s.enabled}, {"mode", modes[s.mode]}, {"rate", s.rate},
        {"rateType", StringArray{"straight", "triplet", "dotted"}[s.rateType]}, {"rateHz", s.rateHz},
        {"gate", s.gate}, {"octaves", s.octaves}, {"swing", s.swing}, {"latch", s.latch}, {"sync", s.sync},
        {"velocity", s.fixed ? "fixed" : "original"}, {"fixedVelocity", s.velocity}, {"seed", (int64)s.seed}, {"latencySamples", 0}});
}
Settings parse(const var& p, Settings s = {}) {
    for (const auto* field : {"enabled", "latch", "sync"}) if (p.hasProperty(field)) {
        const auto value = boolField(p, field);
        if (String(field) == "enabled") s.enabled = value;
        if (String(field) == "latch") s.latch = value;
        if (String(field) == "sync") s.sync = value;
    }
    if (p.hasProperty("mode")) { s.mode = modes.indexOf(stringField(p, "mode")); require(s.mode >= 0, "Invalid arpeggiator mode"); }
    if (p.hasProperty("rateType")) {
        s.rateType = StringArray{"straight", "triplet", "dotted"}.indexOf(stringField(p, "rateType"));
        require(s.rateType >= 0, "Invalid arpeggiator rateType");
    }
    if (p.hasProperty("rate")) s.rate = numberField(p, "rate", 1.0 / 64.0, 16);
    if (p.hasProperty("rateHz")) s.rateHz = numberField(p, "rateHz", .1, 100);
    if (p.hasProperty("gate")) s.gate = numberField(p, "gate", .01, 1);
    if (p.hasProperty("swing")) s.swing = numberField(p, "swing", .5, .75);
    if (p.hasProperty("octaves")) s.octaves = integerField(p, "octaves", 1, 4);
    if (p.hasProperty("fixedVelocity")) s.velocity = integerField(p, "fixedVelocity", 1, 127);
    if (p.hasProperty("velocity")) {
        const auto velocity = stringField(p, "velocity");
        require(velocity == "original" || velocity == "fixed", "Invalid arpeggiator velocity mode");
        s.fixed = velocity == "fixed";
    }
    if (p.hasProperty("seed")) {
        const auto seed = numberField(p, "seed", 0, 4294967295.0);
        require(seed == std::floor(seed), "seed must be an integer");
        s.seed = (uint32_t)seed;
    }
    return s;
}
struct Clock {
    const te::TempoSequence& tempo;
    double sampleRate;
    int64 sample(double beat) const { return (int64)std::llround(tempo.toTime(te::BeatPosition::fromBeats(beat)).inSeconds() * sampleRate); }
    double beat(int64 sample) const { return tempo.toBeats(te::TimePosition::fromSeconds(sample / sampleRate)).inBeats(); }
};
struct Tone { int pitch = 0, channel = 1, velocity = 0; uint64_t order = 0; };
struct Held { Tone tone; int physical = 0; bool present = false; };

// All event times are absolute integer samples. Both the plugin and arp.render
// feed the same scheduler, including events which cross an audio-block boundary.
class Scheduler {
public:
    void reset(uint32_t seed) {
        held.fill({}); activeCount = 0; physicalCount = 0; order = 0;
        running = false; stepIndex = patternIndex = 0; random.seed(seed);
    }
    template<class Emit>
    void release(int64 sample, Emit&& emit) {
        for (int i = 0; i < activeCount; ++i) {
            const auto& tone = active[(size_t)i];
            emit(MidiMessage::noteOff(tone.channel, tone.pitch), sample);
        }
        activeCount = 0;
    }
    template<class Emit>
    void process(const te::MidiMessageArray& input, int64 first, int frames, const Clock& clock, const Settings& settings,
                 bool settingsChanged, Emit&& emit) {
        if (settingsChanged) {
            release(first, emit);
            running = false; patternIndex = 0; random.seed(settings.seed);
        }
        int index = 0;
        while (index < input.size()) {
            const auto sample = std::clamp(first + (int64)std::llround(input[index].getTimeStamp() * clock.sampleRate), first, first + frames - 1);
            advance(sample, false, clock, settings, emit);
            do {
                const auto& message = input[index++];
                if (message.isArticulationKey || !message.isNoteOnOrOff()) {
                    if (message.isAllNotesOff() || message.isAllSoundOff()) { release(sample, emit); reset(settings.seed); }
                    emit(message, sample);
                    continue;
                }
                const auto slot = (size_t)((message.getChannel() - 1) * 128 + message.getNoteNumber());
                auto& note = held[slot];
                if (message.isNoteOn()) {
                    if (settings.latch && physicalCount == 0) {
                        for (auto& old : held) old.present = false;
                    }
                    if (!note.present) note.tone = {message.getNoteNumber(), message.getChannel(), message.getVelocity(), order++};
                    note.tone.velocity = message.getVelocity();
                    note.present = true; ++note.physical; ++physicalCount;
                } else if (note.physical > 0) {
                    --note.physical; --physicalCount;
                    if (!settings.latch && note.physical == 0) note.present = false;
                }
            } while (index < input.size() && first + (int64)std::llround(input[index].getTimeStamp() * clock.sampleRate) <= sample);
            if (!hasHeld()) { release(sample, emit); running = false; }
            else if (!running) start(sample, clock, settings);
            advance(sample, true, clock, settings, emit);
        }
        if (!running && hasHeld()) start(first, clock, settings);
        advance(first + frames, false, clock, settings, emit);
    }
private:
    bool hasHeld() const { return std::any_of(held.begin(), held.end(), [](const auto& note) { return note.present; }); }
    int64 pulse(const Clock& clock, const Settings& settings, int64 index) const {
        const double units = (index / 2) * 2.0 + (index % 2 ? settings.swing * 2.0 : 0);
        return settings.sync ? clock.sample(units * settings.step())
            : origin + (int64)std::llround(units * clock.sampleRate / settings.rateHz);
    }
    void start(int64 sample, const Clock& clock, const Settings& settings) {
        origin = sample; patternIndex = 0;
        stepIndex = settings.sync ? std::max((int64)0, (int64)std::floor(clock.beat(sample) / settings.step())) : 0;
        while (pulse(clock, settings, stepIndex) < sample) ++stepIndex;
        nextPulse = pulse(clock, settings, stepIndex);
        running = true;
    }
    template<class Emit>
    void advance(int64 end, bool inclusive, const Clock& clock, const Settings& settings, Emit&& emit) {
        while (running) {
            const auto next = activeCount > 0 ? std::min(nextPulse, nextOff) : nextPulse;
            if (next > end || (!inclusive && next == end)) break;
            if (activeCount > 0 && nextOff <= nextPulse) { release(nextOff, emit); continue; }
            const auto at = nextPulse;
            release(at, emit);
            nextPulse = pulse(clock, settings, ++stepIndex);
            nextOff = std::max(at + 1, at + (int64)std::llround((nextPulse - at) * settings.gate));
            int count = 0;
            for (const auto& heldNote : held) if (heldNote.present) for (int octave = 0; octave < settings.octaves; ++octave) {
                auto tone = heldNote.tone;
                tone.pitch += octave * 12;
                if (tone.pitch > 127) continue;
                tone.order += (uint64_t)octave * 65536;
                candidates[(size_t)count++] = tone;
            }
            if (count == 0) { running = false; break; }
            std::sort(candidates.begin(), candidates.begin() + count, [&](const Tone& a, const Tone& b) {
                if (settings.mode == 3) return a.order < b.order;
                if (a.pitch != b.pitch) return a.pitch < b.pitch;
                return a.channel < b.channel;
            });
            const auto play = [&](const Tone& tone) {
                if (activeCount >= (int)active.size()) return;
                if (std::any_of(active.begin(), active.begin() + activeCount, [&](const Tone& old) { return old.pitch == tone.pitch && old.channel == tone.channel; })) return;
                active[(size_t)activeCount++] = tone;
                emit(MidiMessage::noteOn(tone.channel, tone.pitch, (uint8)(settings.fixed ? settings.velocity : tone.velocity)), at);
            };
            auto selected = patternIndex % (uint64_t)count;
            if (settings.mode == 1) selected = count - 1 - selected;
            if (settings.mode == 2 && count > 1) {
                const auto cycle = (uint64_t)(count * 2 - 2);
                selected = patternIndex % cycle;
                if (selected >= (uint64_t)count) selected = cycle - selected;
            }
            if (settings.mode == 4) selected = random() % (uint32_t)count;
            if (settings.mode == 5) for (int i = 0; i < count; ++i) play(candidates[(size_t)i]);
            else play(candidates[(size_t)selected]);
            ++patternIndex;
        }
    }
    std::array<Held, 16 * 128> held{};
    std::array<Tone, 16 * 128 * 4> candidates{};
    std::array<Tone, 16 * 128> active{};
    int activeCount = 0, physicalCount = 0;
    uint64_t order = 0, patternIndex = 0;
    int64 origin = 0, stepIndex = 0, nextPulse = 0, nextOff = 0;
    bool running = false;
    std::mt19937 random{0};
};

class Arpeggiator final : public te::Plugin {
public:
    explicit Arpeggiator(te::PluginCreationInfo info) : Plugin(info) { cache(); output.reserve(16384); }
    ~Arpeggiator() override { notifyListenersOfDeletion(); }
    static constexpr auto xmlTypeName = arpeggiatorType;
    String getName() const override { return "Arpeggiator"; }
    String getPluginType() override { return xmlTypeName; }
    String getSelectableDescription() override { return getName(); }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return false; }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }
    int getNumOutputChannelsGivenInputs(int inputs) override { return inputs; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    double getLatencySeconds() override { return 0; }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToMaster() override { return false; }
    void initialise(const te::PluginInitialisationInfo& info) override { sampleRate = info.sampleRate; reset(); }
    void deinitialise() override { reset(); }
    void reset() override { panic.store(true); }
    void midiPanic() override { reset(); }
    Settings stored() const { return parse(JSON::parse(state[settingsProperty].toString())); }
    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* midi = context.bufferForMidiMessages;
        if (!midi || context.bufferNumSamples <= 0) return;
        const auto generation = load();
        const bool changed = generation != seen;
        const bool playing = context.isPlaying || context.isRendering;
        const auto position = (int64)std::llround(context.editTime.getStart().inSeconds() * sampleRate);
        const bool resetRequested = panic.exchange(false) || midi->isAllNotesOff;
        const bool stoppedSeek = !playing && (resetRequested || position != stoppedPosition);
        // The stopped playhead stays fixed while audition advances. Anchor the
        // synthetic clock there again after a seek, stop or processor reset.
        const int64 first = playing || wasPlaying || stoppedSeek ? position : stoppedSample;
        const bool discontinuity = playing != wasPlaying || stoppedSeek || (playing && std::abs(first - expectedSample) > 1);
        if (resetRequested || discontinuity) {
            scheduler.reset(cached.seed);
            midi->isAllNotesOff = true;
        }
        expectedSample = first + context.bufferNumSamples;
        stoppedSample = playing ? 0 : expectedSample;
        stoppedPosition = position;
        wasPlaying = playing;
        seen = generation;
        if (!cached.enabled) {
            if (changed) { midi->isAllNotesOff = true; scheduler.reset(cached.seed); }
            return;
        }
        output.clear();
        output.isAllNotesOff = midi->isAllNotesOff;
        const Clock clock{edit.tempoSequence, sampleRate};
        scheduler.process(*midi, first, context.bufferNumSamples, clock, cached, changed, [&](const auto& message, int64 sample) {
            // Downstream MIDI buffers truncate seconds to integer samples.
            // Keep a sub-millionth-sample roundoff guard at that conversion.
            if (output.size() < 16384) {
                const auto timestamp = (sample - first + .000001) / sampleRate;
                if constexpr (std::is_same_v<std::decay_t<decltype(message)>, te::MidiMessageWithSource>) output.add(message, timestamp);
                else output.addMidiMessage(message, timestamp, source);
            }
            else output.isAllNotesOff = true;
        });
        output.swapWith(*midi);
    }
private:
    void valueTreePropertyChanged(ValueTree& tree, const Identifier& property) override {
        if (tree == state && property == settingsProperty) cache();
        Plugin::valueTreePropertyChanged(tree, property);
    }
    void cache() {
        Settings s;
        try { s = stored(); } catch (const std::exception&) {}
        version.fetch_add(1);
        flags.store((uint64_t)s.enabled | ((uint64_t)s.latch << 1) | ((uint64_t)s.sync << 2) | ((uint64_t)s.fixed << 3)
            | ((uint64_t)s.mode << 4) | ((uint64_t)s.octaves << 8) | ((uint64_t)s.velocity << 12) | ((uint64_t)s.rateType << 20));
        rate.store(s.rate); hz.store(s.rateHz); gate.store(s.gate); swing.store(s.swing); seed.store(s.seed);
        version.fetch_add(1);
        // AFM_ARP is authoritative during history replay and reopening. Derive
        // native bypass without adding another undo action from this listener.
        const bool bypassChanged = isEnabled() != s.enabled;
        state.setProperty(te::IDs::enabled, s.enabled, nullptr);
        if (bypassChanged) edit.restartPlayback();
    }
    uint32_t load() {
        const auto before = version.load();
        if (before & 1u) return seen;
        const auto word = flags.load();
        Settings s;
        s.enabled = (word & 1) != 0; s.latch = (word & 2) != 0; s.sync = (word & 4) != 0; s.fixed = (word & 8) != 0;
        s.mode = (word >> 4) & 15; s.octaves = (word >> 8) & 15; s.velocity = (word >> 12) & 255; s.rateType = (word >> 20) & 3;
        s.rate = rate.load(); s.rateHz = hz.load(); s.gate = gate.load(); s.swing = swing.load(); s.seed = seed.load();
        if (version.load() != before) return seen;
        cached = s;
        return before;
    }
    std::atomic<uint32_t> version{0}, seed{0};
    std::atomic<uint64_t> flags{0};
    std::atomic<double> rate{.25}, hz{8}, gate{.8}, swing{.5};
    std::atomic<bool> panic{true};
    uint32_t seen = 0;
    Settings cached;
    Scheduler scheduler;
    te::MidiMessageArray output;
    te::MPESourceID source = te::createUniqueMPESourceID();
    double sampleRate = 48000;
    int64 expectedSample = 0, stoppedSample = 0, stoppedPosition = -1;
    bool wasPlaying = false;
};
Arpeggiator* processor(const te::AudioTrack& track) { return track.pluginList.findFirstPluginOfType<Arpeggiator>(); }

struct RenderedEvent { MidiMessage message; int64 sample; };
var render(Session& session, te::AudioTrack& track, const var& p, const Settings& settings) {
    require(settings.enabled, "Enable the arpeggiator before rendering MIDI");
    std::vector<te::MidiClip*> clips;
    const auto* ids = p["clipIds"].getArray();
    require(!p.hasProperty("clipIds") || (ids && !ids->isEmpty() && ids->size() <= 128), "Choose 1..128 MIDI clips");
    std::set<String> selected;
    if (ids) for (const auto& id : *ids) {
        auto* clip = dynamic_cast<te::MidiClip*>(session.clip(id.toString()));
        require(clip && clip->getAudioTrack() == &track && selected.insert(id.toString()).second, "Choose distinct MIDI clips on this track");
    }
    double firstBeat = 1000000, endBeat = 0;
    MidiMessageSequence sequence;
    for (auto* item : track.getClips()) {
        auto* clip = dynamic_cast<te::MidiClip*>(item);
        if (!clip || clip->isMuted() || (ids && !selected.contains(clip->itemID.toString()))) continue;
        clips.push_back(clip);
        firstBeat = std::min(firstBeat, clip->getStartBeat().inBeats());
        endBeat = std::max(endBeat, timeBeat(*session.edit, clip->getPosition().getEnd()));
        auto events = clip->getSequenceLooped().exportToPlaybackMidiSequence(*clip, te::MidiList::TimeBase::seconds, clip->getMPEMode());
        for (auto* event : events) event->message.multiplyVelocity(Decibels::decibelsToGain(clip->getVolumeDb()));
        sequence.addSequence(events, clip->getPosition().getStart().inSeconds());
    }
    require(!clips.empty(), "No MIDI clips to arpeggiate");
    require(sequence.getNumEvents() <= 200000, "Arpeggiator input exceeds 200000 events");
    if (p.hasProperty("startBeat")) firstBeat = numberField(p, "startBeat", 0, 1000000);
    if (p.hasProperty("endBeat")) endBeat = numberField(p, "endBeat", firstBeat + .001, 1000000);
    require(endBeat > firstBeat && endBeat - firstBeat <= 4096, "Render 0..4096 beats");
    const double sampleRate = session.engine.getDeviceManager().getSampleRate() > 0 ? session.engine.getDeviceManager().getSampleRate() : 48000;
    const Clock clock{session.edit->tempoSequence, sampleRate};
    const auto first = clock.sample(firstBeat), end = clock.sample(endBeat);
    require(end > first && end - first <= (int64)sampleRate * 3600, "Render up to one hour of MIDI");
    auto scheduler = std::make_unique<Scheduler>();
    scheduler->reset(settings.seed);
    te::MidiMessageArray input;
    input.reserve(8192);
    std::vector<RenderedEvent> output;
    const auto emit = [&](const MidiMessage& message, int64 sample) {
        require(output.size() < 200000, "Arpeggiator output exceeds 200000 events");
        output.push_back({message, sample});
    };
    int event = 0;
    // Consume earlier note-ons as a playback seek would, keeping their ordering.
    while (event < sequence.getNumEvents() && sequence.getEventTime(event) * sampleRate < first) {
        auto message = sequence.getEventPointer(event++)->message;
        message.setTimeStamp(0);
        input.addMidiMessage(std::move(message), 0);
    }
    for (auto at = first; at < end; at += 480) {
        const int frames = (int)std::min((int64)480, end - at);
        while (event < sequence.getNumEvents() && std::llround(sequence.getEventTime(event) * sampleRate) < at + frames) {
            auto message = sequence.getEventPointer(event++)->message;
            message.setTimeStamp((std::max(at, (int64)std::llround(message.getTimeStamp() * sampleRate)) - at) / sampleRate);
            input.addMidiMessage(std::move(message), 0);
        }
        scheduler->process(input, at, frames, clock, settings, false, emit);
        input.clear();
    }
    scheduler->release(end, emit);
    auto* undo = &session.edit->getUndoManager();
    const auto result = session.execute("track.duplicate", object({{"trackId", track.itemID.toString()}}));
    auto* destination = session.track(result["trackId"].toString());
    destination->setName(track.getName() + " Arp MIDI");
    if (auto* arp = processor(*destination)) arp->state.setProperty(settingsProperty, JSON::toString(describe(Settings{}), true), undo);
    auto previousClips = destination->getClips();
    for (auto* clip : previousClips) clip->removeFromParent();
    auto target = destination->insertMIDIClip(p.hasProperty("name") ? stringField(p, "name") : track.getName() + " Arp",
        {beatTime(*session.edit, firstBeat), beatTime(*session.edit, endBeat)}, nullptr);
    require(target, "Cannot create rendered MIDI clip");
    target->state.setProperty("AFM_EXACT_TIMING", true, undo);
    target->state.setProperty("AFM_MERGED", true, undo);
    // Each channel uses a separate native list when importing and retains its
    // channel as a playback stream after consolidation into the new clip.
    auto data = te::MidiList::createMidiList();
    std::map<std::pair<int, int>, std::pair<int64, int>> active;
    for (const auto& event : output) {
        const auto& m = event.message;
        const auto key = std::make_pair(m.getChannel(), m.isNoteOnOrOff() ? m.getNoteNumber() : 0);
        if (m.isNoteOn()) active[key] = {event.sample, m.getVelocity()};
        else if (m.isNoteOff() && active.contains(key)) {
            const auto down = active.at(key);
            const auto start = clock.beat(down.first) - firstBeat;
            const auto duration = clock.beat(event.sample) - firstBeat - start;
            te::MidiList list;
            auto* note = list.addNote(m.getNoteNumber(), te::BeatPosition::fromBeats(start), te::BeatDuration::fromBeats(duration), down.second, 0, nullptr);
            auto state = note->state.createCopy();
            state.setProperty("AFM_CHANNEL", m.getChannel(), nullptr);
            state.setProperty("AFM_MERGE_STREAM", String(m.getChannel()), nullptr);
            data.appendChild(state, nullptr);
            active.erase(key);
        } else if (!m.isNoteOnOrOff() && !m.isMetaEvent()) {
            MidiMessageSequence events;
            auto message = m;
            message.setTimeStamp(clock.beat(event.sample) - firstBeat);
            events.addEvent(message);
            te::MidiList list;
            if (m.getChannel() > 0) list.setMidiChannel(te::MidiChannel(m.getChannel()));
            list.importMidiSequence(events, nullptr, {}, nullptr);
            for (auto state : list.state) {
                auto copy = state.createCopy();
                copy.setProperty("AFM_CHANNEL", std::max(1, m.getChannel()), nullptr);
                copy.setProperty("AFM_MERGE_STREAM", String(std::max(1, m.getChannel())), nullptr);
                data.appendChild(copy, nullptr);
            }
        }
    }
    te::MidiList list(data, nullptr);
    target->getSequence().copyFrom(list, undo);
    for (auto* clip : clips) clip->setMuted(true);
    return object({{"trackId", destination->itemID.toString()}, {"clipId", target->itemID.toString()},
        {"events", (int)output.size()}, {"sampleRate", sampleRate}, {"latencySamples", 0}});
}
}

void registerArpeggiator(te::Engine& engine) { engine.getPluginManager().createBuiltInType<Arpeggiator>(); }
var arpeggiatorSettings(const te::AudioTrack& track) {
    if (const auto* arp = processor(track)) return describe(arp->stored());
    return describe(Settings{});
}
var arpeggiatorCommand(Session& session, const String& method, const var& p) {
    auto& track = *session.track(stringField(p, "trackId"));
    require(!isMixerTrack(track), "Arpeggiator needs a track that can play MIDI");
    auto* existing = processor(track);
    const auto before = existing ? existing->stored() : Settings{};
    if (method == "arp.render") {
        require(!session.edit->getTransport().isPlaying(), "Stop playback before rendering arpeggiator MIDI");
        requireEditableClips(track);
        return render(session, track, p, before);
    }
    require(method == "arp.set", "Unknown arpeggiator command");
    const auto after = parse(p, before);
    bool changed = false;
    for (const auto& property : p.getDynamicObject()->getProperties()) changed |= property.name != Identifier("trackId");
    if (!changed) return describe(before);
    requireEditableClips(track);
    require(!session.edit->getTransport().isRecording(), "Stop recording before changing the arpeggiator");
    te::Plugin::Ptr created;
    if (!existing) {
        created = session.edit->getPluginCache().createNewPlugin(arpeggiatorType, {});
        require(created, "Cannot create arpeggiator");
        const int idx = (track.pluginList.size() > 0 && track.pluginList[0]->state[te::IDs::type].toString() == "afm_chord_pads") ? 1 : 0;
        track.pluginList.insertPlugin(created, idx, nullptr);
        existing = dynamic_cast<Arpeggiator*>(created.get());
    }
    existing->state.setProperty(settingsProperty, JSON::toString(describe(after), true), &session.edit->getUndoManager());
    return describe(after);
}
}
