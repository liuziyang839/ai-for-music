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
        // Convolution kernels are built here on the message thread (and in initialise), never on the audio thread.
        if (kind == DynamicsKind::convolution) dsp.convolver().offlineBuilds = false;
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
        return kind == DynamicsKind::reverb || kind == DynamicsKind::delay || kind == DynamicsKind::convolution
            || isAutomationNeeded();
    }
    double getTailLength() const override {
        const auto settings = values();
        if (kind == DynamicsKind::reverb) {
            // A frozen space rings on; renders keep a minute of it. Otherwise the longest band's decay.
            if (settings[rvFreeze] >= .5f) return 60.0;
            return settings[rvPredelay] * .001 + .1 + settings[rvDecay] * std::max(1.0f, settings[rvBass]) * 1.25;
        }
        if (kind == DynamicsKind::delay) {
            // Repeats until the feedback has fallen 60 dB.
            const auto feedback = settings[dlFeedback] / 100.0;
            const auto repeats = feedback > .01 ? std::ceil(std::log(.001) / std::log(feedback)) : 1.0;
            return std::min(30.0, DelayDSP::delayMs(settings, tempo.load(std::memory_order_relaxed)) * .001 * (repeats + 1));
        }
        if (kind == DynamicsKind::convolution) return settings[cvPredelay] * .001 + impulseSeconds.load(std::memory_order_relaxed);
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
        if (kind == DynamicsKind::convolution) { builtSignature.clear(); refreshImpulse(); }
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
        if (kind == DynamicsKind::autoFilter || kind == DynamicsKind::tremolo)
            result.getDynamicObject()->setProperty("tempoBpm", edit.tempoSequence.getBpmAt(edit.getTransport().getPosition()));
        if (kind == DynamicsKind::delay) {
            // Read the tempo at the playhead here, so a stopped transport still reports the right time.
            const auto bpm = edit.tempoSequence.getBpmAt(edit.getTransport().getPosition());
            tempo.store(bpm, std::memory_order_relaxed);
            result.getDynamicObject()->setProperty("tempoBpm", bpm);
            result.getDynamicObject()->setProperty("delayMs", DelayDSP::delayMs(values(), bpm));
        }
        if (kind == DynamicsKind::convolution) {
            const ScopedLock lock(impulseLock);
            juce::Array<var> envelope;
            for (const auto value : impulseEnvelope) envelope.add(value);
            auto* row = result.getDynamicObject();
            row->setProperty("impulseSeconds", impulseSeconds.load(std::memory_order_relaxed));
            row->setProperty("impulseEnvelopeDb", envelope);
            row->setProperty("impulseFile", state[impulseNameProperty].toString());
            row->setProperty("impulseFileLoaded", fileImpulse.getNumSamples() > 0);
        }
        return result;
    }
    // Project-relative (and absolute fallback) path of a loaded impulse response file.
    static inline const Identifier impulseSourceProperty{"AFM_IR_SOURCE"}, impulseAbsoluteProperty{"AFM_IR_ABSOLUTE"},
        impulseNameProperty{"AFM_IR_NAME"};
    /** Reads the impulse file named in the state (if it changed) and offers a new kernel when the settings changed. */
    void refreshImpulse() {
        const ScopedLock lock(impulseLock);
        const auto relative = state[impulseSourceProperty].toString(), absolute = state[impulseAbsoluteProperty].toString();
        if (relative + "|" + absolute != loadedPath) {
            loadedPath = relative + "|" + absolute;
            fileImpulse.setSize(0, 0); fileRate = 0;
            const auto editFile = edit.editFileRetriever ? edit.editFileRetriever() : File();
            File file;
            if (relative.isNotEmpty() && editFile != File()) file = editFile.getParentDirectory().getChildFile(relative);
            if (!file.existsAsFile() && File::isAbsolutePath(absolute)) file = File(absolute);
            if (file.existsAsFile()) {
                AudioFormatManager formats;
                formats.registerBasicFormats();
                if (std::unique_ptr<AudioFormatReader> reader{formats.createReaderFor(file)}) {
                    const auto frames = (int)std::min<int64>(reader->lengthInSamples, (int64)(ConvolutionDSP::maximumSeconds * reader->sampleRate));
                    fileImpulse.setSize((int)std::min(2u, reader->numChannels), std::max(1, frames));
                    reader->read(&fileImpulse, 0, frames, 0, true, true);
                    fileRate = reader->sampleRate;
                }
            }
            ++fileGeneration;
        }
        const auto rate = preparedRate.load(std::memory_order_relaxed);
        const auto settings = values();
        const auto signature = ConvolutionDSP::signature(settings, fileGeneration, rate);
        if (signature != builtSignature) {
            builtSignature = signature;
            auto kernel = ConvolutionDSP::build(settings, fileImpulse.getNumSamples() ? &fileImpulse : nullptr, fileRate, rate, signature);
            impulseSeconds.store(kernel->seconds, std::memory_order_relaxed);
            impulseEnvelope = kernel->envelopeDb;
            dsp.convolver().offer(std::move(kernel));
        }
        dsp.convolver().takeRetired();   // frees the kernel the audio thread replaced, here rather than there
    }
    const DynamicsKind kind;
private:
    void timerCallback() override {
        if (blockSize == 0) return;
        if (kind == DynamicsKind::convolution) refreshImpulse();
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
    CriticalSection impulseLock;
    AudioBuffer<float> fileImpulse;
    double fileRate = 0;
    int fileGeneration = 0;
    String loadedPath = "|", builtSignature;
    std::vector<float> impulseEnvelope;
    std::atomic<double> impulseSeconds{0};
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
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::convolution>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::amp>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::tape>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::autoFilter>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::tremolo>>();
    manager.createBuiltInType<BuiltinDynamicsPlugin<DynamicsKind::lofi>>();
}
bool isBuiltinDynamics(const te::Plugin& plugin) { return dynamic_cast<const DynamicsPlugin*>(&plugin) != nullptr; }
bool isBuiltinConvolution(const te::Plugin& plugin) {
    const auto* dynamics = dynamic_cast<const DynamicsPlugin*>(&plugin);
    return dynamics && dynamics->kind == DynamicsKind::convolution;
}
var builtinImpulseState(te::Plugin& plugin) {
    require(isBuiltinConvolution(plugin), "Choose an AI for Music convolution reverb");
    return object({{"type", plugin.getPluginType()}, {"properties", object({
        {"impulse", plugin.state[DynamicsPlugin::impulseAbsoluteProperty].toString()},
        {"impulseProjectPath", plugin.state[DynamicsPlugin::impulseSourceProperty].toString()},
        {"impulseName", plugin.state[DynamicsPlugin::impulseNameProperty].toString()}})}});
}
var loadBuiltinImpulse(te::Plugin& plugin, const File& source, const File& projectFolder, UndoManager* undo) {
    auto* reverb = dynamic_cast<DynamicsPlugin*>(&plugin);
    require(reverb && reverb->kind == DynamicsKind::convolution, "Choose an AI for Music convolution reverb");
    require(source.existsAsFile(), "Impulse response file not found: " + source.getFullPathName());
    AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<AudioFormatReader> reader{formats.createReaderFor(source)};
    require(reader != nullptr && reader->lengthInSamples > 0, "Unsupported or empty audio file: " + source.getFileName());
    auto stored = source;
    if (projectFolder != File() && !source.isAChildOf(projectFolder)) {
        const auto folder = projectFolder.getChildFile("Assets/Impulses");
        require(folder.createDirectory().wasOk(), "Could not create Assets/Impulses");
        stored = folder.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension(), false);
        require(source.copyFileTo(stored), "Could not copy the impulse response into the project");
    }
    plugin.state.setProperty(DynamicsPlugin::impulseSourceProperty,
        projectFolder != File() && stored.isAChildOf(projectFolder) ? stored.getRelativePathFrom(projectFolder).replaceCharacter('\\', '/') : String(), undo);
    plugin.state.setProperty(DynamicsPlugin::impulseAbsoluteProperty, stored.getFullPathName(), undo);
    plugin.state.setProperty(DynamicsPlugin::impulseNameProperty, source.getFileNameWithoutExtension(), undo);
    for (auto* parameter : plugin.getAutomatableParameters())
        if (parameter->paramID == "source") parameter->setParameter(0.0f, sendNotificationSync);
    reverb->refreshImpulse();
    return object({{"impulse", stored.getFullPathName()}, {"seconds", (double)reader->lengthInSamples / reader->sampleRate},
        {"channels", (int)reader->numChannels}, {"sampleRate", reader->sampleRate}});
}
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
        add(DynamicsKind::reverb, "小房间", {{rvType, 1}, {rvSize, .4f}, {rvDecay, .6f}, {rvPredelay, 5}, {rvDamping, .6f}, {rvEarly, .45f}});
        add(DynamicsKind::reverb, "鼓房", {{rvType, 1}, {rvSize, .55f}, {rvDecay, .9f}, {rvPredelay, 2}, {rvDamping, .45f}, {rvEarly, .6f},
            {rvBass, .7f}, {rvCrossover, 250}, {rvLowCut, 150}});
        add(DynamicsKind::reverb, "混响室", {{rvType, 2}, {rvSize, .6f}, {rvDecay, 1.4f}, {rvPredelay, 12}, {rvDamping, .4f}, {rvEarly, .3f}});
        add(DynamicsKind::reverb, "人声板", {{rvType, 3}, {rvSize, .45f}, {rvDecay, 1.8f}, {rvPredelay, 30}, {rvDamping, .35f}, {rvLowCut, 200},
            {rvDiffusion, .9f}});
        add(DynamicsKind::reverb, "人声板（闪避）", {{rvType, 3}, {rvSize, .45f}, {rvDecay, 2.2f}, {rvPredelay, 40}, {rvDamping, .35f},
            {rvLowCut, 250}, {rvDiffusion, .9f}, {rvDuck, 9}, {rvMix, .3f}});
        add(DynamicsKind::reverb, "大厅", {{rvSize, .85f}, {rvDecay, 3.5f}, {rvPredelay, 25}, {rvDamping, .5f}, {rvEarly, .2f}, {rvBass, 1.3f}});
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
        add(DynamicsKind::convolution, "小房间", {{cvSource, 1}, {cvMix, .2f}});
        add(DynamicsKind::convolution, "中厅", {{cvSource, 2}, {cvMix, .25f}, {cvPredelay, 15}});
        add(DynamicsKind::convolution, "大厅", {{cvSource, 3}, {cvMix, .3f}, {cvPredelay, 25}, {cvLowCut, 150}});
        add(DynamicsKind::convolution, "人声板", {{cvSource, 4}, {cvMix, .2f}, {cvPredelay, 30}, {cvLowCut, 250}});
        add(DynamicsKind::convolution, "反向起音", {{cvSource, 3}, {cvReverse, 1}, {cvLength, 40}, {cvMix, .5f}});
        add(DynamicsKind::amp, "清音", {{ampModel, 0}, {ampGain, 6}, {ampTreble, 2}, {ampCabinet, 1}, {ampOutput, -3}});
        add(DynamicsKind::amp, "布鲁斯轻失真", {{ampModel, 1}, {ampGain, 20}, {ampMid, 3}, {ampCabinet, 2}, {ampOutput, -8}});
        add(DynamicsKind::amp, "金属高增益", {{ampModel, 2}, {ampGain, 38}, {ampBass, 3}, {ampMid, -4}, {ampTreble, 3}, {ampCabinet, 3}, {ampOutput, -14}});
        add(DynamicsKind::amp, "贝斯过载", {{ampModel, 1}, {ampGain, 14}, {ampBass, 4}, {ampTreble, -3}, {ampPresence, 0}, {ampCabinet, 3}, {ampMix, .6f}});
        add(DynamicsKind::tape, "温暖磁带", {{tpMode, 0}, {tpDrive, 8}, {tpSpeed, 1}, {tpWow, .15f}, {tpFlutter, .15f}, {tpNoise, -78}});
        add(DynamicsKind::tape, "旧盒带", {{tpMode, 0}, {tpDrive, 10}, {tpSpeed, 0}, {tpWow, .6f}, {tpFlutter, .5f}, {tpNoise, -60}, {tpWear, .5f}});
        add(DynamicsKind::tape, "老唱片", {{tpMode, 1}, {tpCrackle, .5f}, {tpNoise, -62}, {tpWear, .6f}, {tpWow, .2f}});
        add(DynamicsKind::tape, "Lo-Fi 嘻哈", {{tpMode, 1}, {tpCrackle, .7f}, {tpNoise, -58}, {tpWear, .8f}, {tpWow, .35f}, {tpDrive, 6}});
        add(DynamicsKind::autoFilter, "低通扫频 1/4", {{afSync, 1}, {afDivision, 8}, {afCutoff, 600}, {afDepth, 2}, {afResonance, 2.5f}});
        add(DynamicsKind::autoFilter, "Wah 包络", {{afType, 2}, {afCutoff, 400}, {afEnvelope, 3}, {afDepth, 0}, {afResonance, 4}, {afAttack, 3}, {afRelease, 120}});
        add(DynamicsKind::autoFilter, "随机阶梯", {{afShape, 3}, {afSync, 1}, {afDivision, 5}, {afCutoff, 900}, {afDepth, 2.5f}, {afResonance, 3}});
        add(DynamicsKind::tremolo, "吉他颤音", {{trmRate, 5}, {trmDepth, .6f}});
        add(DynamicsKind::tremolo, "1/8 斩波", {{trmSync, 1}, {trmDivision, 5}, {trmShape, 2}, {trmDepth, 1}});
        add(DynamicsKind::tremolo, "慢速自动声像", {{trmMode, 1}, {trmRate, .25f}, {trmDepth, .8f}});
        add(DynamicsKind::lofi, "8 位游戏机", {{lfBits, 8}, {lfRate, 16000}});
        add(DynamicsKind::lofi, "电话", {{lfBits, 12}, {lfRate, 8000}, {lfAntiAlias, 1}, {lfDrive, 6}});
        add(DynamicsKind::lofi, "碎音", {{lfBits, 4}, {lfRate, 4000}, {lfMix, .5f}});
        return result;
    }();
    return sounds;
}
}
