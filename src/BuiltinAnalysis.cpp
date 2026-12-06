#include "BuiltinAnalysis.h"
#include "Commands.h"
#include "BuiltinContinuity.h"
#include <optional>

namespace afm {
using namespace juce;
using namespace builtin;
namespace {
class AnalysisPlugin : public te::Plugin, private Timer {
public:
    AnalysisPlugin(te::PluginCreationInfo info, AnalysisKind type)
        : Plugin(info), kind(type), pipeline(type == AnalysisKind::loudness) {
        if (kind == AnalysisKind::equaliser) { equaliser = std::make_unique<EqualiserDSP>(); linear = std::make_unique<LinearPhaseEQ>(); }
        const auto specs = analysisParameterSpecs(kind);
        parameters.reserve(specs.size());
        for (const auto& spec : specs)
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [spec](float value) {
                    const auto options = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                    if (!options.isEmpty()) return options[jlimit(0, options.size()-1, roundToInt(value))];
                    return String(value, spec.step >= 1 ? 0 : 2) + (String(spec.unit).isEmpty() ? "" : " " + String(spec.unit));
                });
        startTimerHz(30);
    }
    ~AnalysisPlugin() override { stopTimer(); notifyListenersOfDeletion(); parameters.clear(); }
    String getName() const override { return String::fromUTF8(analysisDisplayName(kind)); }
    String getPluginType() override { return analysisTypeName(kind); }
    String getVendor() override { return "AI for Music"; }
    String getSelectableDescription() override { return getName(); }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return true; }
    bool canBeAddedToClip() override { return false; }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    double getLatencySeconds() override {
        const auto rate = preparedRate > 0 ? preparedRate : 48000.0;
        return linearMode() ? LinearPhaseEQ::latencySamples(rate) / rate : 0.0;
    }
    bool linearMode() const noexcept { return linear && parameters[(size_t)eqPhase].getCurrentValue() >= .5f; }
    AnalysisValues values() const noexcept {
        AnalysisValues result{};
        for (size_t i = 0; i < parameters.size(); ++i) result[i] = parameters[i].getCurrentValue();
        return result;
    }
    void initialise(const te::PluginInitialisationInfo& info) override {
        blockSize = std::max(1, info.blockSizeSamples);
        if (equaliser) { audio.setSize(2, blockSize); equaliser->prepare(info.sampleRate); }
        if (preparedRate != info.sampleRate) { pipeline.prepare(info.sampleRate); preparedRate = info.sampleRate; response = var(); }
        if (linear) {
            linear->prepare(info.sampleRate);
            kernelValues.reset();
            if (linearMode()) refreshKernel();   // the first block already plays through the FIR
            lastLatency = getLatencySeconds();
        }
    }
    void deinitialise() override {}
    void reset() override { resetPending.store(true, std::memory_order_relaxed); }
    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* buffer = context.destBuffer;
        if (!buffer || buffer->getNumChannels() == 0 || blockSize == 0) return;
        if (resetPending.exchange(false, std::memory_order_relaxed) && equaliser) { equaliser->reset(); linear->reset(); }
        const bool linearPhase = linearMode() && linear->ready();
        const auto settings = values();
        if (kind == AnalysisKind::loudness) pipeline.setRunning(settings[1] >= .5f);
        for (int offset = 0; offset < context.bufferNumSamples; offset += blockSize) {
            const auto frames = std::min(blockSize, context.bufferNumSamples-offset);
            const auto first = context.bufferStartSample+offset;
            if (kind == AnalysisKind::equaliser) {
                for (int c = 0; c < 2; ++c) audio.copyFrom(c, 0, *buffer, std::min(c, buffer->getNumChannels()-1), first, frames);
                if (linearPhase) linear->process(audio, frames);
                else equaliser->process(audio, frames, settings);
                // Output gain, ramped across the block so automation and knob moves never click.
                const auto target = std::pow(10.0f, juce::jlimit(-24.0f, 24.0f, settings[(size_t)eqOutput]) / 20.0f);
                if (outputGain < 0) outputGain = target;
                if (outputGain != 1.0f || target != 1.0f)
                    for (int c = 0; c < 2; ++c) audio.applyGainRamp(c, 0, frames, outputGain, target);
                outputGain = target;
                float peak = 0;
                for (int c = 0; c < 2; ++c) peak = std::max(peak, audio.getMagnitude(c, 0, frames));
                if (peak > outputPeak.load(std::memory_order_relaxed)) outputPeak.store(peak, std::memory_order_relaxed);
                pipeline.process(buffer->getReadPointer(0, first), buffer->getReadPointer(std::min(1, buffer->getNumChannels()-1), first),
                    audio.getReadPointer(0), audio.getReadPointer(1), frames);
                for (int c = 0; c < std::min(2, buffer->getNumChannels()); ++c) buffer->copyFrom(c, first, audio, c, 0, frames);
            } else {
                const auto* left = buffer->getReadPointer(0, first);
                const auto* right = buffer->getReadPointer(std::min(1, buffer->getNumChannels()-1), first);
                pipeline.process(left, right, left, right, frames);
            }
        }
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& parameter : parameters) parameter.setFromValueTree(source);
    }
    var statistics() {
        auto result = pipeline.statistics();
        result.getDynamicObject()->setProperty("instanceId", itemID.toString());
        result.getDynamicObject()->setProperty("type", getPluginType());
        if (kind == AnalysisKind::loudness) result.getDynamicObject()->setProperty("targetLUFS", parameters[0].getCurrentValue());
        if (kind == AnalysisKind::equaliser) {
            result.getDynamicObject()->setProperty("response", response);
            result.getDynamicObject()->setProperty("phase", linearMode() ? "linear" : "minimum");
            // Output peak since the last reading (after the output gain), for the level meter beside the figure.
            const auto peak = outputPeak.exchange(0, std::memory_order_relaxed);
            result.getDynamicObject()->setProperty("outputPeakDb", peak > 1.e-6f ? std::round(20 * std::log10(peak) * 10) / 10 : -120.0);
            result.getDynamicObject()->setProperty("latencySamples", roundToInt(getLatencySeconds() * (preparedRate > 0 ? preparedRate : 48000.0)));
            if (linearMode() && ignoredBands > 0) result.getDynamicObject()->setProperty("ignoredBands", ignoredBands);
            const auto learnt = pipeline.learned();
            result.getDynamicObject()->setProperty("matchEq", object({{"learning", pipeline.learning()}, {"learnedSeconds", learnt.seconds}}));
        }
        result.getDynamicObject()->setProperty("messageThreadMeanMicros", timerCount ? timerMicros/timerCount : 0);
        result.getDynamicObject()->setProperty("messageThreadMaximumMicros", timerMaximumMicros);
        return result;
    }
    var subscribe(const var& request) {
        require(kind != AnalysisKind::loudness, "Choose the spectrum analyser or spectral equaliser");
        const auto id = stringField(request, "subscriptionId");
        require(id.isNotEmpty() && id.length() <= 100, "Use a subscription ID of 1 to 100 characters");
        if (boolField(request, "enabled")) {
            require(subscriptions.contains(id) || subscriptions.size() < 64, "Too many spectrum subscriptions");
            subscriptions[id] = Time::getMillisecondCounterHiRes()+2500;
        } else subscriptions.erase(id);
        updateSettings();
        return object({{"instanceId", itemID.toString()}, {"subscribers", (int)subscriptions.size()}, {"leaseMs", 2500}});
    }
    var resetMeasurement() { pipeline.requestReset(); return statistics(); }
    void setLearning(bool enabled) { pipeline.setLearning(enabled); updateSettings(); }
    bool learning() const { return pipeline.learning(); }
    LearnedSpectrum learned() const { return pipeline.learned(); }
    void service() { timerCallback(); }
    const AnalysisKind kind;
private:
    void updateSettings() {
        const juce::MessageManager::ScopedTaskObservation task("analysis.settings");
        const auto now = Time::getMillisecondCounterHiRes();
        std::erase_if(subscriptions, [now](const auto& row) { return row.second <= now; });
        if (kind != AnalysisKind::loudness) {
            const auto p = values();
            const size_t at = kind == AnalysisKind::equaliser ? analysisFirst : 0;
            pipeline.configure({roundToInt(p[at]), roundToInt(p[at+5]), p[at+1], p[at+2],
                                p[at+3] >= .5f, p[at+4] >= .5f, p[at+6] >= .5f});
            pipeline.setSpectrumActive(!subscriptions.empty() || pipeline.learning());
            if (kind == AnalysisKind::equaliser && (!response.isObject() || curveValues != p)) {
                response = equaliserResponse(p, preparedRate > 0 ? preparedRate : 48000);
                curveValues = p;
            }
            if (linear && preparedRate > 0) {
                if (linearMode()) refreshKernel();
                linear->takeRetired();
                if (const auto latency = getLatencySeconds(); latency != lastLatency) {
                    lastLatency = latency;
                    requestBuiltinLatencyChange(edit);
                }
            }
        }
    }
    void timerCallback() override {
        const juce::MessageManager::ScopedTaskObservation task("analysis.timer");
        const auto started = Time::getHighResolutionTicks();
        updateSettings(); pipeline.drain();
        const auto micros = (Time::getHighResolutionTicks()-started)*1.e6/Time::getHighResolutionTicksPerSecond();
        timerMicros += micros; timerMaximumMicros = std::max(timerMaximumMicros, micros); ++timerCount;
    }
    std::vector<te::ParameterWithStateValue> parameters;
    // Rebuilds the FIR when the bands change (at most once per timer tick).
    void refreshKernel() {
        auto bands = values();
        for (int i = analysisFirst; i < analysisParameterCount; ++i) bands[(size_t)i] = 0;   // display settings don't shape the FIR
        if (kernelValues && *kernelValues == bands) return;
        auto kernel = LinearPhaseEQ::build(bands, preparedRate);
        ignoredBands = kernel->ignoredBands;
        linear->offer(std::move(kernel));
        kernelValues = bands;
    }
    std::unique_ptr<EqualiserDSP> equaliser;
    std::unique_ptr<LinearPhaseEQ> linear;
    float outputGain = -1;                 // audio thread; -1 until the first block
    std::atomic<float> outputPeak{0};      // written by the audio thread, read and cleared by statistics()
    std::optional<AnalysisValues> kernelValues;
    double lastLatency = 0;
    int ignoredBands = 0;
    AnalysisPipeline pipeline;
    std::map<String, double> subscriptions;
    AudioBuffer<float> audio;
    std::atomic<bool> resetPending{false};
    double preparedRate = 0;
    var response;
    AnalysisValues curveValues{};
    double timerMicros = 0, timerMaximumMicros = 0;
    uint64 timerCount = 0;
    int blockSize = 0;
};
template<AnalysisKind Kind> class BuiltinAnalysisPlugin final : public AnalysisPlugin {
public:
    explicit BuiltinAnalysisPlugin(te::PluginCreationInfo info) : AnalysisPlugin(info, Kind) {}
    static inline const char* xmlTypeName = analysisTypeName(Kind);
};
}
void registerBuiltinAnalysis(te::Engine& engine) {
    auto& manager = engine.getPluginManager();
    manager.createBuiltInType<BuiltinAnalysisPlugin<AnalysisKind::equaliser>>();
    manager.createBuiltInType<BuiltinAnalysisPlugin<AnalysisKind::loudness>>();
    manager.createBuiltInType<BuiltinAnalysisPlugin<AnalysisKind::spectrum>>();
}
bool isBuiltinAnalysis(const te::Plugin& plugin) { return dynamic_cast<const AnalysisPlugin*>(&plugin) != nullptr; }
const char* builtinAnalysisType(const String& type) {
    for (const auto kind : {AnalysisKind::equaliser, AnalysisKind::loudness, AnalysisKind::spectrum})
        if (type == analysisTypeName(kind)) return analysisTypeName(kind);
    return nullptr;
}
bool isBuiltinAnalysisType(const String& type) { return builtinAnalysisType(type) != nullptr; }
var builtinAnalysisStatistics(te::Plugin& plugin) {
    auto* analysis = dynamic_cast<AnalysisPlugin*>(&plugin);
    require(analysis != nullptr, "Choose an AI for Music analysis plugin");
    return analysis->statistics();
}
var subscribeBuiltinAnalysis(te::Plugin& plugin, const var& request) {
    auto* analysis = dynamic_cast<AnalysisPlugin*>(&plugin);
    require(analysis != nullptr, "Choose an AI for Music analysis plugin");
    return analysis->subscribe(request);
}
static AnalysisPlugin& spectralEqualiser(te::Plugin& plugin) {
    auto* analysis = dynamic_cast<AnalysisPlugin*>(&plugin);
    require(analysis != nullptr && analysis->kind == AnalysisKind::equaliser, "Choose an AI for Music spectral equaliser");
    return *analysis;
}
void setBuiltinEqLearning(te::Plugin& plugin, bool enabled) { spectralEqualiser(plugin).setLearning(enabled); }
bool builtinEqLearning(te::Plugin& plugin) { return spectralEqualiser(plugin).learning(); }
LearnedSpectrum builtinEqLearned(te::Plugin& plugin) { return spectralEqualiser(plugin).learned(); }
var resetBuiltinAnalysis(te::Plugin& plugin) {
    auto* analysis = dynamic_cast<AnalysisPlugin*>(&plugin);
    require(analysis != nullptr, "Choose an AI for Music analysis plugin");
    return analysis->resetMeasurement();
}
void addBuiltinAnalysisParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (const auto* analysis = dynamic_cast<const AnalysisPlugin*>(&plugin))
        for (const auto& spec : analysisParameterSpecs(analysis->kind)) if (id == spec.id) {
            row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
            row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step); row.setProperty("unit", spec.unit);
            Array<var> options;
            for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
            row.setProperty("choices", options);
            return;
        }
}
const std::vector<AnalysisFactorySound>& builtinAnalysisFactorySounds() {
    static const auto sounds = [] {
        std::vector<AnalysisFactorySound> result;
        const auto add = [&](AnalysisKind kind, const char* name, std::initializer_list<std::pair<int, float>> changes) {
            auto values = analysisDefaultValues(kind);
            for (const auto& [index, value] : changes) values[(size_t)index] = value;
            result.push_back({kind, name, values});
        };
        add(AnalysisKind::equaliser, "平直响应", {});
        add(AnalysisKind::equaliser, "人声清晰", {{eqEnabled, 1}, {eqType, 3}, {eqFrequency, 80}, {eqSlope, 24},
            {eqBandParameters+eqEnabled, 1}, {eqBandParameters+eqFrequency, 3000}, {eqBandParameters+eqGain, 2}});
        add(AnalysisKind::equaliser, "温暖倾斜", {{eqEnabled, 1}, {eqType, 7}, {eqFrequency, 1000}, {eqGain, -3}});
        add(AnalysisKind::loudness, "流媒体 −14", {{0, -14}});
        add(AnalysisKind::loudness, "Apple −16", {{0, -16}});
        add(AnalysisKind::loudness, "广播 −23", {{0, -23}});
        add(AnalysisKind::spectrum, "混音频谱", {});
        add(AnalysisKind::spectrum, "精细低频", {{0, 4}, {1, 1000}});
        add(AnalysisKind::spectrum, "中侧观察", {{3, 1}, {2, 0}});
        return result;
    }();
    return sounds;
}
var benchmarkBuiltinAnalysisWrappers(Session& session) {
    constexpr double rate = 48000;
    constexpr int block = 128, warmup = 100, blocks = 2000;
    Array<var> rows;
    for (const auto kind : {AnalysisKind::equaliser, AnalysisKind::loudness, AnalysisKind::spectrum}) {
        for (int variant = 0; variant < (kind == AnalysisKind::loudness ? 1 : 2); ++variant) {
            auto values = analysisDefaultValues(kind);
            if (kind == AnalysisKind::equaliser && variant)
                for (int b = 0; b < eqBands; ++b) {
                    values[(size_t)(b*eqBandParameters+eqEnabled)] = 1;
                    values[(size_t)(b*eqBandParameters+eqGain)] = b%2 ? -3.0f : 3.0f;
                }
            auto plugin = session.edit->getPluginCache().createNewPlugin(analysisTypeName(kind), {});
            const auto specs = analysisParameterSpecs(kind);
            for (size_t i = 0; i < specs.size(); ++i)
                plugin->getAutomatableParameterByID(specs[i].id)->setParameter(values[i], dontSendNotification);
            plugin->baseClassInitialise({te::TimePosition::fromSeconds(0), rate, block});
            auto* analysis = dynamic_cast<AnalysisPlugin*>(plugin.get());
            require(analysis != nullptr, "Analysis benchmark plugin missing");
            EqualiserDSP reference;
            reference.prepare(rate);
            AnalysisPipeline referenceMeter(kind == AnalysisKind::loudness);
            referenceMeter.prepare(rate); referenceMeter.setSpectrumActive(variant != 0);
            AudioBuffer<float> audio(2, block), expected(2, block), input(2, block);
            std::vector<double> wrapperTimes, dspTimes;
            double maximumDelta = 0;
            const auto scale = 1.e6/Time::getHighResolutionTicksPerSecond();
            for (int b = 0; b < blocks+warmup; ++b) {
                if (variant && b%200 == 0)
                    analysis->subscribe(object({{"subscriptionId", "benchmark"}, {"enabled", true}}));
                for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) {
                    const auto sample = (float)(.2*std::sin(MathConstants<double>::twoPi*(997+c*300)*(b*block+i)/rate));
                    audio.setSample(c, i, sample); expected.setSample(c, i, sample); input.setSample(c, i, sample);
                }
                const te::PluginRenderContext context(&audio, 0, block, nullptr, 0,
                    te::TimeRange(te::TimePosition::fromSeconds(b*block/rate), te::TimePosition::fromSeconds((b+1)*block/rate)),
                    true, false, false, false);
                auto started = Time::getHighResolutionTicks();
                plugin->applyToBufferWithAutomation(context);
                const auto wrapperMicros = (Time::getHighResolutionTicks()-started)*scale;
                started = Time::getHighResolutionTicks();
                if (kind == AnalysisKind::equaliser) reference.process(expected, block, values);
                referenceMeter.process(input.getReadPointer(0), input.getReadPointer(1), expected.getReadPointer(0), expected.getReadPointer(1), block);
                const auto dspMicros = (Time::getHighResolutionTicks()-started)*scale;
                analysis->service(); referenceMeter.drain();
                if (b >= warmup) { wrapperTimes.push_back(wrapperMicros); dspTimes.push_back(dspMicros); }
                for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i)
                    maximumDelta = std::max(maximumDelta, (double)std::abs(audio.getSample(c, i)-expected.getSample(c, i)));
            }
            const auto telemetry = analysis->statistics();
            plugin->baseClassDeinitialise();
            std::sort(wrapperTimes.begin(), wrapperTimes.end()); std::sort(dspTimes.begin(), dspTimes.end());
            rows.add(object({{"type", analysisTypeName(kind)}, {"variant", variant}, {"sampleRate", rate}, {"blockSize", block},
                {"wrapperMedianMicros", wrapperTimes[blocks/2]}, {"wrapperP95Micros", wrapperTimes[blocks*95/100]},
                {"wrapperMaximumMicros", wrapperTimes.back()}, {"dspMedianMicros", dspTimes[blocks/2]},
                {"maximumAudioDelta", maximumDelta}, {"messageThreadMeanMicros", telemetry["messageThreadMeanMicros"]},
                {"messageThreadMaximumMicros", telemetry["messageThreadMaximumMicros"]},
                {"droppedSamples", telemetry["droppedSamples"]}, {"droppedPackets", telemetry["droppedPackets"]}}));
        }
    }
    return object({{"results", rows}, {"scope", "te::Plugin::applyToBufferWithAutomation including parameter dispatch, copies, filters and SPSC writes; message service measured separately"}});
}
}
