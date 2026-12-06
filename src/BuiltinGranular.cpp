// Host plugin for the granular texture instrument (afm_granular): parameters from the DSP table, MIDI notes, the sustain
// pedal (CC 64) and all-notes-off drive the engine; an imported audio file (path in the plugin state, undoable, loaded
// on the message thread and handed to the audio thread atomically); telemetry for the key lights, the sounding grains,
// the source overview and the live scope. The engine is src/GranularDSP.*; granular.load is executeGranularCommand.
#include "BuiltinGranular.h"
#include "Commands.h"
#include "GranularDSP.h"
#include "InstrumentScope.h"

namespace afm {
using namespace juce;
namespace gr = granular;
namespace {
class GranularPlugin final : public te::Plugin, private AsyncUpdater {
public:
    static constexpr auto xmlTypeName = gr::typeName;
    explicit GranularPlugin(te::PluginCreationInfo info) : Plugin(info) {
        const auto specs = gr::parameterSpecs();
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
        // A project opened with an imported source: load it now (the edit's plugins are not always initialised before
        // the first telemetry read, and an offline render starts right away); initialise() reloads it if the rate differs.
        if (state[granularSourceProperty].toString().isNotEmpty()) loadSource();
    }
    ~GranularPlugin() override {
        cancelPendingUpdate();
        notifyListenersOfDeletion();
        parameters.clear();
    }
    String getName() const override { return String::fromUTF8(gr::displayName); }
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
    double getTailLength() const override {   // released notes: -100 dB at 5/3 of the release T60, plus a grain
        return parameters[(size_t)gr::release].getCurrentValue() * .001 * 5.0 / 3.0 + parameters[(size_t)gr::size].getCurrentValue() * .001 + .05;
    }
    gr::Settings settings() const noexcept {
        gr::Settings result{};
        for (size_t i = 0; i < parameters.size() && i < result.size(); ++i) result[i] = parameters[i].getCurrentValue();
        return result;
    }
    void initialise(const te::PluginInitialisationInfo& info) override {
        engine.prepare(info.sampleRate);
        preparedRate.store(info.sampleRate, std::memory_order_relaxed);
        loadSource();   // synchronously: offline renders start right after initialisation
    }
    void valueTreePropertyChanged(ValueTree& tree, const Identifier& id) override {
        Plugin::valueTreePropertyChanged(tree, id);
        if (tree == state && id.toString() == granularSourceProperty) triggerAsyncUpdate();
    }
    void handleAsyncUpdate() override { loadSource(); }
    /** Reads the state's audio path (mono mix, up to 30 s), resamples it to the engine rate and hands it over. */
    void loadSource() {
        const auto path = state[granularSourceProperty].toString();
        const auto rate = preparedRate.load(std::memory_order_relaxed);
        if (path == loadedPath && rate == loadedRate) return;
        loadedPath = path; loadedRate = rate; loadError = {};
        if (path.isEmpty()) { engine.setLoaded(nullptr); return; }
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(File(path)));
        if (!reader || reader->lengthInSamples <= 0 || reader->numChannels == 0) {
            loadError = "Could not read " + path; engine.setLoaded(nullptr); return;
        }
        const auto frames = (int)std::min<int64>(reader->lengthInSamples, (int64)(gr::maxLoadedSeconds * reader->sampleRate));
        AudioBuffer<float> audio((int)reader->numChannels, frames);
        reader->read(&audio, 0, frames, 0, true, true);
        std::vector<std::vector<float>> channels((size_t)audio.getNumChannels());
        for (int c = 0; c < audio.getNumChannels(); ++c) channels[(size_t)c].assign(audio.getReadPointer(c), audio.getReadPointer(c) + frames);
        auto buffer = std::make_shared<gr::SourceBuffer>();
        buffer->samples = gr::resampleSource(channels, reader->sampleRate, rate);
        buffer->name = File(path).getFileNameWithoutExtension().toStdString();
        engine.setLoaded(std::move(buffer));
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
        const auto list = engine.grains(s);
        grainCount.store((int)list.size(), std::memory_order_relaxed);
        for (size_t g = 0; g < list.size(); ++g)
            for (size_t k = 0; k < 3; ++k) grainState[g * 3 + k].store(list[g][k], std::memory_order_relaxed);
        std::array<float, 128> levels{};
        for (const auto& [note, level] : engine.sounding()) levels[(size_t)note] = level;
        for (size_t n = 0; n < levels.size(); ++n) keyLevels[n].store(levels[n], std::memory_order_relaxed);
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& p : parameters) p.setFromValueTree(source);
        if (source.hasProperty(granularSourceProperty)) state.setProperty(granularSourceProperty, source[granularSourceProperty], nullptr);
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
        juce::Array<var> grains;
        for (int g = 0, n = grainCount.load(std::memory_order_relaxed); g < n; ++g)
            grains.add(juce::Array<var>{std::round(grainState[(size_t)g * 3].load() * 1000.0f) / 1000.0f,
                std::round(grainState[(size_t)g * 3 + 1].load() * 1000.0f) / 1000.0f, std::round(grainState[(size_t)g * 3 + 2].load() * 1000.0f) / 1000.0f});
        auto* row = result.getDynamicObject();
        row->setProperty("grains", grains);
        const auto s = settings();
        const auto held = engine.loadedSource();
        row->setProperty("sourceSeconds", engine.sourceSeconds(s));
        row->setProperty("loadedName", held ? var(String::fromUTF8(held->name.c_str())) : var());
        row->setProperty("loadedPath", state[granularSourceProperty].toString());
        row->setProperty("loadError", loadError);
        if (!light) {
            juce::Array<var> peaks;
            for (const auto& [lo, hi] : engine.overview(s, 256)) peaks.add(juce::Array<var>{std::round(lo * 1000.0f) / 1000.0f, std::round(hi * 1000.0f) / 1000.0f});
            row->setProperty("overview", peaks);
            juce::Array<var> sources;
            for (int m = 0; m < gr::sourceCount; ++m) sources.add(String::fromUTF8(gr::sourceName(m)));
            row->setProperty("sources", sources);
            row->setProperty("polyphony", gr::polyphony);
        }
        scope.addTo(*result.getDynamicObject(), preparedRate.load(std::memory_order_relaxed));
        return result;
    }
    std::vector<te::ParameterWithStateValue> parameters;
    gr::GranularEngine engine;
    String loadError;
private:
    std::vector<float> scratch;
    std::atomic<double> preparedRate{48000};
    std::atomic<bool> resetPending{false}, pedal{false};
    std::atomic<int> voices{0};
    std::atomic<float> peak{0};
    InstrumentScope scope;
    std::array<std::atomic<float>, 128> keyLevels{};
    std::array<std::atomic<float>, 64 * 3> grainState{};
    std::atomic<int> grainCount{0};
    String loadedPath;
    double loadedRate = 0;
};
}

void registerBuiltinGranular(te::Engine& engine) { engine.getPluginManager().createBuiltInType<GranularPlugin>(); }
bool isBuiltinGranular(const te::Plugin& plugin) { return dynamic_cast<const GranularPlugin*>(&plugin) != nullptr; }
bool isBuiltinGranularType(const String& type) { return type == gr::typeName; }
var builtinGranularStatistics(te::Plugin& plugin, const var& request) {
    auto* instance = dynamic_cast<GranularPlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music granular texture instrument (afm_granular)");
    return instance->statistics(request);
}
void addBuiltinGranularParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (!isBuiltinGranular(plugin)) return;
    const auto index = gr::parameterIndex(id.toStdString());
    if (index < 0) return;
    const auto& spec = gr::parameterSpecs()[(size_t)index];
    row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
    row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step);
    row.setProperty("unit", spec.unit);
    juce::Array<var> options;
    for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
    row.setProperty("choices", options);
}

GranularPlugin& granularPlugin(Session& session, const var& p) {
    auto* plugin = dynamic_cast<GranularPlugin*>(session.plugin(stringField(p, "instanceId")));
    require(plugin != nullptr, "Choose an AI for Music granular texture instrument (afm_granular)");
    return *plugin;
}
var executeGranularCommand(Session& session, const String& method, const var& p) {
    require(method == "granular.load", "Unknown granular command: " + method);
    auto& plugin = granularPlugin(session, p);
    String path;
    if (!(p["path"].isString() && p["path"].toString().isEmpty())) {
        path = stringField(p, "path");
        require(File::isAbsolutePath(path) && File(path).existsAsFile(), "path must be an existing audio file (absolute path)");
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> reader(formats.createReaderFor(File(path)));
        require(reader != nullptr, "Not a readable audio file: " + path);
    }
    plugin.state.setProperty(granularSourceProperty, path, &session.edit->getUndoManager());
    plugin.loadSource();
    if (path.isNotEmpty()) plugin.parameters[(size_t)gr::source].setParameter((float)gr::loaded, sendNotification);
    return object({{"instanceId", plugin.itemID.toString()}, {"path", path}, {"loadError", plugin.loadError},
        {"seconds", plugin.engine.sourceSeconds(plugin.settings())}});
}
}
