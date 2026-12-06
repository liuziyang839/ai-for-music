// Host plugin for the tonewheel organ (afm_organ): parameters from the DSP table, MIDI notes (velocity ignored, like
// an organ key), the mod wheel (CC 1: Leslie fast) and all-notes-off drive the engine; telemetry for the key lights
// and the Leslie screen. The engine is src/OrganDSP.*.
#include "BuiltinOrgan.h"
#include "Commands.h"
#include "OrganDSP.h"
#include "InstrumentScope.h"

namespace afm {
using namespace juce;
namespace og = organ;
namespace {
class OrganPlugin final : public te::Plugin {
public:
    static constexpr auto xmlTypeName = og::typeName;
    explicit OrganPlugin(te::PluginCreationInfo info) : Plugin(info) {
        const auto specs = og::parameterSpecs();
        parameters.reserve(specs.size());
        for (const auto& spec : specs)
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [spec](float value) {
                    const auto options = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                    if (!options.isEmpty()) return options[jlimit(0, options.size() - 1, roundToInt(value))];
                    const auto unit = String::fromUTF8(spec.unit);
                    if (unit.isEmpty() && spec.step >= 1) return String(roundToInt(value));   // drawbars 0..8
                    if (unit == "%" || unit == "cent" || unit == "°") return String(roundToInt(value)) + " " + unit;
                    return String(value, spec.step >= 1 ? 0 : std::abs(value) >= 100 ? 0 : std::abs(value) >= 10 ? 1 : 2)
                        + (unit.isEmpty() ? "" : " " + unit);
                });
    }
    ~OrganPlugin() override {
        notifyListenersOfDeletion();
        parameters.clear();
    }
    String getName() const override { return String::fromUTF8(og::displayName); }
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
    double getTailLength() const override { return .05; }   // keys stop within 5 ms; the scanner and Leslie add under 2 ms
    og::Settings settings() const noexcept {
        og::Settings result{};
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
        if (midi && midi->isAllNotesOff) engine.allNotesOff();   // transport stop / loop jump: release every key
        if (midi && midi->size() > 1) midi->sortByTimestamp();
        if (midi) for (const auto& message : *midi) {
            const auto at = jlimit(rendered, context.bufferNumSamples,
                roundToInt((message.getTimeStamp() - context.midiBufferOffset) * preparedRate.load(std::memory_order_relaxed)));
            renderTo(at);
            if (message.isNoteOn()) engine.noteOn(message.getNoteNumber(), message.getFloatVelocity(), s);
            else if (message.isNoteOff()) engine.noteOff(message.getNoteNumber());
            else if (message.isController() && message.getControllerNumber() == 1) engine.modWheel(message.getControllerValue());
            else if (message.isAllSoundOff()) engine.reset();
            else if (message.isAllNotesOff()) engine.allNotesOff();
        }
        renderTo(context.bufferNumSamples);
        if (!right) for (int i = 0; i < context.bufferNumSamples; ++i) left[i] = (left[i] + scratch[(size_t)i]) * .5f;
        scope.push(left, right, context.bufferNumSamples);   // the window's live oscilloscope
        for (int c = 2; c < buffer->getNumChannels(); ++c) buffer->clear(c, first, context.bufferNumSamples);
        peak.store(engine.peak(), std::memory_order_relaxed);
        percussion.store(engine.percussionLevel(), std::memory_order_relaxed);
        hornHz.store(engine.hornSpeed(), std::memory_order_relaxed);
        drumHz.store(engine.drumSpeed(), std::memory_order_relaxed);
        hornAngle.store(engine.hornAngle(), std::memory_order_relaxed);
        drumAngle.store(engine.drumAngle(), std::memory_order_relaxed);
        std::array<bool, 128> held{};
        for (const auto note : engine.keysDown()) held[(size_t)note] = true;
        for (size_t n = 0; n < held.size(); ++n) keysHeld[n].store(held[n], std::memory_order_relaxed);
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& p : parameters) p.setFromValueTree(source);
    }
    var statistics(const var& request) {
        const bool light = (bool)request.getProperty("light", false);
        juce::Array<var> held;
        for (int n = 0; n < 128; ++n) if (keysHeld[(size_t)n].load(std::memory_order_relaxed)) held.add(n);
        auto result = object({{"instanceId", itemID.toString()}, {"type", getPluginType()},
            {"sampleRate", preparedRate.load(std::memory_order_relaxed)}, {"latencySamples", 0},
            {"voices", held.size()}, {"peak", peak.load(std::memory_order_relaxed)}, {"keysHeld", held},
            {"percussion", percussion.load(std::memory_order_relaxed)},
            {"hornHz", rotorSpeed(hornHz.load(std::memory_order_relaxed), og::hornSlow, og::hornFast)},
            {"drumHz", rotorSpeed(drumHz.load(std::memory_order_relaxed), og::drumSlow, og::drumFast)},
            {"hornAngle", hornAngle.load(std::memory_order_relaxed)}, {"drumAngle", drumAngle.load(std::memory_order_relaxed)}});
        if (!light) {
            juce::Array<var> wheels;
            for (int w = 1; w <= og::wheelCount; ++w) wheels.add(og::wheelFrequency(w));
            result.getDynamicObject()->setProperty("wheels", wheels);
            result.getDynamicObject()->setProperty("lowestNote", og::lowestNote);
            result.getDynamicObject()->setProperty("keyCount", og::keyCount);
        }
        scope.addTo(*result.getDynamicObject(), preparedRate.load(std::memory_order_relaxed));
        return result;
    }
    std::vector<te::ParameterWithStateValue> parameters;
private:
    /** Rotor speed for telemetry: the engine's, or (before the plugin has played) the one its Leslie switch sets. */
    double rotorSpeed(double measured, double slow, double fast) const {
        if (measured > 0) return measured;
        return parameters[(size_t)og::leslie].getCurrentValue() >= 1.5f ? fast : slow;
    }
    og::OrganEngine engine;
    std::vector<float> scratch;
    std::atomic<double> preparedRate{48000}, hornHz{0}, drumHz{0}, hornAngle{0}, drumAngle{0};
    std::atomic<bool> resetPending{false};
    std::atomic<float> peak{0}, percussion{0};
    InstrumentScope scope;
    std::array<std::atomic<bool>, 128> keysHeld{};
};
}

void registerBuiltinOrgan(te::Engine& engine) { engine.getPluginManager().createBuiltInType<OrganPlugin>(); }
bool isBuiltinOrgan(const te::Plugin& plugin) { return dynamic_cast<const OrganPlugin*>(&plugin) != nullptr; }
bool isBuiltinOrganType(const String& type) { return type == og::typeName; }
var builtinOrganStatistics(te::Plugin& plugin, const var& request) {
    auto* instance = dynamic_cast<OrganPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music tonewheel organ (afm_organ)");
    return instance->statistics(request);
}
void addBuiltinOrganParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (!isBuiltinOrgan(plugin)) return;
    const auto index = og::parameterIndex(id.toStdString());
    if (index < 0) return;
    const auto& spec = og::parameterSpecs()[(size_t)index];
    row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
    row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step);
    row.setProperty("unit", spec.unit);
    juce::Array<var> options;
    for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
    row.setProperty("choices", options);
}
}
