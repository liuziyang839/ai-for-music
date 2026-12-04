#include "BuiltinDynamics.h"
#include "BuiltinContinuity.h"

namespace afm {
using namespace juce;
using namespace builtin;
namespace {
class DynamicsPlugin : public te::Plugin, private Timer {
public:
    DynamicsPlugin(te::PluginCreationInfo info, DynamicsKind type) : Plugin(info), kind(type), dsp(type) {
        const auto specs = parameterSpecs(kind);
        parameters.reserve(specs.size());
        for (const auto& spec : specs) {
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step),
                [spec](float value) {
                    const auto options = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                    if (!options.isEmpty()) return options[jlimit(0, options.size() - 1, roundToInt(value))];
                    return String(value, spec.step >= 1 ? 0 : 2) + (String(spec.unit).isEmpty() ? "" : " " + String(spec.unit));
                });
        }
        startTimerHz(30);
    }
    ~DynamicsPlugin() override { stopTimer(); notifyListenersOfDeletion(); parameters.clear(); }
    String getName() const override { return String::fromUTF8(displayName(kind)); }
    String getPluginType() override { return typeName(kind); }
    String getVendor() override { return "AI for Music"; }
    String getSelectableDescription() override { return getName(); }
    bool takesAudioInput() override { return true; }
    // A reverb keeps ringing after its input stops; everything else is silent without input.
    bool producesAudioWhenNoAudioInput() override {
        return kind == DynamicsKind::reverb || kind == DynamicsKind::delay || isAutomationNeeded();
    }
    double getTailLength() const override {
        const auto settings = values();
        if (kind == DynamicsKind::reverb) return settings[rvPredelay] * .001 + settings[rvDecay] * 1.25;
        if (kind == DynamicsKind::delay) {
            // Repeats until the feedback has fallen 60 dB.
            const auto feedback = settings[dlFeedback] / 100.0;
            const auto repeats = feedback > .01 ? std::ceil(std::log(.001) / std::log(feedback)) : 1.0;
            return std::min(30.0, DelayDSP::delayMs(settings, tempo.load(std::memory_order_relaxed)) * .001 * (repeats + 1));
        }
        return 0.0;
    }
    bool canBeAddedToClip() override { return false; }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    bool canSidechain() override { return sidechainChannels() > 0; }
    int sidechainChannels() const {
        return kind == DynamicsKind::gate || kind == DynamicsKind::multiband || kind == DynamicsKind::compressor
            || kind == DynamicsKind::deesser || kind == DynamicsKind::dynamicEq ? 2 : 0;
    }
    BusLayout getBusses() const override {
        auto layout = BusLayout::singleStereoInOut();
        if (sidechainChannels()) layout.inputs.push_back(te::ChannelConfiguration::stereo());
        return layout;
    }
    void getChannelNames(StringArray* inputs, StringArray* outputs) override {
        Plugin::getChannelNames(inputs, outputs);
        if (inputs && sidechainChannels()) { inputs->add("Sidechain L"); inputs->add("Sidechain R"); }
    }
    Values values() const noexcept {
        Values result{};
        for (size_t i = 0; i < parameters.size(); ++i) result[i] = parameters[i].getCurrentValue();
        return result;
    }
    double getLatencySeconds() override {
        return dsp.latency(values()) / preparedRate.load(std::memory_order_relaxed);
    }
    void initialise(const te::PluginInitialisationInfo& info) override {
        blockSize = std::max(1, info.blockSizeSamples);
        scratch.setSize(2, blockSize); sidechain.setSize(2, blockSize);
        dsp.prepare(info.sampleRate, blockSize);
        preparedRate.store(info.sampleRate, std::memory_order_relaxed);
        tempo.store(edit.tempoSequence.getBpmAt(info.startTime), std::memory_order_relaxed);
        lastLatency = dsp.latency(values());
    }
    void deinitialise() override {}
    void reset() override { resetPending.store(true, std::memory_order_relaxed); }
    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* buffer = context.destBuffer;
        if (!buffer || buffer->getNumChannels() == 0 || blockSize == 0) return;
        if (resetPending.exchange(false, std::memory_order_relaxed)) dsp.reset();
        const auto settings = values();
        const auto bpm = edit.tempoSequence.getBpmAt(context.editTime.getStart());
        tempo.store(bpm, std::memory_order_relaxed);
        dsp.setTempo(bpm);
        const auto channels = buffer->getNumChannels();
        const bool externalKey = sidechainChannels() && channels > 2;
        for (int offset = 0; offset < context.bufferNumSamples; offset += blockSize) {
            const auto frames = std::min(blockSize, context.bufferNumSamples - offset);
            const auto first = context.bufferStartSample + offset;
            for (int c = 0; c < 2; ++c) {
                scratch.copyFrom(c, 0, *buffer, std::min(c, channels - 1), first, frames);
                sidechain.copyFrom(c, 0, *buffer, externalKey ? std::min(c + 2, channels - 1) : std::min(c, channels - 1), first, frames);
            }
            dsp.process(scratch, sidechain, frames, settings);
            for (int c = 0; c < std::min(2, channels); ++c) buffer->copyFrom(c, first, scratch, c, 0, frames);
            const auto reduction = dsp.gainReduction(), upward = dsp.upwardGain();
            for (size_t b = 0; b < 4; ++b) {
                gainReduction[b].store(reduction[b], std::memory_order_relaxed);
                upwardGain[b].store(upward[b], std::memory_order_relaxed);
            }
            correlation.store(dsp.correlation(), std::memory_order_relaxed);
        }
        for (int c = 2; c < channels; ++c) buffer->clear(c, context.bufferStartSample, context.bufferNumSamples);
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& p : parameters) p.setFromValueTree(source);
    }
    var statistics() {
        juce::Array<var> reduction, upward;
        for (size_t b = 0; b < 4; ++b) {
            reduction.add(gainReduction[b].load(std::memory_order_relaxed));
            upward.add(upwardGain[b].load(std::memory_order_relaxed));
        }
        auto result = object({{"instanceId", itemID.toString()}, {"type", getPluginType()}, {"latencySamples", dsp.latency(values())},
            {"sampleRate", preparedRate.load(std::memory_order_relaxed)}, {"gainReductionDb", reduction}, {"upwardGainDb", upward}});
        if (kind == DynamicsKind::imager)
            result.getDynamicObject()->setProperty("correlation", correlation.load(std::memory_order_relaxed));
        if (kind == DynamicsKind::compressor)
            result.getDynamicObject()->setProperty("autoMakeupDb", CompressorDSP::autoMakeupDb(values()));
        if (kind == DynamicsKind::delay) {
            // Read the tempo at the playhead here, so a stopped transport still reports the right time.
            const auto bpm = edit.tempoSequence.getBpmAt(edit.getTransport().getPosition());
            tempo.store(bpm, std::memory_order_relaxed);
            result.getDynamicObject()->setProperty("tempoBpm", bpm);
            result.getDynamicObject()->setProperty("delayMs", DelayDSP::delayMs(values(), bpm));
        }
        return result;
    }
    const DynamicsKind kind;
private:
    void timerCallback() override {
        if (blockSize == 0) return;
        const auto next = dsp.latency(values());
        if (next == lastLatency) return;
        lastLatency = next;
        requestBuiltinLatencyChange(edit);
    }
    std::vector<te::ParameterWithStateValue> parameters;
    DynamicsDSP dsp;
    AudioBuffer<float> scratch, sidechain;
    std::array<std::atomic<float>, 4> gainReduction{}, upwardGain{};
    std::atomic<float> correlation{1};
    std::atomic<double> tempo{120};
    std::atomic<double> preparedRate{48000};
    std::atomic<bool> resetPending{false};
    int blockSize = 0, lastLatency = 0;
};

template<DynamicsKind Kind>
class BuiltinDynamicsPlugin final : public DynamicsPlugin {
public:
    explicit BuiltinDynamicsPlugin(te::PluginCreationInfo info) : DynamicsPlugin(info, Kind) {}
    static inline const char* xmlTypeName = typeName(Kind);
};
}

void registerBuiltinDynamics(te::Engine& engine) {
    auto& manager = engine.getPluginManager();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::limiter>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::gate>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::saturator>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::multiband>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::compressor>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::deesser>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::transient>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::imager>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::reverb>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::delay>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::modulation>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::utility>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::dynamicEq>>();
}
bool isBuiltinDynamics(const te::Plugin& plugin) { return dynamic_cast<const DynamicsPlugin*>(&plugin) != nullptr; }
bool isBuiltinDynamicsType(const String& type) {
    for (auto kind : allDynamicsKinds)
        if (type == typeName(kind)) return true;
    return false;
}
int builtinDynamicsSidechainChannels(const te::Plugin& plugin) {
    const auto* dynamics = dynamic_cast<const DynamicsPlugin*>(&plugin);
    return dynamics ? dynamics->sidechainChannels() : 0;
}
var builtinDynamicsStatistics(te::Plugin& plugin) {
    auto* dynamics = dynamic_cast<DynamicsPlugin*>(&plugin);
    require(dynamics != nullptr, "Choose an AI for Music dynamics plugin");
    return dynamics->statistics();
}
void addBuiltinDynamicsParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (const auto* dynamics = dynamic_cast<const DynamicsPlugin*>(&plugin))
        for (const auto& spec : parameterSpecs(dynamics->kind)) if (id == spec.id) {
            row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
            row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step);
            row.setProperty("unit", spec.unit);
            Array<var> options;
            for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
            row.setProperty("choices", options);
            return;
        }
}

const std::vector<BuiltinFactorySound>& builtinDynamicsFactorySounds() {
    static const auto sounds = [] {
        std::vector<BuiltinFactorySound> result;
        const auto add = [&](DynamicsKind kind, const char* name, std::initializer_list<std::pair<int, float>> changes) {
            auto values = defaultValues(kind);
            for (const auto& [index, value] : changes) values[(size_t)index] = value;
            result.push_back({kind, name, values});
        };
        add(DynamicsKind::limiter, "透明峰值", {});
        add(DynamicsKind::limiter, "流媒体真峰值", {{truePeak, 1}, {limiterLookahead, 3}, {ceiling, -1}});
        add(DynamicsKind::limiter, "鼓组增厚", {{inputGain, 6}, {limiterRelease, 50}, {autoRelease, 0}});
        add(DynamicsKind::gate, "轻柔降噪", {{threshold, -48}, {range, 24}, {gateRelease, 180}});
        add(DynamicsKind::gate, "紧致鼓组", {{threshold, -30}, {gateAttack, .2f}, {hold, 25}, {gateRelease, 60}});
        add(DynamicsKind::gate, "侧链闪避", {{duck, 1}, {threshold, -24}, {range, 12}, {gateLookahead, 2}});
        add(DynamicsKind::saturator, "温暖磁带", {{curve, 2}, {drive, 6}});
        add(DynamicsKind::saturator, "电子管染色", {{curve, 3}, {drive, 12}, {mix, .7f}});
        add(DynamicsKind::saturator, "硬削波", {{curve, 1}, {drive, 9}, {oversampling, 2}});
        add(DynamicsKind::saturator, "波形折叠", {{curve, 4}, {drive, 12}, {mix, .5f}});
        add(DynamicsKind::multiband, "平坦分频", {});
        add(DynamicsKind::multiband, "轻柔总线", {{firstBand + downRatio, 2}, {firstBand + bandParameterCount + downRatio, 2},
            {firstBand + 2 * bandParameterCount + downRatio, 2}});
        auto ott = defaultValues(DynamicsKind::multiband);
        for (int b = 0; b < 3; ++b) {
            const auto at = (size_t)(firstBand + b * bandParameterCount);
            ott[at + downThreshold] = -24; ott[at + downRatio] = 8;
            ott[at + upThreshold] = -36; ott[at + upRatio] = 4;
            ott[at + bandAttack] = 1; ott[at + bandRelease] = 50;
        }
        result.push_back({DynamicsKind::multiband, "OTT 风格", ott});
        add(DynamicsKind::compressor, "人声平衡", {{compThreshold, -20}, {compRatio, 3}, {compAttack, 5}, {compRelease, 80}, {compAutoRelease, 1}, {compAutoMakeup, 1}});
        add(DynamicsKind::compressor, "鼓组并联", {{compThreshold, -30}, {compRatio, 8}, {compAttack, 1}, {compRelease, 60}, {compAutoMakeup, 1}, {compMix, .4f}});
        add(DynamicsKind::compressor, "总线粘合", {{compThreshold, -16}, {compRatio, 2}, {compKnee, 12}, {compAttack, 30}, {compRelease, 300}, {compAutoRelease, 1}, {compDetector, 1}, {compHighpass, 90}});
        add(DynamicsKind::compressor, "贝斯稳定", {{compThreshold, -22}, {compRatio, 4}, {compAttack, 15}, {compRelease, 150}, {compAutoMakeup, 1}});
        add(DynamicsKind::deesser, "女声齿音", {{deFrequency, 7500}, {deThreshold, -32}});
        add(DynamicsKind::deesser, "男声齿音", {{deFrequency, 5500}, {deThreshold, -30}});
        add(DynamicsKind::deesser, "镲片驯服", {{deFrequency, 9000}, {deThreshold, -28}, {deRange, 6}, {deRelease, 120}});
        add(DynamicsKind::transient, "鼓更有冲击", {{trAttack, 50}, {trSustain, -20}});
        add(DynamicsKind::transient, "收紧尾巴", {{trSustain, -60}});
        add(DynamicsKind::transient, "柔化起音", {{trAttack, -50}});
        add(DynamicsKind::imager, "低频单声道", {{imMonoBelow, 120}});
        add(DynamicsKind::imager, "加宽", {{imWidth, 140}, {imMonoBelow, 150}});
        add(DynamicsKind::imager, "单声道检查", {{imWidth, 0}});
        add(DynamicsKind::reverb, "小房间", {{rvSize, .25f}, {rvDecay, .6f}, {rvPredelay, 5}, {rvDamping, .6f}});
        add(DynamicsKind::reverb, "人声板", {{rvSize, .45f}, {rvDecay, 1.8f}, {rvPredelay, 30}, {rvDamping, .35f}, {rvLowCut, 200}});
        add(DynamicsKind::reverb, "大厅", {{rvSize, .85f}, {rvDecay, 3.5f}, {rvPredelay, 25}, {rvDamping, .5f}});
        add(DynamicsKind::reverb, "氛围长尾", {{rvSize, 1}, {rvDecay, 12}, {rvModulation, .6f}, {rvDamping, .4f}, {rvMix, .4f}});
        add(DynamicsKind::delay, "1/8 附点", {{dlDivision, 6}, {dlFeedback, 40}});
        add(DynamicsKind::delay, "乒乓 1/4", {{dlDivision, 8}, {dlFeedback, 45}, {dlPingPong, 1}});
        add(DynamicsKind::delay, "人声回声（闪避）", {{dlDivision, 8}, {dlFeedback, 30}, {dlDuck, 12}, {dlLowCut, 250}, {dlHighCut, 5000}});
        add(DynamicsKind::delay, "磁带回声", {{dlSync, 0}, {dlTime, 320}, {dlFeedback, 55}, {dlHighCut, 3500}, {dlModDepth, .25f}, {dlModRate, .7f}});
        add(DynamicsKind::delay, "Slapback", {{dlSync, 0}, {dlTime, 110}, {dlFeedback, 0}, {dlMix, .25f}});
        add(DynamicsKind::modulation, "宽合唱", {{mdMode, 0}, {mdVoices, 3}, {mdDepth, .6f}, {mdRate, .5f}, {mdSpread, 120}});
        add(DynamicsKind::modulation, "喷气镶边", {{mdMode, 1}, {mdDelay, 4}, {mdDepth, .9f}, {mdRate, .15f}, {mdFeedback, 70}});
        add(DynamicsKind::modulation, "经典移相", {{mdMode, 2}, {mdStages, 1}, {mdRate, .4f}, {mdDepth, .7f}, {mdFeedback, 40}});
        add(DynamicsKind::utility, "单声道检查", {{utChannels, 4}});
        add(DynamicsKind::utility, "反相检查", {{utInvertLeft, 1}, {utInvertRight, 1}});
        auto vocal = defaultValues(DynamicsKind::dynamicEq);
        vocal[deqEnabled] = 1; vocal[deqType] = 0; vocal[deqFrequency] = 300; vocal[deqThreshold] = -30; vocal[deqRange] = -4;
        vocal[2 * deqBandParameterCount + deqEnabled] = 1; vocal[2 * deqBandParameterCount + deqFrequency] = 3500;
        vocal[2 * deqBandParameterCount + deqThreshold] = -32; vocal[2 * deqBandParameterCount + deqRange] = -5;
        result.push_back({DynamicsKind::dynamicEq, "人声浑浊与刺耳", vocal});
        auto bass = defaultValues(DynamicsKind::dynamicEq);
        bass[deqEnabled] = 1; bass[deqType] = 1; bass[deqFrequency] = 90; bass[deqThreshold] = -20; bass[deqRange] = -6; bass[deqQ] = .7f;
        result.push_back({DynamicsKind::dynamicEq, "低频稳定", bass});
        return result;
    }();
    return sounds;
}
}
