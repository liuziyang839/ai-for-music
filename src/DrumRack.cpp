#include "DrumRack.h"
#include "Commands.h"
#include "SamplerDSP.h"
#include "RackZones.h"
#include "TrackMacros.h"
#include "ParallelRacks.h"
#include "AudioTransients.h"
#include "SlicePads.h"
#include "SyntheticDrums.h"
#include "SampleLibrary.h"
#include "InstrumentScope.h"
#include "RecordingInput.h"
#include <array>

namespace afm {
using namespace juce;
using namespace builtin;
namespace {
constexpr int maxVoices = 64;
constexpr int releaseFrames = 32;

struct Sample {
    AudioBuffer<float> audio;
    double rate = 0;
    DetectedRoot root;
    std::array<float, 256> waveform{};
};

std::shared_ptr<const Sample> readSample(te::Engine& engine, const File& file) {
    std::unique_ptr<AudioFormatReader> reader(te::AudioFileUtils::createReaderFor(engine, file));
    require(reader && reader->numChannels >= 1 && reader->numChannels <= 2
        && reader->sampleRate >= 8000 && reader->sampleRate <= 192000
        && reader->lengthInSamples >= drumPadMinFrames && reader->lengthInSamples <= reader->sampleRate * drumPadMaxSeconds,
        "Choose a mono or stereo drum sample from 32 frames to 30 seconds long");
    auto sample = std::make_shared<Sample>();
    sample->rate = reader->sampleRate;
    sample->audio.setSize((int)reader->numChannels, (int)reader->lengthInSamples);
    require(reader->read(&sample->audio, 0, sample->audio.getNumSamples(), 0, true, reader->numChannels == 2),
        "Could not decode the drum sample");
    sample->root = detectSampleRoot(sample->audio, sample->rate);
    for (int channel = 0; channel < sample->audio.getNumChannels(); ++channel)
        for (int frame = 0; frame < sample->audio.getNumSamples(); ++frame) {
            auto& peak = sample->waveform[(size_t)((int64)frame * sample->waveform.size() / sample->audio.getNumSamples())];
            peak = std::max(peak, std::abs(sample->audio.getSample(channel, frame)));
        }
    return sample;
}

struct Pad {
    File file;
    std::shared_ptr<const Sample> sample;
    int first = 0, last = 0, choke = 0;
    float left = 1, right = 1;
    double rateRatio = 1;
    bool muted = false, gated = false;
    int slot = 0;
    RackZones zones;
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

enum class SamplerKind { legacy, sampler, drums };
class DrumRack : public te::Plugin, private AsyncUpdater {
public:
    explicit DrumRack(te::PluginCreationInfo info, SamplerKind type = SamplerKind::legacy) : Plugin(info), kind(type) {
        if (modern()) {
            state.setProperty("AFM_SAMPLER_VERSION", 2, nullptr);
            const auto specs = samplerParameterSpecs(drums());
            parameters.reserve(specs.size());
            for (const auto& spec : specs)
                parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                    NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [spec](float value) {
                        const auto choices = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                        return choices.isEmpty() ? String(value, spec.step >= 1 ? 0 : 3) + " " + spec.unit
                            : choices[jlimit(0, choices.size() - 1, roundToInt(value))];
                    });
        }
        triggerAsyncUpdate();
    }
    ~DrumRack() override { cancelPendingUpdate(); notifyListenersOfDeletion(); parameters.clear(); }
    static constexpr auto xmlTypeName = drumRackType;
    bool modern() const { return kind != SamplerKind::legacy; }
    bool drums() const { return kind == SamplerKind::drums; }
    String getName() const override { return String::fromUTF8(drums() ? "鼓机" : modern() ? "采样器" : "鼓组采样器"); }
    String getPluginType() override { return drums() ? drumMachineType : modern() ? samplerType : drumRackType; }
    String getSelectableDescription() override { return getName(); }
    bool isSynth() override { return true; }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return !modern(); }
    bool producesAudioWhenNoAudioInput() override { return true; }
    int getNumOutputChannelsGivenInputs(int) override { return drums() ? 64 : 2; }
    BusLayout getBusses() const override {
        if (!modern()) return BusLayout::singleStereoInOut();
        BusLayout layout;
        for (int bus = 0; bus < (drums() ? 32 : 1); ++bus) layout.outputs.push_back(te::ChannelConfiguration::stereo());
        return layout;
    }
    void getChannelNames(StringArray* inputs, StringArray* outputs) override {
        if (!modern()) { Plugin::getChannelNames(inputs, outputs); return; }
        if (inputs) inputs->clear();
        if (outputs) {
            outputs->clear();
            for (int bus = 0; bus < (drums() ? 32 : 1); ++bus) {
                outputs->add("Pad " + String(bus + 1) + " L"); outputs->add("Pad " + String(bus + 1) + " R");
            }
        }
    }
    void initialise(const te::PluginInitialisationInfo&) override {
        handleUpdateNowIfNeeded();
        if (modern()) { const SpinLock::ScopedLockType guard(lock); sampler.prepare(sampleRate); }
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& parameter : parameters) parameter.setFromValueTree(source);
        triggerAsyncUpdate();
    }
    void deinitialise() override { reset(); }
    void reset() override { panic.store(true, std::memory_order_relaxed); }
    void midiPanic() override { reset(); }

    const Pad& pad(int note) {
        handleUpdateNowIfNeeded();
        return kit->pads[(size_t)note];
    }
    void readControls() noexcept {
        if (!modern()) return;
        for (size_t i = 0; i < global.size(); ++i) global[i] = parameters[i].getCurrentValue();
        const auto count = samplerPadSpecs(drums()).size();
        for (int slot = 0; slot < samplerPads; ++slot) {
            controls[(size_t)slot] = samplerDefaults(drums());
            for (size_t i = 0; i < count; ++i)
                controls[(size_t)slot][i] = parameters[samplerGlobalCount + (size_t)slot * count + i].getCurrentValue();
        }
    }
    String parameterId(int slot, int index) const { return "p" + String(slot + 1) + "." + samplerPadSpecs(drums())[(size_t)index].id; }
    int auditionKey(int note) {
        const auto& selected = pad(note);
        if (!modern() || drums()) return note;
        const auto root = getAutomatableParameterByID(parameterId(selected.slot, sampleRoot))->getCurrentValue();
        return jlimit(selected.zones.keys.low, selected.zones.keys.high, roundToInt(root));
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
                if (count > drumRackMaxFrames - frames) continue;
                const auto first = roundToInt((double)node["startSeconds"] * sample->rate);
                const auto last = roundToInt((double)node["endSeconds"] * sample->rate);
                if (first < 0 || last > count || last - first < drumPadMinFrames) continue;
                frames += count;
                pad.sample = std::move(sample);
                pad.first = first;
                pad.last = last;
                pad.rateRatio = std::exp2((double)node["tune"] / 12.0);
                pad.choke = jlimit(0, 16, (int)node["choke"]);
                pad.muted = (bool)node["muted"];
                pad.gated = (bool)node["gated"];
                if (modern()) {
                    pad.slot = jlimit(0, samplerPads - 1, (int)node["slot"]);
                    if (node.hasProperty("zone")) pad.zones = parseRackZones(JSON::parse(node["zone"].toString()));
                }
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
            sampler.reset();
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
        if (modern()) { applySampler(context); return; }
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
    const SamplerKind kind;
    SamplerControls controls{};
    SamplerGlobals global{16, 0, 0};
    std::vector<te::ParameterWithStateValue> parameters;

private:
    void applySampler(const te::PluginRenderContext& context) noexcept {
        readControls();
        context.destBuffer->clear(context.bufferStartSample, context.bufferNumSamples);
        auto* midi = context.bufferForMidiMessages;
        if (panic.exchange(false, std::memory_order_relaxed) || (midi && midi->isAllNotesOff)) sampler.reset();
        int rendered = 0;
        if (midi && midi->size() > 1) midi->sortByTimestamp();
        if (midi) for (const auto& message : *midi) {
            if (!(message.isNoteOnOrOff() || message.isAllNotesOff() || message.isAllSoundOff())) continue;
            const auto at = jlimit(rendered, context.bufferNumSamples, roundToInt((message.getTimeStamp() - context.midiBufferOffset) * sampleRate));
            sampler.render(*context.destBuffer, context.bufferStartSample + rendered, at - rendered, controls, global);
            rendered = at;
            if (message.isNoteOn()) {
                for (int note = 0; note < 128; ++note) {
                    const auto& pad = kit->pads[(size_t)note];
                    if (!pad.sample || (drums() && note != message.getNoteNumber())) continue;
                    const auto mapped = pad.zones.route(message.getNoteNumber(), message.getVelocity(), 0);
                    if (mapped.velocity == 0) continue;
                    const auto& audio = pad.sample->audio;
                    sampler.noteOn(pad.slot, {audio.getReadPointer(0), audio.getReadPointer(audio.getNumChannels() - 1),
                        audio.getNumSamples(), pad.sample->rate}, mapped.pitch, message.getChannel(), mapped.velocity / 127.0f,
                        controls, global, message.getNoteNumber());
                }
            } else if (message.isNoteOff()) sampler.noteOff(message.getNoteNumber(), message.getChannel(), controls);
            else sampler.allNotesOff(message.getChannel());
        }
        sampler.render(*context.destBuffer, context.bufferStartSample + rendered, context.bufferNumSamples - rendered, controls, global);
        // telemetry for the window: level, voices, the sounding keys, the read heads and the live scope (main bus)
        auto& out = *context.destBuffer;
        const int first = context.bufferStartSample, frames = context.bufferNumSamples;
        float blockPeak = 0;
        for (int c = 0; c < std::min(2, out.getNumChannels()); ++c) blockPeak = std::max(blockPeak, out.getMagnitude(c, first, frames));
        meterPeak.store(blockPeak, std::memory_order_relaxed);
        voiceCount.store(sampler.activeVoices(), std::memory_order_relaxed);
        scope.push(out.getReadPointer(0, first), out.getNumChannels() > 1 ? out.getReadPointer(1, first) : nullptr, frames);
        std::array<float, 128> levels{};
        for (const auto& [note, level] : sampler.sounding()) if (note >= 0 && note < 128) levels[(size_t)note] = std::max(level, .0001f);
        for (size_t n = 0; n < levels.size(); ++n) keyLevels[n].store(levels[n], std::memory_order_relaxed);
        const auto heads = sampler.playheads(16);
        headCount.store((int)heads.size(), std::memory_order_relaxed);
        for (size_t h = 0; h < heads.size(); ++h) { headSlots[h].store(heads[h].first, std::memory_order_relaxed); headPositions[h].store(heads[h].second, std::memory_order_relaxed); }
    }
public:
    /** plugin.telemetry for the sampler and drum machine (see DrumRack.h). */
    var statistics(const var& request) {
        juce::Array<var> notes, heads;
        for (int n = 0; n < 128; ++n) if (const auto level = keyLevels[(size_t)n].load(std::memory_order_relaxed); level > 0) notes.add(juce::Array<var>{n, level});
        for (int h = 0, count = headCount.load(std::memory_order_relaxed); h < count; ++h)
            heads.add(juce::Array<var>{headSlots[(size_t)h].load(std::memory_order_relaxed), std::round(headPositions[(size_t)h].load(std::memory_order_relaxed) * 10000.0f) / 10000.0f});
        auto result = object({{"instanceId", itemID.toString()}, {"type", getPluginType()}, {"sampleRate", sampleRate}, {"latencySamples", 0},
            {"voices", voiceCount.load(std::memory_order_relaxed)}, {"peak", meterPeak.load(std::memory_order_relaxed)}, {"notes", notes}, {"playheads", heads}});
        scope.addTo(*result.getDynamicObject(), sampleRate);
        (void)request;
        return result;
    }
private:
    InstrumentScope scope;
    std::atomic<float> meterPeak{0};
    std::atomic<int> voiceCount{0}, headCount{0};
    std::array<std::atomic<float>, 128> keyLevels{};
    std::array<std::atomic<int>, 16> headSlots{};
    std::array<std::atomic<float>, 16> headPositions{};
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
    SamplerEngine sampler;
};

template<SamplerKind Kind> class ModernSampler final : public DrumRack {
public:
    explicit ModernSampler(te::PluginCreationInfo info) : DrumRack(info, Kind) {}
    static constexpr auto xmlTypeName = Kind == SamplerKind::drums ? drumMachineType : samplerType;
};

struct DrumCategory { int note; const char* category; const char* key; };
constexpr DrumCategory libraryPads[]{{36, "kick", "kick"}, {38, "snare", "snare"}, {39, "clap", "clap"},
    {42, "hihat_closed", "hihat_closed"}, {46, "hihat_open", "hihat_open"}, {45, "tom", "tom_low"},
    {47, "tom", "tom_mid"}, {50, "tom", "tom_high"}, {49, "crash", "crash"}, {51, "ride", "ride"},
    {54, "perc", "perc"}, {56, "perc", "perc_aux"}};

bool drumSample(const LibraryItem& item) {
    return item.kind == "oneshot" && item.channels >= 1 && item.channels <= 2
        && item.sampleRate >= 8000 && item.sampleRate <= 192000
        && item.durationSeconds <= drumPadMaxSeconds && item.durationSeconds * item.sampleRate >= drumPadMinFrames;
}

using DrumPool = std::vector<const LibraryItem*>;

struct FolderKit {
    String pack;
    std::map<String, DrumPool> pools;
};

bool completeKit(const FolderKit& kit) {
    return kit.pools.contains("kick") && kit.pools.contains("snare")
        && (kit.pools.contains("hihat_closed") || kit.pools.contains("hihat_open")
            || kit.pools.contains("clap") || kit.pools.contains("tom"));
}

std::map<String, FolderKit> folderKits(const LibraryIndex& index, const String& pack = {}) {
    std::map<String, FolderKit> result;
    for (const auto& [path, item] : index) {
        if ((!pack.isEmpty() && !item.pack.equalsIgnoreCase(pack)) || !drumSample(item)
            || std::none_of(std::begin(libraryPads), std::end(libraryPads), [&](const auto& pad) { return item.category == pad.category; }))
            continue;
        const File root(item.folder);
        const File packRoot = File(path).getParentDirectory() == root ? root : root.getChildFile(item.pack);
        auto folder = File(path).getParentDirectory();
        for (int depth = 0; folder == packRoot || folder.isAChildOf(packRoot); ++depth) {
            const auto words = StringArray::fromTokens(folder.getFileName().toLowerCase(), " _-.", "");
            if (depth <= 1 || words.contains("drums") || words.contains("drum")) {
                auto& kit = result[folder.getFullPathName()];
                kit.pack = item.pack;
                kit.pools[item.category].push_back(&item);
            }
            if (folder == packRoot) break;
            folder = folder.getParentDirectory();
        }
    }
    std::erase_if(result, [](const auto& row) { return !completeKit(row.second); });
    return result;
}

DrumPool padPool(const FolderKit& kit, const DrumCategory& pad) {
    const auto found = kit.pools.find(pad.category);
    if (found == kit.pools.end()) return {};
    auto pool = found->second;
    const auto tomRank = [](const LibraryItem& item) {
        const auto source = File(item.path);
        const auto matches = [&](const String& word) {
            const auto stem = source.getFileNameWithoutExtension().toLowerCase();
            const auto parent = source.getParentDirectory().getFileName().toLowerCase();
            return stem.contains(word) || parent.contains(word);
        };
        if (matches("floor") || matches("low")) return 45;
        if (matches("mid")) return 47;
        if (matches("high")) return 50;
        return 0;
    };
    if (String(pad.category) == "tom") {
        const bool explicitSlot = std::any_of(pool.begin(), pool.end(), [&](auto* item) { return tomRank(*item) == pad.note; });
        std::erase_if(pool, [&](auto* item) {
            return tomRank(*item) != (explicitSlot ? pad.note : 0);
        });
    }
    std::sort(pool.begin(), pool.end(), [](auto* a, auto* b) {
        const auto order = a->filename.compareNatural(b->filename, false);
        return order == 0 ? a->path < b->path : order < 0;
    });
    return pool;
}

using KitSelection = std::vector<std::pair<DrumCategory, const LibraryItem*>>;

KitSelection selectFolderKit(const FolderKit& kit) {
    KitSelection selected;
    std::set<String> used;
    for (const auto& pad : libraryPads) {
        const auto pool = padPool(kit, pad);
        const auto found = std::find_if(pool.begin(), pool.end(), [&](auto* item) { return !used.contains(item->path); });
        const auto* source = found == pool.end() ? nullptr : *found;
        if (source) used.insert(source->path);
        selected.emplace_back(pad, source);
    }
    return selected;
}

DrumRack* rackOn(te::AudioTrack& track) {
    for (auto* plugin : track.pluginList)
        if (auto* rack = dynamic_cast<DrumRack*>(displayedPlugin(*plugin))) return rack;
    return nullptr;
}

var padsSnapshot(DrumRack& rack) {
    Array<var> pads;
    for (const auto& state : rack.state) if (state.hasType(drumPadType)) {
        const auto note = (int)state["note"];
        if (!isPositiveAndBelow(note, 128)) continue;
        const auto& pad = rack.pad(note);
        auto row = object({{"note", note}, {"name", state[te::IDs::name]}, {"file", pad.file.getFullPathName()},
            {"missing", !pad.sample}, {"seconds", pad.sample ? pad.sample->audio.getNumSamples() / pad.sample->rate : 0.0},
            {"gainDb", (double)state["gainDb"]}, {"pan", (double)state["pan"]}, {"tune", (double)state["tune"]}, {"choke", (int)state["choke"]},
            {"startSeconds", (double)state["startSeconds"]}, {"endSeconds", (double)state["endSeconds"]},
            {"muted", (bool)state["muted"]}, {"gated", (bool)state["gated"]}});
        if (state.hasProperty("AFM_LIBRARY_PATH")) {
            row.getDynamicObject()->setProperty("libraryPath", state["AFM_LIBRARY_PATH"]);
            row.getDynamicObject()->setProperty("libraryPack", state["AFM_LIBRARY_PACK"]);
            row.getDynamicObject()->setProperty("libraryCategory", state["AFM_LIBRARY_CATEGORY"]);
        }
        if (rack.modern()) {
            row.getDynamicObject()->setProperty("slot", pad.slot);
            row.getDynamicObject()->setProperty("zone", describeRackZones(pad.zones));
            row.getDynamicObject()->setProperty("detectedRoot", pad.sample ? pad.sample->root.note : 60);
            row.getDynamicObject()->setProperty("detectedFrequency", pad.sample ? pad.sample->root.frequency : 0);
            row.getDynamicObject()->setProperty("sampleRate", pad.sample ? pad.sample->rate : 48000);
            const auto specs = samplerPadSpecs(rack.drums());
            for (size_t index = 0; index < specs.size(); ++index)
                row.getDynamicObject()->setProperty(specs[index].id, rack.getAutomatableParameterByID(rack.parameterId(pad.slot, (int)index))->getCurrentValue());
            row.getDynamicObject()->setProperty("gainDb", row["gain"]);
            row.getDynamicObject()->setProperty("startSeconds", row["start"]);
            row.getDynamicObject()->setProperty("endSeconds", std::min((double)row["end"], (double)row["seconds"]));
            row.getDynamicObject()->setProperty("gated", (double)row["mode"] < .5);
            row.getDynamicObject()->setProperty("muted", (double)row["muted"] >= .5);
            Array<var> waveform;
            if (pad.sample) for (const auto peak : pad.sample->waveform) waveform.add(peak);
            row.getDynamicObject()->setProperty("waveform", waveform);
        }
        pads.add(row);
    }
    auto result = object({{"instanceId", rack.itemID.toString()}, {"pads", pads}});
    if (rack.modern()) {
        result.getDynamicObject()->setProperty("type", rack.getPluginType());
        result.getDynamicObject()->setProperty("version", 2);
        const auto source = rack.state["AFM_SAMPLER_SOURCE"].toString();
        result.getDynamicObject()->setProperty("sourceFile", source.isEmpty() ? String()
            : te::SourceFileReference::findFileFromString(rack.edit, source).getFullPathName());
    }
    return result;
}

void setPad(DrumRack& rack, File project, int note, const var& p, ValueTree previous,
            const LibraryItem* libraryItem = nullptr, bool preserveSettings = false, Array<File>* copied = nullptr) {
    const bool replacing = p.hasProperty("path");
    require(replacing || previous.isValid(), "Load a sample on this drum pad first");
    if (replacing) require(File::isAbsolutePath(stringField(p, "path")), "Use an absolute sample file path");
    const auto source = replacing ? File(stringField(p, "path")) : rack.pad(note).file;
    auto sample = replacing ? readSample(rack.engine, source) : rack.pad(note).sample;
    require(sample || (!p.hasProperty("startSeconds") && !p.hasProperty("endSeconds")), "Replace the missing sample before trimming it");
    const auto frames = sample ? sample->audio.getNumSamples() : 0;
    if (replacing) require(frames <= drumRackMaxFrames - rack.otherFrames(note), "Drum rack sample memory limit reached");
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
    set("tune", p.hasProperty("tune") ? numberField(p, "tune", rack.modern() ? -48 : -24, rack.modern() ? 48 : 24) : (double)previous.getProperty("tune", 0.0));
    set("choke", p.hasProperty("choke") ? integerField(p, "choke", 0, 16) : (int)previous.getProperty("choke", 0));
    const auto first = p.hasProperty("startSeconds") ? numberField(p, "startSeconds", 0, duration)
        : replacing ? (preserveSettings ? jlimit(0.0, duration - drumPadMinFrames / sample->rate,
            (double)previous["startSeconds"]) : 0.0) : (double)previous["startSeconds"];
    const auto last = p.hasProperty("endSeconds") ? numberField(p, "endSeconds", 0, duration)
        : replacing ? (preserveSettings ? jlimit(first + drumPadMinFrames / sample->rate, duration,
            (double)previous["endSeconds"]) : duration) : (double)previous["endSeconds"];
    if (sample) require(roundToInt(last * sample->rate) - roundToInt(first * sample->rate) >= drumPadMinFrames,
        "Leave at least 32 sample frames between trim points");
    set("startSeconds", first);
    set("endSeconds", last);
    std::vector<std::pair<te::AutomatableParameter::Ptr, float>> updates;
    if (rack.modern()) {
        int slot = previous.isValid() ? (int)previous["slot"] : 0;
        if (!previous.isValid()) {
            std::set<int> used;
            for (const auto& child : rack.state) if (child.hasType(drumPadType)) used.insert((int)child["slot"]);
            while (used.contains(slot)) ++slot;
            if (p.hasProperty("slot")) {
                slot = integerField(p, "slot", 0, samplerPads - 1);
                require(!used.contains(slot), "The sampler slot is already occupied");
            }
        }
        require(slot < samplerPads, "Use up to 32 sampler zones or drum pads");
        set("slot", slot);
        if (p.hasProperty("zone")) set("zone", JSON::toString(describeRackZones(parseRackZones(p["zone"])), true));
        const auto defaults = samplerDefaults(rack.drums());
        const auto specs = samplerPadSpecs(rack.drums());
        for (size_t index = 0; !preserveSettings && index < specs.size(); ++index) {
            auto parameter = rack.getAutomatableParameterByID(rack.parameterId(slot, (int)index));
            auto value = previous.isValid() ? parameter->getCurrentExplicitValue() : defaults[index];
            if (replacing && index == sampleRoot) value = (float)sample->root.note;
            if (replacing && (index == sampleStart || index == sampleLoopStart)) value = 0;
            if (replacing && (index == sampleEnd || index == sampleLoopEnd)) value = 30;
            if (index == sampleMode && p.hasProperty("gated") && !p.hasProperty("mode")) value = (bool)p["gated"] ? 0.0f : 1.0f;
            if (p.hasProperty(specs[index].id)) {
                if (index == sampleMode && p["mode"].isString()) {
                    const auto mode = p["mode"].toString();
                    require(mode == "classic" || mode == "one_shot" || mode == "slice", "Unknown sampler mode");
                    value = mode == "classic" ? 0.0f : mode == "one_shot" ? 1.0f : 2.0f;
                } else if (p[specs[index].id].isBool() && specs[index].minimum == 0 && specs[index].maximum == 1)
                    value = (bool)p[specs[index].id] ? 1.0f : 0.0f;
                else value = (float)numberField(p, specs[index].id, specs[index].minimum, specs[index].maximum);
            }
            if (index == sampleGain && p.hasProperty("gainDb")) value = (float)p["gainDb"];
            if (index == sampleStart && p.hasProperty("startSeconds")) value = (float)first;
            if (index == sampleEnd && p.hasProperty("endSeconds")) value = (float)last;
            if (!controllingMacro(rack, parameter->paramID).isEmpty()) {
                require(!p.hasProperty(specs[index].id) && !(index == sampleGain && p.hasProperty("gainDb")),
                    "Sampler parameter is controlled by a macro");
                continue;
            }
            if (value != parameter->getCurrentExplicitValue()) updates.emplace_back(parameter, value);
        }
    }
    auto destination = source;
    if (replacing) {
        const auto assets = project.getChildFile("Assets/Drums");
        require(assets.createDirectory().wasOk(), "Could not create the drum assets folder");
        if (!source.isAChildOf(assets)) {
            destination = assets.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension());
            require(source.copyFileTo(destination), "Could not copy the drum sample into the project");
            if (copied) copied->add(destination);
        }
        set(te::IDs::source, destination.getRelativePathFrom(project));
        for (const auto* property : {"AFM_LIBRARY_PATH", "AFM_LIBRARY_PACK", "AFM_LIBRARY_CATEGORY"})
            next.removeProperty(property, nullptr);
        if (libraryItem) {
            set("AFM_LIBRARY_PATH", libraryItem->path);
            set("AFM_LIBRARY_PACK", libraryItem->pack);
            set("AFM_LIBRARY_CATEGORY", libraryItem->category);
        }
    }
    auto* undo = rack.getUndoManager();
    if (previous.isValid()) previous.copyPropertiesFrom(next, undo);
    else rack.state.appendChild(next, undo);
    for (const auto& [parameter, value] : updates) parameter->setParameter(value, sendNotification);
    rack.setKit(destination, replacing ? std::move(sample) : nullptr);
}
}

var SampleLibrary::kits(const var& params) const {
    Array<var> rows;
    for (const auto& [folder, kit] : folderKits(*index, params.hasProperty("pack") ? stringField(params, "pack") : String())) {
        auto pads = object({});
        auto candidates = object({});
        for (const auto& [pad, item] : selectFolderKit(kit)) if (item) {
            pads.getDynamicObject()->setProperty(pad.key, item->path);
            Array<var> paths;
            for (const auto* option : padPool(kit, pad))
                if (option != item) paths.add(option->path);
            candidates.getDynamicObject()->setProperty(pad.key, paths);
        }
        rows.add(object({{"id", folder}, {"name", File(folder).getFileName()}, {"pack", kit.pack},
            {"folder", folder}, {"pads", pads}, {"candidates", candidates}}));
    }
    return rows;
}

void registerDrumRack(te::Engine& engine) {
    auto& manager = engine.getPluginManager();
    manager.createBuiltInType<DrumRack>();
    manager.createBuiltInType<ModernSampler<SamplerKind::sampler>>();
    manager.createBuiltInType<ModernSampler<SamplerKind::drums>>();
}
bool isDrumRack(const te::Plugin& plugin) { return dynamic_cast<const DrumRack*>(&plugin) != nullptr; }
bool isModernSampler(const te::Plugin& plugin) { const auto* rack = dynamic_cast<const DrumRack*>(&plugin); return rack && rack->modern(); }
bool isDrumMachine(const te::Plugin& plugin) { const auto* rack = dynamic_cast<const DrumRack*>(&plugin); return rack && rack->drums(); }
bool isModernSamplerType(const String& type) { return type == samplerType || type == drumMachineType; }
var samplerStatistics(te::Plugin& plugin, const var& request) {
    auto* rack = dynamic_cast<DrumRack*>(&plugin);
    require(rack != nullptr && rack->modern(), "Choose an AI for Music sampler or drum machine");
    return rack->statistics(request);
}
var samplerSnapshot(te::Plugin& plugin) {
    auto* rack = dynamic_cast<DrumRack*>(&plugin);
    require(rack && rack->modern(), "Choose a sampler or drum machine");
    return padsSnapshot(*rack);
}
ValueTree captureSamplerAssets(te::Plugin& plugin) {
    auto* rack = dynamic_cast<DrumRack*>(&plugin);
    require(rack && rack->modern(), "Choose a modern sampler for a portable preset");
    ValueTree result("SAMPLER_ASSETS");
    std::map<String, int> assets;
    int64 total = 0;
    const auto capture = [&](const File& file) {
        const auto path = file.getFullPathName();
        if (assets.contains(path)) return assets.at(path);
        MemoryBlock data;
        require(file.loadFileAsData(data) && data.getSize() > 0 && data.getSize() <= 256 * 1024 * 1024, "Sampler preset source is missing or too large");
        total += (int64)data.getSize();
        require(total <= 256 * 1024 * 1024, "Sampler preset assets exceed the preset size limit");
        const auto index = (int)assets.size();
        assets.emplace(path, index);
        auto state = te::createValueTree("SAMPLE_ASSET", "filename", file.getFileName(), "data", var(data));
        result.appendChild(state, nullptr);
        return index;
    };
    for (const auto& node : rack->state) if (node.hasType(drumPadType)) {
        const auto& sample = rack->pad((int)node["note"]);
        auto state = node.createCopy();
        state.setProperty("assetIndex", capture(sample.file), nullptr);
        state.removeProperty(te::IDs::source, nullptr);
        result.appendChild(state, nullptr);
    }
    const auto original = te::SourceFileReference::findFileFromString(rack->edit, rack->state["AFM_SAMPLER_SOURCE"].toString());
    if (original.existsAsFile()) result.setProperty("originalAsset", capture(original), nullptr);
    return result;
}
void restoreSamplerAssets(te::Plugin& plugin, const ValueTree& source, const File& project) {
    if (!source.isValid()) return;
    auto* rack = dynamic_cast<DrumRack*>(&plugin);
    require(rack && rack->modern() && source.hasType("SAMPLER_ASSETS"), "Invalid sampler preset assets");
    std::vector<ValueTree> assets, pads;
    std::set<int> notes, slots;
    int64 total = 0;
    for (const auto& node : source) {
        if (node.hasType("SAMPLE_ASSET")) {
            const auto* data = node["data"].getBinaryData();
            require(data && data->getSize() > 0 && data->getSize() <= 256 * 1024 * 1024, "Invalid sampler preset file");
            total += (int64)data->getSize();
            require(total <= 256 * 1024 * 1024 && assets.size() <= 32, "Sampler preset assets exceed their limits");
            assets.push_back(node);
        } else {
            require(node.hasType(drumPadType) && pads.size() < samplerPads, "Invalid sampler preset pad");
            const int note = node["note"], slot = node["slot"];
            require(isPositiveAndBelow(note, 128) && isPositiveAndBelow(slot, samplerPads)
                && notes.insert(note).second && slots.insert(slot).second, "Invalid sampler preset pad mapping");
            if (node.hasProperty("zone")) parseRackZones(JSON::parse(node["zone"].toString()));
            pads.push_back(node);
        }
    }
    for (const auto& node : pads) require(isPositiveAndBelow((int)node["assetIndex"], (int)assets.size()), "Invalid sampler preset file reference");
    const auto folder = project.getChildFile("Assets/Drums/Preset-" + Uuid().toString());
    require(folder.createDirectory().wasOk(), "Could not create preset sample Assets");
    std::vector<File> files;
    for (size_t index = 0; index < assets.size(); ++index) {
        const auto filename = File::createLegalFileName(assets[index]["filename"].toString());
        require(filename.isNotEmpty(), "Invalid preset sample filename");
        const auto file = folder.getChildFile(String((int)index) + "-" + filename);
        const auto& data = *assets[index]["data"].getBinaryData();
        require(file.replaceWithData(data.getData(), data.getSize()), "Could not restore a preset sample");
        readSample(rack->engine, file);
        files.push_back(file);
    }
    for (int index = rack->state.getNumChildren(); --index >= 0;)
        if (rack->state.getChild(index).hasType(drumPadType)) rack->state.removeChild(index, rack->getUndoManager());
    for (const auto& node : pads) {
        auto state = node.createCopy();
        state.setProperty(te::IDs::source, files[(size_t)(int)node["assetIndex"]].getRelativePathFrom(project), nullptr);
        state.removeProperty("assetIndex", nullptr);
        rack->state.appendChild(state, rack->getUndoManager());
    }
    const auto original = source.getProperty("originalAsset", -1);
    rack->state.setProperty("AFM_SAMPLER_SOURCE", isPositiveAndBelow((int)original, (int)files.size())
        ? files[(size_t)(int)original].getRelativePathFrom(project) : String(), rack->getUndoManager());
    rack->setKit();
}
void addSamplerParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (!isModernSampler(plugin)) return;
    for (const auto& spec : samplerParameterSpecs(isDrumMachine(plugin))) if (id == spec.id) {
        row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum); row.setProperty("step", spec.step);
        row.setProperty("defaultValue", spec.initial); row.setProperty("unit", spec.unit);
        Array<var> choices;
        for (const auto& choice : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) choices.add(choice);
        row.setProperty("choices", choices);
        break;
    }
}
var benchmarkSamplerWrappers(Session& session) {
    constexpr int block = 128, blocks = 4000, warmup = 200;
    constexpr double rate = 48000;
    AudioBuffer<float> source(2, 24000);
    for (int channel = 0; channel < 2; ++channel) for (int frame = 0; frame < source.getNumSamples(); ++frame)
        source.setSample(channel, frame, (float)(.2 * std::sin(MathConstants<double>::twoPi * (440 + channel * 110) * frame / rate)));
    const auto file = session.root.getChildFile(".runtime/sampler-benchmark.wav");
    {
        std::unique_ptr<OutputStream> stream = file.createOutputStream();
        WavAudioFormat wav;
        const auto options = AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(32)
            .withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint);
        auto writer = wav.createWriterFor(stream, options);
        require(writer && writer->writeFromAudioSampleBuffer(source, 0, source.getNumSamples()), "Could not prepare sampler CPU fixture");
    }
    Array<var> rows;
    for (const bool drums : {false, true}) for (int variant = 0; variant < 2; ++variant) {
        auto plugin = session.edit->getPluginCache().createNewPlugin(drums ? drumMachineType : samplerType, {});
        auto* rack = dynamic_cast<DrumRack*>(plugin.get());
        require(rack != nullptr, "Could not create sampler benchmark plugin");
        const int count = variant ? 16 : 1;
        for (int slot = 0; slot < count; ++slot) {
            auto fields = object({{"path", file.getFullPathName()}, {"root", 69}});
            if (variant) {
                auto* values = fields.getDynamicObject();
                values->setProperty("mode", "classic"); values->setProperty("loop", true); values->setProperty("sustain", 1.0);
                values->setProperty("filter", 1); values->setProperty("cutoff", 1000 + slot * 150);
                values->setProperty("filterAmount", 2.0); values->setProperty("filterSustain", .3);
            }
            setPad(*rack, session.projectFolder, drums ? 36 + slot : 60 + slot, fields, {});
            if (!drums && variant) {
                auto node = rack->state.getChildWithProperty("note", 60 + slot);
                node.setProperty("zone", JSON::toString(object({{"keys", object({{"low", 69 + slot}, {"high", 69 + slot}})}}), true), nullptr);
            }
        }
        rack->setKit();
        plugin->baseClassInitialise({te::TimePosition::fromSeconds(0), rate, block});
        rack->readControls();
        const auto controls = rack->controls;
        const auto global = rack->global;
        SamplerEngine reference;
        reference.prepare(rate);
        AudioBuffer<float> audio(drums ? 64 : 2, block), expected(drums ? 64 : 2, block);
        te::MidiMessageArray midi;
        std::vector<double> timings, dspTimings;
        double maximumDelta = 0;
        const auto scale = 1.e6 / Time::getHighResolutionTicksPerSecond();
        for (int index = 0; index < blocks + warmup; ++index) {
            midi.clear(); audio.clear(); expected.clear();
            if ((variant && index == 0) || (!variant && index % 128 == 0)) {
                for (int slot = 0; slot < count; ++slot) midi.addMidiMessage(MidiMessage::noteOn(1, drums ? 36 + slot : 69 + slot, (uint8)127), 0);
            }
            if (!variant && index % 128 == 96) midi.addMidiMessage(MidiMessage::noteOff(1, drums ? 36 : 69), 0);
            const te::PluginRenderContext context(&audio, 0, block, &midi, 0,
                te::TimeRange(te::TimePosition::fromSeconds(index * block / rate), te::TimePosition::fromSeconds((index + 1) * block / rate)),
                true, false, false, false);
            auto started = Time::getHighResolutionTicks();
            plugin->applyToBufferWithAutomation(context);
            const auto wrapperMicros = (Time::getHighResolutionTicks() - started) * scale;
            started = Time::getHighResolutionTicks();
            for (const auto& message : midi) {
                if (message.isNoteOn()) {
                    const int slot = message.getNoteNumber() - (drums ? 36 : 69);
                    const auto& pad = rack->pad((drums ? 36 : 60) + slot);
                    const auto& samples = pad.sample->audio;
                    reference.noteOn(slot, {samples.getReadPointer(0), samples.getReadPointer(1), samples.getNumSamples(), rate},
                        message.getNoteNumber(), 1, 1, controls, global);
                } else if (message.isNoteOff()) reference.noteOff(message.getNoteNumber(), 1, controls);
            }
            reference.render(expected, 0, block, controls, global);
            const auto dspMicros = (Time::getHighResolutionTicks() - started) * scale;
            if (index >= warmup) { timings.push_back(wrapperMicros); dspTimings.push_back(dspMicros); }
            for (int channel = 0; channel < audio.getNumChannels(); ++channel) for (int frame = 0; frame < block; ++frame)
                maximumDelta = std::max(maximumDelta, (double)std::abs(audio.getSample(channel, frame) - expected.getSample(channel, frame)));
        }
        plugin->baseClassDeinitialise();
        std::sort(timings.begin(), timings.end()); std::sort(dspTimings.begin(), dspTimings.end());
        rows.add(object({{"type", drums ? drumMachineType : samplerType}, {"variant", variant}, {"voices", count},
            {"wrapperMedianMicros", timings[blocks / 2]}, {"wrapperP95Micros", timings[blocks * 95 / 100]},
            {"wrapperMaximumMicros", timings.back()}, {"dspMedianMicros", dspTimings[blocks / 2]}, {"maximumAudioDelta", maximumDelta}}));
    }
    return object({{"sampleRate", rate}, {"blockSize", block}, {"results", rows},
        {"scope", "Complete te::Plugin::applyToBufferWithAutomation, parameter dispatch, output clearing, MIDI dispatch and sampler DSP; paired sample-exact reference"}});
}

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
            target->playGuideNote(rack->auditionKey(cue.note), te::MidiChannel(1), cue.velocity, true, true, true);
}

var Session::executeDrumRack(const String& method, const var& p) {
    if (method == "sampler.get") return samplerSnapshot(*plugin(stringField(p, "instanceId")));
    if (method == "drum.kit_list") return Array<var>{object({{"id", 808}, {"name", "808 风格"}}), object({{"id", 909}, {"name", "909 风格"}})};
    if (method == "sampler.upload") {
        const auto phase = stringField(p, "phase");
        if (phase == "begin") {
            require(sampleUploads.size() < 4, "Finish the active sample uploads first");
            const auto bytes = (int64)integerField(p, "bytes", 1, 64 * 1024 * 1024);
            const auto filename = File::createLegalFileName(stringField(p, "filename"));
            require(filename.isNotEmpty() && filename.length() <= 120, "Choose a sample filename of up to 120 characters");
            const auto id = Uuid().toString();
            const auto folder = root.getChildFile(".runtime/sampler-upload");
            require(folder.createDirectory().wasOk(), "Could not create the upload folder");
            const auto file = folder.getChildFile(id + "-" + filename);
            require(file.create().wasOk(), "Could not create the sample upload");
            sampleUploads.emplace(id, SampleUpload{file, bytes, 0});
            return object({{"uploadId", id}, {"received", 0}});
        }
        const auto id = stringField(p, "uploadId");
        auto found = sampleUploads.find(id);
        if (phase == "cancel") {
            if (found != sampleUploads.end()) { found->second.file.deleteFile(); sampleUploads.erase(found); }
            return true;
        }
        require(found != sampleUploads.end(), "Sample upload is unavailable");
        auto& upload = found->second;
        if (phase == "chunk") {
            const auto encoded = stringField(p, "dataBase64");
            require(encoded.length() <= ((512 * 1024 + 2) / 3) * 4, "Use a base64 upload chunk of up to 512 KiB");
            MemoryOutputStream decoded;
            require(Base64::convertFromBase64(decoded, encoded) && decoded.getDataSize() > 0 && decoded.getDataSize() <= 512 * 1024,
                "Use a base64 upload chunk of up to 512 KiB");
            const auto data = decoded.getMemoryBlock();
            const auto offset = (int64)integerField(p, "offset", 0, (int)upload.bytes);
            require(offset + (int64)data.getSize() <= upload.bytes, "Upload exceeds its declared size");
            if (offset < upload.received) {
                MemoryBlock previous(data.getSize());
                FileInputStream input(upload.file);
                require(offset + (int64)data.getSize() <= upload.received && input.setPosition(offset)
                    && input.read(previous.getData(), (int)data.getSize()) == (int)data.getSize() && previous == data,
                    "Repeated upload chunk differs from the received bytes");
            } else {
                require(offset == upload.received, "Upload chunks must arrive in order");
                FileOutputStream output(upload.file);
                require(output.openedOk() && output.setPosition(offset), "Could not append the sample upload");
                const auto written = output.write(data.getData(), data.getSize());
                output.flush();
                if (!written || output.getStatus().failed()) {
                    output.setPosition(offset); output.truncate();
                    require(false, "Could not write the sample upload");
                }
                upload.received += (int64)data.getSize();
            }
        } else require(phase == "end", "Unknown sample upload phase");
        if (phase == "end") require(upload.received == upload.bytes, "Sample upload is incomplete");
        return object({{"uploadId", id}, {"received", upload.received}, {"path", upload.file.getFullPathName()},
            {"ready", upload.received == upload.bytes}});
    }
    const auto sourceFile = [&] {
        if (p.hasProperty("uploadId")) {
            const auto found = sampleUploads.find(stringField(p, "uploadId"));
            require(found != sampleUploads.end() && found->second.received == found->second.bytes, "Sample upload is incomplete or unavailable");
            return found->second.file;
        }
        require(File::isAbsolutePath(stringField(p, "path")), "Use an absolute sample path");
        return File(stringField(p, "path"));
    };
    if (method == "sampler.slice_preview") {
        const auto source = sourceFile();
        std::unique_ptr<AudioFormatReader> reader(te::AudioFileUtils::createReaderFor(engine, source));
        require(reader && reader->numChannels <= 2 && reader->sampleRate >= 8000 && reader->sampleRate <= 192000
            && reader->lengthInSamples >= drumPadMinFrames && reader->lengthInSamples <= reader->sampleRate * drumPadMaxSeconds,
            "Choose a mono or stereo sample up to 30 seconds long");
        if (!transientAnalysis) transientAnalysis = std::make_unique<TransientAnalysis>();
        return transientAnalysis->inspect(source, reader->sampleRate, 0, reader->lengthInSamples,
            p.hasProperty("sensitivity") ? numberField(p, "sensitivity", 0, 1) : .5,
            p.hasProperty("gapMs") ? numberField(p, "gapMs", 1, 1000) : 30);
    }
    if (method == "sampler.load") {
        require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(), "Stop playback before loading a sample");
        const auto source = sourceFile();
        const auto sample = readSample(engine, source);
        const auto mode = p.hasProperty("mode") ? stringField(p, "mode") : String("classic");
        require(mode == "classic" || mode == "one_shot" || mode == "slice", "Unknown sampler mode");
        std::vector<int> boundaries{0};
        if (mode == "slice") {
            auto preview = executeDrumRack("sampler.slice_preview", p);
            require(preview["status"].toString() == "ready", "Wait for sampler.slice_preview before loading slices");
            for (const auto& marker : *preview["markers"].getArray()) {
                const auto frame = roundToInt((double)marker["sourceSeconds"] * sample->rate);
                if (frame - boundaries.back() >= drumPadMinFrames && sample->audio.getNumSamples() - frame >= drumPadMinFrames) {
                    require(boundaries.size() < samplerPads, "Use up to 32 detected slices; reduce sensitivity or increase gapMs");
                    boundaries.push_back(frame);
                }
            }
        }
        boundaries.push_back(sample->audio.getNumSamples());
        te::AudioTrack* target = nullptr;
        DrumRack* rack = nullptr;
        if (p.hasProperty("instanceId")) {
            rack = dynamic_cast<DrumRack*>(plugin(stringField(p, "instanceId")));
            require(rack && rack->modern(), "Choose a sampler or drum machine");
            target = deviceOwnerTrack(*rack);
        } else if (p.hasProperty("trackId")) { target = track(stringField(p, "trackId")); rack = rackOn(*target); }
        if (target) {
            requireEditableClips(*target);
            require(!isMixerTrack(*target), "Choose an instrument track for a sampler");
            if (!rack || !rack->modern()) {
                const auto slots = userPlugins(target->pluginList);
                for (auto* slot : slots) if (isInstrumentSlot(*slot))
                    executePlugins("plugin.remove", object({{"instanceId", displayedPlugin(*slot)->itemID.toString()}}));
                rack = nullptr;
            }
        }
        if (!rack) {
            auto added = executePlugins("plugin.builtin", target ? object({{"trackId", target->itemID.toString()}, {"type", samplerType}})
                : object({{"newTrack", true}, {"type", samplerType}, {"name", source.getFileNameWithoutExtension()}}));
            target = track(added["trackId"].toString()); rack = rackOn(*target);
        }
        require(target && rack && rack->modern(), "Choose an editable sampler instrument track");
        requireEditableClips(*target);
        const auto firstNote = p.hasProperty("note") ? integerField(p, "note", 0, 127) : mode == "slice" || rack->drums() ? 36 : 60;
        require(firstNote + (int)boundaries.size() - 2 <= 127, "Slice notes exceed the MIDI range");
        if (mode == "slice" || (p.hasProperty("replaceAll") && boolField(p, "replaceAll"))) {
            for (int index = rack->state.getNumChildren(); --index >= 0;)
                if (rack->state.getChild(index).hasType(drumPadType)) rack->state.removeChild(index, rack->getUndoManager());
            rack->setKit();
        }
        const auto assets = projectFolder.getChildFile("Assets/Drums");
        require(assets.createDirectory().wasOk(), "Could not create the sampler assets folder");
        auto original = source;
        if (!source.isAChildOf(assets)) {
            original = assets.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension());
            require(source.copyFileTo(original), "Could not copy the sample into project Assets");
        }
        rack->state.setProperty("AFM_SAMPLER_SOURCE", original.getRelativePathFrom(projectFolder), rack->getUndoManager());
        File sliceFolder;
        if (mode == "slice" && boundaries.size() > 2) {
            sliceFolder = assets.getChildFile("Slices-" + Uuid().toString());
            require(sliceFolder.createDirectory().wasOk(), "Could not create the slice assets folder");
            const auto prepared = root.getChildFile(".runtime/sampler-slices-" + Uuid().toString() + ".wav");
            const ScopeGuard cleanup([&] { prepared.deleteFile(); });
            {
                std::unique_ptr<OutputStream> stream = prepared.createOutputStream();
                WavAudioFormat wav;
                const auto options = AudioFormatWriterOptions{}.withSampleRate(sample->rate).withNumChannels(sample->audio.getNumChannels())
                    .withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint);
                auto writer = wav.createWriterFor(stream, options);
                require(writer && writer->writeFromAudioSampleBuffer(sample->audio, 0, sample->audio.getNumSamples()), "Could not prepare the slice source");
            }
            std::unique_ptr<AudioFormatReader> reader(te::AudioFileUtils::createReaderFor(engine, prepared));
            String counts("0");
            for (size_t index = 1; index < boundaries.size(); ++index) counts += "," + String(boundaries[index] - boundaries[index - 1]);
            writeSlicePadFiles(*reader, sliceFolder, counts);
        }
        for (size_t index = 1; index < boundaries.size(); ++index) {
            const auto note = firstNote + (int)index - 1;
            auto fields = object({{"path", sliceFolder == File() ? original.getFullPathName()
                : sliceFolder.getChildFile("Slice-" + String((int)index).paddedLeft('0', 2) + ".wav").getFullPathName()}, {"mode", mode}});
            if (mode == "slice") {
                fields.getDynamicObject()->setProperty("keyTrack", false);
                fields.getDynamicObject()->setProperty("zone", object({{"keys", object({{"low", note}, {"high", note}})}}));
            } else if (p.hasProperty("zone")) fields.getDynamicObject()->setProperty("zone", p["zone"]);
            if (p.hasProperty("root")) fields.getDynamicObject()->setProperty("root", integerField(p, "root", 0, 127));
            if (mode != "slice" && p.hasProperty("slot")) fields.getDynamicObject()->setProperty("slot", integerField(p, "slot", 0, samplerPads - 1));
            setPad(*rack, projectFolder, note, fields, rack->state.getChildWithProperty("note", note));
        }
        if (p.hasProperty("uploadId")) {
            auto found = sampleUploads.find(p["uploadId"].toString());
            found->second.file.deleteFile(); sampleUploads.erase(found);
        }
        return object({{"trackId", target->itemID.toString()}, {"instanceId", rack->itemID.toString()}, {"sampler", padsSnapshot(*rack)}});
    }
    auto* target = track(stringField(p, "trackId"));
    auto* rack = rackOn(*target);
    if (method == "drum.kit_from_library" || method == "drum.kit_load_folder"
        || method == "drum.pad_candidates" || method == "drum.pad_replace") {
        auto& library = sampleLibrary();
        const auto requestedPack = p.hasProperty("pack") ? stringField(p, "pack") : String();
        const auto trackId = target->itemID.toString();
        if (method == "drum.pad_candidates") {
            const int note = integerField(p, "note", 0, 127);
            const auto previous = rack ? rack->state.getChildWithProperty("note", note) : ValueTree();
            auto category = previous.getProperty("AFM_LIBRARY_CATEGORY").toString();
            if (category.isEmpty()) for (const auto& mapping : libraryPads)
                if (mapping.note == note) category = mapping.category;
            require(category.isNotEmpty(), "This pad has no library category");
            const auto priority = requestedPack.isNotEmpty() ? requestedPack : previous.getProperty("AFM_LIBRARY_PACK").toString();
            const int limit = p.hasProperty("limit") ? integerField(p, "limit", 1, 1000) : 50;
            Array<var> items;
            const auto kitId = rack ? rack->state["AFM_LIBRARY_KIT"].toString() : String();
            if (kitId.isNotEmpty() && requestedPack.isEmpty()) {
                const auto kits = folderKits(*library.index, previous.getProperty("AFM_LIBRARY_PACK").toString());
                const auto kit = kits.find(kitId);
                if (kit != kits.end()) {
                    for (const auto& pad : libraryPads) if (pad.note == note && category == pad.category) {
                        for (const auto* item : padPool(kit->second, pad))
                            if (items.size() < limit) items.add(library.item(*item));
                        return object({{"trackId", trackId}, {"note", note}, {"category", category}, {"items", items}});
                    }
                }
            }
            for (bool preferred : {true, false}) {
                for (const auto& [path, item] : *library.index) if (items.size() < limit &&
                    item.category == category && drumSample(item) && (item.pack.equalsIgnoreCase(priority) == preferred))
                    items.add(library.item(item));
                if (items.size() >= limit) break;
            }
            return object({{"trackId", trackId}, {"note", note}, {"category", category}, {"items", items}});
        }
        requireEditableClips(*target);
        require(!isMixerTrack(*target), "Choose an audio or instrument track for the drum machine");
        require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(),
            "Stop playback before changing drum pads");
        if (method == "drum.pad_replace") {
            require(rack, "This track has no drum rack");
            const int note = integerField(p, "note", 0, 127);
            const auto previous = rack->state.getChildWithProperty("note", note);
            require(previous.isValid(), "Load a sample on this drum pad first");
            const auto path = stringField(p, "path");
            require(File::isAbsolutePath(path), "Use an absolute sample path");
            const auto found = library.index->find(File(path).getFullPathName());
            require(found != library.index->end() && drumSample(found->second), "Choose an indexed one-shot sample");
            setPad(*rack, projectFolder, note, object({{"path", found->second.path}}), previous, &found->second, true);
            return padsSnapshot(*rack);
        }

        String pack = requestedPack;
        String kitId;
        int seed = 0;
        KitSelection selected;
        if (method == "drum.kit_load_folder") {
            kitId = stringField(p, "kitId");
            const auto kits = folderKits(*library.index);
            const auto kit = kits.find(kitId);
            require(kit != kits.end(), "Drum kit is not in the sample library");
            pack = kit->second.pack;
            selected = selectFolderKit(kit->second);
        } else {
            const auto style = p.hasProperty("style") ? stringField(p, "style") : String();
            seed = p.hasProperty("seed") ? integerField(p, "seed", 0, std::numeric_limits<int>::max()) : 0;
            const auto styleMatch = [&](const LibraryItem& item) {
                if (style.isEmpty()) return false;
                if (item.pack.containsIgnoreCase(style) || item.filename.containsIgnoreCase(style)) return true;
                const auto flags = library.annotations.getDynamicObject()->getProperty(Identifier(item.path));
                if (const auto* tags = flags["tags"].getArray())
                    for (const auto& tag : *tags) if (tag.toString().containsIgnoreCase(style)) return true;
                return false;
            };
            std::map<String, std::vector<const LibraryItem*>> candidates;
            std::map<String, std::set<String>> packCoverage;
            std::set<String> stylePacks;
            for (const auto& [path, item] : *library.index) {
                if (!drumSample(item) || std::none_of(std::begin(libraryPads), std::end(libraryPads),
                        [&](const auto& slot) { return item.category == slot.category; })) continue;
                candidates[item.category].push_back(&item);
                packCoverage[item.pack].insert(item.category);
                if (styleMatch(item)) stylePacks.insert(item.pack);
            }
            require(!candidates.empty(), "Scan a sample pack containing drum one-shots first");
            if (pack.isEmpty()) {
                require(!packCoverage.empty(), "No drum sample packs found");
                const auto best = std::max_element(packCoverage.begin(), packCoverage.end(), [&](const auto& a, const auto& b) {
                    if (stylePacks.contains(a.first) != stylePacks.contains(b.first)) return stylePacks.contains(b.first);
                    return a.second.size() < b.second.size();
                });
                pack = best->first;
            }
            std::set<String> used;
            for (const auto& mapping : libraryPads) {
                auto pool = candidates[mapping.category];
                if (pool.empty()) { selected.emplace_back(mapping, nullptr); continue; }
                const auto priority = [&](const LibraryItem* item) {
                    return 4 * item->pack.equalsIgnoreCase(pack) + 2 * !used.contains(item->path) + styleMatch(*item);
                };
                const auto best = priority(*std::max_element(pool.begin(), pool.end(), [&](auto* a, auto* b) {
                    return priority(a) < priority(b);
                }));
                std::erase_if(pool, [&](auto* item) { return priority(item) != best; });
                const auto* choice = pool[((size_t)seed + (size_t)mapping.note) % pool.size()];
                selected.emplace_back(mapping, choice);
                used.insert(choice->path);
            }
        }
        if (!rack || !rack->drums()) {
            const auto slots = userPlugins(target->pluginList);
            for (auto* slot : slots) if (isInstrumentSlot(*slot))
                executePlugins("plugin.remove", object({{"instanceId", displayedPlugin(*slot)->itemID.toString()}}));
            auto created = edit->getPluginCache().createNewPlugin(drumMachineType, {});
            rack = dynamic_cast<DrumRack*>(created.get());
            require(rack && target->pluginList.canInsertPlugin(), "Could not create a drum machine");
            target->pluginList.insertPlugin(created, pluginInsertIndex(target->pluginList, 0), nullptr);
            seedParameterState(*rack);
            target->state.setProperty("AFM_KIND", "instrument", &edit->getUndoManager());
            if (!target->state.hasProperty("AFM_INPUT"))
                target->state.setProperty("AFM_INPUT", allMidiInputId, &edit->getUndoManager());
        }
        auto* undo = rack->getUndoManager();
        for (int index = rack->state.getNumChildren(); --index >= 0;)
            if (rack->state.getChild(index).hasType(drumPadType)) rack->state.removeChild(index, undo);
        rack->state.removeProperty("AFM_FACTORY_KIT", undo);
        if (kitId.isEmpty()) rack->state.removeProperty("AFM_LIBRARY_KIT", undo);
        else rack->state.setProperty("AFM_LIBRARY_KIT", kitId, undo);
        rack->setKit();
        Array<var> assignments;
        Array<File> copied;
        try {
            for (const auto& [mapping, source] : selected) {
                if (source)
                    setPad(*rack, projectFolder, mapping.note, object({{"path", source->path},
                        {"choke", String(mapping.category).startsWith("hihat_") ? 1 : 0}}), {}, source, false, &copied);
                assignments.add(object({{"note", mapping.note}, {"category", mapping.category},
                    {"path", source ? var(source->path) : var()}, {"pack", source ? var(source->pack) : var()},
                    {"fallback", source && !source->pack.equalsIgnoreCase(pack)}}));
            }
        } catch (...) {
            for (const auto& file : copied) file.deleteFile();
            throw;
        }
        auto result = object({{"trackId", trackId}, {"instanceId", rack->itemID.toString()}, {"pack", pack}, {"seed", seed}, {"pads", assignments}});
        if (kitId.isNotEmpty()) result.getDynamicObject()->setProperty("kitId", kitId);
        return result;
    }
    require(rack, "This track has no drum rack");
    if (method == "drum.rack_get") return padsSnapshot(*rack);
    requireEditableClips(*target);
    require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(), "Stop playback before changing or auditioning drum pads");
    if (method == "drum.kit_load") {
        require(rack->drums(), "Choose the drum machine for synthetic kits");
        const auto style = integerField(p, "kit", 808, 909);
        require(style == 808 || style == 909, "Choose kit 808 or 909");
        const auto sounds = generateSyntheticKit(projectFolder.getChildFile("Assets/Drums/Factory-" + String(style)), style);
        for (int index = rack->state.getNumChildren(); --index >= 0;)
            if (rack->state.getChild(index).hasType(drumPadType)) rack->state.removeChild(index, rack->getUndoManager());
        rack->setKit();
        for (const auto& sound : sounds) setPad(*rack, projectFolder, sound.note,
            object({{"path", sound.file.getFullPathName()}, {"name", sound.name}, {"choke", sound.choke}}), {});
        rack->state.removeProperty("AFM_LIBRARY_KIT", rack->getUndoManager());
        rack->state.setProperty("AFM_FACTORY_KIT", style, rack->getUndoManager());
        return padsSnapshot(*rack);
    }
    if (method == "drum.outputs_activate" || method == "drum.pad_send_set") {
        require(rack->drums(), "Choose the drum machine for per-pad outputs");
        Array<var> indices;
        for (const auto& node : rack->state) if (node.hasType(drumPadType)) {
            const auto slot = (int)node["slot"];
            if (slot > 0) indices.add(slot);
            rack->getAutomatableParameterByID(rack->parameterId(slot, sampleOutput))->setParameter((float)slot, sendNotification);
        }
        te::Plugin::Ptr keepAlive(rack);
        const auto outputs = setInstrumentOutputs(object({{"instanceId", rack->itemID.toString()}, {"busIndices", indices}}));
        if (method == "drum.outputs_activate") return outputs;
        const auto note = integerField(p, "note", 0, 127);
        const auto node = rack->state.getChildWithProperty("note", note);
        require(node.isValid(), "Load a sample on this pad before adding a send");
        for (const auto& bus : *outputs["outputBuses"].getArray()) if ((int)bus["index"] == (int)node["slot"])
            return executeRouting("routing.send_set", object({{"trackId", bus["trackId"]}, {"returnId", stringField(p, "returnId")},
                {"db", numberField(p, "db", -100, 6)}}));
        require(false, "The pad output channel is unavailable");
    }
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
        if (live) target->playGuideNote(rack->auditionKey(note), te::MidiChannel(1), velocity, true, true, true);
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
        require(previous.isValid() || count < drumPadLimit, "Use up to 32 pads in one drum rack");
        setPad(*rack, projectFolder, note, p, previous);
    }
    return padsSnapshot(*rack);
}
}
