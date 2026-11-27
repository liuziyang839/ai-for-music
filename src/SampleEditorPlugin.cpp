#include "SampleEditorPlugin.h"
#include "PluginManagement.h"
#include <cstring>

namespace afm::sampleEditor {
using namespace juce;
namespace {
constexpr int processBlockSize = 512;
constexpr int maxStateChars = 1024 * 1024;
constexpr int maxOfflineFrames = 32 * 1024 * 1024;

struct Builtin {
    const char* id;
    const char* name;
    const char* type;
};
const Builtin builtins[] = {
    {"gain", "Gain", te::VolumeAndPanPlugin::xmlTypeName},
    {"eq", "EQ", te::EqualiserPlugin::xmlTypeName},
    {"reverb", "Reverb", te::ReverbPlugin::xmlTypeName},
    {"delay", "Delay", te::DelayPlugin::xmlTypeName},
    {"compressor", "Compressor", te::CompressorPlugin::xmlTypeName},
    {"chorus", "Chorus", te::ChorusPlugin::xmlTypeName},
    {"afm_spectral_eq", "Spectral EQ", "afm_spectral_eq"},
    {"afm_limiter", "Limiter", "afm_limiter"},
    {"afm_gate", "Gate", "afm_gate"},
    {"afm_saturator", "Saturator", "afm_saturator"},
    {"afm_multiband", "Multiband Compressor", "afm_multiband"}
};

const Builtin& findBuiltin(const String& id) {
    for (const auto& entry : builtins) if (id == entry.id) return entry;
    throw std::runtime_error("Unknown built-in sample effect");
}

bool supported(const PluginDescription& plugin) {
    return !plugin.isInstrument && plugin.numInputChannels > 0 && plugin.numOutputChannels > 0
        && (plugin.pluginFormatName == "VST" || plugin.pluginFormatName == "VST3");
}

MemoryBlock decodeState(const var& value) {
    require(value.isString() && value.toString().length() <= maxStateChars,
        "Sample plugin state must be a base64 string of at most 1048576 characters");
    const auto text = value.toString();
    MemoryOutputStream stream;
    require(text.isEmpty() || (Base64::convertFromBase64(stream, text) && Base64::toBase64(stream.getData(), stream.getDataSize()) == text),
        "Invalid sample plugin base64 state");
    return stream.getMemoryBlock();
}

void restoreBuiltin(te::Plugin& plugin, const MemoryBlock& state) {
    if (state.isEmpty()) return;
    const auto json = JSON::parse(state.toString());
    const auto* fields = json.getDynamicObject();
    require(fields, "Built-in sample state must decode to a JSON object");
    for (const auto& field : fields->getProperties())
        require(field.name == Identifier("type") || field.name == Identifier("properties")
            || field.name == Identifier("parameters") || field.name == Identifier("gainDb"), "Unknown built-in sample state field");
    if (json.hasProperty("type"))
        require(json["type"].toString() == plugin.getPluginType(), "Built-in sample state type does not match the effect");
    if (json.hasProperty("properties")) {
        const auto* properties = json["properties"].getDynamicObject();
        require(properties, "Built-in sample properties must be an object");
        setBuiltinStateProperties(plugin, properties->getProperties(), nullptr);
    }
    if (json.hasProperty("parameters")) {
        const auto* parameters = json["parameters"].getDynamicObject();
        require(parameters, "Built-in sample parameters must be an object");
        for (const auto& entry : parameters->getProperties()) {
            auto parameter = plugin.getAutomatableParameterByID(entry.name.toString());
            require(parameter != nullptr, "Unknown built-in sample parameter: " + entry.name.toString());
            parameter->setNormalisedParameter((float)numberField(json["parameters"], entry.name, 0, 1), dontSendNotification);
        }
    }
    if (json.hasProperty("gainDb")) {
        auto* gain = dynamic_cast<te::VolumeAndPanPlugin*>(&plugin);
        require(gain != nullptr, "gainDb applies to the built-in Gain device");
        gain->setVolumeDb((float)numberField(json, "gainDb", -100, 6));
    }
}

void restoreExternal(AudioPluginInstance& plugin, const MemoryBlock& state) {
    if (state.isEmpty()) return;
    const auto magic = [&](const char* bytes) { return state.getSize() >= 4 && std::memcmp(state.getData(), bytes, 4) == 0; };
    if (auto* vst3 = plugin.getVST3Client()) {
        require(magic("VST3") ? vst3->setPreset(state) : vst3->restoreStateChecked(state.getData(), (int)state.getSize()),
            "VST3 plugin rejected its sample state");
    } else if (auto* vst = plugin.getVSTClient()) {
        const Span<const std::byte> data(static_cast<const std::byte*>(state.getData()), state.getSize());
        require(magic("CcnK") ? vst->loadFromFXBFile(data) : vst->setChunkData(data, false),
            "VST2 plugin rejected its sample state");
    } else throw std::runtime_error("Unsupported offline plugin format");
}

class OfflinePlayHead final : public AudioPlayHead {
public:
    Optional<PositionInfo> getPosition() const override {
        PositionInfo result;
        result.setTimeInSamples(frame);
        result.setTimeInSeconds(frame / rate);
        result.setBpm(120);
        result.setTimeSignature(TimeSignature{4, 4});
        result.setPpqPosition(frame / rate * 2);
        result.setIsPlaying(true);
        return result;
    }
    double rate = 48000;
    int64 frame = 0;
};

int configureLayout(AudioPluginInstance& plugin, int channels) {
    auto layout = plugin.getBusesLayout();
    require(!layout.inputBuses.isEmpty() && !layout.outputBuses.isEmpty(), "Sample plugin must accept audio input and output");
    for (int i = 1; i < layout.inputBuses.size(); ++i) layout.inputBuses.set(i, AudioChannelSet::disabled());
    for (int i = 1; i < layout.outputBuses.size(); ++i) layout.outputBuses.set(i, AudioChannelSet::disabled());
    for (const int count : {channels, channels == 1 ? 2 : 1}) {
        const auto speakers = count == 1 ? AudioChannelSet::mono() : AudioChannelSet::stereo();
        layout.inputBuses.set(0, speakers);
        layout.outputBuses.set(0, speakers);
        if (plugin.setBusesLayout(layout)) return count;
    }
    throw std::runtime_error("Sample plugin requires a mono or stereo main bus");
}

template<typename ProcessBlock>
var renderBlocks(const AudioBuffer<float>& input, double rate, int channels, int latency, double reportedTail,
                 const var& request, const File& output, const File& heartbeat, ProcessBlock process) {
    require(latency >= 0 && latency <= rate * maxPluginTailSeconds, "Sample plugin reported unsupported latency");
    const auto& params = request["params"];
    const double seconds = params.hasProperty("tailSeconds") ? (double)params["tailSeconds"] : reportedTail;
    require(std::isfinite(seconds) && seconds >= 0 && seconds <= maxPluginTailSeconds,
        "Sample plugin tail exceeds 60 seconds; set tailSeconds explicitly");
    const auto tail = std::min((int)std::llround(seconds * rate), (int)request["maxTailFrames"]);
    const auto frames = input.getNumSamples() + tail;
    require(tail >= 0 && frames <= maxOfflineFrames, "Sample plugin output exceeds frame limit");
    AudioBuffer<float> result(input.getNumChannels(), frames);
    AudioBuffer<float> block(channels, processBlockSize);
    require(heartbeat.replaceWithText("0"), "Cannot report offline plugin progress");
    double nextHeartbeat = 0;
    for (int at = 0; at < frames + latency; at += processBlockSize) {
        const auto count = std::min(processBlockSize, frames + latency - at);
        block.setSize(channels, count, false, false, true);
        block.clear();
        const auto dry = std::clamp(input.getNumSamples() - at, 0, count);
        for (int c = 0; c < channels && dry != 0; ++c)
            block.copyFrom(c, 0, input, std::min(c, input.getNumChannels() - 1), at, dry);
        if (channels == 1 && input.getNumChannels() == 2 && dry != 0) {
            block.addFrom(0, 0, input, 1, at, dry);
            block.applyGain(0, dry, .5f);
        }
        process(block, at);
        const auto first = std::clamp(latency - at, 0, count);
        for (int c = 0; c < result.getNumChannels(); ++c) {
            auto* dest = result.getWritePointer(c);
            const auto* left = block.getReadPointer(std::min(c, channels - 1));
            const auto* right = block.getReadPointer(channels - 1);
            for (int i = first; i < count; ++i) {
                const auto value = result.getNumChannels() == 1 && channels == 2 ? .5f * (left[i] + right[i]) : left[i];
                dest[at + i - latency] = value;
            }
        }
        const auto now = Time::getMillisecondCounterHiRes();
        if (now >= nextHeartbeat) {
            const auto progress = (double)(at + count) / (frames + latency);
            require(heartbeat.replaceWithText(String(progress, 12)), "Cannot report offline plugin progress");
            nextHeartbeat = now + 200;
        }
    }
    writeWav(output, result, rate);
    return object({{"kind", "plugin"}, {"tailSeconds", seconds}, {"tailFrames", tail},
        {"latencyFrames", latency}, {"isolation", "worker"}});
}

var runBuiltin(const var& request, const MemoryBlock& state, const AudioBuffer<float>& audio,
               double rate, const File& output, const File& heartbeat, const File& workspace) {
    Session host(workspace, false, false, workspace.getChildFile("settings"));
    host.edit = te::Edit::createSingleTrackEdit(host.engine, te::Edit::EditRole::forRendering);
    const auto& definition = findBuiltin(request["params"]["builtin"].toString());
    auto plugin = host.edit->getPluginCache().createNewPlugin(definition.type, {});
    require(plugin != nullptr, "Cannot construct built-in sample effect");
    restoreBuiltin(*plugin, state);
    plugin->baseClassInitialise({{}, rate, processBlockSize});
    ScopeGuard release([&] { plugin->baseClassDeinitialise(); });
    const auto latency = plugin->getLatencySeconds();
    require(std::isfinite(latency) && latency >= 0 && latency <= maxPluginTailSeconds, "Invalid built-in sample latency");
    te::MidiMessageArray midi;
    return renderBlocks(audio, rate, 2, (int)std::llround(latency * rate), plugin->getTailLength(), request, output,
        heartbeat, [&](AudioBuffer<float>& block, int at) {
            const auto start = te::TimePosition::fromSamples(at, rate);
            const auto end = te::TimePosition::fromSamples(at + block.getNumSamples(), rate);
            midi.clear();
            plugin->applyToBufferWithAutomation({&block, 0, block.getNumSamples(), &midi, 0, {start, end}, true, false, true, false});
        });
}

var runExternal(const var& request, const MemoryBlock& state, const AudioBuffer<float>& audio,
                double rate, const File& output, const File& heartbeat) {
    PluginDescription description;
    const auto xml = parseXML(request["plugin"].toString());
    require(xml && description.loadFromXml(*xml) && supported(description), "Invalid catalogued sample plug-in");
    AudioPluginFormatManager formats;
    formats.addFormat(std::make_unique<VST3PluginFormat>());
    formats.addFormat(std::make_unique<VSTPluginFormat>());
    String error;
    auto plugin = formats.createPluginInstance(description, rate, processBlockSize, error);
    require(plugin != nullptr, "Cannot open offline sample plugin: " + error);
    ScopedNoDenormals noDenormals;
    OfflinePlayHead playhead;
    playhead.rate = rate;
    plugin->setPlayHead(&playhead);
    const auto channels = configureLayout(*plugin, audio.getNumChannels());
    if (auto* vst3 = plugin->getVST3Client()) vst3->setStrictOfflineErrors(true);
    plugin->setNonRealtime(true);
    plugin->prepareToPlay(rate, processBlockSize);
    ScopeGuard release([&] { plugin->releaseResources(); plugin->setPlayHead(nullptr); });
    restoreExternal(*plugin, state);
    const auto latency = plugin->getLatencySamples();
    MidiBuffer midi;
    return renderBlocks(audio, rate, channels, latency, plugin->getTailLengthSeconds(), request, output, heartbeat,
        [&](AudioBuffer<float>& block, int at) {
            playhead.frame = at;
            midi.clear();
            plugin->processBlock(block, midi);
            require(plugin->getLatencySamples() == latency, "Sample plugin changed its latency during offline processing");
        });
}
}

var offlinePluginTargets(te::Engine& engine) {
    Array<var> internal, plugins;
    for (const auto& definition : builtins)
        internal.add(object({{"builtin", definition.id}, {"name", definition.name}}));
    for (const auto& description : engine.getPluginManager().knownPluginList.getTypes())
        if (supported(description) && !isPluginBlocked(engine, description))
            plugins.add(object({{"pluginId", description.createIdentifierString()}, {"name", description.name},
                {"manufacturer", description.manufacturerName}, {"format", description.pluginFormatName == "VST" ? "VST2" : "VST3"},
                {"isolation", "worker"}}));
    return object({{"builtins", internal}, {"plugins", plugins}});
}

var offlinePluginParams(const var& p) {
    require(p.hasProperty("pluginId") != p.hasProperty("builtin"), "Choose pluginId or builtin for sample processing");
    decodeState(p["state"]);
    auto output = object({{"state", p["state"]}});
    const Identifier key(p.hasProperty("pluginId") ? "pluginId" : "builtin");
    const auto id = stringField(p, key);
    if (key == Identifier("builtin")) findBuiltin(id);
    output.getDynamicObject()->setProperty(key, id);
    if (p.hasProperty("tailSeconds"))
        output.getDynamicObject()->setProperty("tailSeconds", numberField(p, "tailSeconds", 0, maxPluginTailSeconds));
    return output;
}

void resolveOfflinePlugin(Step& step, te::Engine& engine) {
    if (step.op != "plugin" || !step.enabled) return;
    step.params = offlinePluginParams(step.params);
    if (step.params.hasProperty("builtin")) return;
    for (const auto& candidate : engine.getPluginManager().knownPluginList.getTypes())
        if (candidate.createIdentifierString() == step.params["pluginId"].toString()
            && supported(candidate) && !isPluginBlocked(engine, candidate)) {
            step.plugin = candidate;
            return;
        }
    throw std::runtime_error("Sample plugin is unavailable or blocked. Choose a scanned audio effect.");
}

AudioBuffer<float> processOfflinePlugin(const AudioBuffer<float>& audio, double rate, Range range, Step& step,
                                       const File& scratch, const Progress& progress) {
    const auto workspace = scratch.getChildFile(".sample-plugin-" + Uuid().toString());
    require(workspace.createDirectory().wasOk(), "Cannot create offline plugin directory");
    const ScopeGuard cleanup([&] { workspace.deleteRecursively(false); });
    const auto input = workspace.getChildFile("input.wav"), output = workspace.getChildFile("output.wav");
    const auto config = workspace.getChildFile("config.json"), resultFile = workspace.getChildFile("result.json");
    const auto heartbeat = workspace.getChildFile("progress");
    AudioBuffer<float> selection(audio.getNumChannels(), range.length());
    for (int c = 0; c < audio.getNumChannels(); ++c) selection.copyFrom(c, 0, audio, c, range.start, range.length());
    writeWav(input, selection, rate);
    const auto maxTail = range.end < audio.getNumSamples() ? audio.getNumSamples() - range.end : maxOfflineFrames - audio.getNumSamples();
    const auto request = object({{"params", step.params}, {"maxTailFrames", maxTail},
        {"plugin", step.plugin ? step.plugin->createXml()->toString() : String()}});
    require(config.replaceWithText(JSON::toString(request, true)), "Cannot write offline sample plugin request");
    ChildProcess child;
    require(child.start({File::getSpecialLocation(File::currentExecutableFile).getFullPathName(), "--sample-plugin-worker",
        config.getFullPathName(), resultFile.getFullPathName()}, 0), "Cannot launch offline sample plugin worker");
    const ScopeGuard stop([&] {
        if (child.isRunning()) { child.kill(); child.waitForProcessToFinish(3000); }
    });
    const auto start = Time::getMillisecondCounterHiRes();
    auto renewed = start;
    double last = -1;
    while (child.isRunning()) {
        const auto now = Time::getMillisecondCounterHiRes();
        const auto current = heartbeat.existsAsFile() ? heartbeat.loadFileAsString().getDoubleValue() : -1;
        if (current > last) { last = current; renewed = now; }
        require(now - renewed < (last < 0 ? 30000 : 15000) && now - start < 600000, "Offline sample plugin timed out");
        if (progress) progress(std::clamp(last, 0., .99));
        Thread::sleep(50);
    }
    const auto response = JSON::parse(resultFile);
    require(response.isObject(), "Offline sample plugin crashed (exit " + String((int)child.getExitCode()) + ")");
    require(child.getExitCode() == 0 && (bool)response["ok"], "Offline sample plugin failed: " + response["error"].toString());
    const auto diagnostic = response["result"];
    const auto tail = integerField(diagnostic, "tailFrames", 0, maxTail);
    auto reader = readerFor(output);
    require(reader->lengthInSamples == range.length() + tail && reader->sampleRate == rate
        && (int)reader->numChannels == audio.getNumChannels(), "Offline sample plugin produced unexpected audio metadata");
    step.result = diagnostic;
    return readAudio(*reader, {0, range.length() + tail});
}

var runOfflinePluginWorker(const File& configFile) {
    Process::setPriority(Process::LowPriority);
    try {
        require(SystemStats::getEnvironmentVariable("AFM_DISABLE_HARDWARE_MIDI", {}) == "1", "Offline sample MIDI isolation is required");
        const auto workspace = configFile.getParentDirectory();
        const auto request = JSON::parse(configFile);
        const auto params = offlinePluginParams(request["params"]);
        const auto state = decodeState(params["state"]);
        const auto output = workspace.getChildFile("output.wav"), heartbeat = workspace.getChildFile("progress");
        auto reader = readerFor(workspace.getChildFile("input.wav"));
        require(reader->lengthInSamples <= maxOfflineFrames && reader->sampleRate >= 8000 && reader->sampleRate <= 192000,
            "Unsupported offline sample plugin audio");
        const auto input = readAudio(*reader, {0, (int)reader->lengthInSamples});
        const auto result = params.hasProperty("builtin")
            ? runBuiltin(request, state, input, reader->sampleRate, output, heartbeat, workspace)
            : runExternal(request, state, input, reader->sampleRate, output, heartbeat);
        return object({{"ok", true}, {"result", result}});
    } catch (const std::exception& error) {
        return object({{"ok", false}, {"error", String::fromUTF8(error.what())}});
    } catch (...) {
        return object({{"ok", false}, {"error", "Unknown offline sample plug-in error"}});
    }
}
}
