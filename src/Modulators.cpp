#include "Commands.h"
#include "Modulators.h"
#include "TrackMonitoring.h"
#include "TrackMacros.h"
#include "ParallelRacks.h"
#include "TrackFolders.h"
#include <tracktion_graph/tracktion_graph.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestUtilities.h>
#include <tracktion_graph/tracktion_graph/tracktion_TestNodes.h>
#include <tracktion_engine/playback/graph/tracktion_TracktionEngineNode.h>
#include <tracktion_engine/playback/graph/tracktion_EditNodeBuilder.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>

namespace afm {
using namespace juce;

namespace {

const Identifier modulatorTypeId("AFM_MODULATOR");
const Identifier propModType("modType"), propModName("name"), propBipolar("bipolar");
const Identifier propShape("shape"), propSync("sync"), propRetrigger("retrigger");
const Identifier propRateBeats("rateBeats"), propRateHz("rateHz"), propPhase("phase"), propSmooth("smooth");
const Identifier propSourceTrack("sourceTrack"), propAttackMs("attackMs"), propReleaseMs("releaseMs"), propGainDb("gainDb");
const Identifier propSteps("steps"), propStepBeats("stepBeats"), propGlide("glide");
const Identifier propTargetOrder("AFM_MOD_ORDER");

const Identifier presetModBankType("AFM_MODULATOR_BANK"), presetModRowType("AFM_MODULATOR_PRESET");
const Identifier presetModTargetType("AFM_MODULATOR_TARGET");

constexpr int maxModulatorsPerTrack = 8;
constexpr int maxTargetsPerModulator = 32;
constexpr int maxStepCount = 32;

enum class ModKind : int { lfo = 0, envelope = 1, step = 2 };
enum class LfoShape : int {
    sine = 0, triangle = 1, sawUp = 2, sawDown = 3, square = 4, sampleHold = 5, smoothRandom = 6
};

uint32_t fnv1a32(const String& s) noexcept {
    uint32_t h = 2166136261u;
    for (const char* p = s.toRawUTF8(); *p != '\0'; ++p) {
        h ^= static_cast<uint8_t>(*p);
        h *= 16777619u;
    }
    return h;
}

float randomForCycle(uint32_t seed, int64_t cycle) noexcept {
    uint64_t x = (uint64_t(seed) << 32) ^ (uint64_t(cycle) * 0x9E3779B97F4A7C15ULL);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x = x ^ (x >> 31);
    return static_cast<float>(x >> 40) * (1.0f / 16777216.0f);
}

int sidechainBusIdForTrack(te::EditItemID trackId) noexcept {
    constexpr size_t magic = 0xaf40d5c8a1b3ULL;
    return static_cast<int>(tracktion::hash(magic, trackId.getRawID()));
}

ModKind parseModKind(const String& t) {
    if (t == "lfo") return ModKind::lfo;
    if (t == "envelope") return ModKind::envelope;
    if (t == "step") return ModKind::step;
    require(false, "Unknown modulator type; expected lfo, envelope or step");
    return ModKind::lfo;
}

String modKindString(ModKind k) {
    switch (k) {
        case ModKind::lfo: return "lfo";
        case ModKind::envelope: return "envelope";
        case ModKind::step: return "step";
    }
    return "lfo";
}

LfoShape parseLfoShape(const String& s) {
    if (s == "sine") return LfoShape::sine;
    if (s == "triangle") return LfoShape::triangle;
    if (s == "saw_up") return LfoShape::sawUp;
    if (s == "saw_down") return LfoShape::sawDown;
    if (s == "square") return LfoShape::square;
    if (s == "sample_hold") return LfoShape::sampleHold;
    if (s == "smooth_random") return LfoShape::smoothRandom;
    require(false, "Invalid LFO shape; expected sine, triangle, saw_up, saw_down, square, sample_hold or smooth_random");
    return LfoShape::sine;
}

String lfoShapeString(LfoShape s) {
    switch (s) {
        case LfoShape::sine: return "sine";
        case LfoShape::triangle: return "triangle";
        case LfoShape::sawUp: return "saw_up";
        case LfoShape::sawDown: return "saw_down";
        case LfoShape::square: return "square";
        case LfoShape::sampleHold: return "sample_hold";
        case LfoShape::smoothRandom: return "smooth_random";
    }
    return "sine";
}

std::vector<float> defaultStepValues() {
    return {1.0f, 0.5f, 0.75f, 0.25f, 1.0f, 0.0f, 0.5f, 0.25f};
}

String serializeSteps(const std::vector<float>& steps) {
    StringArray parts;
    for (float v : steps) parts.add(String(v, 7));
    return parts.joinIntoString(",");
}

std::vector<float> deserializeSteps(const String& text) {
    if (text.isEmpty()) return defaultStepValues();
    StringArray tokens;
    tokens.addTokens(text, ",", "");
    std::vector<float> out;
    out.reserve((size_t)jmin(maxStepCount, tokens.size()));
    for (int i = 0; i < tokens.size() && (int)out.size() < maxStepCount; ++i) {
        const auto s = tokens[i].trim().toStdString();
        float v = 0.0f;
        const auto end = s.data() + s.size();
        const auto parsed = std::from_chars(s.data(), end, v);
        if (parsed.ec == std::errc{} && parsed.ptr == end && std::isfinite(v))
            out.push_back(jlimit(0.0f, 1.0f, v));
    }
    return out.empty() ? defaultStepValues() : out;
}

double finiteNumberField(const var& obj, const char* field, double minVal, double maxVal, const String& errorMessage) {
    require(obj.isObject() && obj.hasProperty(field), errorMessage);
    const auto& v = obj[field];
    require((v.isDouble() || v.isInt() || v.isInt64()) && !v.isBool(), errorMessage);
    const double d = static_cast<double>(v);
    require(std::isfinite(d) && d >= minVal && d <= maxVal, errorMessage);
    return d;
}

bool strictBoolField(const var& obj, const char* field, const String& errorMessage) {
    require(obj.isObject() && obj.hasProperty(field) && obj[field].isBool(), errorMessage);
    return static_cast<bool>(obj[field]);
}

String validateModulatorName(const var& rawName) {
    require(rawName.isString(), "Modulator name must be 1 to 80 single-line characters");
    const auto trimmed = rawName.toString().trim();
    require(trimmed.isNotEmpty() && trimmed.length() <= 80 && !trimmed.containsAnyOf("\r\n\t"),
        "Modulator name must be 1 to 80 single-line characters");
    return trimmed;
}

float evaluateLfoUnipolar(LfoShape shape, double continuousCycles, float smooth, uint32_t seed) noexcept {
    const double floored = std::floor(continuousCycles);
    const int64_t cycleIndex = static_cast<int64_t>(floored);
    float p = static_cast<float>(continuousCycles - floored);
    if (p < 0.0f) p = 0.0f;
    if (p >= 1.0f) p = 0.99999994f;
    const float s = jlimit(0.0f, 1.0f, smooth);

    switch (shape) {
        case LfoShape::sine:
            return 0.5f + 0.5f * std::sin(p * MathConstants<float>::twoPi);
        case LfoShape::triangle:
            return p < 0.5f ? (2.0f * p) : (2.0f - 2.0f * p);
        case LfoShape::sawUp:
            return p;
        case LfoShape::sawDown:
            return 1.0f - p;
        case LfoShape::square:
            return p < 0.5f ? 1.0f : 0.0f;
        case LfoShape::sampleHold: {
            const float rk = randomForCycle(seed, cycleIndex);
            if (s <= 1.0e-6f || p >= s) return rk;
            const float prev = randomForCycle(seed, cycleIndex - 1);
            const float w = 0.5f - 0.5f * std::cos(MathConstants<float>::pi * (p / s));
            return jlimit(0.0f, 1.0f, prev + (rk - prev) * w);
        }
        case LfoShape::smoothRandom: {
            const float rPrev2 = randomForCycle(seed, cycleIndex - 2);
            const float rPrev1 = randomForCycle(seed, cycleIndex - 1);
            const float rk = randomForCycle(seed, cycleIndex);
            const float w = 0.5f - 0.5f * std::cos(MathConstants<float>::pi * p);
            const float u0 = rPrev1 + (rk - rPrev1) * w;
            const float omp = 1.0f - p;
            const float u1 = 0.5f * omp * omp * rPrev2 + (0.5f + p - p * p) * rPrev1 + 0.5f * p * p * rk;
            return jlimit(0.0f, 1.0f, (1.0f - s) * u0 + s * u1);
        }
    }
    return 0.0f;
}

float evaluateStepUnipolar(const float* steps, int count, double beats, float stepBeats, float glide) noexcept {
    if (count <= 0) return 0.0f;
    const double sb = std::max(0.0625, static_cast<double>(stepBeats));
    const double pos = beats / sb;
    const double posFloor = std::floor(pos);
    const int64_t rawIdx = static_cast<int64_t>(posFloor);
    int idx = static_cast<int>(rawIdx % count);
    if (idx < 0) idx += count;
    const int nextIdx = (idx + 1) % count;
    const float frac = jlimit(0.0f, 1.0f, static_cast<float>(pos - posFloor));
    const float s0 = steps[idx];
    const float s1 = steps[nextIdx];
    const float g = jlimit(0.0f, 1.0f, glide);
    if (g <= 1.0e-6f) return s0;
    const float startGlide = 1.0f - g;
    if (frac <= startGlide) return s0;
    const float t = jlimit(0.0f, 1.0f, (frac - startGlide) / g);
    return jlimit(0.0f, 1.0f, s0 + (s1 - s0) * t);
}

class ModulatorBlockDriver;

//==============================================================================
class TrackModulator final : public te::Modifier, private ValueTree::Listener {
public:
    struct Assignment final : public te::AutomatableParameter::ModifierAssignment {
        Assignment(const ValueTree& v, const TrackModulator& owner)
            : te::AutomatableParameter::ModifierAssignment(owner.edit, v), modId(owner.itemID) {}

        bool isForModifierSource(const te::AutomatableParameter::ModifierSource& source) const override {
            if (const auto* m = dynamic_cast<const TrackModulator*>(&source))
                return m->itemID == modId;
            return false;
        }
        const te::EditItemID modId;
    };

    TrackModulator(te::Edit& e, const ValueTree& v)
        : te::Modifier(e, v),
          tempoPosition(te::createPosition(e.tempoSequence)),
          messageTempoPosition(te::createPosition(e.tempoSequence)) {
        auto* um = &edit.getUndoManager();
        rateBeatsVal.referTo(state, propRateBeats, um, 1.0f);
        rateHzVal.referTo(state, propRateHz, um, 1.0f);
        phaseVal.referTo(state, propPhase, um, 0.0f);
        smoothVal.referTo(state, propSmooth, um, 0.0f);
        attackMsVal.referTo(state, propAttackMs, um, 10.0f);
        releaseMsVal.referTo(state, propReleaseMs, um, 150.0f);
        gainDbVal.referTo(state, propGainDb, um, 0.0f);
        stepBeatsVal.referTo(state, propStepBeats, um, 0.25f);
        glideVal.referTo(state, propGlide, um, 0.0f);

        auto addLinearParam = [this](const String& id, const String& label, NormalisableRange<float> range,
                                     CachedValue<float>& attached, const String& suffix) -> te::AutomatableParameter::Ptr {
            te::AutomatableParameter::Ptr p = new te::SuffixedParameter(id, label, *this, range, suffix);
            addAutomatableParameter(p);
            p->attachToCurrentValue(attached);
            return p;
        };

        rateBeatsParam = addLinearParam("rateBeats", String::fromUTF8("速度"), {0.0625f, 64.0f}, rateBeatsVal, String::fromUTF8("拍"));
        rateHzParam    = addLinearParam("rateHz",    String::fromUTF8("速度"), {0.01f, 40.0f},   rateHzVal,    "Hz");
        phaseParam     = addLinearParam("phase",     String::fromUTF8("相位"), {0.0f, 1.0f},     phaseVal,     {});
        smoothParam    = addLinearParam("smooth",    String::fromUTF8("平滑"), {0.0f, 1.0f},     smoothVal,    {});
        attackMsParam  = addLinearParam("attackMs",  String::fromUTF8("起音"), {0.1f, 500.0f},   attackMsVal,  "ms");
        releaseMsParam = addLinearParam("releaseMs", String::fromUTF8("释放"), {5.0f, 5000.0f},  releaseMsVal, "ms");
        gainDbParam    = addLinearParam("gainDb",    String::fromUTF8("增益"), {-24.0f, 24.0f},  gainDbVal,    "dB");
        stepBeatsParam = addLinearParam("stepBeats", String::fromUTF8("步长"), {0.0625f, 4.0f},  stepBeatsVal, String::fromUTF8("拍"));
        glideParam     = addLinearParam("glide",     String::fromUTF8("滑音"), {0.0f, 1.0f},     glideVal,     {});

        cachedSeed = fnv1a32(itemID.toString());
        syncCachedPropertiesFromState();
        syncStepsFromState();
        state.addListener(this);
    }

    ~TrackModulator() override {
        state.removeListener(this);
        if (blockDriver) removeFromBlockDriver();
        notifyListenersOfDeletion();
        for (auto* p : getAutomatableParameters()) p->detachFromCurrentValue();
        deleteAutomatableParameters();
    }

    void initialise() override {
        cachedSeed = fnv1a32(itemID.toString());
        restoreChangedParametersFromState();
        syncCachedPropertiesFromState();
        syncStepsFromState();
        if (!blockDriver) addToBlockDriver();
    }

    String getName() const override {
        const auto n = state[propModName].toString();
        return n.isNotEmpty() ? n : String("Modulator");
    }
    String getSelectableDescription() override { return getName(); }

    bool usesValueFifo() const noexcept override { return false; }
    bool isModulatorEnabled() const override { return enabledAtomic.load(std::memory_order_acquire); }

    ProcessingPosition getProcessingPosition() override { return ProcessingPosition::none; }

    te::AutomatableParameter::ModifierAssignment* createAssignment(const ValueTree& v) override {
        return new Assignment(v, *this);
    }

    void initialise(double sr, int /*blockSizeSamples*/) override {
        audioSampleRate.store(sr > 0.0 ? sr : 48000.0, std::memory_order_release);
        envelopeState = 0.0f;
    }

    void deinitialise() override {
        envelopeState = 0.0f;
    }

    ModKind kind() const noexcept { return static_cast<ModKind>(kindAtomic.load(std::memory_order_acquire)); }
    bool isBipolar() const noexcept { return bipolarAtomic.load(std::memory_order_acquire); }
    bool isTempoSync() const noexcept { return syncTempoAtomic.load(std::memory_order_acquire); }
    bool isNoteRetrigger() const noexcept { return retriggerNoteAtomic.load(std::memory_order_acquire); }
    te::EditItemID sidechainSourceTrackId() const noexcept {
        return te::EditItemID::fromRawID(sidechainRawIdAtomic.load(std::memory_order_acquire));
    }

    float applyPolarity(float unipolar) const noexcept {
        const float u = jlimit(0.0f, 1.0f, unipolar);
        return isBipolar() ? (2.0f * u - 1.0f) : u;
    }

    float getCurrentValue() override {
        if (!isModulatorEnabled()) return 0.0f;
        return currentOutputAtomic.load(std::memory_order_acquire);
    }

    float evaluateMessageThreadOutput(te::TimePosition editTime) {
        if (!isModulatorEnabled()) return 0.0f;
        if (edit.getTransport().isPlaying())
            return currentOutputAtomic.load(std::memory_order_acquire);
        return computeAtEditTime(editTime, false);
    }

    float getValueForEditTime(te::TimePosition editTime, bool realtime) override {
        if (!isModulatorEnabled()) return 0.0f;
        if (realtime) {
            const double sec = editTime.inSeconds();
            if (sec == lastRealtimeEvalSec) return lastRealtimeEvalValue;
            const float out = computeAtEditTime(editTime, true);
            realtimeConsumed.store(true, std::memory_order_relaxed);
            lastRealtimeEvalSec = sec;
            lastRealtimeEvalValue = out;
            fastEvalTimeSec = sec;
            fastEvalValue = out;
            currentOutputAtomic.store(out, std::memory_order_release);
            return out;
        }
        return computeAtEditTime(editTime, false);
    }

    // Called from PrePluginModulatorNode on the audio thread before track plugins run.
    void recordMidiBlock(const te::MidiMessageArray& midi, te::TimePosition blockStart, double blockSeconds) noexcept {
        lastRealtimeEvalSec = -1.0e30;
        fastEvalTimeSec = -1.0e30;
        if (!isModulatorEnabled() || kind() != ModKind::lfo || !isNoteRetrigger()) return;
        const double startSec = blockStart.inSeconds();
        // Carry over latest note-on from previous block if this block doesn't replace it at t=0.
        int count = 0;
        for (const auto& m : midi) {
            if (m.isNoteOn() && count < (int)blockNoteOns.size()) {
                const double offset = jlimit(0.0, std::max(0.0, blockSeconds), m.getTimeStamp());
                blockNoteOns[(size_t)count++] = startSec + offset;
            }
        }
        blockNoteOnStartSec = startSec;
        blockNoteOnCount = count;
        if (count > 0) {
            // Keep the last note-on anchored for subsequent blocks too.
            activeNoteAnchorSec = blockNoteOns[(size_t)(count - 1)];
            tempoPosition.set(te::TimePosition::fromSeconds(activeNoteAnchorSec));
            activeNoteAnchorBeats = tempoPosition.getBeats().inBeats();
            hasActiveNoteAnchor = true;
        }
    }

    // Called from PrePluginModulatorNode (sidechain) or PreFaderModulatorNode (own track) on audio thread.
    void processAudioDetector(choc::buffer::ChannelArrayView<float> audioView,
                              te::TimePosition blockStart, double sampleRate, bool forceZero) noexcept {
        lastRealtimeEvalSec = -1.0e30;
        if (sampleRate <= 0.0) sampleRate = audioSampleRate.load(std::memory_order_relaxed);
        const int numFrames = static_cast<int>(audioView.getNumFrames());
        const int numChannels = static_cast<int>(audioView.getNumChannels());
        if (!isModulatorEnabled() || forceZero || numFrames <= 0) {
            if (forceZero || !isModulatorEnabled()) envelopeState = 0.0f;
            envSubBlockCount = 1;
            envSubBlocks[0] = envelopeState;
            envBlockStartSec = blockStart.inSeconds();
            envBlockDurationSec = numFrames > 0 ? numFrames / sampleRate : 0.0;
            currentOutputAtomic.store(isModulatorEnabled() ? applyPolarity(envelopeState) : 0.0f, std::memory_order_release);
            return;
        }

        const float attackMs = jlimit(0.1f, 500.0f, attackMsParam->getCurrentValue());
        const float releaseMs = jlimit(5.0f, 5000.0f, releaseMsParam->getCurrentValue());
        const float gainDb = jlimit(-24.0f, 24.0f, gainDbParam->getCurrentValue());
        if (sampleRate != cachedEnvSr || attackMs != cachedAttackMs || releaseMs != cachedReleaseMs || gainDb != cachedGainDb) {
            cachedEnvSr = sampleRate;
            cachedAttackMs = attackMs;
            cachedReleaseMs = releaseMs;
            cachedGainDb = gainDb;
            cachedGainLinear = Decibels::decibelsToGain(gainDb);
            cachedAttackCoeff = std::exp(-1.0f / std::max(1.0f, static_cast<float>(sampleRate * attackMs * 0.001)));
            cachedReleaseCoeff = std::exp(-1.0f / std::max(1.0f, static_cast<float>(sampleRate * releaseMs * 0.001)));
        }
        const float gainLinear = cachedGainLinear;
        const float attackCoeff = cachedAttackCoeff;
        const float releaseCoeff = cachedReleaseCoeff;

        const int stride = std::max(16, (numFrames + (int)envSubBlocks.size() - 1) / (int)envSubBlocks.size());
        int bucket = 0;
        float env = envelopeState;

        if (numChannels == 2) {
            const float* c0 = audioView.getChannel(0).data.data;
            const float* c1 = audioView.getChannel(1).data.data;
            for (int frame = 0; frame < numFrames; ++frame) {
                const float peak = std::max(std::abs(c0[frame]), std::abs(c1[frame]));
                const float x = std::min(1.0f, peak * gainLinear);
                const float coeff = x > env ? attackCoeff : releaseCoeff;
                env = coeff * (env - x) + x;
                if ((frame % stride) == (stride - 1) || frame == numFrames - 1) {
                    if (bucket < (int)envSubBlocks.size())
                        envSubBlocks[(size_t)bucket++] = jlimit(0.0f, 1.0f, env);
                }
            }
        } else {
            for (int frame = 0; frame < numFrames; ++frame) {
                float peak = 0.0f;
                for (int ch = 0; ch < numChannels; ++ch)
                    peak = std::max(peak, std::abs(audioView.getSample((choc::buffer::ChannelCount)ch, (choc::buffer::FrameCount)frame)));
                const float x = std::min(1.0f, peak * gainLinear);
                const float coeff = x > env ? attackCoeff : releaseCoeff;
                env = coeff * (env - x) + x;
                if ((frame % stride) == (stride - 1) || frame == numFrames - 1) {
                    if (bucket < (int)envSubBlocks.size())
                        envSubBlocks[(size_t)bucket++] = jlimit(0.0f, 1.0f, env);
                }
            }
        }
        if (env < 1.0e-12f) env = 0.0f;
        envelopeState = jlimit(0.0f, 1.0f, env);
        envSubBlockCount = std::max(1, bucket);
        envBlockStartSec = blockStart.inSeconds();
        envBlockDurationSec = numFrames / sampleRate;
        currentOutputAtomic.store(applyPolarity(envelopeState), std::memory_order_release);
    }

    void resetEnvelopeZero() noexcept {
        lastRealtimeEvalSec = -1.0e30;
        fastEvalTimeSec = -1.0e30;
        envelopeState = 0.0f;
        envSubBlockCount = 1;
        envSubBlocks[0] = 0.0f;
        currentOutputAtomic.store(isModulatorEnabled() ? applyPolarity(0.0f) : 0.0f, std::memory_order_release);
    }

    te::AutomatableParameter::Ptr rateBeatsParam, rateHzParam, phaseParam, smoothParam;
    te::AutomatableParameter::Ptr attackMsParam, releaseMsParam, gainDbParam;
    te::AutomatableParameter::Ptr stepBeatsParam, glideParam;

    CachedValue<float> rateBeatsVal, rateHzVal, phaseVal, smoothVal;
    CachedValue<float> attackMsVal, releaseMsVal, gainDbVal;
    CachedValue<float> stepBeatsVal, glideVal;

private:
    friend class ModulatorBlockDriver;

    // Render thread: warms the fields onBlockStart touches, issued a couple of modulators ahead.
    void prefetchBlockState() const noexcept {
       #if JUCE_MSVC && JUCE_INTEL
        _mm_prefetch(reinterpret_cast<const char*>(&fastEvalTimeSec), _MM_HINT_T0);
        _mm_prefetch(reinterpret_cast<const char*>(&enabledAtomic), _MM_HINT_T0);
        _mm_prefetch(reinterpret_cast<const char*>(&lastRealtimeEvalSec), _MM_HINT_T0);
        _mm_prefetch(reinterpret_cast<const char*>(&blockNoteOnCount), _MM_HINT_T0);
       #endif
    }

    void onBlockStart(te::TimePosition editTime, int numSamples) {
        lastRealtimeEvalSec = -1.0e30;
        fastEvalTimeSec = -1.0e30;
        const double sr = std::max(1.0, getSampleRate() > 0.0 ? getSampleRate() : audioSampleRate.load(std::memory_order_relaxed));
        const double blockSec = std::max(0.0, numSamples / sr);
        setEditTime(editTime);
        updateParameterStreams(editTime);

        const double nowSec = editTime.inSeconds();
        const bool discontinuous = !streamStarted
            || std::abs(nowSec - expectedNextSec) > std::max(0.002, blockSec * 2.5);
        if (discontinuous) {
            streamStarted = true;
            freeBaseSec = nowSec;
            freeAccumCycles = 0.0;
            hasActiveNoteAnchor = false;
            prevNoteAnchorValid = false;
            blockNoteOnCount = 0;
            if (nowSec < expectedNextSec - 1.0e-4)
                envelopeState = 0.0f;
        } else {
            // Advance free-running phase from the previous block, and snapshot previous note anchor
            // so sub-blocks preceding a mid-block note-on continue smoothly.
            const float prevHz = jlimit(0.01f, 40.0f, lastBlockRateHz);
            freeAccumCycles += (nowSec - lastBlockStartSec) * static_cast<double>(prevHz);
            prevNoteAnchorValid = hasActiveNoteAnchor;
            prevNoteAnchorSec = activeNoteAnchorSec;
            prevNoteAnchorBeats = activeNoteAnchorBeats;
            blockNoteOnCount = 0;
        }
        lastBlockStartSec = nowSec;
        // Only a free-running LFO accumulates phase from its Hz rate; skip that parameter otherwise.
        if (kind() == ModKind::lfo && !isTempoSync())
            lastBlockRateHz = jlimit(0.01f, 40.0f, rateHzParam->getCurrentValue());
        expectedNextSec = nowSec + blockSec;

        if (!isModulatorEnabled()) {
            currentOutputAtomic.store(0.0f, std::memory_order_release);
            return;
        }
        // A modulator that a target read last block computes its value on the render thread when
        // first read, so this serial per-block pass only evaluates unread ones (for the UI meter).
        const bool consumed = realtimeConsumed.exchange(false, std::memory_order_relaxed);
        if (kind() != ModKind::envelope && !consumed) {
            const float out = computeAtEditTime(editTime, true);
            currentOutputAtomic.store(out, std::memory_order_release);
            if (!isNoteRetrigger()) {
                lastRealtimeEvalSec = nowSec;
                lastRealtimeEvalValue = out;
                fastEvalTimeSec = nowSec;
                fastEvalValue = out;
            }
        }
    }

    float computeAtEditTime(te::TimePosition editTime, bool realtime) {
        const auto k = kind();
        if (k == ModKind::envelope) {
            if (!realtime) return applyPolarity(0.0f);
            const double t = editTime.inSeconds();
            if (envSubBlockCount > 0 && envBlockDurationSec > 1.0e-9) {
                const double origin = sidechainSourceTrackId().isValid()
                    ? envBlockStartSec
                    : (envBlockStartSec + envBlockDurationSec);
                if (t >= origin - 1.0e-6 && t <= origin + envBlockDurationSec + 1.0e-6) {
                    const double rel = jlimit(0.0, 0.999999, (t - origin) / envBlockDurationSec);
                    const int idx = jlimit(0, envSubBlockCount - 1, static_cast<int>(rel * envSubBlockCount));
                    return applyPolarity(envSubBlocks[(size_t)idx]);
                }
            }
            return applyPolarity(envelopeState);
        }

        auto& tp = realtime ? tempoPosition : messageTempoPosition;
        tp.set(editTime);
        const double beats = tp.getBeats().inBeats();

        if (k == ModKind::step) {
            const auto& table = stepBuffers[(size_t)activeStepBuffer.load(std::memory_order_acquire)];
            const float sb = jlimit(0.0625f, 4.0f, stepBeatsParam->getCurrentValue());
            const float gl = jlimit(0.0f, 1.0f, glideParam->getCurrentValue());
            const float u = evaluateStepUnipolar(table.values.data(), table.count, beats, sb, gl);
            return applyPolarity(u);
        }

        // LFO
        const auto shape = static_cast<LfoShape>(shapeAtomic.load(std::memory_order_acquire));
        const float phase = jlimit(0.0f, 1.0f, phaseParam->getCurrentValue());
        const float smooth = jlimit(0.0f, 1.0f, smoothParam->getCurrentValue());
        const bool tempoSync = isTempoSync();
        const bool noteRetrig = isNoteRetrigger();

        double cycles = 0.0;
        const double tSec = editTime.inSeconds();

        // Resolve active note-on anchor at editTime (including mid-block note-ons!).
        bool useNoteAnchor = false;
        double anchorSec = 0.0;
        double anchorBeats = 0.0;
        if (realtime && noteRetrig) {
            double chosenSec = -1.0;
            if (blockNoteOnCount > 0 && tSec >= blockNoteOnStartSec - 1.0e-6) {
                for (int i = 0; i < blockNoteOnCount; ++i) {
                    if (blockNoteOns[(size_t)i] <= tSec + 1.0e-4)
                        chosenSec = blockNoteOns[(size_t)i];
                }
            }
            if (chosenSec >= 0.0) {
                useNoteAnchor = true;
                anchorSec = chosenSec;
                tp.set(te::TimePosition::fromSeconds(anchorSec));
                anchorBeats = tp.getBeats().inBeats();
                tp.set(editTime);
            } else if (prevNoteAnchorValid) {
                useNoteAnchor = true;
                anchorSec = prevNoteAnchorSec;
                anchorBeats = prevNoteAnchorBeats;
            } else if (hasActiveNoteAnchor && activeNoteAnchorSec <= tSec + 1.0e-4) {
                useNoteAnchor = true;
                anchorSec = activeNoteAnchorSec;
                anchorBeats = activeNoteAnchorBeats;
            }
        }

        if (tempoSync) {
            const double rateBeats = jlimit(0.0625, 64.0, static_cast<double>(rateBeatsParam->getCurrentValue()));
            const double relBeats = useNoteAnchor ? std::max(0.0, beats - anchorBeats) : beats;
            cycles = (relBeats / rateBeats) + static_cast<double>(phase);
        } else {
            const double rateHz = jlimit(0.01, 40.0, static_cast<double>(rateHzParam->getCurrentValue()));
            if (!realtime) {
                cycles = static_cast<double>(phase);
            } else if (useNoteAnchor) {
                cycles = std::max(0.0, tSec - anchorSec) * rateHz + static_cast<double>(phase);
            } else {
                const double dtFromBlockStart = std::max(0.0, tSec - lastBlockStartSec);
                cycles = freeAccumCycles + dtFromBlockStart * rateHz + static_cast<double>(phase);
            }
        }

        const float u = evaluateLfoUnipolar(shape, cycles, smooth, cachedSeed);
        return applyPolarity(u);
    }

    void syncCachedPropertiesFromState() {
        const auto typeStr = state.getProperty(propModType, "lfo").toString();
        ModKind k = ModKind::lfo;
        if (typeStr == "envelope") k = ModKind::envelope;
        else if (typeStr == "step") k = ModKind::step;
        kindAtomic.store(static_cast<int>(k), std::memory_order_release);

        const bool defBipolar = (k == ModKind::lfo);
        bipolarAtomic.store(static_cast<bool>(state.getProperty(propBipolar, defBipolar)), std::memory_order_release);
        const bool en = static_cast<bool>(state.getProperty(te::IDs::enabled, true));
        enabledAtomic.store(en, std::memory_order_release);
        fastEnabled.store(en, std::memory_order_release);

        const auto shapeStr = state.getProperty(propShape, "sine").toString();
        LfoShape sh = LfoShape::sine;
        if (shapeStr == "triangle") sh = LfoShape::triangle;
        else if (shapeStr == "saw_up") sh = LfoShape::sawUp;
        else if (shapeStr == "saw_down") sh = LfoShape::sawDown;
        else if (shapeStr == "square") sh = LfoShape::square;
        else if (shapeStr == "sample_hold") sh = LfoShape::sampleHold;
        else if (shapeStr == "smooth_random") sh = LfoShape::smoothRandom;
        shapeAtomic.store(static_cast<int>(sh), std::memory_order_release);

        syncTempoAtomic.store(state.getProperty(propSync, "tempo").toString() != "free", std::memory_order_release);
        retriggerNoteAtomic.store(state.getProperty(propRetrigger, "transport").toString() == "note", std::memory_order_release);

        const auto srcStr = state.getProperty(propSourceTrack, "").toString();
        const auto srcId = srcStr.isEmpty() ? te::EditItemID{} : te::EditItemID::fromString(srcStr);
        sidechainRawIdAtomic.store(srcId.getRawID(), std::memory_order_release);
    }

    void syncStepsFromState() {
        const auto parsed = deserializeSteps(state.getProperty(propSteps, "").toString());
        const int nextIndex = 1 - activeStepBuffer.load(std::memory_order_relaxed);
        auto& dst = stepBuffers[(size_t)nextIndex];
        dst.count = jlimit(1, maxStepCount, (int)parsed.size());
        dst.values.fill(0.0f);
        for (int i = 0; i < dst.count; ++i) dst.values[(size_t)i] = parsed[(size_t)i];
        activeStepBuffer.store(nextIndex, std::memory_order_release);
    }

    void valueTreePropertyChanged(ValueTree& v, const Identifier& prop) override {
        if (v != state) return;
        if (prop == propSteps) syncStepsFromState();
        else syncCachedPropertiesFromState();
    }
    void valueTreeChildAdded(ValueTree&, ValueTree&) override {}
    void valueTreeChildRemoved(ValueTree&, ValueTree&, int) override {}
    void valueTreeChildOrderChanged(ValueTree&, int, int) override {}
    void valueTreeParentChanged(ValueTree&) override {}

    struct StepTable {
        int count = 8;
        std::array<float, maxStepCount> values{};
    };
    std::array<StepTable, 2> stepBuffers{};
    std::atomic<int> activeStepBuffer{0};

    std::atomic<int> kindAtomic{0}, shapeAtomic{0};
    std::atomic<bool> bipolarAtomic{true}, enabledAtomic{true}, syncTempoAtomic{true}, retriggerNoteAtomic{false};
    std::atomic<uint64_t> sidechainRawIdAtomic{0};
    std::atomic<double> audioSampleRate{48000.0};
    std::atomic<float> currentOutputAtomic{0.0f};
    uint32_t cachedSeed = 0;

    std::shared_ptr<ModulatorBlockDriver> blockDriver;
    void addToBlockDriver();
    void removeFromBlockDriver();
    te::tempo::Sequence::Position tempoPosition;
    te::tempo::Sequence::Position messageTempoPosition;

    // Audio-thread playback tracking
    double lastRealtimeEvalSec = -1.0e30;
    std::atomic<bool> realtimeConsumed{false};
    float lastRealtimeEvalValue = 0.0f;
    bool streamStarted = false;
    double expectedNextSec = 0.0;
    double lastBlockStartSec = 0.0;
    float lastBlockRateHz = 1.0f;
    double freeBaseSec = 0.0;
    double freeAccumCycles = 0.0;

    bool hasActiveNoteAnchor = false;
    double activeNoteAnchorSec = 0.0;
    double activeNoteAnchorBeats = 0.0;
    bool prevNoteAnchorValid = false;
    double prevNoteAnchorSec = 0.0;
    double prevNoteAnchorBeats = 0.0;
    double blockNoteOnStartSec = 0.0;
    int blockNoteOnCount = 0;
    std::array<double, 16> blockNoteOns{};

    // Envelope detector audio-thread state
    float envelopeState = 0.0f;
    double cachedEnvSr = -1.0;
    float cachedAttackMs = -1.0f, cachedReleaseMs = -1.0f, cachedGainDb = -999.0f;
    float cachedGainLinear = 1.0f, cachedAttackCoeff = 0.0f, cachedReleaseCoeff = 0.0f;
    double envBlockStartSec = 0.0;
    double envBlockDurationSec = 0.0;
    int envSubBlockCount = 0;
    std::array<float, 32> envSubBlocks{};
};

//==============================================================================
// One per Edit, registered as a single modifier timer: advances every track modulator at block start
// in one pass (serially, before the graph runs), fetching the next modulators' state ahead so their
// cache misses overlap instead of stalling one after another.
class ModulatorBlockDriver final : public te::ModifierTimer {
public:
    explicit ModulatorBlockDriver(te::Edit& e) : edit(e) { edit.addModifierTimer(*this); }
    ~ModulatorBlockDriver() override { edit.removeModifierTimer(*this); }

    static std::shared_ptr<ModulatorBlockDriver> forEdit(te::Edit& e) {
        static CriticalSection driversLock;
        static std::map<te::Edit*, std::weak_ptr<ModulatorBlockDriver>> drivers;
        const ScopedLock sl(driversLock);
        for (auto it = drivers.begin(); it != drivers.end();)
            it = it->second.expired() ? drivers.erase(it) : std::next(it);
        if (auto existing = drivers[&e].lock()) return existing;
        auto created = std::make_shared<ModulatorBlockDriver>(e);
        drivers[&e] = created;
        return created;
    }

    void add(TrackModulator* m) {
        const ScopedLock sl(lock);
        mods.push_back(m);
    }

    void remove(TrackModulator* m) {
        const ScopedLock sl(lock);
        mods.erase(std::remove(mods.begin(), mods.end(), m), mods.end());
    }

    void updateStreamTime(te::TimePosition editTime, int numSamples) override {
        const ScopedLock sl(lock);
        const size_t n = mods.size();
        for (size_t i = 0; i < n; ++i) {
            if (i + 2 < n) mods[i + 2]->prefetchBlockState();
            mods[i]->onBlockStart(editTime, numSamples);
        }
    }

private:
    te::Edit& edit;
    CriticalSection lock;
    std::vector<TrackModulator*> mods;
};

void TrackModulator::addToBlockDriver() {
    blockDriver = ModulatorBlockDriver::forEdit(edit);
    blockDriver->add(this);
}

void TrackModulator::removeFromBlockDriver() {
    blockDriver->remove(this);
    blockDriver.reset();
}

//==============================================================================
// Graph Tap Nodes (zero heap allocations in process, zero locks)
class PrePluginModulatorTapNode final : public tracktion::graph::Node {
public:
    struct SidechainTap {
        juce::ReferenceCountedObjectPtr<TrackModulator> modulator;
        std::unique_ptr<tracktion::graph::Node> returnNode;
        te::AudioTrack* sourceTrack = nullptr;
    };

    PrePluginModulatorTapNode(std::unique_ptr<tracktion::graph::Node> mainInput,
                              std::vector<juce::ReferenceCountedObjectPtr<TrackModulator>> noteMods,
                              std::vector<SidechainTap> scTaps,
                              tracktion::graph::PlayHeadState& phs,
                              double sr,
                              size_t ownerKey)
        : input(std::move(mainInput)),
          noteModulators(std::move(noteMods)),
          sidechains(std::move(scTaps)),
          playHeadState(phs),
          sampleRate(sr),
          trackKey(ownerKey) {
        setOptimisations({tracktion::graph::ClearBuffers::no, tracktion::graph::AllocateAudioBuffer::no});
    }

    std::vector<Node*> getDirectInputNodes() override {
        std::vector<Node*> nodes;
        nodes.reserve(1 + sidechains.size());
        nodes.push_back(input.get());
        for (auto& sc : sidechains)
            if (sc.returnNode) nodes.push_back(sc.returnNode.get());
        return nodes;
    }

    tracktion::graph::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        if (!noteModulators.empty()) props.hasMidi = true;
        tracktion::hash_combine(props.nodeID, trackKey ^ 0x51deca11ULL);
        return props;
    }

    void prepareToPlay(const tracktion::graph::PlaybackInitialisationInfo& info) override {
        sampleRate = info.sampleRate;
        for (auto& m : noteModulators) m->initialise(sampleRate, info.blockSize);
        for (auto& sc : sidechains) sc.modulator->initialise(sampleRate, info.blockSize);
    }

    bool isReadyToProcess() override {
        if (!input->hasProcessed()) return false;
        for (auto& sc : sidechains)
            if (sc.returnNode && !sc.returnNode->hasProcessed()) return false;
        return true;
    }

    void process(ProcessContext& pc) override {
        auto in = input->getProcessedOutput();
        setAudioOutput(input.get(), in.audio);
        pc.buffers.midi.copyFrom(in.midi);

        const auto numFrames = pc.referenceSampleRange.getLength();
        const auto timelineRange = te::referenceSampleRangeToSplitTimelineRange(playHeadState.playHead, pc.referenceSampleRange);
        const auto editRange = te::timeRangeFromSamples(timelineRange.timelineRange1, sampleRate);
        const double blockSec = static_cast<double>(numFrames) / std::max(1.0, sampleRate);

        if (playHeadState.playHead.isPlaying()) {
            for (auto& m : noteModulators)
                m->recordMidiBlock(in.midi, editRange.getStart(), blockSec);
            for (auto& sc : sidechains) {
                const bool muted = sc.sourceTrack == nullptr || sc.sourceTrack->isMuted(true) || !sc.sourceTrack->isProcessing(true);
                if (sc.returnNode && !muted) {
                    auto scOut = sc.returnNode->getProcessedOutput();
                    sc.modulator->processAudioDetector(scOut.audio, editRange.getStart(), sampleRate, false);
                } else {
                    sc.modulator->processAudioDetector({}, editRange.getStart(), sampleRate, true);
                }
            }
        } else {
            for (auto& sc : sidechains) sc.modulator->resetEnvelopeZero();
        }
    }

private:
    std::unique_ptr<tracktion::graph::Node> input;
    std::vector<juce::ReferenceCountedObjectPtr<TrackModulator>> noteModulators;
    std::vector<SidechainTap> sidechains;
    tracktion::graph::PlayHeadState& playHeadState;
    double sampleRate = 48000.0;
    size_t trackKey = 0;
};

class PreFaderModulatorTapNode final : public tracktion::graph::Node {
public:
    PreFaderModulatorTapNode(te::AudioTrack& owner,
                             std::unique_ptr<tracktion::graph::Node> mainInput,
                             std::vector<juce::ReferenceCountedObjectPtr<TrackModulator>> envMods,
                             tracktion::graph::PlayHeadState& phs,
                             double sr)
        : track(owner),
          input(std::move(mainInput)),
          envelopeModulators(std::move(envMods)),
          playHeadState(phs),
          sampleRate(sr) {
        setOptimisations({tracktion::graph::ClearBuffers::no, tracktion::graph::AllocateAudioBuffer::no});
    }

    std::vector<Node*> getDirectInputNodes() override { return {input.get()}; }

    tracktion::graph::NodeProperties getNodeProperties() override {
        auto props = input->getNodeProperties();
        tracktion::hash_combine(props.nodeID, static_cast<size_t>(track.itemID.getRawID()) ^ 0x9efade77ULL);
        return props;
    }

    void prepareToPlay(const tracktion::graph::PlaybackInitialisationInfo& info) override {
        sampleRate = info.sampleRate;
        for (auto& m : envelopeModulators) m->initialise(sampleRate, info.blockSize);
    }

    bool isReadyToProcess() override { return input->hasProcessed(); }

    void process(ProcessContext& pc) override {
        auto in = input->getProcessedOutput();
        setAudioOutput(input.get(), in.audio);
        pc.buffers.midi.copyFrom(in.midi);

        const auto timelineRange = te::referenceSampleRangeToSplitTimelineRange(playHeadState.playHead, pc.referenceSampleRange);
        const auto editRange = te::timeRangeFromSamples(timelineRange.timelineRange1, sampleRate);
        const bool muted = track.isMuted(true) || !track.isProcessing(true);

        if (playHeadState.playHead.isPlaying()) {
            for (auto& m : envelopeModulators)
                m->processAudioDetector(in.audio, editRange.getStart(), sampleRate, muted);
        } else {
            for (auto& m : envelopeModulators)
                m->resetEnvelopeZero();
        }
    }

private:
    te::AudioTrack& track;
    std::unique_ptr<tracktion::graph::Node> input;
    std::vector<juce::ReferenceCountedObjectPtr<TrackModulator>> envelopeModulators;
    tracktion::graph::PlayHeadState& playHeadState;
    double sampleRate = 48000.0;
};

//==============================================================================
juce::ReferenceCountedArray<TrackModulator> typedModulators(te::AudioTrack& track) {
    juce::ReferenceCountedArray<TrackModulator> out;
    if (auto* list = track.getModifierList())
        for (auto* m : list->getModifiers())
            if (auto* tm = dynamic_cast<TrackModulator*>(m))
                out.add(tm);
    return out;
}

TrackModulator* findTrackModulator(te::AudioTrack& track, const String& id) {
    for (auto* m : typedModulators(track))
        if (m->itemID.toString() == id)
            return m;
    return nullptr;
}

bool isTrackAudioSourceEligible(te::AudioTrack& candidate) {
    if (isVcaTrack(candidate)) return false;
    if (isFolderTrack(candidate) && !isSummingFolder(candidate)) return false;
    return true;
}

bool trackFeedsInto(te::AudioTrack& start, const te::AudioTrack& target) {
    std::multimap<te::EditItemID, te::AudioTrack*> sidechains;
    for (auto* t : te::getAudioTracks(start.edit)) {
        for (auto* p : t->pluginList)
            if (auto src = p->getSidechainSourceID(); src.isValid()) sidechains.emplace(src, t);
        if (auto archive = frozenSource(*t); archive.isValid())
            for (const auto& child : archive)
                if (child.hasType(te::IDs::PLUGIN))
                    if (auto src = te::EditItemID::fromVar(child[te::IDs::sidechainSourceID]); src.isValid())
                        sidechains.emplace(src, t);
        for (auto* mod : typedModulators(*t))
            if (auto src = mod->sidechainSourceTrackId(); src.isValid())
                sidechains.emplace(src, t);
    }
    std::vector<te::AudioTrack*> pending{&start};
    std::set<te::AudioTrack*> visited;
    while (!pending.empty()) {
        auto* cur = pending.back();
        pending.pop_back();
        if (cur == &target) return true;
        if (!visited.insert(cur).second) continue;
        if (auto* dst = cur->getOutput().getDestinationTrack()) pending.push_back(dst);
        for (auto* p : cur->pluginList)
            if (auto* send = dynamic_cast<te::AuxSendPlugin*>(p))
                if (auto* dst = sendDestination(*send)) pending.push_back(dst);
        const auto [first, last] = sidechains.equal_range(cur->itemID);
        for (auto it = first; it != last; ++it) pending.push_back(it->second);
    }
    return false;
}

bool isTrackModulatorSidechainSource(te::AudioTrack& source) {
    const auto id = source.itemID;
    for (auto* t : te::getAudioTracks(source.edit))
        for (auto* m : typedModulators(*t))
            if (m->kind() == ModKind::envelope && m->sidechainSourceTrackId() == id)
                return true;
    return false;
}

ValueTree pluginAssignments(const te::Plugin& p) {
    return p.state.getChildWithName(te::IDs::MODIFIERASSIGNMENTS);
}

ValueTree macroAssignmentsTree(te::AudioTrack& track) {
    if (auto* vol = track.getVolumePlugin()) {
        auto macrosState = vol->state.getChildWithName(te::IDs::MACROPARAMETERS);
        if (macrosState.isValid())
            return macrosState.getChildWithName(te::IDs::MODIFIERASSIGNMENTS);
    }
    return {};
}

bool isModulatorAssignment(const ValueTree& state) {
    return state.hasType(modulatorTypeId);
}

struct ModTargetSpec {
    bool isMacro = false;
    te::Plugin::Ptr device;
    te::MacroParameter::Ptr macro;
    te::AutomatableParameter::Ptr parameter;
    float depth = 0.0f;
    int order = 0;
};

std::vector<ModTargetSpec> collectModulatorTargets(te::AudioTrack& track, TrackModulator& mod) {
    std::vector<ModTargetSpec> rows;
    const auto modId = mod.itemID;
    for (auto* dev : soundDevices(track)) {
        for (const auto& a : pluginAssignments(*dev)) {
            if (!isModulatorAssignment(a) || te::EditItemID::fromProperty(a, te::IDs::source) != modId) continue;
            const auto pid = a[te::IDs::paramID].toString();
            auto param = dev->getAutomatableParameterByID(pid);
            if (!param) continue;
            rows.push_back({false, dev, {}, param, static_cast<float>(a[te::IDs::value]), static_cast<int>(a.getProperty(propTargetOrder, 0))});
        }
    }
    const auto macros = trackMacros(track);
    if (auto macroTree = macroAssignmentsTree(track); macroTree.isValid()) {
        for (const auto& a : macroTree) {
            if (!isModulatorAssignment(a) || te::EditItemID::fromProperty(a, te::IDs::source) != modId) continue;
            const auto mid = a[te::IDs::paramID].toString();
            for (auto* m : macros) {
                if (m->paramID == mid) {
                    rows.push_back({true, {}, m, m, static_cast<float>(a[te::IDs::value]), static_cast<int>(a.getProperty(propTargetOrder, 0))});
                    break;
                }
            }
        }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.order < b.order; });
    return rows;
}

std::vector<ModTargetSpec> parseModulatorTargets(te::AudioTrack& track, const var& targetsVar) {
    const auto* arr = targetsVar.getArray();
    require(arr != nullptr && arr->size() <= maxTargetsPerModulator,
        "Use an array of up to 32 modulator targets");
    const auto slots = soundDevices(track);
    const auto macros = trackMacros(track);
    std::vector<ModTargetSpec> result;
    result.reserve((size_t)arr->size());
    std::set<String> seenKeys;

    for (int i = 0; i < arr->size(); ++i) {
        const auto& row = (*arr)[i];
        require(row.isObject(), "Each modulator target must specify either {instanceId, parameterId, depth} or {macroId, depth}");
        const bool hasInstance = row.hasProperty("instanceId") || row.hasProperty("parameterId");
        const bool hasMacro = row.hasProperty("macroId");
        require(hasInstance != hasMacro,
            "Each modulator target must specify either {instanceId, parameterId, depth} or {macroId, depth}");
        const float depth = static_cast<float>(finiteNumberField(row, "depth", -1.0, 1.0,
            "Target depth must be between -1 and 1"));

        if (hasMacro) {
            const auto macroId = stringField(row, "macroId");
            require(seenKeys.insert("macro:" + macroId).second, "Duplicate modulator target in the same modulator");
            te::MacroParameter::Ptr foundMacro;
            for (auto* m : macros) if (m->paramID == macroId) { foundMacro = m; break; }
            require(foundMacro != nullptr, "Target track macro not found");
            result.push_back({true, {}, foundMacro, foundMacro, depth, i});
        } else {
            const auto instanceId = stringField(row, "instanceId");
            const auto paramId = stringField(row, "parameterId");
            require(seenKeys.insert("dev:" + instanceId + ":" + paramId).second,
                "Duplicate modulator target in the same modulator");
            auto it = std::find_if(slots.begin(), slots.end(),
                [&](te::Plugin* d) { return d->itemID.toString() == instanceId; });
            require(it != slots.end() && isPluginReady(**it), "Target device not found on this track");
            auto* dev = *it;
            auto param = dev->getAutomatableParameterByID(paramId);
            require(param != nullptr, "Target plugin parameter not found");
            require(controllingMacro(*dev, paramId).isEmpty(),
                "Target parameter is controlled by a track macro; modulate that macro instead");
            result.push_back({false, dev, {}, param, depth, i});
        }
    }
    return result;
}

void refreshParameterAndMacroChildren(te::Edit& edit, te::AutomatableParameter& p) {
    if (edit.getTransport().isPlaying()) return;
    const auto cursor = edit.getTransport().getPosition();
    p.updateToFollowCurve(cursor);
    if (auto* macro = dynamic_cast<te::MacroParameter*>(&p)) {
        for (auto* target : te::getAllParametersBeingModifiedBy(edit, *macro))
            target->updateToFollowCurve(cursor);
    }
}

void applyModulatorTargets(te::AudioTrack& track, TrackModulator& mod, const std::vector<ModTargetSpec>& desired) {
    auto* um = &track.edit.getUndoManager();
    const auto current = collectModulatorTargets(track, mod);

    // Remove targets that are no longer present
    for (const auto& old : current) {
        const bool kept = std::any_of(desired.begin(), desired.end(), [&](const auto& d) {
            return d.parameter.get() == old.parameter.get();
        });
        if (!kept) {
            old.parameter->removeModifier(mod);
            refreshParameterAndMacroChildren(track.edit, *old.parameter);
        }
    }

    // Add or update desired targets in order
    for (const auto& t : desired) {
        te::AutomatableParameter::ModifierAssignment::Ptr found;
        for (auto* ass : t.parameter->getAssignments()) {
            if (ass->isForModifierSource(mod)) {
                found = ass;
                break;
            }
        }
        if (!found)
            found = t.parameter->addModifier(mod, t.depth, 0.0f, 0.0f);
        else
            found->value.setValue(t.depth, um);

        require(found != nullptr, "Could not bind modulator target");
        found->state.setProperty(propTargetOrder, t.order, um);
        refreshParameterAndMacroChildren(track.edit, *t.parameter);
    }
}

void removeAllModulatorTargets(te::AudioTrack& track, TrackModulator& mod) {
    const auto current = collectModulatorTargets(track, mod);
    for (const auto& t : current) {
        t.parameter->removeModifier(mod);
        refreshParameterAndMacroChildren(track.edit, *t.parameter);
    }
}

String defaultModulatorName(te::AudioTrack& track, ModKind kind) {
    const String prefix = kind == ModKind::lfo ? String("LFO ")
        : kind == ModKind::envelope ? String::fromUTF8("包络 ")
        : String::fromUTF8("步进 ");
    const auto existing = typedModulators(track);
    for (int n = 1; n <= 1024; ++n) {
        const auto candidate = prefix + String(n);
        const bool taken = std::any_of(existing.begin(), existing.end(), [&](TrackModulator* m) {
            return m->getName().equalsIgnoreCase(candidate);
        });
        if (!taken) return candidate;
    }
    return prefix + "1";
}

struct ParsedModSettings {
    std::optional<bool> bipolar;
    // lfo
    std::optional<String> shape, sync, retrigger;
    std::optional<float> rate, phase, smooth;
    // envelope
    std::optional<String> source;
    std::optional<float> attackMs, releaseMs, gainDb;
    // step
    std::optional<std::vector<float>> steps;
    std::optional<float> stepBeats, glide;
};

ParsedModSettings validateSettingsForKind(te::AudioTrack& track, ModKind kind, const String& currentSync,
                                          const var& topParams, const var& settingsObj) {
    ParsedModSettings out;
    if (topParams.hasProperty("bipolar"))
        out.bipolar = strictBoolField(topParams, "bipolar", "bipolar must be true or false");

    if (settingsObj.isVoid()) return out;
    const auto* dyn = settingsObj.getDynamicObject();
    require(dyn != nullptr, "settings must be an object");

    // Pre-check sync if LFO so rate is validated against the effective sync mode.
    String effectiveSync = currentSync;
    if (kind == ModKind::lfo && settingsObj.hasProperty("sync")) {
        require(settingsObj["sync"].isString(), "Invalid LFO sync mode; expected tempo or free");
        effectiveSync = settingsObj["sync"].toString();
        require(effectiveSync == "tempo" || effectiveSync == "free",
            "Invalid LFO sync mode; expected tempo or free");
        out.sync = effectiveSync;
    }

    for (const auto& entry : dyn->getProperties()) {
        const auto key = entry.name.toString();
        if (key == "bipolar") {
            const bool b = strictBoolField(settingsObj, "bipolar", "bipolar must be true or false");
            require(!out.bipolar.has_value() || *out.bipolar == b, "Conflicting bipolar values supplied");
            out.bipolar = b;
            continue;
        }
        if (kind == ModKind::lfo) {
            if (key == "sync") continue;
            if (key == "shape") {
                require(entry.value.isString(),
                    "Invalid LFO shape; expected sine, triangle, saw_up, saw_down, square, sample_hold or smooth_random");
                const auto s = entry.value.toString();
                parseLfoShape(s);
                out.shape = s;
            } else if (key == "rate") {
                if (effectiveSync == "tempo")
                    out.rate = static_cast<float>(finiteNumberField(settingsObj, "rate", 0.0625, 64.0,
                        "LFO tempo rate must be between 0.0625 and 64 beats"));
                else
                    out.rate = static_cast<float>(finiteNumberField(settingsObj, "rate", 0.01, 40.0,
                        "LFO free rate must be between 0.01 and 40 Hz"));
            } else if (key == "phase") {
                out.phase = static_cast<float>(finiteNumberField(settingsObj, "phase", 0.0, 1.0,
                    "LFO phase must be between 0 and 1"));
            } else if (key == "retrigger") {
                require(entry.value.isString(), "Invalid LFO retrigger mode; expected transport or note");
                const auto r = entry.value.toString();
                require(r == "transport" || r == "note", "Invalid LFO retrigger mode; expected transport or note");
                out.retrigger = r;
            } else if (key == "smooth") {
                out.smooth = static_cast<float>(finiteNumberField(settingsObj, "smooth", 0.0, 1.0,
                    "LFO smooth must be between 0 and 1"));
            } else {
                require(false, "Unknown setting '" + key + "' for lfo modulator");
            }
        } else if (kind == ModKind::envelope) {
            if (key == "source") {
                require(entry.value.isString(), "Envelope source must be a track ID string or empty string");
                const auto srcId = entry.value.toString();
                if (srcId.isNotEmpty()) {
                    te::AudioTrack* found = nullptr;
                    for (auto* cand : te::getAudioTracks(track.edit))
                        if (cand->itemID.toString() == srcId) { found = cand; break; }
                    require(found != nullptr, "Envelope source track not found");
                    require(found != &track, "Use an empty source string for the current track; sidechain source cannot be the track itself");
                    require(isTrackAudioSourceEligible(*found), "Envelope source must be an audio-producing track");
                    require(!trackFeedsInto(track, *found), "Envelope sidechain source would create a feedback loop");
                }
                out.source = srcId;
            } else if (key == "attackMs") {
                out.attackMs = static_cast<float>(finiteNumberField(settingsObj, "attackMs", 0.1, 500.0,
                    "Envelope attackMs must be between 0.1 and 500 ms"));
            } else if (key == "releaseMs") {
                out.releaseMs = static_cast<float>(finiteNumberField(settingsObj, "releaseMs", 5.0, 5000.0,
                    "Envelope releaseMs must be between 5 and 5000 ms"));
            } else if (key == "gainDb") {
                out.gainDb = static_cast<float>(finiteNumberField(settingsObj, "gainDb", -24.0, 24.0,
                    "Envelope gainDb must be between -24 and 24 dB"));
            } else {
                require(false, "Unknown setting '" + key + "' for envelope modulator");
            }
        } else {
            if (key == "steps") {
                const auto* arr = entry.value.getArray();
                require(arr != nullptr && arr->size() >= 1 && arr->size() <= maxStepCount,
                    "Step modulator steps must be an array of 1 to 32 values");
                std::vector<float> vals;
                vals.reserve((size_t)arr->size());
                for (const auto& item : *arr) {
                    require((item.isDouble() || item.isInt() || item.isInt64()) && !item.isBool(),
                        "Each step value in steps must be between 0 and 1");
                    const double d = static_cast<double>(item);
                    require(std::isfinite(d) && d >= 0.0 && d <= 1.0,
                        "Each step value in steps must be between 0 and 1");
                    vals.push_back(static_cast<float>(d));
                }
                out.steps = std::move(vals);
            } else if (key == "stepBeats") {
                out.stepBeats = static_cast<float>(finiteNumberField(settingsObj, "stepBeats", 0.0625, 4.0,
                    "Step modulator stepBeats must be between 0.0625 and 4 beats"));
            } else if (key == "glide") {
                out.glide = static_cast<float>(finiteNumberField(settingsObj, "glide", 0.0, 1.0,
                    "Step modulator glide must be between 0 and 1"));
            } else {
                require(false, "Unknown setting '" + key + "' for step modulator");
            }
        }
    }
    return out;
}

var describeModulator(te::AudioTrack& track, TrackModulator& mod) {
    const auto k = mod.kind();
    const auto cursor = track.edit.getTransport().getPosition();
    Array<var> targetRows;
    for (const auto& t : collectModulatorTargets(track, mod)) {
        if (t.isMacro) {
            targetRows.add(object({{"macroId", t.macro->paramID}, {"depth", (double)t.depth}}));
        } else {
            targetRows.add(object({{"instanceId", t.device->itemID.toString()},
                                   {"parameterId", t.parameter->paramID},
                                   {"depth", (double)t.depth}}));
        }
    }

    auto obj = object({
        {"id", mod.itemID.toString()},
        {"type", modKindString(k)},
        {"name", mod.getName()},
        {"enabled", mod.isModulatorEnabled()},
        {"bipolar", mod.isBipolar()},
    });
    auto* props = obj.getDynamicObject();

    if (k == ModKind::lfo) {
        const bool tempoSync = mod.isTempoSync();
        props->setProperty("shape", mod.state.getProperty(propShape, "sine").toString());
        props->setProperty("sync", tempoSync ? "tempo" : "free");
        props->setProperty("rate", (double)(tempoSync ? mod.rateBeatsParam->getCurrentValue() : mod.rateHzParam->getCurrentValue()));
        props->setProperty("phase", (double)mod.phaseParam->getCurrentValue());
        props->setProperty("retrigger", mod.isNoteRetrigger() ? "note" : "transport");
        props->setProperty("smooth", (double)mod.smoothParam->getCurrentValue());
    } else if (k == ModKind::envelope) {
        props->setProperty("source", mod.state.getProperty(propSourceTrack, "").toString());
        props->setProperty("attackMs", (double)mod.attackMsParam->getCurrentValue());
        props->setProperty("releaseMs", (double)mod.releaseMsParam->getCurrentValue());
        props->setProperty("gainDb", (double)mod.gainDbParam->getCurrentValue());
    } else {
        Array<var> stepArr;
        for (float v : deserializeSteps(mod.state.getProperty(propSteps, "").toString()))
            stepArr.add((double)v);
        props->setProperty("steps", stepArr);
        props->setProperty("stepBeats", (double)mod.stepBeatsParam->getCurrentValue());
        props->setProperty("glide", (double)mod.glideParam->getCurrentValue());
    }

    props->setProperty("targets", targetRows);
    props->setProperty("value", (double)mod.evaluateMessageThreadOutput(cursor));
    return obj;
}

float normalizedBaseForParameter(te::Edit& edit, te::AutomatableParameter& param) {
    if (edit.getTransport().isPlaying())
        return jlimit(0.0f, 1.0f, param.valueRange.convertTo0to1(param.getCurrentBaseValue()));

    const auto cursor = edit.getTransport().getPosition();
    if (auto* macro = dynamic_cast<te::MacroParameter*>(&param)) {
        if (macro->hasAutomationPoints() && edit.getAutomationRecordManager().isReadingAutomation() && !macro->getCurve().bypass.get())
            return jlimit(0.0f, 1.0f, macro->getCurve().getValueAt(cursor, (float)macro->value));
        return jlimit(0.0f, 1.0f, (float)macro->value);
    }
    if (param.hasAutomationPoints() && edit.getAutomationRecordManager().isReadingAutomation() && !param.getCurve().bypass.get())
        return jlimit(0.0f, 1.0f, param.valueRange.convertTo0to1(param.getCurve().getValueAt(cursor, param.getCurrentExplicitValue())));
    return jlimit(0.0f, 1.0f, param.valueRange.convertTo0to1(param.getCurrentExplicitValue()));
}

TrackModulator& createModulatorOnTrack(te::AudioTrack& track, ModKind kind, const String& name, bool enabled, bool bipolar) {
    auto* list = track.getModifierList();
    require(list != nullptr, "Track modulator list unavailable");
    ValueTree state(modulatorTypeId);
    state.setProperty(propModType, modKindString(kind), nullptr);
    state.setProperty(propModName, name, nullptr);
    state.setProperty(te::IDs::enabled, enabled, nullptr);
    state.setProperty(propBipolar, bipolar, nullptr);
    if (kind == ModKind::lfo) {
        state.setProperty(propShape, "sine", nullptr);
        state.setProperty(propSync, "tempo", nullptr);
        state.setProperty(propRateBeats, 1.0f, nullptr);
        state.setProperty(propRateHz, 1.0f, nullptr);
        state.setProperty(propPhase, 0.0f, nullptr);
        state.setProperty(propRetrigger, "transport", nullptr);
        state.setProperty(propSmooth, 0.0f, nullptr);
    } else if (kind == ModKind::envelope) {
        state.setProperty(propSourceTrack, "", nullptr);
        state.setProperty(propAttackMs, 10.0f, nullptr);
        state.setProperty(propReleaseMs, 150.0f, nullptr);
        state.setProperty(propGainDb, 0.0f, nullptr);
    } else {
        state.setProperty(propSteps, serializeSteps(defaultStepValues()), nullptr);
        state.setProperty(propStepBeats, 0.25f, nullptr);
        state.setProperty(propGlide, 0.0f, nullptr);
    }
    auto inserted = list->insertModifier(state, -1, nullptr);
    auto* mod = dynamic_cast<TrackModulator*>(inserted.get());
    require(mod != nullptr, "Could not create track modulator");
    mod->enabled.setValue(enabled ? 1.0f : 0.0f, &track.edit.getUndoManager());
    mod->enabledParam->setParameter(enabled ? 1.0f : 0.0f, dontSendNotification);
    return *mod;
}

void applyModulatorSettings(te::AudioTrack& track, TrackModulator& mod, const ParsedModSettings& s) {
    auto* um = &track.edit.getUndoManager();
    bool needsGraphRebuild = false;

    if (s.bipolar.has_value())
        mod.state.setProperty(propBipolar, *s.bipolar, um);

    if (mod.kind() == ModKind::lfo) {
        if (s.shape.has_value()) mod.state.setProperty(propShape, *s.shape, um);
        if (s.sync.has_value()) mod.state.setProperty(propSync, *s.sync, um);
        const bool tempoSync = (s.sync.has_value() ? *s.sync : mod.state.getProperty(propSync, "tempo").toString()) != "free";
        if (s.rate.has_value()) {
            if (tempoSync) mod.rateBeatsParam->setParameter(*s.rate, sendNotification);
            else mod.rateHzParam->setParameter(*s.rate, sendNotification);
        }
        if (s.phase.has_value()) mod.phaseParam->setParameter(*s.phase, sendNotification);
        if (s.retrigger.has_value()) {
            const auto prev = mod.state.getProperty(propRetrigger, "transport").toString();
            if (prev != *s.retrigger) needsGraphRebuild = true;
            mod.state.setProperty(propRetrigger, *s.retrigger, um);
        }
        if (s.smooth.has_value()) mod.smoothParam->setParameter(*s.smooth, sendNotification);
    } else if (mod.kind() == ModKind::envelope) {
        if (s.source.has_value()) {
            const auto prev = mod.state.getProperty(propSourceTrack, "").toString();
            if (prev != *s.source) needsGraphRebuild = true;
            mod.state.setProperty(propSourceTrack, *s.source, um);
        }
        if (s.attackMs.has_value()) mod.attackMsParam->setParameter(*s.attackMs, sendNotification);
        if (s.releaseMs.has_value()) mod.releaseMsParam->setParameter(*s.releaseMs, sendNotification);
        if (s.gainDb.has_value()) mod.gainDbParam->setParameter(*s.gainDb, sendNotification);
    } else {
        if (s.steps.has_value()) mod.state.setProperty(propSteps, serializeSteps(*s.steps), um);
        if (s.stepBeats.has_value()) mod.stepBeatsParam->setParameter(*s.stepBeats, sendNotification);
        if (s.glide.has_value()) mod.glideParam->setParameter(*s.glide, sendNotification);
    }

    if (needsGraphRebuild)
        track.edit.restartPlayback();
}

} // namespace

//==============================================================================
void installModulatorEngineHooks() {
    static bool installed = false;
    if (installed) return;
    installed = true;

    te::ModifierList::createCustomModifier = [](te::Edit& edit, const ValueTree& v) -> te::Modifier* {
        return new TrackModulator(edit, v);
    };

    te::EditNodeBuilder::createPrePluginTrackModulatorNode =
        [](te::Track& t, std::unique_ptr<tracktion::graph::Node> node,
           tracktion::graph::PlayHeadState& playHeadState, const te::CreateNodeParams& params)
        -> std::unique_ptr<tracktion::graph::Node> {
            auto* at = dynamic_cast<te::AudioTrack*>(&t);
            if (!at) return node;
            node = addTrackMonitoring(*at, std::move(node), playHeadState, params);
            if (!node) return node;
            std::vector<juce::ReferenceCountedObjectPtr<TrackModulator>> noteMods;
            std::vector<PrePluginModulatorTapNode::SidechainTap> scTaps;
            for (auto* m : typedModulators(*at)) {
                if (m->kind() == ModKind::lfo && m->isNoteRetrigger())
                    noteMods.emplace_back(m);
                else if (m->kind() == ModKind::envelope) {
                    const auto scId = m->sidechainSourceTrackId();
                    if (scId.isValid()) {
                        te::AudioTrack* srcTrack = te::findAudioTrackForID(t.edit, scId);
                        auto ret = tracktion::graph::makeNode<tracktion::graph::ReturnNode>(
                            sidechainBusIdForTrack(scId), static_cast<size_t>(m->itemID.getRawID()));
                        scTaps.push_back({m, std::move(ret), srcTrack});
                    }
                }
            }
            if (noteMods.empty() && scTaps.empty()) return node;
            return tracktion::graph::makeNode<PrePluginModulatorTapNode>(
                std::move(node), std::move(noteMods), std::move(scTaps),
                playHeadState, params.sampleRate, static_cast<size_t>(t.itemID.getRawID()));
        };

    te::EditNodeBuilder::createPreFaderTrackModulatorNode =
        [](te::AudioTrack& at, std::unique_ptr<tracktion::graph::Node> node,
           tracktion::graph::PlayHeadState& playHeadState, const te::CreateNodeParams& params)
        -> std::unique_ptr<tracktion::graph::Node> {
            if (!node) return node;
            std::vector<juce::ReferenceCountedObjectPtr<TrackModulator>> selfEnvMods;
            for (auto* m : typedModulators(at))
                if (m->kind() == ModKind::envelope && !m->sidechainSourceTrackId().isValid())
                    selfEnvMods.emplace_back(m);
            if (selfEnvMods.empty()) return node;
            return tracktion::graph::makeNode<PreFaderModulatorTapNode>(
                at, std::move(node), std::move(selfEnvMods), playHeadState, params.sampleRate);
        };

    te::EditNodeBuilder::createPostMuteTrackModulatorSendNode =
        [](te::AudioTrack& at, std::unique_ptr<tracktion::graph::Node> node, const te::CreateNodeParams&)
        -> std::unique_ptr<tracktion::graph::Node> {
            if (!node || !isTrackModulatorSidechainSource(at)) return node;
            return tracktion::graph::makeNode<te::SendNode>(std::move(node), sidechainBusIdForTrack(at.itemID));
        };
    // Extended sidechain taps wrap the pre-fader hook above, so they are installed after it.
    installSidechainEngineHooks();
}

juce::ReferenceCountedArray<te::Modifier> trackModulators(te::AudioTrack& track) {
    juce::ReferenceCountedArray<te::Modifier> out;
    for (auto* m : typedModulators(track)) out.add(m);
    return out;
}

juce::Array<var> modulatingModulatorIds(te::AudioTrack& ownerTrack, const te::Plugin& device, const String& parameterId) {
    Array<var> ids;
    const auto tree = pluginAssignments(device);
    if (!tree.isValid()) return ids;
    for (auto* m : typedModulators(ownerTrack)) {
        for (const auto& a : tree) {
            if (isModulatorAssignment(a)
                && a[te::IDs::paramID].toString() == parameterId
                && te::EditItemID::fromProperty(a, te::IDs::source) == m->itemID) {
                ids.add(m->itemID.toString());
                break;
            }
        }
    }
    return ids;
}

juce::Array<var> modulatingModulatorIdsForMacro(te::AudioTrack& ownerTrack, const String& macroId) {
    Array<var> ids;
    const auto tree = macroAssignmentsTree(ownerTrack);
    if (!tree.isValid()) return ids;
    for (auto* m : typedModulators(ownerTrack)) {
        for (const auto& a : tree) {
            if (isModulatorAssignment(a)
                && a[te::IDs::paramID].toString() == macroId
                && te::EditItemID::fromProperty(a, te::IDs::source) == m->itemID) {
                ids.add(m->itemID.toString());
                break;
            }
        }
    }
    return ids;
}

bool isModulatedByTrackModulator(te::AudioTrack& ownerTrack, const te::Plugin& device, const String& parameterId) {
    return !modulatingModulatorIds(ownerTrack, device, parameterId).isEmpty();
}

void addModulatorAutomationTargets(te::AudioTrack& track, std::vector<AutomationTarget>& targets) {
    for (auto* m : typedModulators(track)) {
        const auto id = m->itemID.toString();
        const auto label = m->getName() + " ";
        if (m->kind() == ModKind::lfo) {
            auto* rateP = m->isTempoSync() ? m->rateBeatsParam.get() : m->rateHzParam.get();
            targets.push_back({"mod:" + id + ":rate",   label + String::fromUTF8("速度"), rateP});
            targets.push_back({"mod:" + id + ":phase",  label + String::fromUTF8("相位"), m->phaseParam.get()});
            targets.push_back({"mod:" + id + ":smooth", label + String::fromUTF8("平滑"), m->smoothParam.get()});
        } else if (m->kind() == ModKind::envelope) {
            targets.push_back({"mod:" + id + ":attackMs",  label + String::fromUTF8("起音"), m->attackMsParam.get()});
            targets.push_back({"mod:" + id + ":releaseMs", label + String::fromUTF8("释放"), m->releaseMsParam.get()});
            targets.push_back({"mod:" + id + ":gainDb",    label + String::fromUTF8("增益"), m->gainDbParam.get()});
        } else {
            targets.push_back({"mod:" + id + ":stepBeats", label + String::fromUTF8("步长"), m->stepBeatsParam.get()});
            targets.push_back({"mod:" + id + ":glide",     label + String::fromUTF8("滑音"), m->glideParam.get()});
        }
    }
}

bool isModulatorAutomationParam(const te::AutomatableParameter& p) {
    return dynamic_cast<const TrackModulator*>(&p.automatableEditElement) != nullptr;
}

void refreshTrackModulatorTargets(te::AudioTrack& track) {
    if (track.edit.getTransport().isPlaying()) return;
    for (auto* m : typedModulators(track))
        for (const auto& t : collectModulatorTargets(track, *m))
            refreshParameterAndMacroChildren(track.edit, *t.parameter);
}

void removeMacroModulatorAssignments(te::AudioTrack& track, const String& macroId) {
    if (auto tree = macroAssignmentsTree(track); tree.isValid()) {
        auto* um = &track.edit.getUndoManager();
        for (int i = tree.getNumChildren(); --i >= 0;) {
            auto child = tree.getChild(i);
            if (isModulatorAssignment(child) && child[te::IDs::paramID].toString() == macroId)
                tree.removeChild(child, um);
        }
    }
}

std::vector<std::pair<te::EditItemID, te::AudioTrack*>> modulatorSidechainEdges(te::Edit& edit) {
    std::vector<std::pair<te::EditItemID, te::AudioTrack*>> edges;
    for (auto* t : te::getAudioTracks(edit))
        for (auto* m : typedModulators(*t))
            if (auto src = m->sidechainSourceTrackId(); src.isValid())
                edges.emplace_back(src, t);
    return edges;
}

void removeModulatorRoutesToTrack(te::AudioTrack& removed) {
    auto* um = &removed.edit.getUndoManager();
    const auto removedId = removed.itemID.toString();
    for (auto* t : te::getAudioTracks(removed.edit)) {
        if (t == &removed) continue;
        for (auto* m : typedModulators(*t)) {
            if (m->state.getProperty(propSourceTrack, "").toString() == removedId)
                m->state.setProperty(propSourceTrack, "", um);
        }
    }
}

//==============================================================================
// Commands: modulator.get, modulator.configure, modulator.remove, modulator.values
var Session::executeModulators(const String& method, const var& p) {
    auto* t = track(stringField(p, "trackId"));

    if (method == "modulator.get") {
        Array<var> rows;
        for (auto* m : typedModulators(*t)) rows.add(describeModulator(*t, *m));
        return object({{"trackId", t->itemID.toString()}, {"modulators", rows}, {"revision", revision}});
    }

    if (method == "modulator.values") {
        auto valuesObj = object({});
        auto* vProps = valuesObj.getDynamicObject();
        const auto cursor = edit->getTransport().getPosition();
        const auto mods = typedModulators(*t);
        std::set<te::EditItemID> modIds;
        for (auto* m : mods) {
            modIds.insert(m->itemID);
            vProps->setProperty(m->itemID.toString(), (double)m->evaluateMessageThreadOutput(cursor));
        }

        Array<var> targetOut;
        if (!mods.isEmpty()) {
            for (auto* dev : soundDevices(*t)) {
                const auto tree = pluginAssignments(*dev);
                if (!tree.isValid() || tree.getNumChildren() == 0) continue;
                std::set<String> paramIds;
                for (const auto& a : tree) {
                    if (isModulatorAssignment(a) && modIds.contains(te::EditItemID::fromProperty(a, te::IDs::source)))
                        paramIds.insert(a[te::IDs::paramID].toString());
                }
                if (paramIds.empty()) continue;
                const auto instId = dev->itemID.toString();
                for (auto* param : dev->getAutomatableParameters()) {
                    if (!paramIds.contains(param->paramID)) continue;
                    const double baseNorm = normalizedBaseForParameter(*edit, *param);
                    const double modNorm = jlimit(0.0, 1.0, (double)param->getCurrentNormalisedValue());
                    targetOut.add(object({{"instanceId", instId},
                                          {"parameterId", param->paramID},
                                          {"base", baseNorm},
                                          {"modulated", modNorm}}));
                }
            }
            if (auto macroTree = macroAssignmentsTree(*t); macroTree.isValid() && macroTree.getNumChildren() > 0) {
                std::set<String> macroIds;
                for (const auto& a : macroTree) {
                    if (isModulatorAssignment(a) && modIds.contains(te::EditItemID::fromProperty(a, te::IDs::source)))
                        macroIds.insert(a[te::IDs::paramID].toString());
                }
                if (!macroIds.empty()) {
                    for (auto* macro : trackMacros(*t)) {
                        if (!macroIds.contains(macro->paramID)) continue;
                        const double baseNorm = normalizedBaseForParameter(*edit, *macro);
                        const double modNorm = jlimit(0.0, 1.0, (double)macro->getCurrentNormalisedValue());
                        targetOut.add(object({{"macroId", macro->paramID},
                                              {"base", baseNorm},
                                              {"modulated", modNorm}}));
                    }
                }
            }
        }
        return object({{"values", valuesObj}, {"targets", targetOut}});
    }

    require(!isFrozenTrack(*t) && !isFreezing(*t), "Unfreeze the track before editing modulators");
    require(!edit->getTransport().isRecording(), "Stop recording before editing modulators");

    if (method == "modulator.remove") {
        const auto modId = stringField(p, "modulatorId");
        auto* mod = findTrackModulator(*t, modId);
        require(mod != nullptr, "Track modulator not found");
        beginParameterEdit(*edit);
        removeAllModulatorTargets(*t, *mod);
        mod->remove();
        endParameterEdit(*edit);
        return object({{"trackId", t->itemID.toString()}, {"modulatorId", modId}});
    }

    require(method == "modulator.configure", "Unknown modulator command");
    const bool hasId = p.hasProperty("modulatorId") && !p["modulatorId"].isVoid() && p["modulatorId"].toString().isNotEmpty();
    TrackModulator* existing = nullptr;
    ModKind kind = ModKind::lfo;

    if (hasId) {
        existing = findTrackModulator(*t, stringField(p, "modulatorId"));
        require(existing != nullptr, "Track modulator not found");
        kind = existing->kind();
        if (p.hasProperty("type") && !p["type"].isVoid()) {
            const auto reqKind = parseModKind(stringField(p, "type"));
            require(reqKind == kind, "Cannot change the type of an existing modulator");
        }
    } else {
        require(p.hasProperty("type") && p["type"].isString(), "Modulator type is required when creating a modulator");
        kind = parseModKind(stringField(p, "type"));
        require(typedModulators(*t).size() < maxModulatorsPerTrack, "This track already has 8 modulators");
    }

    const String nextName = p.hasProperty("name")
        ? validateModulatorName(p["name"])
        : (existing ? existing->getName() : defaultModulatorName(*t, kind));
    const bool nextEnabled = p.hasProperty("enabled")
        ? strictBoolField(p, "enabled", "enabled must be true or false")
        : (existing ? existing->isModulatorEnabled() : true);
    const String currentSync = existing ? existing->state.getProperty(propSync, "tempo").toString() : String("tempo");
    const auto parsedSettings = validateSettingsForKind(*t, kind, currentSync, p, p.hasProperty("settings") ? p["settings"] : var());
    const bool hasTargets = p.hasProperty("targets");
    const auto parsedTargets = hasTargets ? parseModulatorTargets(*t, p["targets"]) : std::vector<ModTargetSpec>{};

    // All validation passed; perform atomic mutation within the current undo transaction.
    beginParameterEdit(*edit);
    auto* um = &edit->getUndoManager();
    TrackModulator* mod = existing;
    if (!mod) {
        const bool defaultBipolar = (kind == ModKind::lfo);
        const bool initialBipolar = parsedSettings.bipolar.value_or(defaultBipolar);
        mod = &createModulatorOnTrack(*t, kind, nextName, nextEnabled, initialBipolar);
    } else {
        if (p.hasProperty("name")) mod->state.setProperty(propModName, nextName, um);
        if (p.hasProperty("enabled")) {
            mod->state.setProperty(te::IDs::enabled, nextEnabled, um);
            mod->enabled.setValue(nextEnabled ? 1.0f : 0.0f, um);
            mod->enabledParam->setParameter(nextEnabled ? 1.0f : 0.0f, dontSendNotification);
        }
    }

    applyModulatorSettings(*t, *mod, parsedSettings);
    if (hasTargets) applyModulatorTargets(*t, *mod, parsedTargets);
    else refreshTrackModulatorTargets(*t);
    endParameterEdit(*edit);

    return object({
        {"modulatorId", mod->itemID.toString()},
        {"modulator", describeModulator(*t, *mod)},
        {"revision", revision}
    });
}

//==============================================================================
// Live gesture support for modulator.configure (numeric settings & target depth)
std::vector<ModulatorLiveResolved> resolveModulatorLiveTargets(Session& session, const var& params) {
    require(params.isObject(), "modulator.configure live params must be an object");
    auto* owner = session.track(stringField(params, "trackId"));
    require(!isFrozenTrack(*owner), String::fromUTF8("请先解冻轨道再编辑调制器"));
    auto* mod = findTrackModulator(*owner, stringField(params, "modulatorId"));
    require(mod != nullptr, "Track modulator not found");

    auto resolveSetting = [&](const String& name, const std::optional<var>& initial) -> ModulatorLiveResolved {
        ModulatorLiveResolved r;
        r.modulator = mod;
        r.settingName = name;
        if (mod->kind() == ModKind::lfo) {
            if (name == "rate") {
                if (mod->isTempoSync()) { r.settingParam = mod->rateBeatsParam; r.minVal = 0.0625; r.maxVal = 64.0; }
                else { r.settingParam = mod->rateHzParam; r.minVal = 0.01; r.maxVal = 40.0; }
            } else if (name == "phase") { r.settingParam = mod->phaseParam; r.minVal = 0.0; r.maxVal = 1.0; }
            else if (name == "smooth") { r.settingParam = mod->smoothParam; r.minVal = 0.0; r.maxVal = 1.0; }
            else require(false, "Unsupported live LFO setting: " + name);
        } else if (mod->kind() == ModKind::envelope) {
            if (name == "attackMs") { r.settingParam = mod->attackMsParam; r.minVal = 0.1; r.maxVal = 500.0; }
            else if (name == "releaseMs") { r.settingParam = mod->releaseMsParam; r.minVal = 5.0; r.maxVal = 5000.0; }
            else if (name == "gainDb") { r.settingParam = mod->gainDbParam; r.minVal = -24.0; r.maxVal = 24.0; }
            else require(false, "Unsupported live envelope setting: " + name);
        } else {
            if (name == "stepBeats") { r.settingParam = mod->stepBeatsParam; r.minVal = 0.0625; r.maxVal = 4.0; }
            else if (name == "glide") { r.settingParam = mod->glideParam; r.minVal = 0.0; r.maxVal = 1.0; }
            else require(false, "Unsupported live step setting: " + name);
        }
        if (initial.has_value() && !initial->isVoid()) {
            const auto holder = object({{"v", *initial}});
            r.initialValue = static_cast<float>(finiteNumberField(holder, "v", r.minVal, r.maxVal,
                "Modulator live setting '" + name + "' is out of range"));
        }
        return r;
    };

    // Target depth live gesture: params has target:{instanceId,parameterId}/{macroId} or top-level instanceId/macroId
    const bool hasNestedTarget = params.hasProperty("target") && params["target"].isObject();
    const var targetSpec = hasNestedTarget ? params["target"] : params;
    if (hasNestedTarget || params.hasProperty("instanceId") || params.hasProperty("macroId")) {
        const bool isMacro = targetSpec.hasProperty("macroId");
        te::AutomatableParameter::Ptr targetParam;
        if (isMacro) {
            const auto mid = stringField(targetSpec, "macroId");
            for (auto* m : trackMacros(*owner)) if (m->paramID == mid) { targetParam = m; break; }
            require(targetParam != nullptr, "Target track macro not found");
        } else {
            const auto iid = stringField(targetSpec, "instanceId");
            const auto pid = stringField(targetSpec, "parameterId");
            for (auto* d : soundDevices(*owner))
                if (d->itemID.toString() == iid) { targetParam = d->getAutomatableParameterByID(pid); break; }
            require(targetParam != nullptr, "Target plugin parameter not found");
        }
        te::AutomatableParameter::ModifierAssignment::Ptr found;
        for (auto* ass : targetParam->getAssignments())
            if (ass->isForModifierSource(*mod)) { found = ass; break; }
        require(found != nullptr, "Modulator target assignment not found");
        ModulatorLiveResolved r;
        r.modulator = mod;
        r.depthAssignment = found;
        r.targetParam = targetParam;
        r.settingName = "depth";
        r.minVal = -1.0;
        r.maxVal = 1.0;
        if (targetSpec.hasProperty("depth") && !targetSpec["depth"].isVoid())
            r.initialValue = static_cast<float>(finiteNumberField(targetSpec, "depth", -1.0, 1.0,
                "Target depth must be between -1 and 1"));
        return {r};
    }

    if (params.hasProperty("setting") || params.hasProperty("parameter")) {
        const auto key = stringField(params, params.hasProperty("setting") ? "setting" : "parameter");
        return {resolveSetting(key, std::nullopt)};
    }

    require(params.hasProperty("settings") && params["settings"].isObject(),
        "Specify settings, setting/parameter, or target for modulator.configure live gesture");
    const auto* dyn = params["settings"].getDynamicObject();
    require(dyn != nullptr && dyn->getProperties().size() >= 1 && dyn->getProperties().size() <= 8,
        "Live modulator.configure settings must contain 1 to 8 numeric fields");
    std::vector<ModulatorLiveResolved> list;
    for (const auto& entry : dyn->getProperties())
        list.push_back(resolveSetting(entry.name.toString(), entry.value));
    return list;
}

void applyModulatorDepthAssignment(te::AutomatableParameter::ModifierAssignment& assignment,
                                   te::AutomatableParameter* targetParam, float depth) {
    const float clamped = jlimit(-1.0f, 1.0f, depth);
    assignment.state.setProperty(te::IDs::value, clamped, nullptr);
    assignment.value.forceUpdateOfCachedValue();
    if (targetParam) refreshParameterAndMacroChildren(assignment.edit, *targetParam);
}

//==============================================================================
// Track Presets & Track Duplication
ValueTree saveModulatorBank(te::AudioTrack& track) {
    ValueTree bank(presetModBankType);
    const auto slots = soundDevices(track);
    const auto macros = trackMacros(track);

    for (auto* m : typedModulators(track)) {
        ValueTree row(presetModRowType);
        const auto k = m->kind();
        row.setProperty(propModType, modKindString(k), nullptr);
        row.setProperty(propModName, m->getName(), nullptr);
        row.setProperty(te::IDs::enabled, m->isModulatorEnabled(), nullptr);
        row.setProperty(propBipolar, m->isBipolar(), nullptr);
        if (k == ModKind::lfo) {
            row.setProperty(propShape, m->state.getProperty(propShape, "sine"), nullptr);
            row.setProperty(propSync, m->isTempoSync() ? "tempo" : "free", nullptr);
            row.setProperty(propRateBeats, (double)m->rateBeatsParam->getCurrentExplicitValue(), nullptr);
            row.setProperty(propRateHz, (double)m->rateHzParam->getCurrentExplicitValue(), nullptr);
            row.setProperty(propPhase, (double)m->phaseParam->getCurrentExplicitValue(), nullptr);
            row.setProperty(propRetrigger, m->isNoteRetrigger() ? "note" : "transport", nullptr);
            row.setProperty(propSmooth, (double)m->smoothParam->getCurrentExplicitValue(), nullptr);
        } else if (k == ModKind::envelope) {
            const auto srcId = m->state.getProperty(propSourceTrack, "").toString();
            row.setProperty(propSourceTrack, srcId, nullptr);
            if (srcId.isNotEmpty()) {
                if (auto* srcTrack = te::findAudioTrackForID(track.edit, te::EditItemID::fromString(srcId)))
                    row.setProperty("sourceTrackName", srcTrack->getName(), nullptr);
            }
            row.setProperty(propAttackMs, (double)m->attackMsParam->getCurrentExplicitValue(), nullptr);
            row.setProperty(propReleaseMs, (double)m->releaseMsParam->getCurrentExplicitValue(), nullptr);
            row.setProperty(propGainDb, (double)m->gainDbParam->getCurrentExplicitValue(), nullptr);
        } else {
            row.setProperty(propSteps, m->state.getProperty(propSteps, serializeSteps(defaultStepValues())), nullptr);
            row.setProperty(propStepBeats, (double)m->stepBeatsParam->getCurrentExplicitValue(), nullptr);
            row.setProperty(propGlide, (double)m->glideParam->getCurrentExplicitValue(), nullptr);
        }

        for (const auto& target : collectModulatorTargets(track, *m)) {
            ValueTree child(presetModTargetType);
            child.setProperty("depth", (double)target.depth, nullptr);
            child.setProperty("order", target.order, nullptr);
            if (target.isMacro) {
                int macroIdx = -1;
                for (int i = 0; i < macros.size(); ++i)
                    if (macros[i]->paramID == target.macro->paramID) { macroIdx = i; break; }
                if (macroIdx < 0) continue;
                child.setProperty("macroIndex", macroIdx, nullptr);
            } else {
                const int slot = slots.indexOf(target.device.get());
                if (slot < 0) continue;
                child.setProperty("slot", slot, nullptr);
                child.setProperty(te::IDs::paramID, target.parameter->paramID, nullptr);
            }
            row.addChild(child, -1, nullptr);
        }
        bank.addChild(row, -1, nullptr);
    }
    return bank;
}

void validateModulatorBank(const ValueTree& bank, const te::Plugin::Array& plugins, int macroCount) {
    if (!bank.isValid()) return;
    require(bank.hasType(presetModBankType) && bank.getNumChildren() <= maxModulatorsPerTrack,
        "Invalid modulator preset bank");
    for (const auto& row : bank) {
        require(row.hasType(presetModRowType) && row.getNumChildren() <= maxTargetsPerModulator,
            "Invalid modulator preset entry");
        const auto kind = parseModKind(row[propModType].toString());
        validateModulatorName(row[propModName]);
        require(row[te::IDs::enabled].isBool() && row[propBipolar].isBool(), "Invalid modulator preset flags");
        if (kind == ModKind::lfo) {
            parseLfoShape(row[propShape].toString());
            const auto sync = row[propSync].toString();
            require(sync == "tempo" || sync == "free", "Invalid preset LFO sync");
            const auto retrig = row[propRetrigger].toString();
            require(retrig == "transport" || retrig == "note", "Invalid preset LFO retrigger");
        }
        for (const auto& t : row) {
            require(t.hasType(presetModTargetType), "Invalid modulator preset target");
            const double depth = (double)t["depth"];
            require(std::isfinite(depth) && depth >= -1.0 && depth <= 1.0, "Invalid modulator preset target depth");
            if (t.hasProperty("macroIndex")) {
                const int mi = (int)t.getProperty("macroIndex", -1);
                require(mi >= 0 && mi < macroCount, "Modulator preset references an unavailable macro");
            } else {
                const int slot = (int)t.getProperty("slot", -1);
                require(slot >= 0 && slot < plugins.size(), "Modulator preset references an unavailable device");
                auto param = plugins[slot]->getAutomatableParameterByID(t[te::IDs::paramID].toString());
                require(param != nullptr, "Modulator preset references an unavailable parameter");
            }
        }
    }
}

void loadModulatorBank(te::AudioTrack& track, const ValueTree& bank, const te::Plugin::Array& plugins, Array<var>& warnings) {
    if (!bank.isValid()) return;
    const auto macros = trackMacros(track);

    for (const auto& row : bank) {
        if (!row.hasType(presetModRowType)) continue;
        const auto kind = parseModKind(row[propModType].toString());
        const auto name = row[propModName].toString();
        const bool enabled = (bool)row[te::IDs::enabled];
        const bool bipolar = (bool)row[propBipolar];
        auto& mod = createModulatorOnTrack(track, kind, name, enabled, bipolar);

        ParsedModSettings s;
        s.bipolar = bipolar;
        if (kind == ModKind::lfo) {
            s.shape = row[propShape].toString();
            s.sync = row[propSync].toString();
            s.retrigger = row[propRetrigger].toString();
            s.phase = jlimit(0.0f, 1.0f, (float)row[propPhase]);
            s.smooth = jlimit(0.0f, 1.0f, (float)row[propSmooth]);
            mod.rateBeatsParam->setParameter(jlimit(0.0625f, 64.0f, (float)row[propRateBeats]), sendNotification);
            mod.rateHzParam->setParameter(jlimit(0.01f, 40.0f, (float)row[propRateHz]), sendNotification);
        } else if (kind == ModKind::envelope) {
            String srcId = row[propSourceTrack].toString();
            if (srcId.isNotEmpty()) {
                te::AudioTrack* found = nullptr;
                for (auto* cand : te::getAudioTracks(track.edit))
                    if (cand->itemID.toString() == srcId) { found = cand; break; }
                if (!found || found == &track || !isTrackAudioSourceEligible(*found) || trackFeedsInto(track, *found)) {
                    const auto savedName = row.getProperty("sourceTrackName", srcId).toString();
                    warnings.add("Modulator \"" + name + "\": sidechain source track \"" + savedName
                        + "\" is unavailable in this project; reset to current track.");
                    srcId = "";
                }
            }
            s.source = srcId;
            s.attackMs = jlimit(0.1f, 500.0f, (float)row[propAttackMs]);
            s.releaseMs = jlimit(5.0f, 5000.0f, (float)row[propReleaseMs]);
            s.gainDb = jlimit(-24.0f, 24.0f, (float)row[propGainDb]);
        } else {
            s.steps = deserializeSteps(row[propSteps].toString());
            s.stepBeats = jlimit(0.0625f, 4.0f, (float)row[propStepBeats]);
            s.glide = jlimit(0.0f, 1.0f, (float)row[propGlide]);
        }
        applyModulatorSettings(track, mod, s);

        std::vector<ModTargetSpec> targets;
        int idx = 0;
        for (const auto& t : row) {
            if (!t.hasType(presetModTargetType)) continue;
            const float depth = jlimit(-1.0f, 1.0f, (float)t["depth"]);
            const int order = (int)t.getProperty("order", idx++);
            if (t.hasProperty("macroIndex")) {
                auto macro = macros[(int)t["macroIndex"]];
                targets.push_back({true, {}, macro, macro, depth, order});
            } else {
                auto dev = plugins[(int)t["slot"]];
                auto param = dev->getAutomatableParameterByID(t[te::IDs::paramID].toString());
                targets.push_back({false, dev, {}, param, depth, order});
            }
        }
        applyModulatorTargets(track, mod, targets);
    }
}

void remapRackModulatorSources(te::AudioTrack& original, te::AudioTrack& duplicate, const juce::Array<te::Plugin*>& plugins) {
    const auto srcMods = typedModulators(original);
    const auto dstMods = typedModulators(duplicate);
    if (srcMods.isEmpty()) return;
    require(srcMods.size() == dstMods.size(), "Could not copy the track modulator bank");
    auto* undo = &duplicate.edit.getUndoManager();
    for (auto* plugin : plugins) {
        auto tree = pluginAssignments(*plugin);
        if (!tree.isValid()) continue;
        for (int i = 0; i < tree.getNumChildren(); ++i) {
            auto mapping = tree.getChild(i);
            if (!isModulatorAssignment(mapping)) continue;
            const auto srcId = te::EditItemID::fromProperty(mapping, te::IDs::source);
            for (int mIdx = 0; mIdx < srcMods.size(); ++mIdx) {
                if (srcMods[mIdx]->itemID == srcId) {
                    auto copy = mapping.createCopy();
                    dstMods[mIdx]->itemID.setProperty(copy, te::IDs::source, nullptr);
                    tree.removeChild(mapping, undo);
                    tree.addChild(copy, i, undo);
                    break;
                }
            }
        }
    }
}

} // namespace afm
