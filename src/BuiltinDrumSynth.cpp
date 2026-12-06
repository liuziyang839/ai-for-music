// Host plugin for the drum synthesiser (afm_drumsynth): parameters from the DSP table, MIDI notes (General MIDI drum
// map) trigger the drums, telemetry for the pad lights. The engine is src/DrumSynthDSP.*.
#include "BuiltinDrumSynth.h"
#include "Commands.h"
#include "DrumSynthDSP.h"
#include "InstrumentScope.h"

namespace afm {
using namespace juce;
namespace ds = drumsynth;
namespace {
class DrumSynthPlugin final : public te::Plugin {
public:
    static constexpr auto xmlTypeName = ds::typeName;
    explicit DrumSynthPlugin(te::PluginCreationInfo info) : Plugin(info) {
        const auto specs = ds::parameterSpecs();
        parameters.reserve(specs.size());
        for (const auto& spec : specs)
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [spec](float value) {
                    const auto options = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                    if (!options.isEmpty()) return options[jlimit(0, options.size() - 1, roundToInt(value))];
                    const auto unit = String::fromUTF8(spec.unit);
                    if (unit == "%") return String(roundToInt(value)) + " %";
                    return String(value, spec.step >= 1 ? 0 : std::abs(value) >= 100 ? 0 : std::abs(value) >= 10 ? 1 : 2)
                        + (unit.isEmpty() ? "" : " " + unit);
                });
    }
    ~DrumSynthPlugin() override {
        notifyListenersOfDeletion();
        parameters.clear();
    }
    String getName() const override { return String::fromUTF8(ds::displayName); }
    String getPluginType() override { return xmlTypeName; }
    String getVendor() override { return "AI for Music"; }
    String getSelectableDescription() override { return getName(); }
    bool isSynth() override { return true; }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return false; }
    bool producesAudioWhenNoAudioInput() override { return true; }
    bool canBeAddedToClip() override { return false; }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    BusLayout getBusses() const override {
        BusLayout layout;
        layout.outputs.push_back(te::ChannelConfiguration::stereo());
        return layout;
    }
    void getChannelNames(StringArray* inputs, StringArray* outputs) override {
        if (inputs) inputs->clear();
        if (outputs) { outputs->clear(); outputs->add("L"); outputs->add("R"); }
    }
    double getTailLength() const override {
        const auto s = settings();
        float longest = 0;
        for (int d = 0; d < ds::drumCount; ++d) longest = std::max(longest, s[(size_t)ds::index((ds::Drum)d, ds::decay)]);
        return longest * .001 * 5.0 / 3.0;   // -100 dB = 5/3 of the -60 dB decay time
    }
    ds::Settings settings() const noexcept {
        ds::Settings result{};
        for (size_t i = 0; i < parameters.size() && i < result.size(); ++i) result[i] = parameters[i].getCurrentValue();
        return result;
    }
    void initialise(const te::PluginInitialisationInfo& info) override {
        engine.prepare(info.sampleRate);
        preparedRate.store(info.sampleRate, std::memory_order_relaxed);
    }
    void deinitialise() override {}
    void reset() override { resetPending.store(true, std::memory_order_relaxed); }
    void midiPanic() override { reset(); }
    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* buffer = context.destBuffer;
        if (!buffer || buffer->getNumChannels() == 0) return;
        if (resetPending.exchange(false, std::memory_order_relaxed)) engine.reset();
        const auto s = settings();
        const auto first = context.bufferStartSample;
        auto* left = buffer->getWritePointer(0, first);
        auto* right = buffer->getNumChannels() > 1 ? buffer->getWritePointer(1, first) : nullptr;
        scratch.resize((size_t)context.bufferNumSamples);
        auto* rightOut = right ? right : scratch.data();
        int rendered = 0;
        const auto renderTo = [&](int at) {
            if (at <= rendered) return;
            engine.render(left + rendered, rightOut + rendered, at - rendered, s);
            rendered = at;
        };
        auto* midi = context.bufferForMidiMessages;
        if (midi && midi->size() > 1) midi->sortByTimestamp();
        if (midi) for (const auto& message : *midi) {
            const auto at = jlimit(rendered, context.bufferNumSamples,
                roundToInt((message.getTimeStamp() - context.midiBufferOffset) * preparedRate.load(std::memory_order_relaxed)));
            renderTo(at);
            if (message.isNoteOn()) engine.noteOn(message.getNoteNumber(), message.getFloatVelocity(), s);
            else if (message.isAllSoundOff()) engine.reset();   // drums are one-shots: note-offs and all-notes-off let hits ring
        }
        renderTo(context.bufferNumSamples);
        if (!right) for (int i = 0; i < context.bufferNumSamples; ++i) left[i] = (left[i] + scratch[(size_t)i]) * .5f;
        scope.push(left, right, context.bufferNumSamples);   // the window's live oscilloscope
        for (int c = 2; c < buffer->getNumChannels(); ++c) buffer->clear(c, first, context.bufferNumSamples);
        voices.store(engine.activeVoices(), std::memory_order_relaxed);
        peak.store(engine.peak(), std::memory_order_relaxed);
        const auto activity = engine.activity();
        const auto hits = engine.hits();
        for (size_t d = 0; d < activity.size(); ++d) {
            levels[d].store(activity[d], std::memory_order_relaxed);
            hitCounts[d].store(hits[d], std::memory_order_relaxed);
        }
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& p : parameters) p.setFromValueTree(source);
    }
    var statistics(const var& request) {
        const bool light = (bool)request.getProperty("light", false);
        juce::Array<var> drumLevels, hitCounters;
        for (size_t d = 0; d < levels.size(); ++d) {
            drumLevels.add(levels[d].load(std::memory_order_relaxed));
            hitCounters.add((int64)hitCounts[d].load(std::memory_order_relaxed));
        }
        auto result = object({{"instanceId", itemID.toString()}, {"type", getPluginType()},
            {"sampleRate", preparedRate.load(std::memory_order_relaxed)}, {"latencySamples", 0},
            {"voices", voices.load(std::memory_order_relaxed)}, {"peak", peak.load(std::memory_order_relaxed)},
            {"drumLevels", drumLevels}, {"drumHits", hitCounters}});
        if (!light) {
            juce::Array<var> drums, noteMap;
            for (int d = 0; d < ds::drumCount; ++d) {
                juce::Array<var> notes;
                for (int n = 0; n < 128; ++n) if (ds::drumForNote(n) == d) notes.add(n);
                drums.add(object({{"id", ds::drumId(d)}, {"name", String::fromUTF8(ds::drumName(d))}, {"note", ds::noteForDrum(d)}, {"notes", notes},
                    {"sweep", ds::usesField(d, ds::sweep)}}));
            }
            result.getDynamicObject()->setProperty("drums", drums);
        }
        scope.addTo(*result.getDynamicObject(), preparedRate.load(std::memory_order_relaxed));
        return result;
    }
    std::vector<te::ParameterWithStateValue> parameters;
private:
    ds::DrumEngine engine;
    std::vector<float> scratch;
    std::atomic<double> preparedRate{48000};
    std::atomic<bool> resetPending{false};
    std::atomic<int> voices{0};
    std::atomic<float> peak{0};
    InstrumentScope scope;
    std::array<std::atomic<float>, ds::drumCount> levels{};
    std::array<std::atomic<uint32_t>, ds::drumCount> hitCounts{};
};
}

void registerBuiltinDrumSynth(te::Engine& engine) { engine.getPluginManager().createBuiltInType<DrumSynthPlugin>(); }
bool isBuiltinDrumSynth(const te::Plugin& plugin) { return dynamic_cast<const DrumSynthPlugin*>(&plugin) != nullptr; }
bool isBuiltinDrumSynthType(const String& type) { return type == ds::typeName; }
var builtinDrumSynthStatistics(te::Plugin& plugin, const var& request) {
    auto* instance = dynamic_cast<DrumSynthPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music drum synthesiser (afm_drumsynth)");
    return instance->statistics(request);
}
void addBuiltinDrumSynthParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (!isBuiltinDrumSynth(plugin)) return;
    const auto index = ds::parameterIndex(id.toStdString());
    if (index < 0) return;
    const auto& spec = ds::parameterSpecs()[(size_t)index];
    row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
    row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step);
    row.setProperty("unit", spec.unit);
    juce::Array<var> options;
    for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
    row.setProperty("choices", options);
}
}
