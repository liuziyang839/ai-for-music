#include "DrumRack.h"
#include "Commands.h"
#include <array>

namespace afm {
using namespace juce;
namespace {
constexpr int maxPads = 32;
constexpr int maxVoices = 64;
constexpr int releaseFrames = 32;
constexpr int maxRackFrames = 16 * 1024 * 1024;
constexpr double maxSampleSeconds = 30.0;

struct Sample {
    AudioBuffer<float> audio;
    double rate = 0;
};

std::shared_ptr<const Sample> readSample(te::Engine& engine, const File& file) {
    std::unique_ptr<AudioFormatReader> reader(te::AudioFileUtils::createReaderFor(engine, file));
    require(reader && reader->numChannels >= 1 && reader->numChannels <= 2
        && reader->sampleRate >= 8000 && reader->sampleRate <= 192000
        && reader->lengthInSamples >= 32 && reader->lengthInSamples <= reader->sampleRate * maxSampleSeconds,
        "Choose a mono or stereo drum sample from 32 frames to 30 seconds long");
    auto sample = std::make_shared<Sample>();
    sample->rate = reader->sampleRate;
    sample->audio.setSize((int)reader->numChannels, (int)reader->lengthInSamples);
    require(reader->read(&sample->audio, 0, sample->audio.getNumSamples(), 0, true, reader->numChannels == 2),
        "Could not decode the drum sample");
    return sample;
}

struct Pad {
    File file;
    std::shared_ptr<const Sample> sample;
    int first = 0, last = 0, choke = 0;
    float left = 1, right = 1;
    double rateRatio = 1;
    bool muted = false, gated = false;
};

struct Kit {
    ValueTree state{"AFM_DRUM_KIT"};
    std::array<Pad, 128> pads;
};

struct Voice {
    const Pad* pad = nullptr;
    double frame = 0, advance = 1;
    float left = 0, right = 0;
    int note = 0, channel = 0, release = -1;
    uint64 age = 0;
};

class DrumRack final : public te::Plugin, private AsyncUpdater {
public:
    explicit DrumRack(te::PluginCreationInfo info) : Plugin(info) { triggerAsyncUpdate(); }
    ~DrumRack() override { cancelPendingUpdate(); notifyListenersOfDeletion(); }
    static constexpr auto xmlTypeName = drumRackType;
    String getName() const override { return String::fromUTF8("鼓组采样器"); }
    String getPluginType() override { return xmlTypeName; }
    String getSelectableDescription() override { return getName(); }
    bool isSynth() override { return true; }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return true; }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    void initialise(const te::PluginInitialisationInfo&) override { handleUpdateNowIfNeeded(); }
    void deinitialise() override { reset(); }
    void reset() override { panic.store(true, std::memory_order_relaxed); }
    void midiPanic() override { reset(); }

    const Pad& pad(int note) {
        handleUpdateNowIfNeeded();
        return kit->pads[(size_t)note];
    }

    void setKit(const File& loadedPath = {}, std::shared_ptr<const Sample> decoded = {}) {
        cancelPendingUpdate();
        auto next = std::make_unique<Kit>();
        for (const auto& node : state) if (node.hasType(drumPadType))
            next->state.appendChild(node.createCopy(), nullptr);
        if (next->state.isEquivalentTo(kit->state) && !decoded) return;

        // Decode off the audio thread. Retain already decoded sample data when
        // editing the gain, trim or note behaviour of a pad.
        int frames = 0;
        for (const auto& node : next->state) {
            const auto note = (int)node["note"];
            if (!isPositiveAndBelow(note, 128)) continue;
            auto& pad = next->pads[(size_t)note];
            pad.file = te::SourceFileReference::findFileFromString(edit, node[te::IDs::source].toString());
            const auto& old = kit->pads[(size_t)note];
            try {
                auto sample = decoded && pad.file == loadedPath ? decoded
                    : old.sample && old.file == pad.file ? old.sample : readSample(engine, pad.file);
                const auto count = sample->audio.getNumSamples();
                if (count > maxRackFrames - frames) continue;
                const auto first = roundToInt((double)node["startSeconds"] * sample->rate);
                const auto last = roundToInt((double)node["endSeconds"] * sample->rate);
                if (first < 0 || last > count || last - first < 32) continue;
                frames += count;
                pad.sample = std::move(sample);
                pad.first = first;
                pad.last = last;
                pad.rateRatio = std::exp2((double)node["tune"] / 12.0);
                pad.choke = jlimit(0, 16, (int)node["choke"]);
                pad.muted = (bool)node["muted"];
                pad.gated = (bool)node["gated"];
                const auto gain = Decibels::decibelsToGain((float)node["gainDb"]);
                const auto pan = jlimit(-1.0f, 1.0f, (float)node["pan"]);
                pad.left = gain * std::sqrt(std::min(1.0f, 1.0f - pan));
                pad.right = gain * std::sqrt(std::min(1.0f, 1.0f + pan));
            } catch (const std::runtime_error&) {
                // Keep the pad mapping visible so a missing file can be replaced.
            }
        }
        // Keep the decoded buffers alive while the audio thread can see them.
        // Destroy the previous kit after releasing the lock.
        {
            const SpinLock::ScopedLockType guard(lock);
            voices.fill({});
            kit.swap(next);
        }
    }

    int otherFrames(int note) {
        handleUpdateNowIfNeeded();
        int frames = 0;
        for (int i = 0; i < 128; ++i)
            if (i != note && kit->pads[(size_t)i].sample)
                frames += kit->pads[(size_t)i].sample->audio.getNumSamples();
        return frames;
    }

    void applyToBuffer(const te::PluginRenderContext& context) override {
        if (!context.destBuffer || context.destBuffer->getNumChannels() == 0) return;
        const SpinLock::ScopedTryLockType guard(lock);
        if (!guard.isLocked()) return;
        auto* midi = context.bufferForMidiMessages;
        if (panic.exchange(false, std::memory_order_relaxed) || (midi && midi->isAllNotesOff))
            voices.fill({});
        int rendered = 0;
        if (midi && midi->size() > 1) midi->sortByTimestamp();
        if (midi) for (const auto& message : *midi) {
            if (!(message.isNoteOnOrOff() || message.isAllNotesOff() || message.isAllSoundOff())) continue;
            const auto at = jlimit(rendered, context.bufferNumSamples,
                roundToInt((message.getTimeStamp() - context.midiBufferOffset) * sampleRate));
            render(context, rendered, at);
            rendered = at;
            if (message.isNoteOn()) {
                trigger(message.getNoteNumber(), message.getChannel(), message.getFloatVelocity());
            } else if (message.isNoteOff()) {
                for (auto& voice : voices)
                    if (voice.pad && voice.pad->gated && voice.note == message.getNoteNumber() && voice.channel == message.getChannel())
                        stop(voice);
            } else {
                for (auto& voice : voices)
                    if (voice.pad && voice.channel == message.getChannel()) stop(voice);
            }
        }
        render(context, rendered, context.bufferNumSamples);
    }

private:
    void valueTreeChanged() override {
        triggerAsyncUpdate();
        Plugin::valueTreeChanged();
    }
    void handleAsyncUpdate() override { setKit(); }

    static void stop(Voice& voice) noexcept {
        if (voice.release < 0) voice.release = releaseFrames;
    }

    void trigger(int note, int channel, float velocity) noexcept {
        const auto& pad = kit->pads[(size_t)note];
        if (!pad.sample || pad.muted) return;
        Voice* free = nullptr;
        auto* oldest = &voices.front();
        for (auto& voice : voices) {
            if (!voice.pad) {
                if (!free) free = &voice;
                continue;
            }
            if ((pad.choke > 0 && voice.pad->choke == pad.choke)
                || (pad.gated && voice.note == note && voice.channel == channel)) stop(voice);
            if (voice.age < oldest->age) oldest = &voice;
        }
        auto& voice = *(free ? free : oldest);
        voice = {&pad, (double)pad.first, pad.sample->rate * pad.rateRatio / sampleRate,
                 pad.left * velocity, pad.right * velocity, note, channel, -1, ++serial};
    }

    void render(const te::PluginRenderContext& context, int from, int to) noexcept {
        if (from == to) return;
        auto* left = context.destBuffer->getWritePointer(0, context.bufferStartSample);
        auto* right = context.destBuffer->getNumChannels() > 1 ? context.destBuffer->getWritePointer(1, context.bufferStartSample) : nullptr;
        for (auto& voice : voices) if (voice.pad) {
            const auto& audio = voice.pad->sample->audio;
            const auto* l = audio.getReadPointer(0);
            const auto* r = audio.getReadPointer(audio.getNumChannels() - 1);
            const auto end = voice.pad->last;
            for (int i = from; i < to; ++i) {
                if (voice.frame >= end || voice.release == 0) {
                    voice.pad = nullptr;
                    break;
                }
                const auto frame = (int)voice.frame;
                const auto next = std::min(frame + 1, end - 1);
                const auto fraction = (float)(voice.frame - frame);
                auto fade = (float)std::min(1.0, (end - voice.frame) / (voice.advance * releaseFrames));
                if (voice.release > 0) fade *= (float)voice.release-- / releaseFrames;
                const auto a = voice.left * (l[frame] + fraction * (l[next] - l[frame]));
                const auto b = voice.right * (r[frame] + fraction * (r[next] - r[frame]));
                left[i] += fade * (right ? a : (a + b) * 0.5f);
                if (right) right[i] += fade * b;
                voice.frame += voice.advance;
            }
        }
    }

    std::unique_ptr<Kit> kit = std::make_unique<Kit>();
    std::array<Voice, maxVoices> voices{};
    SpinLock lock;
    std::atomic<bool> panic{false};
    uint64 serial = 0;
};

DrumRack* rackOn(te::AudioTrack& track) {
    for (auto* plugin : track.pluginList)
        if (auto* rack = dynamic_cast<DrumRack*>(plugin)) return rack;
    return nullptr;
}

var padsSnapshot(DrumRack& rack) {
    Array<var> pads;
    for (const auto& state : rack.state) if (state.hasType(drumPadType)) {
        const auto note = (int)state["note"];
        if (!isPositiveAndBelow(note, 128)) continue;
        const auto& pad = rack.pad(note);
        pads.add(object({{"note", note}, {"name", state[te::IDs::name]}, {"file", pad.file.getFullPathName()},
            {"missing", !pad.sample}, {"seconds", pad.sample ? pad.sample->audio.getNumSamples() / pad.sample->rate : 0.0},
            {"gainDb", (double)state["gainDb"]}, {"pan", (double)state["pan"]}, {"tune", (double)state["tune"]}, {"choke", (int)state["choke"]},
            {"startSeconds", (double)state["startSeconds"]}, {"endSeconds", (double)state["endSeconds"]},
            {"muted", (bool)state["muted"]}, {"gated", (bool)state["gated"]}}));
    }
    return object({{"instanceId", rack.itemID.toString()}, {"pads", pads}});
}

void setPad(DrumRack& rack, File project, int note, const var& p, ValueTree previous) {
    const bool replacing = p.hasProperty("path");
    require(replacing || previous.isValid(), "Load a sample on this drum pad first");
    if (replacing) require(File::isAbsolutePath(stringField(p, "path")), "Use an absolute sample file path");
    const auto source = replacing ? File(stringField(p, "path")) : rack.pad(note).file;
    auto sample = replacing ? readSample(rack.engine, source) : rack.pad(note).sample;
    require(sample || (!p.hasProperty("startSeconds") && !p.hasProperty("endSeconds")), "Replace the missing sample before trimming it");
    const auto frames = sample ? sample->audio.getNumSamples() : 0;
    if (replacing) require(frames <= maxRackFrames - rack.otherFrames(note), "Drum rack sample memory limit reached");
    const auto duration = sample ? frames / sample->rate : 0.0;
    auto next = previous.isValid() ? previous.createCopy() : ValueTree(drumPadType);
    const auto set = [&](const Identifier& field, var value) { next.setProperty(field, value, nullptr); };
    set("note", note);
    const auto name = p.hasProperty("name") ? stringField(p, "name").trim()
        : previous.isValid() ? previous[te::IDs::name].toString() : source.getFileNameWithoutExtension().substring(0, 100);
    require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"), "Use a drum pad name of 1 to 100 characters on one line");
    set(te::IDs::name, name);
    for (const auto* field : {"muted", "gated"})
        set(field, p.hasProperty(field) ? boolField(p, field) : (bool)previous.getProperty(field, false));
    set("gainDb", p.hasProperty("gainDb") ? numberField(p, "gainDb", -60, 12) : (double)previous.getProperty("gainDb", 0.0));
    set("pan", p.hasProperty("pan") ? numberField(p, "pan", -1, 1) : (double)previous.getProperty("pan", 0.0));
    set("tune", p.hasProperty("tune") ? numberField(p, "tune", -24, 24) : (double)previous.getProperty("tune", 0.0));
    set("choke", p.hasProperty("choke") ? integerField(p, "choke", 0, 16) : (int)previous.getProperty("choke", 0));
    const auto first = p.hasProperty("startSeconds") ? numberField(p, "startSeconds", 0, duration)
        : replacing ? 0.0 : (double)previous["startSeconds"];
    const auto last = p.hasProperty("endSeconds") ? numberField(p, "endSeconds", 0, duration)
        : replacing ? duration : (double)previous["endSeconds"];
    if (sample) require(roundToInt(last * sample->rate) - roundToInt(first * sample->rate) >= 32, "Leave at least 32 sample frames between trim points");
    set("startSeconds", first);
    set("endSeconds", last);
    auto destination = source;
    if (replacing) {
        const auto assets = project.getChildFile("Assets/Drums");
        require(assets.createDirectory().wasOk(), "Could not create the drum assets folder");
        if (!source.isAChildOf(assets)) {
            destination = assets.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension());
            require(source.copyFileTo(destination), "Could not copy the drum sample into the project");
        }
        set(te::IDs::source, destination.getRelativePathFrom(project));
    }
    auto* undo = rack.getUndoManager();
    if (previous.isValid()) previous.copyPropertiesFrom(next, undo);
    else rack.state.appendChild(next, undo);
    rack.setKit(destination, replacing ? std::move(sample) : nullptr);
}
}

void registerDrumRack(te::Engine& engine) { engine.getPluginManager().createBuiltInType<DrumRack>(); }
bool isDrumRack(const te::Plugin& plugin) { return dynamic_cast<const DrumRack*>(&plugin) != nullptr; }

var drumRackSnapshot(te::AudioTrack& track) {
    auto* rack = rackOn(track);
    return rack ? padsSnapshot(*rack) : var();
}

void Session::playPendingDrumAudition() {
    if (!pendingDrumAudition) return;
    const auto cue = *pendingDrumAudition;
    auto* context = edit->getCurrentPlaybackContext();
    if (!context || chainPlayback || edit->getTransport().isPlaying() || edit->getTransport().isRecording()
        || Time::getMillisecondCounterHiRes() >= cue.expires) {
        pendingDrumAudition.reset();
        return;
    }
    const auto clock = context->getSyncPoint();
    if (!clock || clock->referenceSamplePosition == cue.afterSample) return;
    pendingDrumAudition.reset();
    if (auto* target = te::findAudioTrackForID(*edit, cue.trackId))
        if (auto* rack = rackOn(*target); rack && rack->isEnabled() && rack->pad(cue.note).sample && !rack->pad(cue.note).muted)
            target->playGuideNote(cue.note, te::MidiChannel(1), cue.velocity, true, true, true);
}

var Session::executeDrumRack(const String& method, const var& p) {
    auto* target = track(stringField(p, "trackId"));
    auto* rack = rackOn(*target);
    require(rack, "This track has no drum rack");
    if (method == "drum.rack_get") return padsSnapshot(*rack);
    requireEditableClips(*target);
    require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(), "Stop playback before changing or auditioning drum pads");
    const auto note = integerField(p, "note", 0, 127);
    const auto previous = rack->state.getChildWithProperty("note", note);
    if (method == "drum.pad_audition") {
        require(previous.isValid() && rack->pad(note).sample && rack->isEnabled() && !rack->pad(note).muted,
            "Load and enable the drum pad before auditioning");
        const auto velocity = p.hasProperty("velocity") ? integerField(p, "velocity", 1, 127) : 100;
        stopTakePreview();
        const auto* previous = edit->getCurrentPlaybackContext();
        const auto lastClock = previous ? previous->getSyncPoint() : std::nullopt;
        const bool live = previous && previous->isPlaybackGraphAllocated() && lastClock && lastClock->referenceSamplePosition != 0;
        edit->getTransport().ensureContextAllocated();
        const auto* context = edit->getCurrentPlaybackContext();
        require(context && context->isPlaybackGraphAllocated(), "Enable an audio output to audition drum pads");
        pendingDrumAudition.reset();
        if (live) target->playGuideNote(note, te::MidiChannel(1), velocity, true, true, true);
        else {
            // Inject after the stopped graph has processed audio. A new graph
            // can discard live MIDI while it switches to the device clock.
            const auto clock = context->getSyncPoint();
            pendingDrumAudition = DrumAudition{target->itemID, note, velocity,
                clock ? clock->referenceSamplePosition : 0, Time::getMillisecondCounterHiRes() + 1500};
        }
        return object({{"note", note}});
    }
    if (method == "drum.pad_remove") {
        require(previous.isValid(), "The drum pad is empty");
        rack->state.removeChild(previous, rack->getUndoManager());
        rack->setKit();
    } else {
        require(method == "drum.pad_set", "Unknown drum pad command");
        const auto count = std::count_if(rack->state.begin(), rack->state.end(), [](const auto& pad) { return pad.hasType(drumPadType); });
        require(previous.isValid() || count < maxPads, "Use up to 32 pads in one drum rack");
        setPad(*rack, projectFolder, note, p, previous);
    }
    return padsSnapshot(*rack);
}
}
