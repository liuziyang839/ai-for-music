#include "ChordPads.h"
#include "Commands.h"
#include "Harmony.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace afm {
using namespace juce;

namespace {
const Identifier settingsProperty("AFM_CHORD_PADS");
const Identifier presetType("AFM_CHORD_PADS_PRESET");

struct QualitySpec {
    const char* id;
    const char* suffix;
    std::vector<int> steps;
};

const std::vector<QualitySpec>& qualityTable() {
    static const std::vector<QualitySpec> table{
        {"major", "", {0, 4, 7}},
        {"minor", "m", {0, 3, 7}},
        {"diminished", "dim", {0, 3, 6}},
        {"augmented", "aug", {0, 4, 8}},
        {"sus2", "sus2", {0, 2, 7}},
        {"sus4", "sus4", {0, 5, 7}},
        {"power", "5", {0, 7}},
        {"sixth", "6", {0, 4, 7, 9}},
        {"minor6", "m6", {0, 3, 7, 9}},
        {"dominant7", "7", {0, 4, 7, 10}},
        {"major7", "maj7", {0, 4, 7, 11}},
        {"minor7", "m7", {0, 3, 7, 10}},
        {"half_diminished7", "m7b5", {0, 3, 6, 10}},
        {"diminished7", "dim7", {0, 3, 6, 9}},
        {"minor_major7", "mMaj7", {0, 3, 7, 11}},
        {"add9", "add9", {0, 4, 7, 14}},
        {"dominant9", "9", {0, 4, 7, 10, 14}},
        {"major9", "maj9", {0, 4, 7, 11, 14}},
        {"minor9", "m9", {0, 3, 7, 10, 14}},
    };
    return table;
}

int findQualityIndex(const String& id) {
    const auto& table = qualityTable();
    for (size_t i = 0; i < table.size(); ++i)
        if (id == table[i].id) return (int)i;
    return -1;
}

const QualitySpec& qualityAt(int index) {
    const auto& table = qualityTable();
    return table[(size_t)std::clamp(index, 0, (int)table.size() - 1)];
}

const QualitySpec& findQuality(const String& id) {
    const int idx = findQualityIndex(id);
    require(idx >= 0, "Unknown chord quality");
    return qualityTable()[(size_t)idx];
}

String toneName(int pc) {
    static const char* const names[12]{
        "C", "C\xe2\x99\xaf", "D", "E\xe2\x99\xad", "E", "F",
        "F\xe2\x99\xaf", "G", "A\xe2\x99\xad", "A", "B\xe2\x99\xad", "B"
    };
    return String::fromUTF8(names[((pc % 12) + 12) % 12]);
}

int rangeInt(const var& v, const String& name, int lo, int hi) {
    const String msg = name + " must be an integer between " + String(lo) + " and " + String(hi);
    require(!v.isVoid() && !v.isUndefined() && !v.isBool() && (v.isInt() || v.isInt64() || v.isDouble()), msg);
    const double d = (double)v;
    require(std::isfinite(d) && d == std::floor(d) && d >= (double)lo && d <= (double)hi, msg);
    return (int)d;
}

ChordPad parsePad(const var& v) {
    require(v.isObject(), "Each pad must be an object");
    ChordPad pad;
    pad.root = rangeInt(v["root"], "Pad root", 0, 11);
    require(v["quality"].isString(), "Unknown chord quality");
    pad.quality = v["quality"].toString();
    const auto& q = findQuality(pad.quality);
    if (v.hasProperty("inversion") && !v["inversion"].isVoid() && !v["inversion"].isUndefined())
        pad.inversion = rangeInt(v["inversion"], "Pad inversion", 0, (int)q.steps.size() - 1);
    else
        pad.inversion = 0;
    if (v.hasProperty("bass") && !v["bass"].isVoid() && !v["bass"].isUndefined())
        pad.bass = rangeInt(v["bass"], "Pad bass", 0, 11);
    return pad;
}

var describePad(const ChordPad& pad) {
    return object({
        {"root", pad.root},
        {"quality", pad.quality},
        {"inversion", pad.inversion},
        {"bass", pad.bass.has_value() ? var(*pad.bass) : var()},
        {"symbol", chordPadSymbol(pad)},
    });
}

ChordPadSettings defaultSettings() {
    ChordPadSettings s;
    s.pads = suggestChordPads(0, "major", "triads");
    return s;
}

var describeSettings(const ChordPadSettings& s) {
    Array<var> pads;
    for (const auto& pad : s.pads) pads.add(describePad(pad));
    return object({
        {"enabled", s.enabled},
        {"pads", pads},
        {"triggerNote", s.triggerNote},
        {"octave", s.octave},
        {"voiceLeading", s.voiceLeading},
        {"spread", s.spread},
        {"bass", s.bass},
        {"strumMs", s.strumMs},
        {"latencySamples", 0},
    });
}

ChordPadSettings parseSettings(const var& p, ChordPadSettings s = defaultSettings()) {
    if (!p.isObject()) return s;
    if (p.hasProperty("enabled")) {
        require(p["enabled"].isBool(), "enabled must be true or false");
        s.enabled = (bool)p["enabled"];
    }
    if (p.hasProperty("pads")) {
        const auto* arr = p["pads"].getArray();
        require(arr != nullptr && arr->size() >= 1 && arr->size() <= 16, "Use between 1 and 16 pads");
        std::vector<ChordPad> nextPads;
        nextPads.reserve((size_t)arr->size());
        for (const auto& item : *arr) nextPads.push_back(parsePad(item));
        s.pads = std::move(nextPads);
    }
    if (p.hasProperty("triggerNote"))
        s.triggerNote = rangeInt(p["triggerNote"], "triggerNote", 0, 127);
    if (p.hasProperty("octave"))
        s.octave = rangeInt(p["octave"], "octave", 1, 7);
    if (p.hasProperty("strumMs"))
        s.strumMs = rangeInt(p["strumMs"], "strumMs", 0, 200);
    if (p.hasProperty("voiceLeading")) {
        require(p["voiceLeading"].isBool(), "voiceLeading must be true or false");
        s.voiceLeading = (bool)p["voiceLeading"];
    }
    if (p.hasProperty("bass")) {
        require(p["bass"].isBool(), "bass must be true or false");
        s.bass = (bool)p["bass"];
    }
    if (p.hasProperty("spread")) {
        require(p["spread"].isString(), "spread must be close or open");
        const auto sp = p["spread"].toString();
        require(sp == "close" || sp == "open", "spread must be close or open");
        s.spread = sp;
    }
    if (s.pads.empty()) s.pads = suggestChordPads(0, "major", "triads");
    require(s.triggerNote + (int)s.pads.size() - 1 <= 127, "Trigger range must end at or below MIDI note 127");
    return s;
}

struct PodPad {
    int root = 0;
    int qualityIndex = 0;
    int inversion = 0;
    int bass = -1;
};

struct PodSettings {
    bool enabled = false;
    bool voiceLeading = true;
    bool openSpread = false;
    bool bass = true;
    int triggerNote = 36;
    int octave = 4;
    int strumMs = 0;
    int padCount = 8;
    std::array<PodPad, 16> pads{};
    int liveSourceCount = 0;
    std::array<te::MPESourceID, 32> liveSources{};
};

ChordPad toChordPad(const PodPad& p) {
    ChordPad pad;
    pad.root = p.root;
    pad.quality = qualityAt(p.qualityIndex).id;
    pad.inversion = p.inversion;
    if (p.bass >= 0) pad.bass = p.bass;
    return pad;
}

ChordPadSettings toSettings(const PodSettings& pod) {
    ChordPadSettings s;
    s.enabled = pod.enabled;
    s.voiceLeading = pod.voiceLeading;
    s.spread = pod.openSpread ? "open" : "close";
    s.bass = pod.bass;
    s.triggerNote = pod.triggerNote;
    s.octave = pod.octave;
    s.strumMs = pod.strumMs;
    s.pads.reserve((size_t)std::clamp(pod.padCount, 1, 16));
    for (int i = 0; i < std::clamp(pod.padCount, 1, 16); ++i)
        s.pads.push_back(toChordPad(pod.pads[(size_t)i]));
    return s;
}

PodSettings toPod(const ChordPadSettings& s, te::Edit& edit) {
    PodSettings pod;
    pod.enabled = s.enabled;
    pod.voiceLeading = s.voiceLeading;
    pod.openSpread = s.spread == "open";
    pod.bass = s.bass;
    pod.triggerNote = s.triggerNote;
    pod.octave = s.octave;
    pod.strumMs = s.strumMs;
    pod.padCount = std::clamp((int)s.pads.size(), 1, 16);
    for (int i = 0; i < pod.padCount; ++i) {
        const auto& pad = s.pads[(size_t)i];
        pod.pads[(size_t)i] = {
            pad.root,
            std::max(0, findQualityIndex(pad.quality)),
            pad.inversion,
            pad.bass.value_or(-1),
        };
    }
    for (const auto& dev : edit.engine.getDeviceManager().getMidiInDevices()) {
        if (!dev || dev->isTrackDevice()) continue;
        if (pod.liveSourceCount < (int)pod.liveSources.size())
            pod.liveSources[(size_t)pod.liveSourceCount++] = dev->getMPESourceID();
    }
    return pod;
}

struct RecordedMidiEvent {
    MidiMessage message;
    double editSeconds = 0.0;
};

struct FallbackTrackState {
    std::map<int, std::vector<int>> activePads;
    /** chordpads.audition voices (chord assistant keys/clicks), each holding its own notes. */
    std::map<String, std::vector<int>> auditionVoices;
    bool auditionPedal = false;
    std::vector<int> lastUpperNotes;
    std::vector<RecordedMidiEvent> recordedEvents;
    bool recording = false;
    te::MPESourceID source = te::createUniqueMPESourceID();
};

CriticalSection& fallbackLock() {
    static CriticalSection lock;
    return lock;
}

std::map<uint64_t, FallbackTrackState>& fallbackStates() {
    static std::map<uint64_t, FallbackTrackState> states;
    return states;
}

class ChordPadsPlugin final : public te::Plugin {
public:
    explicit ChordPadsPlugin(te::PluginCreationInfo info) : Plugin(info) {
        output.reserve(16384);
        cache(false);
    }
    ~ChordPadsPlugin() override { notifyListenersOfDeletion(); }

    static constexpr auto xmlTypeName = chordPadsType;
    String getName() const override { return "Chord Pads"; }
    String getPluginType() override { return xmlTypeName; }
    String getSelectableDescription() override { return getName(); }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return isEnabled(); }
    bool shouldMeasureCpuUsage() const noexcept override { return false; }
    int getNumOutputChannelsGivenInputs(int inputs) override { return inputs; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    double getLatencySeconds() override { return 0; }
    bool canBeAddedToClip() override { return false; }
    bool canBeAddedToMaster() override { return false; }
    bool isDisabled() override {
        const bool disabled = !isEnabled();
        inGraph.store(!disabled, std::memory_order_release);
        return disabled;
    }

    void initialise(const te::PluginInitialisationInfo& info) override {
        sampleRate = info.sampleRate > 0 ? info.sampleRate : 48000.0;
        refreshLiveSources();
        inGraph.store(true, std::memory_order_release);
    }
    void deinitialise() override {
        inGraph.store(false, std::memory_order_release);
        panic.store(true, std::memory_order_release);
    }
    void reset() override { panic.store(true, std::memory_order_release); }
    void midiPanic() override { reset(); }

    bool isInAudioGraph() const noexcept { return inGraph.load(std::memory_order_acquire) && isEnabled(); }

    ChordPadSettings stored() const {
        if (!state.hasProperty(settingsProperty)) return defaultSettings();
        return parseSettings(JSON::parse(state[settingsProperty].toString()));
    }

    void refreshLiveSources() {
        const auto s = storedSafe();
        const auto pod = toPod(s, edit);
        version.fetch_add(1, std::memory_order_acq_rel);
        sharedPod = pod;
        version.fetch_add(1, std::memory_order_release);
    }

    var triggerFromUI(int padIndex, bool on, int velocity, double editSeconds, bool isRecording) {
        const auto s = storedSafe();
        juce::Array<var> resultNotes;
        std::vector<int> notes;
        {
            const SpinLock::ScopedLockType guard(uiLock);
            if (on) {
                notes = chordPadVoicing(s.pads[(size_t)padIndex], s, s.voiceLeading ? std::span<const int>(uiLastUpperNotes) : std::span<const int>{});
                if (s.bass && notes.size() > 1)
                    uiLastUpperNotes.assign(notes.begin() + 1, notes.end());
                else
                    uiLastUpperNotes = notes;
                uiActivePads[padIndex] = notes;
                uiPendingOffPads.erase(padIndex);
                for (int n : notes) resultNotes.add(n);
            } else {
                uiActivePads.erase(padIndex);
                uiPendingOffPads.insert(padIndex);
            }
            TriggerCmd cmd;
            cmd.pad = padIndex;
            cmd.on = on;
            cmd.velocity = std::clamp(velocity, 1, 127);
            cmd.noteCount = std::min((int)notes.size(), 8);
            for (int i = 0; i < cmd.noteCount; ++i) cmd.notes[(size_t)i] = notes[(size_t)i];
            cmd.editSeconds = editSeconds;
            cmd.record = isRecording;
            if (triggerWrite - triggerRead < triggerQueue.size()) {
                triggerQueue[triggerWrite % triggerQueue.size()] = cmd;
                ++triggerWrite;
            }
        }
        return object({{"pad", padIndex}, {"notes", resultNotes}});
    }

    var activitySnapshot() const {
        std::set<int> activeSet;
        std::set<int> noteSet;
        std::set<int> pendingOff;
        {
            const SpinLock::ScopedLockType guard(uiLock);
            pendingOff = uiPendingOffPads;
            for (const auto& [pad, notes] : uiActivePads) {
                activeSet.insert(pad);
                for (int n : notes) noteSet.insert(n);
            }
        }
        for (;;) {
            const auto seq = activitySeq.load(std::memory_order_acquire);
            if (seq & 1u) continue;
            const uint32_t mask = activityPadMask.load(std::memory_order_relaxed);
            const int count = std::clamp(activityNoteCount.load(std::memory_order_relaxed), 0, 64);
            std::array<int, 64> notesCopy{};
            std::array<int, 64> ownersCopy{};
            for (int i = 0; i < count; ++i) {
                notesCopy[(size_t)i] = activityNotes[(size_t)i].load(std::memory_order_relaxed);
                ownersCopy[(size_t)i] = activityNotePad[(size_t)i].load(std::memory_order_relaxed);
            }
            if (activitySeq.load(std::memory_order_acquire) == seq) {
                for (int p = 0; p < 16; ++p)
                    if ((mask & (1u << p)) && !pendingOff.contains(p)) activeSet.insert(p);
                for (int i = 0; i < count; ++i)
                    if (!pendingOff.contains(ownersCopy[(size_t)i])) noteSet.insert(notesCopy[(size_t)i]);
                break;
            }
        }
        juce::Array<var> activeArr, notesArr;
        for (int p : activeSet) activeArr.add(p);
        for (int n : noteSet) notesArr.add(n);
        return object({{"active", activeArr}, {"notes", notesArr}});
    }

    void releaseAndDrain(bool deletingTrack = false) {
        std::vector<std::pair<int, int>> toInject;
        {
            const SpinLock::ScopedLockType guard(uiLock);
            for (const auto& [pad, notes] : uiActivePads)
                for (int n : notes) toInject.emplace_back(1, n);
            uiActivePads.clear();
            uiPendingOffPads.clear();
            uiLastUpperNotes.clear();
            triggerRead = triggerWrite = 0;
        }
        for (int i = 0; i < 64; ++i) {
            const int packed = activeEmittedPacked[(size_t)i].load(std::memory_order_relaxed);
            if (packed > 0) toInject.emplace_back((packed >> 8) & 0xff, packed & 0xff);
        }
        const bool hadAudioNotes = activeEmittedCount.load(std::memory_order_acquire) > 0;
        releaseRequested.store(true, std::memory_order_release);
        if (hadAudioNotes && inGraph.load(std::memory_order_acquire) && edit.getCurrentPlaybackContext() != nullptr) {
            const auto deadline = Time::getMillisecondCounterHiRes() + 35.0;
            while (activeEmittedCount.load(std::memory_order_acquire) > 0 && Time::getMillisecondCounterHiRes() < deadline)
                Thread::sleep(1);
        }
        if (activeEmittedCount.load(std::memory_order_acquire) > 0 || !inGraph.load(std::memory_order_acquire)) {
            if (auto* owner = dynamic_cast<te::AudioTrack*>(getOwnerTrack())) {
                std::set<std::pair<int, int>> sent;
                for (const auto& [ch, pitch] : toInject) {
                    if (!sent.insert({ch, pitch}).second) continue;
                    owner->injectLiveMidiMessage(MidiMessage::noteOff(ch, pitch), source);
                    if (deletingTrack) {
                        if (auto* dest = owner->getOutput().getDestinationTrack())
                            dest->injectLiveMidiMessage(MidiMessage::noteOff(ch, pitch), source);
                        if (auto* midiOut = dynamic_cast<te::MidiOutputDevice*>(owner->getOutput().getOutputDevice(false)))
                            midiOut->fireMessage(MidiMessage::noteOff(ch, pitch));
                    }
                }
            }
            clearPublishedActivity();
        }
    }

    void beginRecording() {
        const SpinLock::ScopedLockType guard(recordLock);
        recordedWrite = 0;
        recordingActive.store(true, std::memory_order_release);
    }

    std::vector<RecordedMidiEvent> endRecording(double stopEditSeconds) {
        // If any UI trigger commands were queued right before transport.stop and
        // haven't been consumed by applyToBuffer yet, flush them into the log.
        const auto s = storedSafe();
        std::vector<TriggerCmd> remaining;
        {
            const SpinLock::ScopedLockType guard(uiLock);
            while (triggerRead < triggerWrite) {
                remaining.push_back(triggerQueue[triggerRead % triggerQueue.size()]);
                ++triggerRead;
            }
            uiActivePads.clear();
        }
        recordingActive.store(false, std::memory_order_release);
        std::vector<RecordedMidiEvent> events;
        {
            const SpinLock::ScopedLockType guard(recordLock);
            const size_t count = std::min(recordedWrite, recordedBuffer.size());
            events.assign(recordedBuffer.begin(), recordedBuffer.begin() + (ptrdiff_t)count);
            recordedWrite = 0;
        }
        for (const auto& cmd : remaining) {
            if (!cmd.record) continue;
            if (cmd.on) {
                for (int i = 0; i < cmd.noteCount; ++i) {
                    const double t = cmd.editSeconds + i * (s.strumMs * 0.001);
                    events.push_back({MidiMessage::noteOn(1, cmd.notes[(size_t)i], (uint8)cmd.velocity), t});
                }
            } else {
                // Close any currently open notes in events
                std::set<std::pair<int, int>> open;
                for (const auto& ev : events) {
                    if (ev.message.isNoteOn()) open.insert({ev.message.getChannel(), ev.message.getNoteNumber()});
                    else if (ev.message.isNoteOff()) open.erase({ev.message.getChannel(), ev.message.getNoteNumber()});
                }
                for (const auto& [ch, pitch] : open)
                    events.push_back({MidiMessage::noteOff(ch, pitch), std::max(cmd.editSeconds, stopEditSeconds)});
            }
        }
        releaseAndDrain(false);
        return events;
    }

    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* midi = context.bufferForMidiMessages;
        if (!midi || context.bufferNumSamples <= 0) return;

        const auto generation = loadPod();
        const bool changed = generation != seenVersion;
        seenVersion = generation;

        const bool playing = context.isPlaying || context.isRendering;
        const bool transportStopped = wasPlaying && !playing;
        wasPlaying = playing;

        const bool doPanic = panic.exchange(false, std::memory_order_acq_rel) || midi->isAllNotesOff;
        const bool doRelease = releaseRequested.exchange(false, std::memory_order_acq_rel);

        const int64 first = streamSample;
        const int frames = context.bufferNumSamples;
        streamSample += frames;
        const double blockEditStart = context.editTime.getStart().inSeconds();
        const bool rec = recordingActive.load(std::memory_order_acquire) && context.isPlaying;

        output.clear();
        output.isAllNotesOff = midi->isAllNotesOff;

        auto emitMsg = [&](const MidiMessage& m, int64 sample, te::MPESourceID msgSource, bool logForRecord) {
            if (output.size() < 16384) {
                const double ts = (std::clamp(sample, first, first + frames - 1) - first + 0.000001) / sampleRate;
                output.addMidiMessage(m, ts, msgSource);
            } else {
                output.isAllNotesOff = true;
            }
            if (logForRecord && rec && m.isNoteOnOrOff()) {
                const double editSec = blockEditStart + (std::clamp(sample, first, first + frames - 1) - first) / sampleRate;
                const SpinLock::ScopedLockType guard(recordLock);
                if (recordedWrite < recordedBuffer.size())
                    recordedBuffer[recordedWrite++] = {m, editSec};
            }
        };

        auto releasePad = [&](int padIdx, int64 sample) {
            if (padIdx < 0 || padIdx >= 16) return;
            auto& slot = padStates[(size_t)padIdx];
            slot.pendingCount = 0;
            slot.held = false;
            for (int i = 0; i < slot.emittedCount; ++i) {
                const auto& note = slot.emitted[(size_t)i];
                emitMsg(MidiMessage::noteOff(note.channel, note.pitch), sample, source, true);
            }
            slot.emittedCount = 0;
        };

        auto releaseAllPads = [&](int64 sample) {
            for (int p = 0; p < 16; ++p) releasePad(p, sample);
            {
                const SpinLock::ScopedLockType guard(uiLock);
                uiActivePads.clear();
            }
        };

        auto releasePassthroughHeld = [&](int64 sample) {
            for (size_t idx = 0; idx < passthroughHeld.size(); ++idx) {
                if (passthroughHeld[idx] > 0) {
                    const int ch = (int)(idx / 128) + 1;
                    const int note = (int)(idx % 128);
                    emitMsg(MidiMessage::noteOff(ch, note), sample, source, true);
                    passthroughHeld[idx] = 0;
                }
            }
        };

        if (doPanic || doRelease || changed || transportStopped || !cachedPod.enabled) {
            releaseAllPads(first);
            if (doPanic || transportStopped || !cachedPod.enabled) {
                releasePassthroughHeld(first);
                consumedTriggerPad.fill(-1);
                lastUpperCount = 0;
            }
            if (!cachedPod.enabled) {
                publishActivity();
                output.swapWith(*midi);
                return;
            }
        }

        auto stealCommonNote = [&](int targetPad, int channel, int pitch, int64 sample) {
            for (int p = 0; p < 16; ++p) {
                if (p == targetPad) continue;
                auto& other = padStates[(size_t)p];
                for (int i = 0; i < other.emittedCount; ++i) {
                    if (other.emitted[(size_t)i].channel == channel && other.emitted[(size_t)i].pitch == pitch) {
                        emitMsg(MidiMessage::noteOff(channel, pitch), sample, source, true);
                        for (int j = i; j + 1 < other.emittedCount; ++j)
                            other.emitted[(size_t)j] = other.emitted[(size_t)(j + 1)];
                        --other.emittedCount;
                        break;
                    }
                }
            }
        };

        auto triggerPad = [&](int padIdx, int channel, int velocity, int64 sample, const int* prevoiced, int prevoicedCount) {
            if (padIdx < 0 || padIdx >= cachedPod.padCount) return;
            releasePad(padIdx, sample);
            std::array<int, 8> voiced{};
            int voicedCount = 0;
            if (prevoiced && prevoicedCount > 0) {
                voicedCount = std::min(prevoicedCount, 8);
                for (int i = 0; i < voicedCount; ++i) voiced[(size_t)i] = prevoiced[i];
            } else {
                const auto s = toSettings(cachedPod);
                const std::span<const int> prev(lastUpperNotes.data(), (size_t)lastUpperCount);
                const auto v = chordPadVoicing(s.pads[(size_t)padIdx], s, s.voiceLeading ? prev : std::span<const int>{});
                voicedCount = std::min((int)v.size(), 8);
                for (int i = 0; i < voicedCount; ++i) voiced[(size_t)i] = v[(size_t)i];
            }
            if (cachedPod.bass && voicedCount > 1) {
                lastUpperCount = voicedCount - 1;
                for (int i = 0; i < lastUpperCount; ++i) lastUpperNotes[(size_t)i] = voiced[(size_t)(i + 1)];
            } else {
                lastUpperCount = voicedCount;
                for (int i = 0; i < lastUpperCount; ++i) lastUpperNotes[(size_t)i] = voiced[(size_t)i];
            }
            {
                const SpinLock::ScopedLockType guard(uiLock);
                uiLastUpperNotes.assign(lastUpperNotes.begin(), lastUpperNotes.begin() + lastUpperCount);
            }
            auto& slot = padStates[(size_t)padIdx];
            slot.held = true;
            slot.pendingCount = 0;
            for (int i = 0; i < voicedCount; ++i) {
                const int64 due = sample + (int64)std::llround(i * (cachedPod.strumMs * 0.001) * sampleRate);
                if (due <= sample) {
                    stealCommonNote(padIdx, channel, voiced[(size_t)i], sample);
                    if (slot.emittedCount < (int)slot.emitted.size()) {
                        slot.emitted[(size_t)slot.emittedCount++] = {voiced[(size_t)i], channel, velocity};
                        emitMsg(MidiMessage::noteOn(channel, voiced[(size_t)i], (uint8)velocity), sample, source, true);
                    }
                } else if (slot.pendingCount < (int)slot.pending.size()) {
                    slot.pending[(size_t)slot.pendingCount++] = {voiced[(size_t)i], channel, velocity, due};
                }
            }
        };

        auto flushDueStrums = [&](int64 upToSample, bool inclusive) {
            for (int p = 0; p < 16; ++p) {
                auto& slot = padStates[(size_t)p];
                int writeIdx = 0;
                for (int i = 0; i < slot.pendingCount; ++i) {
                    const auto item = slot.pending[(size_t)i];
                    if (item.dueSample < upToSample || (inclusive && item.dueSample == upToSample)) {
                        stealCommonNote(p, item.channel, item.pitch, item.dueSample);
                        if (slot.emittedCount < (int)slot.emitted.size()) {
                            slot.emitted[(size_t)slot.emittedCount++] = {item.pitch, item.channel, item.velocity};
                            emitMsg(MidiMessage::noteOn(item.channel, item.pitch, (uint8)item.velocity), item.dueSample, source, true);
                        }
                    } else {
                        slot.pending[(size_t)writeIdx++] = item;
                    }
                }
                slot.pendingCount = writeIdx;
            }
        };

        // Drain UI trigger commands at the start of the block
        std::array<TriggerCmd, 64> localTriggers{};
        size_t localTriggerCount = 0;
        {
            const SpinLock::ScopedLockType guard(uiLock);
            while (triggerRead < triggerWrite && localTriggerCount < localTriggers.size()) {
                const auto cmd = triggerQueue[triggerRead % triggerQueue.size()];
                ++triggerRead;
                uiPendingOffPads.erase(cmd.pad);
                localTriggers[localTriggerCount++] = cmd;
            }
        }
        for (size_t i = 0; i < localTriggerCount; ++i) {
            const auto& cmd = localTriggers[i];
            if (cmd.on) triggerPad(cmd.pad, 1, cmd.velocity, first, cmd.notes.data(), cmd.noteCount);
            else releasePad(cmd.pad, first);
        }

        // Process incoming MIDI messages
        for (const auto& msg : *midi) {
            const int64 msgSample = std::clamp(first + (int64)std::llround(msg.getTimeStamp() * sampleRate), first, first + frames - 1);
            flushDueStrums(msgSample, false);

            if (!isLiveSource(msg.mpeSourceID)) {
                // Track MIDI clip / non-live message: pass through untouched!
                emitMsg(msg, msgSample, msg.mpeSourceID, false);
                continue;
            }

            if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
                releaseAllPads(msgSample);
                releasePassthroughHeld(msgSample);
                consumedTriggerPad.fill(-1);
                emitMsg(msg, msgSample, msg.mpeSourceID, false);
                continue;
            }

            if (!msg.isNoteOnOrOff() || msg.isArticulationKey) {
                emitMsg(msg, msgSample, msg.mpeSourceID, true);
                continue;
            }

            const int ch = std::clamp(msg.getChannel(), 1, 16);
            const int note = std::clamp(msg.getNoteNumber(), 0, 127);
            const size_t keySlot = (size_t)((ch - 1) * 128 + note);

            if (msg.isNoteOn()) {
                const int padIdx = note - cachedPod.triggerNote;
                if (padIdx >= 0 && padIdx < cachedPod.padCount) {
                    consumedTriggerPad[keySlot] = padIdx;
                    {
                        const SpinLock::ScopedLockType guard(uiLock);
                        uiPendingOffPads.erase(padIdx);
                    }
                    triggerPad(padIdx, ch, std::max(1, (int)msg.getVelocity()), msgSample, nullptr, 0);
                } else {
                    ++passthroughHeld[keySlot];
                    emitMsg(msg, msgSample, msg.mpeSourceID, true);
                }
            } else {
                const int triggeredPad = consumedTriggerPad[keySlot];
                if (triggeredPad >= 0) {
                    consumedTriggerPad[keySlot] = -1;
                    releasePad(triggeredPad, msgSample);
                } else {
                    if (passthroughHeld[keySlot] > 0) --passthroughHeld[keySlot];
                    emitMsg(msg, msgSample, msg.mpeSourceID, true);
                }
            }
            flushDueStrums(msgSample, true);
        }

        flushDueStrums(first + frames, false);
        publishActivity();
        output.swapWith(*midi);
    }

private:
    struct EmittedNote { int pitch = 0, channel = 1, velocity = 100; };
    struct PendingNote { int pitch = 0, channel = 1, velocity = 100; int64 dueSample = 0; };
    struct PadRuntime {
        bool held = false;
        int emittedCount = 0;
        std::array<EmittedNote, 8> emitted{};
        int pendingCount = 0;
        std::array<PendingNote, 8> pending{};
    };
    struct TriggerCmd {
        int pad = 0;
        bool on = false;
        int velocity = 100;
        int noteCount = 0;
        std::array<int, 8> notes{};
        double editSeconds = 0.0;
        bool record = false;
    };

    ChordPadSettings storedSafe() const {
        try { return stored(); } catch (const std::exception&) { return defaultSettings(); }
    }

    bool isLiveSource(te::MPESourceID id) const noexcept {
        for (int i = 0; i < cachedPod.liveSourceCount; ++i)
            if (cachedPod.liveSources[(size_t)i] == id) return true;
        return false;
    }

    void valueTreePropertyChanged(ValueTree& tree, const Identifier& property) override {
        if (tree == state && property == settingsProperty) cache(true);
        Plugin::valueTreePropertyChanged(tree, property);
    }

    void cache(bool fromPropertyChange) {
        const auto s = storedSafe();
        const bool bypassChanged = isEnabled() != s.enabled;
        if (fromPropertyChange && bypassChanged && !s.enabled) {
            // Drain any sounding notes while still in the audio graph before disabling
            releaseAndDrain(false);
        } else if (fromPropertyChange) {
            const SpinLock::ScopedLockType guard(uiLock);
            uiActivePads.clear();
            uiPendingOffPads.clear();
            uiLastUpperNotes.clear();
        }
        const auto pod = toPod(s, edit);
        version.fetch_add(1, std::memory_order_acq_rel);
        sharedPod = pod;
        version.fetch_add(1, std::memory_order_release);
        state.setProperty(te::IDs::enabled, s.enabled, nullptr);
        if (bypassChanged) {
            if (fromPropertyChange && s.enabled) edit.getTransport().ensureContextAllocated();
            edit.restartPlayback();
            if (fromPropertyChange) edit.dispatchPendingUpdatesSynchronously();
        }
    }

    uint32_t loadPod() noexcept {
        const auto before = version.load(std::memory_order_acquire);
        if (before & 1u) return seenVersion;
        const PodSettings copy = sharedPod;
        if (version.load(std::memory_order_acquire) != before) return seenVersion;
        cachedPod = copy;
        return before;
    }

    void clearPublishedActivity() noexcept {
        activitySeq.fetch_add(1, std::memory_order_acq_rel);
        activityPadMask.store(0, std::memory_order_relaxed);
        activityNoteCount.store(0, std::memory_order_relaxed);
        activeEmittedCount.store(0, std::memory_order_release);
        for (auto& item : activeEmittedPacked) item.store(0, std::memory_order_relaxed);
        activitySeq.fetch_add(1, std::memory_order_release);
    }

    void publishActivity() noexcept {
        uint32_t mask = 0;
        int noteCount = 0;
        std::array<int, 64> notes{};
        std::array<int, 64> owners{};
        std::array<int, 64> packed{};
        for (int p = 0; p < 16; ++p) {
            const auto& slot = padStates[(size_t)p];
            if (slot.held || slot.emittedCount > 0 || slot.pendingCount > 0)
                mask |= (1u << p);
            for (int i = 0; i < slot.emittedCount && noteCount < 64; ++i) {
                notes[(size_t)noteCount] = slot.emitted[(size_t)i].pitch;
                owners[(size_t)noteCount] = p;
                packed[(size_t)noteCount] = ((slot.emitted[(size_t)i].channel & 0xff) << 8) | (slot.emitted[(size_t)i].pitch & 0xff);
                ++noteCount;
            }
        }
        activitySeq.fetch_add(1, std::memory_order_acq_rel);
        activityPadMask.store(mask, std::memory_order_relaxed);
        activityNoteCount.store(noteCount, std::memory_order_relaxed);
        for (int i = 0; i < 64; ++i) {
            activityNotes[(size_t)i].store(i < noteCount ? notes[(size_t)i] : 0, std::memory_order_relaxed);
            activityNotePad[(size_t)i].store(i < noteCount ? owners[(size_t)i] : -1, std::memory_order_relaxed);
            activeEmittedPacked[(size_t)i].store(i < noteCount ? packed[(size_t)i] : 0, std::memory_order_relaxed);
        }
        activeEmittedCount.store(noteCount, std::memory_order_release);
        activitySeq.fetch_add(1, std::memory_order_release);
    }

    std::atomic<uint32_t> version{0};
    PodSettings sharedPod{};
    PodSettings cachedPod{};
    uint32_t seenVersion = 0;
    std::atomic<bool> panic{true};
    std::atomic<bool> releaseRequested{false};
    std::atomic<bool> inGraph{false};

    std::array<PadRuntime, 16> padStates{};
    std::array<int, 16 * 128> consumedTriggerPad{};
    std::array<int, 16 * 128> passthroughHeld{};
    std::array<int, 8> lastUpperNotes{};
    int lastUpperCount = 0;

    mutable SpinLock uiLock;
    std::map<int, std::vector<int>> uiActivePads;
    std::set<int> uiPendingOffPads;
    std::vector<int> uiLastUpperNotes;
    std::array<TriggerCmd, 256> triggerQueue{};
    size_t triggerRead = 0, triggerWrite = 0;

    mutable std::atomic<uint32_t> activitySeq{0};
    mutable std::atomic<uint32_t> activityPadMask{0};
    mutable std::atomic<int> activityNoteCount{0};
    mutable std::array<std::atomic<int>, 64> activityNotes{};
    mutable std::array<std::atomic<int>, 64> activityNotePad{};
    mutable std::atomic<int> activeEmittedCount{0};
    mutable std::array<std::atomic<int>, 64> activeEmittedPacked{};

    SpinLock recordLock;
    std::atomic<bool> recordingActive{false};
    std::array<RecordedMidiEvent, 32768> recordedBuffer{};
    size_t recordedWrite = 0;

    te::MidiMessageArray output;
    te::MPESourceID source = te::createUniqueMPESourceID();
    double sampleRate = 48000.0;
    int64 streamSample = 0;
    bool wasPlaying = false;
};

ChordPadsPlugin* processor(const te::AudioTrack& track) {
    return track.pluginList.findFirstPluginOfType<ChordPadsPlugin>();
}

std::pair<int, String> defaultKeyFromEdit(const te::Edit& edit) {
    const double beat = timeBeat(edit, edit.getTransport().getPosition());
    const auto harmony = readHarmony(edit);
    for (int i = (int)harmony.keys.size() - 1; i >= 0; --i) {
        const auto& k = harmony.keys[(size_t)i];
        if (k.beat <= beat + 1e-8 && k.scale != "off") {
            const bool minorLike = k.scale.containsIgnoreCase("minor")
                || k.scale == "dorian" || k.scale == "phrygian" || k.scale == "aeolian" || k.scale == "locrian";
            return {std::clamp(k.root, 0, 11), minorLike ? "minor" : "major"};
        }
    }
    return {0, "major"};
}

double currentRecordingEditSeconds(te::Edit& edit) {
    auto& transport = edit.getTransport();
    if (auto* context = transport.getCurrentPlaybackContext())
        return context->getUnloopedPosition().inSeconds();
    return transport.getPosition().inSeconds();
}

void writeRecordedEventsToClip(te::Edit& edit, te::MidiClip& clip, const std::vector<RecordedMidiEvent>& events,
                               double startSec, double endSec, bool append = false) {
    Array<var> notes;
    std::map<std::pair<int, int>, std::pair<double, int>> openNotes;
    const double clipStartBeat = timeBeat(edit, te::TimePosition::fromSeconds(startSec));
    const double clipEndBeat = timeBeat(edit, te::TimePosition::fromSeconds(endSec));
    const double maxLengthBeats = std::max(0.0625, clipEndBeat - clipStartBeat);

    auto flushNote = [&](int pitch, double onsetSec, double releaseSec, int velocity) {
        if (onsetSec >= endSec || releaseSec <= startSec) return;
        const double clampedStartSec = std::max(onsetSec, startSec);
        const double clampedEndSec = std::min(endSec, std::max(releaseSec, clampedStartSec + 0.005));
        const double sb = std::max(0.0, timeBeat(edit, te::TimePosition::fromSeconds(clampedStartSec)) - clipStartBeat);
        const double eb = std::min(maxLengthBeats, timeBeat(edit, te::TimePosition::fromSeconds(clampedEndSec)) - clipStartBeat);
        const double len = std::max(0.01, eb - sb);
        if (sb < maxLengthBeats) {
            notes.add(object({
                {"pitch", std::clamp(pitch, 0, 127)},
                {"startBeat", sb},
                {"lengthBeats", std::min(len, maxLengthBeats - sb)},
                {"velocity", std::clamp(velocity, 1, 127)},
            }));
        }
    };

    for (const auto& ev : events) {
        if (!ev.message.isNoteOnOrOff()) continue;
        const auto key = std::make_pair(ev.message.getChannel(), ev.message.getNoteNumber());
        if (ev.message.isNoteOn()) {
            if (openNotes.contains(key)) {
                const auto prev = openNotes[key];
                flushNote(key.second, prev.first, ev.editSeconds, prev.second);
            }
            openNotes[key] = {ev.editSeconds, std::max(1, (int)ev.message.getVelocity())};
        } else if (openNotes.contains(key)) {
            const auto prev = openNotes[key];
            openNotes.erase(key);
            flushNote(key.second, prev.first, ev.editSeconds, prev.second);
        }
    }
    for (const auto& [key, prev] : openNotes)
        flushNote(key.second, prev.first, endSec, prev.second);

    if (!append) {
        replaceMidiNotes(clip, notes);
    } else {
        for (const auto& note : notes)
            clip.getSequence().addNote((int)note["pitch"],
                te::BeatPosition::fromBeats((double)note["startBeat"]) + clip.getOffsetInBeats(),
                te::BeatDuration::fromBeats((double)note["lengthBeats"]), (int)note["velocity"], 0,
                &edit.getUndoManager());
    }
}
} // namespace

void registerChordPads(te::Engine& engine) {
    engine.getPluginManager().createBuiltInType<ChordPadsPlugin>();
}

String chordPadSymbol(const ChordPad& pad) {
    const int idx = findQualityIndex(pad.quality);
    const auto& q = qualityAt(idx >= 0 ? idx : 0);
    const String base = toneName(pad.root) + String(q.suffix);
    if (pad.bass.has_value() && *pad.bass != pad.root)
        return base + "/" + toneName(*pad.bass);
    if (pad.inversion > 0 && !q.steps.empty())
        return base + "/" + toneName((pad.root + q.steps[(size_t)pad.inversion % q.steps.size()]) % 12);
    return base;
}

std::vector<ChordPad> suggestChordPads(int root, const String& scale, const String& style) {
    const int normRoot = ((root % 12) + 12) % 12;
    const bool minor = scale == "minor";
    static constexpr std::array<int, 7> majorDegrees{0, 2, 4, 5, 7, 9, 11};
    static constexpr std::array<int, 7> minorDegrees{0, 2, 3, 5, 7, 8, 10};
    static const std::array<const char*, 7> majorTriads{"major", "minor", "minor", "major", "major", "minor", "diminished"};
    static const std::array<const char*, 7> minorTriads{"minor", "diminished", "major", "minor", "major", "major", "major"};
    static const std::array<const char*, 7> majorSevenths{"major7", "minor7", "minor7", "major7", "dominant7", "minor7", "half_diminished7"};
    static const std::array<const char*, 7> minorSevenths{"minor7", "half_diminished7", "major7", "minor7", "dominant7", "major7", "dominant7"};

    const auto& degrees = minor ? minorDegrees : majorDegrees;
    const auto& qualities = style == "sevenths"
        ? (minor ? minorSevenths : majorSevenths)
        : (minor ? minorTriads : majorTriads);

    std::vector<ChordPad> pads;
    pads.reserve(8);
    for (size_t i = 0; i < 7; ++i)
        pads.push_back({(normRoot + degrees[i]) % 12, qualities[i], 0, std::nullopt});
    if (style == "sevenths")
        pads.push_back({normRoot, minor ? "minor" : "major", 0, std::nullopt});
    else
        pads.push_back({(normRoot + 7) % 12, "dominant7", 0, std::nullopt});
    return pads;
}

std::vector<int> chordPadVoicing(const ChordPad& pad, const ChordPadSettings& settings, std::span<const int> previousNotes) {
    const int qIdx = findQualityIndex(pad.quality);
    const auto& steps = qualityAt(qIdx >= 0 ? qIdx : 0).steps;
    const int rootPitch = 12 * (settings.octave + 1) + pad.root;

    auto shape = [&](int inversion, int shift) {
        std::vector<int> notes;
        notes.reserve(steps.size());
        for (size_t i = 0; i < steps.size(); ++i)
            notes.push_back(rootPitch + steps[i] + ((int)i < inversion ? 12 : 0) + shift);
        std::sort(notes.begin(), notes.end());
        if (settings.spread == "open" && notes.size() >= 3) {
            notes[notes.size() - 2] -= 12;
            std::sort(notes.begin(), notes.end());
        }
        return notes;
    };

    const int clampedInversion = std::clamp(pad.inversion, 0, std::max(0, (int)steps.size() - 1));
    auto notes = shape(clampedInversion, 0);

    if (settings.voiceLeading) {
        std::span<const int> prev = previousNotes;
        if (settings.bass && prev.size() > 3 && prev[0] < 48)
            prev = prev.subspan(1);
        if (!prev.empty()) {
            std::optional<std::vector<int>> best;
            int bestCost = std::numeric_limits<int>::max();
            auto searchShifts = [&](std::span<const int> shifts) {
                for (int inv = 0; inv < (int)steps.size(); ++inv) {
                    for (int shift : shifts) {
                        auto candidate = shape(inv, shift);
                        if (candidate.front() < 48 || candidate.back() > 84) continue;
                        int cost = 0;
                        for (int n : candidate) {
                            int minDist = std::numeric_limits<int>::max();
                            for (int p : prev) minDist = std::min(minDist, std::abs(p - n));
                            cost += minDist;
                        }
                        if (!best || cost < bestCost || (cost == bestCost && candidate.front() < best->front())) {
                            best = std::move(candidate);
                            bestCost = cost;
                        }
                    }
                }
            };
            static constexpr int primaryShifts[] = {-12, 0, 12};
            searchShifts(primaryShifts);
            if (!best) {
                static constexpr int fallbackShifts[] = {-48, -36, -24, 24, 36, 48};
                searchShifts(fallbackShifts);
            }
            if (best) notes = std::move(*best);
        } else if (notes.front() < 48 || notes.back() > 84) {
            while (notes.front() < 48 && notes.back() + 12 <= 84)
                for (int& n : notes) n += 12;
            while (notes.back() > 84 && notes.front() - 12 >= 48)
                for (int& n : notes) n -= 12;
        }
    }

    if (settings.bass && !notes.empty()) {
        const int pc = ((pad.bass.value_or(pad.root) % 12) + 12) % 12;
        int low = notes.front() - 1;
        while (((low % 12) + 12) % 12 != pc) --low;
        notes.insert(notes.begin(), low);
    }

    for (int& n : notes) n = std::clamp(n, 0, 127);
    return notes;
}

bool hasChordPadsPreset(const te::AudioTrack& track) {
    if (const auto* proc = processor(track))
        return proc->state.hasProperty(settingsProperty);
    return false;
}

bool isChordPadsInAudioGraph(const te::AudioTrack& track) {
    if (const auto* proc = processor(track))
        return proc->isInAudioGraph();
    return false;
}

var chordPadsSettings(const te::AudioTrack& track) {
    if (const auto* proc = processor(track))
        return describeSettings(proc->stored());
    return describeSettings(defaultSettings());
}

ValueTree saveChordPadsPreset(const te::AudioTrack& track) {
    ValueTree tree(presetType);
    tree.setProperty("json", JSON::toString(chordPadsSettings(track), true), nullptr);
    return tree;
}

void validateChordPadsPreset(const ValueTree& tree) {
    if (!tree.isValid()) return;
    require(tree.hasType(presetType) && tree["json"].isString(), "Invalid chord pads preset");
    const auto parsed = JSON::parse(tree["json"].toString());
    require(parsed.isObject(), "Invalid chord pads preset");
    parseSettings(parsed);
}

void loadChordPadsPreset(te::AudioTrack& track, const ValueTree& tree) {
    auto* undo = &track.edit.getUndoManager();
    auto* existing = processor(track);
    if (!tree.isValid()) {
        if (existing && existing->state.hasProperty(settingsProperty))
            existing->state.removeProperty(settingsProperty, undo);
        return;
    }
    const auto settings = parseSettings(JSON::parse(tree["json"].toString()));
    if (!existing) {
        auto created = track.edit.getPluginCache().createNewPlugin(chordPadsType, {});
        require(created != nullptr, "Cannot create chord pads processor");
        track.pluginList.insertPlugin(created, 0, nullptr);
        existing = dynamic_cast<ChordPadsPlugin*>(created.get());
    }
    existing->state.setProperty(settingsProperty, JSON::toString(describeSettings(settings), true), undo);
}

void releaseTrackChordPads(te::AudioTrack& track, bool deletingTrack) {
    if (auto* proc = processor(track)) proc->releaseAndDrain(deletingTrack);
    const ScopedLock guard(fallbackLock());
    auto it = fallbackStates().find(track.itemID.getRawID());
    if (it != fallbackStates().end()) {
        for (const auto& [pad, notes] : it->second.activePads) {
            for (int n : notes) {
                track.injectLiveMidiMessage(MidiMessage::noteOff(1, n), it->second.source);
                if (deletingTrack) {
                    if (auto* dest = track.getOutput().getDestinationTrack())
                        dest->injectLiveMidiMessage(MidiMessage::noteOff(1, n), it->second.source);
                    if (auto* midiOut = dynamic_cast<te::MidiOutputDevice*>(track.getOutput().getOutputDevice(false)))
                        midiOut->fireMessage(MidiMessage::noteOff(1, n));
                }
            }
        }
        it->second.activePads.clear();
        for (const auto& [voice, notes] : it->second.auditionVoices)
            for (int n : notes) track.injectLiveMidiMessage(MidiMessage::noteOff(1, n), it->second.source);
        it->second.auditionVoices.clear();
        if (it->second.auditionPedal) track.injectLiveMidiMessage(MidiMessage::controllerEvent(1, 64, 0), it->second.source);
        it->second.auditionPedal = false;
        it->second.lastUpperNotes.clear();
    }
}

void releaseEditChordPads(te::Edit& edit) {
    for (auto* track : te::getAudioTracks(edit))
        releaseTrackChordPads(*track, false);
}

void beginChordPadsRecording(te::Edit& edit, te::TimePosition) {
    for (auto* track : te::getAudioTracks(edit)) {
        if (auto* proc = processor(*track)) {
            proc->refreshLiveSources();
            proc->beginRecording();
        }
        const ScopedLock guard(fallbackLock());
        auto& fb = fallbackStates()[track->itemID.getRawID()];
        fb.recordedEvents.clear();
        fb.recording = true;
    }
}

void finalizeChordPadsRecording(te::Edit& edit, te::TimePosition start, te::TimePosition end,
                                const te::Clip::Array& recordedClips, bool discard) {
    const double startSec = start.inSeconds();
    const double endSec = std::max(startSec + 0.02, end.inSeconds());
    for (auto* track : te::getAudioTracks(edit)) {
        std::vector<RecordedMidiEvent> events;
        if (auto* proc = processor(*track))
            events = proc->endRecording(endSec);
        const bool replaceNativeNotes = !events.empty();
        {
            const ScopedLock guard(fallbackLock());
            auto it = fallbackStates().find(track->itemID.getRawID());
            if (it != fallbackStates().end()) {
                it->second.recording = false;
                events.insert(events.end(), it->second.recordedEvents.begin(), it->second.recordedEvents.end());
                it->second.recordedEvents.clear();
            }
        }
        if (discard || events.empty() || !(bool)track->state["AFM_ARMED"]) continue;

        std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) {
            return a.editSeconds < b.editSeconds;
        });

        te::MidiClip* targetClip = nullptr;
        for (auto* c : recordedClips) {
            if (auto* mc = dynamic_cast<te::MidiClip*>(c); mc && mc->getAudioTrack() == track) {
                targetClip = mc;
                break;
            }
        }

        if (targetClip) {
            // Preserve the native take's timeline and input notes when only
            // the supplemental path (audition or fallback pads) has events.
            const auto pos = targetClip->getPosition();
            writeRecordedEventsToClip(edit, *targetClip, events, pos.getStart().inSeconds(),
                pos.getEnd().inSeconds(), !replaceNativeNotes);
        } else {
            auto created = track->insertMIDIClip(track->getName() + " Recording",
                {te::TimePosition::fromSeconds(startSec), te::TimePosition::fromSeconds(endSec)}, nullptr);
            if (created)
                writeRecordedEventsToClip(edit, *created, events, startSec, endSec);
        }
    }
}

var chordPadsCommand(Session& session, const String& method, const var& p) {
    if (method == "chordpads.suggest") {
        auto [defRoot, defScale] = defaultKeyFromEdit(*session.edit);
        const int root = (p.hasProperty("root") && !p["root"].isVoid() && !p["root"].isUndefined())
            ? rangeInt(p["root"], "Key root", 0, 11) : defRoot;
        String scale = defScale;
        if (p.hasProperty("scale") && !p["scale"].isVoid() && !p["scale"].isUndefined()) {
            require(p["scale"].isString(), "scale must be major or minor");
            scale = p["scale"].toString();
            require(scale == "major" || scale == "minor", "scale must be major or minor");
        }
        String style = "triads";
        if (p.hasProperty("style") && !p["style"].isVoid() && !p["style"].isUndefined()) {
            require(p["style"].isString(), "style must be triads or sevenths");
            style = p["style"].toString();
            require(style == "triads" || style == "sevenths", "style must be triads or sevenths");
        }
        Array<var> pads;
        for (const auto& pad : suggestChordPads(root, scale, style))
            pads.add(describePad(pad));
        return object({{"pads", pads}});
    }

    auto& track = *session.track(stringField(p, "trackId"));
    auto* existing = processor(track);

    if (method == "chordpads.get") {
        auto res = existing ? describeSettings(existing->stored()) : describeSettings(defaultSettings());
        auto* obj = res.getDynamicObject();
        obj->setProperty("trackId", track.itemID.toString());
        obj->setProperty("revision", session.revision);
        obj->setProperty("inAudioGraph", existing != nullptr && existing->isInAudioGraph());
        return res;
    }

    if (method == "chordpads.activity") {
        if (existing && existing->isInAudioGraph())
            return existing->activitySnapshot();
        std::set<int> activeSet, noteSet;
        if (existing) {
            const auto snap = existing->activitySnapshot();
            if (const auto* act = snap["active"].getArray()) for (const auto& v : *act) activeSet.insert((int)v);
            if (const auto* nts = snap["notes"].getArray()) for (const auto& v : *nts) noteSet.insert((int)v);
        }
        {
            const ScopedLock guard(fallbackLock());
            auto it = fallbackStates().find(track.itemID.getRawID());
            if (it != fallbackStates().end()) {
                for (const auto& [pad, notes] : it->second.activePads) {
                    activeSet.insert(pad);
                    for (int n : notes) noteSet.insert(n);
                }
            }
        }
        Array<var> activeArr, notesArr;
        for (int pad : activeSet) activeArr.add(pad);
        for (int n : noteSet) notesArr.add(n);
        return object({{"active", activeArr}, {"notes", notesArr}});
    }

    // Chord assistant audition: explicit voicings on named voices, so several can sound at once
    // (hold Q, then W), during playback too. With sustain the pedal is re-pressed at each new chord,
    // so a released chord rings until the next one, like a pianist changing pedal on the chord change.
    if (method == "chordpads.audition") {
        require(!isMixerTrack(track) && isInstrumentTrack(track), "Choose an instrument track to audition chords");
        require(!isFrozenTrack(track), "Unfreeze the track before auditioning chords");
        auto& transport = session.edit->getTransport();
        transport.ensureContextAllocated();
        const ScopedLock guard(fallbackLock());
        auto& fb = fallbackStates()[track.itemID.getRawID()];
        const auto pedal = [&](bool down) {
            track.injectLiveMidiMessage(MidiMessage::controllerEvent(1, 64, down ? 127 : 0), fb.source);
            fb.auditionPedal = down;
        };
        const auto emitNote = [&](const MidiMessage& note) {
            track.injectLiveMidiMessage(note, fb.source);
            if (fb.recording && transport.isRecording() && (bool)track.state["AFM_ARMED"])
                fb.recordedEvents.push_back({note, currentRecordingEditSeconds(*session.edit)});
        };
        const auto release = [&](const std::vector<int>& notes) {
            for (int n : notes) emitNote(MidiMessage::noteOff(1, n));
        };
        if (p.hasProperty("stopAll") && boolField(p, "stopAll")) {
            for (const auto& [voice, notes] : fb.auditionVoices) release(notes);
            fb.auditionVoices.clear();
            if (fb.auditionPedal) pedal(false);
            return object({{"voices", 0}});
        }
        const auto voice = stringField(p, "voice").substring(0, 32);
        require(voice.isNotEmpty(), "voice must be a non-empty string");
        require(p.hasProperty("on") && p["on"].isBool(), "on must be true or false");
        if (auto it = fb.auditionVoices.find(voice); it != fb.auditionVoices.end()) {
            release(it->second);
            fb.auditionVoices.erase(it);
        }
        Array<var> played;
        if ((bool)p["on"]) {
            const auto* items = p["pitches"].getArray();
            require(items != nullptr && !items->isEmpty() && items->size() <= 12, "pitches must be an array of 1 to 12 MIDI notes");
            std::vector<int> notes;
            for (const auto& item : *items) {
                require(item.isInt() || item.isInt64() || item.isDouble(), "pitches must be MIDI note numbers");
                const auto value = static_cast<double>(item);
                require(value >= 0 && value <= 127 && value == std::floor(value), "pitches must be MIDI note numbers 0 to 127");
                notes.push_back(static_cast<int>(value));
            }
            const int velocity = p.hasProperty("velocity") ? rangeInt(p["velocity"], "velocity", 1, 127) : 96;
            const bool sustain = p.hasProperty("sustain") && boolField(p, "sustain");
            if (sustain) { pedal(false); pedal(true); }
            else if (fb.auditionPedal) pedal(false);
            for (int n : notes) {
                emitNote(MidiMessage::noteOn(1, n, (uint8)velocity));
                played.add(n);
            }
            fb.auditionVoices[voice] = std::move(notes);
        }
        return object({{"voice", voice}, {"pitches", played}});
    }

    if (method == "chordpads.trigger") {
        require(!isMixerTrack(track) && isInstrumentTrack(track), "Chord pads need an instrument track");
        require(!isFrozenTrack(track), "Unfreeze the track before triggering chord pads");
        require(p.hasProperty("on") && p["on"].isBool(), "on must be true or false");
        const bool on = (bool)p["on"];
        const auto settings = existing ? existing->stored() : defaultSettings();
        require(p.hasProperty("pad") && !p["pad"].isBool() && (p["pad"].isInt() || p["pad"].isInt64() || p["pad"].isDouble()),
            "Pad index out of range");
        const double rawPad = (double)p["pad"];
        require(std::isfinite(rawPad) && rawPad == std::floor(rawPad) && rawPad >= 0 && rawPad < (double)settings.pads.size(),
            "Pad index out of range");
        const int padIndex = (int)rawPad;
        const int velocity = (p.hasProperty("velocity") && !p["velocity"].isVoid() && !p["velocity"].isUndefined())
            ? rangeInt(p["velocity"], "velocity", 1, 127) : 100;

        auto& transport = session.edit->getTransport();
        transport.ensureContextAllocated();
        session.edit->dispatchPendingUpdatesSynchronously();
        const double editSec = currentRecordingEditSeconds(*session.edit);
        const bool isRec = transport.isRecording() && (bool)track.state["AFM_ARMED"];

        if (existing && existing->isEnabled() && existing->stored().enabled && existing->isInAudioGraph()) {
            return existing->triggerFromUI(padIndex, on, velocity, editSec, isRec);
        }

        Array<var> notesArr;
        const ScopedLock guard(fallbackLock());
        auto& fb = fallbackStates()[track.itemID.getRawID()];
        if (auto prevIt = fb.activePads.find(padIndex); prevIt != fb.activePads.end()) {
            for (int n : prevIt->second) {
                track.injectLiveMidiMessage(MidiMessage::noteOff(1, n), fb.source);
                if (isRec) fb.recordedEvents.push_back({MidiMessage::noteOff(1, n), editSec});
            }
            fb.activePads.erase(prevIt);
        }
        if (on) {
            const auto notes = chordPadVoicing(settings.pads[(size_t)padIndex], settings,
                settings.voiceLeading ? std::span<const int>(fb.lastUpperNotes) : std::span<const int>{});
            if (settings.bass && notes.size() > 1)
                fb.lastUpperNotes.assign(notes.begin() + 1, notes.end());
            else
                fb.lastUpperNotes = notes;
            fb.activePads[padIndex] = notes;
            for (size_t i = 0; i < notes.size(); ++i) {
                const int n = notes[i];
                notesArr.add(n);
                track.injectLiveMidiMessage(MidiMessage::noteOn(1, n, (uint8)velocity), fb.source);
                if (isRec) fb.recordedEvents.push_back({MidiMessage::noteOn(1, n, (uint8)velocity), editSec + i * (settings.strumMs * 0.001)});
            }
        }
        return object({{"pad", padIndex}, {"notes", notesArr}});
    }

    require(method == "chordpads.set", "Unknown chordpads command");
    require(!isMixerTrack(track) && isInstrumentTrack(track), "Chord pads need an instrument track");
    require(!isFrozenTrack(track), "Unfreeze the track before editing chord pads");

    const auto before = existing ? existing->stored() : defaultSettings();
    const auto after = parseSettings(p, before);

    bool hasChanges = false;
    if (auto* obj = p.getDynamicObject())
        for (const auto& prop : obj->getProperties())
            hasChanges |= prop.name != Identifier("trackId");

    if (hasChanges) {
        if (!existing) {
            auto created = session.edit->getPluginCache().createNewPlugin(chordPadsType, {});
            require(created != nullptr, "Cannot create chord pads processor");
            track.pluginList.insertPlugin(created, 0, nullptr);
            existing = dynamic_cast<ChordPadsPlugin*>(created.get());
        }
        existing->state.setProperty(settingsProperty, JSON::toString(describeSettings(after), true), &session.edit->getUndoManager());
    }

    auto res = describeSettings(after);
    auto* obj = res.getDynamicObject();
    obj->setProperty("trackId", track.itemID.toString());
    obj->setProperty("inAudioGraph", existing != nullptr && existing->isInAudioGraph());
    return res;
}
} // namespace afm
