// Host plugin for the physical-model instrument (afm_physmod): parameters from the DSP table, MIDI notes, the sustain
// pedal (CC 64) and all-notes-off drive the engine; telemetry for the key lights and the live scope. The engine is
// src/PhysModDSP.*.
#include "BuiltinPhysMod.h"
#include "Commands.h"
#include "PhysModDSP.h"
#include "InstrumentScope.h"

namespace afm {
using namespace juce;
namespace pm = physmod;
namespace {
class PhysModPlugin final : public te::Plugin {
public:
    static constexpr auto xmlTypeName = pm::typeName;
    explicit PhysModPlugin(te::PluginCreationInfo info) : Plugin(info) {
        const auto specs = pm::parameterSpecs();
        parameters.reserve(specs.size());
        for (const auto& spec : specs)
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [spec](float value) {
                    const auto options = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                    if (!options.isEmpty()) return options[jlimit(0, options.size() - 1, roundToInt(value))];
                    const auto unit = String::fromUTF8(spec.unit);
                    if (unit == "%" || unit == "cent") return String(roundToInt(value)) + " " + unit;
                    return String(value, spec.step >= 1 ? 0 : std::abs(value) >= 100 ? 0 : std::abs(value) >= 10 ? 1 : 2)
                        + (unit.isEmpty() ? "" : " " + unit);
                });
    }
    ~PhysModPlugin() override {
        notifyListenersOfDeletion();
        parameters.clear();
    }
    String getName() const override { return String::fromUTF8(pm::displayName); }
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
        return parameters[(size_t)pm::release].getCurrentValue() * .001 * 5.0 / 3.0 + .05;   // released keys: -100 dB at 5/3 of the release T60
    }
    pm::Settings settings() const noexcept {
        pm::Settings result{};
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
            else if (message.isSustainPedalOn()) engine.sustain(true);
            else if (message.isSustainPedalOff()) engine.sustain(false);
            else if (message.isAllSoundOff()) engine.reset();
            else if (message.isAllNotesOff()) engine.allNotesOff();
        }
        renderTo(context.bufferNumSamples);
        if (!right) for (int i = 0; i < context.bufferNumSamples; ++i) left[i] = (left[i] + scratch[(size_t)i]) * .5f;
        scope.push(left, right, context.bufferNumSamples);   // the window's live oscilloscope
        for (int c = 2; c < buffer->getNumChannels(); ++c) buffer->clear(c, first, context.bufferNumSamples);
        voices.store(engine.activeVoices(), std::memory_order_relaxed);
        peak.store(engine.peak(), std::memory_order_relaxed);
        pedal.store(engine.pedal(), std::memory_order_relaxed);
        std::array<float, 128> levels{};
        for (const auto& [note, level] : engine.sounding()) levels[(size_t)note] = level;
        for (size_t n = 0; n < levels.size(); ++n) keyLevels[n].store(levels[n], std::memory_order_relaxed);
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& p : parameters) p.setFromValueTree(source);
    }
    var statistics(const var& request) {
        const bool light = (bool)request.getProperty("light", false);
        juce::Array<var> notes;
        for (int n = 0; n < 128; ++n) {
            const auto level = keyLevels[(size_t)n].load(std::memory_order_relaxed);
            if (level > 0) notes.add(juce::Array<var>{n, level});
        }
        auto result = object({{"instanceId", itemID.toString()}, {"type", getPluginType()},
            {"sampleRate", preparedRate.load(std::memory_order_relaxed)}, {"latencySamples", 0},
            {"voices", voices.load(std::memory_order_relaxed)}, {"peak", peak.load(std::memory_order_relaxed)},
            {"pedal", pedal.load(std::memory_order_relaxed)}, {"notes", notes}});
        if (!light) {
            juce::Array<var> materials;
            for (int m = 0; m < pm::materialCount; ++m) {
                juce::Array<var> modes;
                for (const auto& mode : pm::materialModes(m)) modes.add(juce::Array<var>{mode.ratio, mode.level});
                materials.add(object({{"name", String::fromUTF8(pm::materialName(m))}, {"modes", modes}}));
            }
            result.getDynamicObject()->setProperty("materials", materials);
            result.getDynamicObject()->setProperty("polyphony", pm::polyphony);
        }
        scope.addTo(*result.getDynamicObject(), preparedRate.load(std::memory_order_relaxed));
        return result;
    }
    std::vector<te::ParameterWithStateValue> parameters;
private:
    pm::PhysModEngine engine;
    std::vector<float> scratch;
    std::atomic<double> preparedRate{48000};
    std::atomic<bool> resetPending{false}, pedal{false};
    std::atomic<int> voices{0};
    std::atomic<float> peak{0};
    InstrumentScope scope;
    std::array<std::atomic<float>, 128> keyLevels{};
};
}

void registerBuiltinPhysMod(te::Engine& engine) { engine.getPluginManager().createBuiltInType<PhysModPlugin>(); }
bool isBuiltinPhysMod(const te::Plugin& plugin) { return dynamic_cast<const PhysModPlugin*>(&plugin) != nullptr; }
bool isBuiltinPhysModType(const String& type) { return type == pm::typeName; }
var builtinPhysModStatistics(te::Plugin& plugin, const var& request) {
    auto* instance = dynamic_cast<PhysModPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music physical-model instrument (afm_physmod)");
    return instance->statistics(request);
}
void addBuiltinPhysModParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (!isBuiltinPhysMod(plugin)) return;
    const auto index = pm::parameterIndex(id.toStdString());
    if (index < 0) return;
    const auto& spec = pm::parameterSpecs()[(size_t)index];
    row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
    row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step);
    row.setProperty("unit", spec.unit);
    juce::Array<var> options;
    for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
    row.setProperty("choices", options);
}
}
