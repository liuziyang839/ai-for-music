#include "BuiltinMultisample.h"
#include "Commands.h"
#include "MultisampleDSP.h"
#include "InstrumentScope.h"
#include <mutex>
#include <set>
#include <thread>

namespace afm {
using namespace juce;
namespace ms = multisample;
namespace {
// Loaded instruments are immutable: instances that open the same file (same program, same
// modification time) share one copy of the sample data.
std::shared_ptr<const ms::Instrument> sharedInstrument(const File& file, int program, const std::atomic<bool>* cancel,
                                                       std::atomic<float>* progress) {
    static std::mutex mutex;
    static std::map<String, std::weak_ptr<const ms::Instrument>> cache;
    const auto key = file.getFullPathName().toLowerCase() + "|" + String(program) + "|" + String(file.getLastModificationTime().toMilliseconds());
    {
        const std::lock_guard<std::mutex> guard(mutex);
        if (auto found = cache.find(key); found != cache.end())
            if (auto existing = found->second.lock()) { progress->store(1); return existing; }
    }
    ms::LoadOptions options;
    options.preset = program;
    std::shared_ptr<const ms::Instrument> loaded = ms::loadInstrument(file, options, cancel, progress);
    const std::lock_guard<std::mutex> guard(mutex);
    for (auto it = cache.begin(); it != cache.end();) it = it->second.expired() ? cache.erase(it) : std::next(it);
    cache[key] = loaded;
    return loaded;
}

var keyMapOf(const ms::Instrument& instrument) {
    // Per key: [velocity layers (distinct attack velocity ranges), attack regions, release regions].
    std::array<std::set<std::pair<int, int>>, 128> layers;
    std::array<int, 128> attack{}, release{};
    for (const auto& r : instrument.regions) {
        if (r.loKey < 0) continue;
        const bool isRelease = r.trigger == ms::Trigger::release || r.trigger == ms::Trigger::releaseKey;
        for (int k = jlimit(0, 127, r.loKey); k <= jlimit(0, 127, r.hiKey); ++k) {
            if (isRelease) { ++release[(size_t)k]; continue; }
            ++attack[(size_t)k];
            layers[(size_t)k].insert({r.loVel, r.hiVel});
        }
    }
    juce::Array<var> rows;
    for (size_t k = 0; k < 128; ++k) rows.add(juce::Array<var>{(int)layers[k].size(), attack[k], release[k]});
    return rows;
}

class MultisamplePlugin final : public te::Plugin, private AsyncUpdater {
public:
    static constexpr auto xmlTypeName = ms::typeName;
    explicit MultisamplePlugin(te::PluginCreationInfo info) : Plugin(info) {
        const auto specs = ms::parameterSpecs();
        parameters.reserve(specs.size());
        for (const auto& spec : specs)
            parameters.emplace_back(*this, spec.id, Identifier(spec.id), String::fromUTF8(spec.name), spec.initial,
                NormalisableRange<float>(spec.minimum, spec.maximum, spec.step), [spec](float value) {
                    const auto options = StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "");
                    if (!options.isEmpty()) return options[jlimit(0, options.size() - 1, roundToInt(value))];
                    const auto unit = String::fromUTF8(spec.unit);
                    return String(value, spec.step >= 1 ? 0 : std::abs(value) >= 100 ? 0 : 2) + (unit.isEmpty() ? "" : " " + unit);
                });
        if (state[multisamplePathProperty].toString().isNotEmpty()) {
            if (renderOnly()) handleAsyncUpdate(); else triggerAsyncUpdate();
        }
    }
    ~MultisamplePlugin() override {
        alive->store(false);
        cancelPendingUpdate();
        stopLoader();
        voiceEngine.setInstrument(nullptr);
        notifyListenersOfDeletion();
        parameters.clear();
    }
    String getName() const override { return String::fromUTF8(ms::displayName); }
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
        return 3.0 * s[(size_t)ms::releaseScale] + (s[(size_t)ms::ampMode] >= .5f ? s[(size_t)ms::release] * .001 : 0);
    }
    ms::Settings settings() const noexcept {
        ms::Settings result{};
        for (size_t i = 0; i < parameters.size() && i < result.size(); ++i) result[i] = parameters[i].getCurrentValue();
        return result;
    }
    void initialise(const te::PluginInitialisationInfo& info) override {
        voiceEngine.prepare(info.sampleRate, std::max(16, info.blockSizeSamples));
        preparedRate.store(info.sampleRate, std::memory_order_relaxed);
    }
    void deinitialise() override {}
    void reset() override { resetPending.store(true, std::memory_order_relaxed); }
    void midiPanic() override { reset(); }
    void applyToBuffer(const te::PluginRenderContext& context) override {
        auto* buffer = context.destBuffer;
        if (!buffer || buffer->getNumChannels() == 0) return;
        if (resetPending.exchange(false, std::memory_order_relaxed)) voiceEngine.reset();
        voiceEngine.setOffline(context.isRendering);
        const auto s = settings();
        const auto first = context.bufferStartSample;
        auto* left = buffer->getWritePointer(0, first);
        auto* right = buffer->getNumChannels() > 1 ? buffer->getWritePointer(1, first) : nullptr;
        scratch.resize((size_t)context.bufferNumSamples);
        auto* rightOut = right ? right : scratch.data();
        auto* midi = context.bufferForMidiMessages;
        if (midi && midi->isAllNotesOff) voiceEngine.allNotesOff();
        int rendered = 0;
        const auto renderTo = [&](int at) {
            if (at <= rendered) return;
            voiceEngine.render(left + rendered, rightOut + rendered, at - rendered, s);
            rendered = at;
        };
        if (midi && midi->size() > 1) midi->sortByTimestamp();
        if (midi) for (const auto& message : *midi) {
            const auto at = jlimit(rendered, context.bufferNumSamples,
                roundToInt((message.getTimeStamp() - context.midiBufferOffset) * preparedRate.load(std::memory_order_relaxed)));
            renderTo(at);
            if (message.isNoteOn()) voiceEngine.noteOn(message.getNoteNumber(), message.getFloatVelocity(), s);
            else if (message.isNoteOff()) voiceEngine.noteOff(message.getNoteNumber(), s);
            else if (message.isAllSoundOff()) voiceEngine.reset();
            else if (message.isAllNotesOff()) voiceEngine.allNotesOff();
            else if (message.isPitchWheel()) voiceEngine.pitchBend((message.getPitchWheelValue() - 8192) / 8192.0f);
            else if (message.isController()) voiceEngine.controller(message.getControllerNumber(), message.getControllerValue() / 127.0f, s);
        }
        renderTo(context.bufferNumSamples);
        if (!right) for (int i = 0; i < context.bufferNumSamples; ++i) left[i] = (left[i] + scratch[(size_t)i]) * .5f;
        scope.push(left, right, context.bufferNumSamples);   // the window's live oscilloscope
        for (int c = 2; c < buffer->getNumChannels(); ++c) buffer->clear(c, first, context.bufferNumSamples);
        voices.store(voiceEngine.activeVoices(), std::memory_order_relaxed);
        peak.store(voiceEngine.peak(), std::memory_order_relaxed);
    }
    void restorePluginStateFromValueTree(const ValueTree& source) override {
        for (auto& p : parameters) p.setFromValueTree(source);
        for (auto id : {multisamplePathProperty, multisampleProgramProperty})
            if (source.hasProperty(id)) state.setProperty(id, source[id], nullptr);
    }
    void reload() { triggerAsyncUpdate(); }
    var statistics(const var& request) {
        const bool light = (bool)request.getProperty("light", false);
        juce::Array<var> keys;
        for (const auto key : voiceEngine.keyStates()) keys.add((int)key);
        auto result = object({{"instanceId", itemID.toString()}, {"type", getPluginType()},
            {"sampleRate", preparedRate.load(std::memory_order_relaxed)}, {"latencySamples", 0},
            {"voices", voices.load(std::memory_order_relaxed)}, {"peak", peak.load(std::memory_order_relaxed)},
            {"underruns", (int64)voiceEngine.underruns()}, {"keys", keys}, {"keyswitch", voiceEngine.keyswitch()},
            {"status", status}, {"progress", status == "loading" ? (double)progress.load() : status == "ready" ? 1.0 : 0.0},
            {"error", error}, {"instrument", summary()}});
        if (!light) result.getDynamicObject()->setProperty("keyMap", keyMap);
        scope.addTo(*result.getDynamicObject(), preparedRate.load(std::memory_order_relaxed));
        return result;
    }
    var summary() const {
        if (!instrument) return var();
        const auto& i = *instrument;
        return object({{"name", i.name}, {"format", i.format}, {"path", i.path}, {"regions", (int)i.regions.size()},
            {"samples", (int)i.samples.size()}, {"streamedSamples", i.streamedSamples}, {"missingSamples", i.missingSamples},
            {"memoryMB", (double)i.residentBytes / 1048576.0}, {"program", i.preset}, {"programs", (int)i.presets.size()},
            {"problems", i.problems.size()}});
    }
    var info() {
        auto result = statistics(object({}));
        if (instrument) {
            const auto& i = *instrument;
            juce::Array<var> presets, switches, labels, problems, unsupported;
            for (size_t n = 0; n < i.presets.size(); ++n)
                presets.add(object({{"index", (int)n}, {"name", i.presets[n].name}, {"bank", i.presets[n].bank}, {"program", i.presets[n].program}}));
            for (int key = std::max(0, i.keyswitchLow); i.keyswitchLow >= 0 && key <= i.keyswitchHigh; ++key) {
                const auto found = i.keyswitchLabels.find(key);
                switches.add(object({{"key", key}, {"label", found != i.keyswitchLabels.end() ? found->second : String()}}));
            }
            for (const auto& [cc, label] : i.ccLabels) labels.add(object({{"cc", cc}, {"label", label}}));
            for (int n = 0; n < std::min(50, i.problems.size()); ++n) problems.add(i.problems[n]);
            for (const auto& [name, count] : i.unsupported) unsupported.add(object({{"opcode", name}, {"count", count}}));
            auto* o = result.getDynamicObject();
            o->setProperty("presets", presets); o->setProperty("keyswitches", switches); o->setProperty("controllers", labels);
            o->setProperty("problems", problems); o->setProperty("unsupported", unsupported);
            o->setProperty("keyswitchDefault", i.keyswitchDefault);
            // Zone map: distinct [loKey, hiKey, loVel, hiVel, kind (0 attack, 1 release, 2 CC trigger), keyswitch] rectangles.
            std::set<std::array<int, 6>> distinct;
            for (const auto& r : i.regions) {
                if (r.loKey < 0 || r.hiKey < r.loKey) continue;
                const int kind = !r.ccTriggers.empty() ? 2 : r.trigger == ms::Trigger::release || r.trigger == ms::Trigger::releaseKey ? 1 : 0;
                distinct.insert({r.loKey, std::min(127, r.hiKey), r.loVel, r.hiVel, kind, r.swLast});
                if (distinct.size() >= 4000) break;
            }
            juce::Array<var> zones;
            for (const auto& z : distinct) zones.add(juce::Array<var>{z[0], z[1], z[2], z[3], z[4], z[5]});
            o->setProperty("zones", zones);
        }
        return result;
    }
    var snapshot() const {
        return object({{"status", status}, {"name", instrument ? var(instrument->name) : var()},
            {"format", instrument ? var(instrument->format) : var()}, {"path", state[multisamplePathProperty]},
            {"program", (int)state.getProperty(multisampleProgramProperty, 0)}});
    }
    String status = "empty", error;
private:
    void valueTreePropertyChanged(ValueTree& tree, const Identifier& id) override {
        Plugin::valueTreePropertyChanged(tree, id);
        if (tree == state && (id.toString() == multisamplePathProperty || id.toString() == multisampleProgramProperty)) triggerAsyncUpdate();
    }
    void handleAsyncUpdate() override {
        stopLoader();
        const auto path = state[multisamplePathProperty].toString();
        const int program = state.getProperty(multisampleProgramProperty, 0);
        const auto generation = ++loadGeneration;
        if (path.isEmpty()) {
            auto previous = voiceEngine.setInstrument(nullptr);
            instrument.reset(); keyMap = var(); status = "empty"; error = {};
            return;
        }
        status = "loading"; error = {};
        progress.store(0);
        cancel.store(false);
        if (renderOnly()) {
            // Offline render processes (--render snapshots) start rendering as soon as the plugins are initialised and
            // nothing pumps callAsync in between: load on this thread so the first notes find the instrument.
            try {
                const auto loaded = sharedInstrument(File(path), program, &cancel, &progress);
                auto previous = voiceEngine.setInstrument(loaded);
                instrument = loaded; keyMap = keyMapOf(*loaded); status = "ready";
            } catch (const std::exception& e) { status = "error"; error = String::fromUTF8(e.what()); }
            return;
        }
        loader = std::thread([this, path, program, generation, token = alive] {
            std::shared_ptr<const ms::Instrument> loaded;
            String failure;
            try { loaded = sharedInstrument(File(path), program, &cancel, &progress); }
            catch (const std::exception& e) { failure = String::fromUTF8(e.what()); }
            MessageManager::callAsync([this, token, generation, loaded, failure] {
                if (!token->load() || generation != loadGeneration) return;
                if (loaded) {
                    auto previous = voiceEngine.setInstrument(loaded);
                    instrument = loaded; keyMap = keyMapOf(*loaded); status = "ready"; error = {};
                } else { status = "error"; error = failure; }
                changed();
            });
        });
    }
    bool renderOnly() const { return edit.getEditRole() == te::Edit::forRendering; }
    void stopLoader() {
        cancel.store(true);
        if (loader.joinable()) loader.join();
    }
    std::vector<te::ParameterWithStateValue> parameters;
    ms::MultisampleEngine voiceEngine;
    std::shared_ptr<const ms::Instrument> instrument;  // message thread
    var keyMap;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    std::thread loader;
    std::atomic<bool> cancel{false};
    std::atomic<float> progress{0};
    int loadGeneration = 0;
    std::vector<float> scratch;
    std::atomic<double> preparedRate{48000};
    std::atomic<bool> resetPending{false};
    std::atomic<int> voices{0};
    std::atomic<float> peak{0};
    InstrumentScope scope;
};

MultisamplePlugin& multisamplePlugin(Session& session, const var& p) {
    auto* plugin = dynamic_cast<MultisamplePlugin*>(session.plugin(stringField(p, "instanceId")));
    require(plugin != nullptr, "Choose an AI for Music multisample instrument (afm_multisample)");
    return *plugin;
}
File instrumentFile(const var& p) {
    const auto path = stringField(p, "path");
    require(File::isAbsolutePath(path), "path must be an absolute path to an .sfz or .sf2 file");
    const File file(path);
    require(file.existsAsFile(), "Instrument file not found: " + path);
    const auto extension = file.getFileExtension().toLowerCase();
    require(extension == ".sfz" || extension == ".sf2", "Choose an .sfz or .sf2 instrument");
    return file;
}
}

void registerBuiltinMultisample(te::Engine& engine) { engine.getPluginManager().createBuiltInType<MultisamplePlugin>(); }
bool isBuiltinMultisample(const te::Plugin& plugin) { return dynamic_cast<const MultisamplePlugin*>(&plugin) != nullptr; }
bool isBuiltinMultisampleType(const String& type) { return type == ms::typeName; }
var builtinMultisampleStatistics(te::Plugin& plugin, const var& request) {
    auto* instance = dynamic_cast<MultisamplePlugin*>(&plugin);
    require(instance != nullptr, "Choose an AI for Music multisample instrument");
    return instance->statistics(request);
}
var builtinMultisampleSnapshot(te::Plugin& plugin) {
    auto* instance = dynamic_cast<MultisamplePlugin*>(&plugin);
    return instance ? instance->snapshot() : var();
}
void addBuiltinMultisampleParameterMetadata(te::Plugin& plugin, const String& id, DynamicObject& row) {
    if (!isBuiltinMultisample(plugin)) return;
    const auto index = ms::parameterIndex(id.toStdString());
    if (index < 0) return;
    const auto& spec = ms::parameterSpecs()[(size_t)index];
    row.setProperty("minimum", spec.minimum); row.setProperty("maximum", spec.maximum);
    row.setProperty("defaultValue", spec.initial); row.setProperty("step", spec.step);
    row.setProperty("unit", spec.unit);
    juce::Array<var> options;
    for (const auto& option : StringArray::fromTokens(String::fromUTF8(spec.choices), "|", "")) options.add(option);
    row.setProperty("choices", options);
}
bool isMultisampleReadOnly(const String& method) {
    return method == "multisample.get" || method == "multisample.presets" || method == "multisample.library";
}

var executeMultisampleCommand(Session& session, const String& method, const var& p) {
    if (method == "multisample.presets") {
        const auto file = instrumentFile(p);
        require(file.hasFileExtension("sf2"), "Only .sf2 files have presets");
        juce::Array<var> rows;
        try {
            const auto presets = ms::soundFontPresets(file);
            for (size_t i = 0; i < presets.size(); ++i)
                rows.add(object({{"index", (int)i}, {"name", presets[i].name}, {"bank", presets[i].bank}, {"program", presets[i].program}}));
        } catch (const std::exception& e) { require(false, String::fromUTF8(e.what())); }
        return object({{"path", file.getFullPathName()}, {"presets", rows}});
    }
    if (method == "multisample.library") {
        juce::Array<File> roots{session.root.getChildFile(".runtime/instruments")};
        if (p.hasProperty("folder")) {
            const auto folder = stringField(p, "folder");
            require(File::isAbsolutePath(folder) && File(folder).isDirectory(), "folder must be an existing absolute directory");
            roots.add(File(folder));
        }
        const auto query = p.getProperty("query", "").toString().toLowerCase();
        const int limit = p.hasProperty("limit") ? integerField(p, "limit", 1, 2000) : 500;
        juce::Array<var> rows;
        bool truncated = false;
        for (const auto& root : roots) {
            if (!root.isDirectory()) continue;
            for (const auto& entry : RangedDirectoryIterator(root, true, "*.sfz;*.sf2", File::findFiles)) {
                const auto file = entry.getFile();
                const auto relative = file.getRelativePathFrom(root);
                if (query.isNotEmpty() && !relative.toLowerCase().contains(query)) continue;
                if (rows.size() >= limit) { truncated = true; break; }
                rows.add(object({{"path", file.getFullPathName()}, {"name", file.getFileNameWithoutExtension()},
                    {"format", file.getFileExtension().substring(1).toLowerCase()}, {"library", root.getFullPathName()},
                    {"relativePath", relative}, {"sizeBytes", (int64)entry.getFileSize()}}));
            }
        }
        return object({{"roots", [&] { juce::Array<var> r; for (const auto& f : roots) r.add(f.getFullPathName()); return r; }()},
            {"instruments", rows}, {"truncated", truncated}});
    }
    auto& plugin = multisamplePlugin(session, p);
    if (method == "multisample.get") return plugin.info();
    if (method == "multisample.load") {
        String path;
        int program = 0;
        if (!(p["path"].isString() && p["path"].toString().isEmpty())) {
            const auto file = instrumentFile(p);
            path = file.getFullPathName();
            if (p.hasProperty("program")) program = integerField(p, "program", 0, 65535);
            if (file.hasFileExtension("sf2")) {
                std::vector<ms::Preset> presets;
                try { presets = ms::soundFontPresets(file); } catch (const std::exception& e) { require(false, String::fromUTF8(e.what())); }
                require(!presets.empty(), "The SoundFont has no presets");
                require(program < (int)presets.size(), "program must be 0.." + String((int)presets.size() - 1) + " (see multisample.presets)");
            } else require(program == 0, "program applies to .sf2 files only");
        }
        auto& undo = session.edit->getUndoManager();
        const bool same = plugin.state[multisamplePathProperty].toString() == path
            && (int)plugin.state.getProperty(multisampleProgramProperty, 0) == program;
        plugin.state.setProperty(multisamplePathProperty, path, &undo);
        plugin.state.setProperty(multisampleProgramProperty, program, &undo);
        if (same) plugin.reload();
        return object({{"instanceId", plugin.itemID.toString()}, {"path", path}, {"program", program},
            {"status", path.isEmpty() ? "empty" : "loading"}});
    }
    require(false, "Unknown multisample command: " + method);
    return {};
}
}
