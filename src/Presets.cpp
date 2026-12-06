#include "Commands.h"
#include "BuiltinDynamics.h"
#include "BuiltinSynth.h"
#include "BuiltinMultisample.h"
#include "MultisampleDSP.h"
#include "BuiltinDrumSynth.h"
#include "DrumSynthDSP.h"
#include "BuiltinEPiano.h"
#include "EPianoDSP.h"
#include "BuiltinOrgan.h"
#include "OrganDSP.h"
#include "BuiltinPhysMod.h"
#include "PhysModDSP.h"
#include "BuiltinGranular.h"
#include "GranularDSP.h"
#include "SynthDSP.h"
#include "PitchTune.h"
#include "BuiltinAnalysis.h"
#include "DrumRack.h"
#include "SamplerDSP.h"
#include "SyntheticDrums.h"
#include "TrackMacros.h"
#include "Modulators.h"
#include "ParallelRacks.h"
#include "ChannelStrip.h"
#include "PluginIsolation.h"
#include "RemotePluginInstance.h"
#include "RemotePluginRecovery.h"
#include "ChordPads.h"

namespace afm {
using namespace juce;
namespace {
constexpr auto presetExtension = ".afmpreset";
constexpr auto presetSignature = "AFMPRST1";
constexpr int signatureSize = 8;
constexpr int maxHeader = 65536;
constexpr int64 maxPresetSize = 256 * 1024 * 1024;
constexpr int maxDevices = 64;

String externalKey(const PluginDescription& desc) {
    if (desc.pluginFormatName != "VST3" && desc.pluginFormatName != "VST") return {};
    return String(desc.pluginFormatName == "VST" ? "vst2:" : "vst3:") + String::toHexString(desc.uniqueId ? desc.uniqueId : desc.deprecatedUid)
        + ":" + desc.manufacturerName.toLowerCase() + ":" + desc.name.toLowerCase();
}

bool supportedBuiltin(const String& type) {
    if (isBuiltinMultisampleType(type)) return true;
    if (isBuiltinDrumSynthType(type)) return true;
    if (isBuiltinEPianoType(type)) return true;
    if (isBuiltinOrganType(type)) return true;
    if (isBuiltinPhysModType(type)) return true;
    if (isBuiltinGranularType(type)) return true;
    return isBuiltinDynamicsType(type) || isBuiltinAnalysisType(type) || type == pitchTuneType || isModernSamplerType(type) || isBuiltinSynthType(type) || type == te::FourOscPlugin::xmlTypeName || type == te::EqualiserPlugin::xmlTypeName
        || type == te::ReverbPlugin::xmlTypeName || type == te::DelayPlugin::xmlTypeName
        || type == te::CompressorPlugin::xmlTypeName || type == te::ChorusPlugin::xmlTypeName;
}

bool validId(const String& id) {
    return id.length() == 32 && id.containsOnly("0123456789abcdef");
}

String presetName(const var& params) {
    auto name = stringField(params, "name").trim();
    require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"), "Preset name must be 1 to 100 characters on one line");
    return name;
}

var readHeader(FileInputStream& input) {
    char signature[signatureSize]{};
    require(input.openedOk() && input.getTotalLength() <= maxPresetSize
        && input.read(signature, signatureSize) == signatureSize
        && std::string_view(signature, signatureSize) == presetSignature, "Invalid preset file");
    const auto length = input.readInt();
    require(length > 0 && length <= maxHeader && input.getTotalLength() > input.getPosition() + length, "Invalid preset metadata");
    MemoryBlock bytes((size_t)length);
    require(input.read(bytes.getData(), length) == length, "Could not read preset metadata");
    auto header = JSON::parse(String::fromUTF8(static_cast<const char*>(bytes.getData()), length));
    const auto kind = header["kind"].toString();
    const auto* devices = header["devices"].getArray();
    const auto* layout = header["rackLayout"].getArray();
    const int schema = header["schemaVersion"];
    require(header.isObject() && header["schemaVersion"].isInt()
        && ((schema == 1 && !header.hasProperty("rackLayout"))
            || ((schema == 2 || schema == 3) && kind != "device" && layout && !layout->isEmpty() && layout->size() <= maxDevices))
        && validId(header["id"].toString()) && header["favorite"].isBool()
        && (kind == "device" || kind == "effects" || kind == "track")
        && devices && devices->size() <= maxDevices && (kind != "device" || devices->size() == 1)
        && (kind != "effects" || !devices->isEmpty() || layout), "Invalid preset metadata");
    presetName(header);
    if (kind == "track") {
        const auto trackKind = stringField(header, "trackKind");
        require(trackKind == "instrument" || trackKind == "audio", "Invalid preset track type");
        colourField(header);
        numberField(header, "gainDb", -100, 12);
        numberField(header, "pan", -1, 1);
    }
    for (const auto& device : *devices)
        require(device["key"].isString() && (device["key"].toString().startsWith("vst3:") || device["key"].toString().startsWith("vst2:") || device["key"].toString().startsWith("builtin:"))
            && device["name"].isString() && device["instrument"].isBool() && device["manufacturer"].isString()
            && device["version"].isString(), "Invalid preset device metadata");
    return header;
}

void writePreset(const File& file, const var& header, const ValueTree& payload, std::unique_ptr<FileInputStream> copyFrom = {}) {
    require(file.getParentDirectory().createDirectory().wasOk(), "Could not create the preset library");
    TemporaryFile temporary(file);
    {
        FileOutputStream output(temporary.getFile());
        const auto json = JSON::toString(header, true);
        const auto length = (int)json.getNumBytesAsUTF8();
        require(output.openedOk() && length <= maxHeader && output.write(presetSignature, signatureSize)
            && output.writeInt(length) && output.write(json.toRawUTF8(), (size_t)length), "Could not write preset metadata");
        if (copyFrom) {
            const auto bytes = copyFrom->getNumBytesRemaining();
            require(output.writeFromInputStream(*copyFrom, bytes) == bytes, "Could not copy preset sound");
        } else payload.writeToStream(output);
        output.flush();
        require(output.getStatus().wasOk() && output.getPosition() <= maxPresetSize, "Could not write the preset or its sound is too large");
    }
    copyFrom.reset();
    require(temporary.overwriteTargetFileWithTemporary(), "Could not save the preset file");
}

void ensureBuiltinFactoryPresets(const File& directory) {
    int index = 0;
    const auto write = [&](const char* type, const char* displayName, const char* name,
                           std::span<const builtin::ParameterSpec> specs, std::span<const float> values, const ValueTree& assets = {}) {
        const auto id = String("afbfac700000400080000000") + String::toHexString(++index).paddedLeft('0', 8);
        const auto file = directory.getChildFile("Factory").getChildFile(id + presetExtension);
        bool favorite = false;
        if (file.existsAsFile()) {
            // Synth factory sounds are rewritten when the synth gains parameters, so loading one resets the new ones
            // too (a preset only sets the parameters it stores). The favourite flag survives the rewrite.
            if (!isBuiltinSynthType(type)) return;
            try {
                FileInputStream input(file);
                const auto stored = readHeader(input);
                if ((int)stored.getProperty("parameterCount", 0) == (int)specs.size()) return;
                favorite = (bool)stored["favorite"];
            } catch (...) {}
        }
        auto header = object({{"schemaVersion", 1}, {"id", id}, {"kind", "device"}, {"name", String::fromUTF8(name)},
            {"favorite", favorite}, {"factory", true}, {"createdAt", (int64)0}, {"parameterCount", (int)specs.size()},
            {"devices", Array<var>{object({{"key", "builtin:" + String(type)}, {"name", String::fromUTF8(displayName)},
                {"instrument", isModernSamplerType(type) || isBuiltinSynthType(type)}, {"manufacturer", "AI for Music"}, {"version", ""}})}}});
        if (isBuiltinMultisampleType(type)) header["devices"][0].getDynamicObject()->setProperty("instrument", true);
        if (isBuiltinDrumSynthType(type)) header["devices"][0].getDynamicObject()->setProperty("instrument", true);
        if (isBuiltinEPianoType(type)) header["devices"][0].getDynamicObject()->setProperty("instrument", true);
        if (isBuiltinOrganType(type)) header["devices"][0].getDynamicObject()->setProperty("instrument", true);
        if (isBuiltinPhysModType(type)) header["devices"][0].getDynamicObject()->setProperty("instrument", true);
        if (isBuiltinGranularType(type)) header["devices"][0].getDynamicObject()->setProperty("instrument", true);
        ValueTree payload("PRESET_SOUND"), sound("DEVICE_SOUND"), parameters("HOST_PARAMETERS");
        sound.setProperty(te::IDs::enabled, true, nullptr);
        sound.addChild(ValueTree("BUILTIN_PROPERTIES"), -1, nullptr);
        for (size_t i = 0; i < specs.size(); ++i) {
            const auto& spec = specs[i];
            auto parameter = te::createValueTree("PARAM", "id", String(spec.id), "normalized",
                (double)((values[i] - spec.minimum) / (spec.maximum - spec.minimum)));
            parameters.addChild(parameter, -1, nullptr);
        }
        sound.addChild(parameters, -1, nullptr); payload.addChild(sound, -1, nullptr);
        if (assets.isValid()) sound.addChild(assets.createCopy(), -1, nullptr);
        writePreset(file, header, payload);
    };
    for (const auto& preset : builtinDynamicsFactorySounds())
        write(builtin::typeName(preset.kind), builtin::displayName(preset.kind), preset.name,
              builtin::parameterSpecs(preset.kind), preset.values);
    for (const auto& preset : builtinAnalysisFactorySounds())
        write(builtin::analysisTypeName(preset.kind), builtin::analysisDisplayName(preset.kind), preset.name,
              builtin::analysisParameterSpecs(preset.kind), preset.values);
    for (const bool drums : {false, true}) for (int variant = 0; variant < 3; ++variant) {
        const auto specs = builtin::samplerParameterSpecs(drums);
        std::vector<float> values;
        for (const auto& spec : specs) {
            auto value = spec.initial;
            const auto id = String(spec.id);
            if (!drums && variant == 1) {
                if (id.endsWith(".attack")) value = 12;
                if (id.endsWith(".filter")) value = 1;
                if (id.endsWith(".cutoff")) value = 3000;
            }
            if (!drums && variant == 2) {
                if (id == "mono") value = 1;
                if (id == "glide") value = 80;
                if (id.endsWith(".loop")) value = 1;
            }
            if (drums && variant == 2 && id.endsWith(".decay")) value = 90;
            if (drums && id.endsWith(".choke") && (id.startsWith("p4.") || id.startsWith("p5.") || id.startsWith("p13."))) value = 1;
            values.push_back(value);
        }
        ValueTree assets;
        const auto nextId = String("afbfac700000400080000000") + String::toHexString(index + 1).paddedLeft('0', 8);
        if (drums && !directory.getChildFile("Factory").getChildFile(nextId + presetExtension).existsAsFile())
            assets = syntheticKitPresetAssets(directory.getChildFile("Factory/Kit-" + String(variant == 1 ? 909 : 808)), variant == 1 ? 909 : 808);
        const char* samplerNames[]{"原音采样", "柔和低通", "单音滑奏"};
        const char* drumNames[]{"808 风格", "909 风格", "紧凑鼓组"};
        write(drums ? drumMachineType : samplerType, drums ? "鼓机" : "采样器", drums ? drumNames[variant] : samplerNames[variant], specs, values, assets);
    }
    // Synth sounds come last so earlier factory preset IDs stay stable.
    for (const auto& sound : synth::factorySounds()) {
        const auto name = String::fromUTF8(sound.category) + String::fromUTF8(" · ") + String::fromUTF8(sound.name);
        write(synth::typeName, synth::displayName, name.toRawUTF8(), synth::parameterSpecs(), sound.values);
    }
    // Multisample playing styles use their own ID block, so sounds appended to other loops never shift them.
    index = 0x1000000;
    for (const auto& sound : multisample::factorySounds()) {
        const auto name = String::fromUTF8(sound.category) + String::fromUTF8(" · ") + String::fromUTF8(sound.name);
        write(multisample::typeName, multisample::displayName, name.toRawUTF8(), multisample::parameterSpecs(), sound.values);
    }
    // Drum synth kits: their own ID block too.
    index = 0x2000000;
    for (const auto& sound : drumsynth::factorySounds()) {
        const auto name = String::fromUTF8(sound.category) + String::fromUTF8(" · ") + String::fromUTF8(sound.name);
        write(drumsynth::typeName, drumsynth::displayName, name.toRawUTF8(), drumsynth::parameterSpecs(), sound.values);
    }
    // Electric piano sounds: their own ID block.
    index = 0x3000000;
    for (const auto& sound : epiano::factorySounds()) {
        const auto name = String::fromUTF8(sound.category) + String::fromUTF8(" · ") + String::fromUTF8(sound.name);
        write(epiano::typeName, epiano::displayName, name.toRawUTF8(), epiano::parameterSpecs(), sound.values);
    }
    // Organ registrations: their own ID block.
    index = 0x4000000;
    for (const auto& sound : organ::factorySounds()) {
        const auto name = String::fromUTF8(sound.category) + String::fromUTF8(" · ") + String::fromUTF8(sound.name);
        write(organ::typeName, organ::displayName, name.toRawUTF8(), organ::parameterSpecs(), sound.values);
    }
    // Physical-model sounds: their own ID block.
    index = 0x5000000;
    for (const auto& sound : physmod::factorySounds()) {
        const auto name = String::fromUTF8(sound.category) + String::fromUTF8(" · ") + String::fromUTF8(sound.name);
        write(physmod::typeName, physmod::displayName, name.toRawUTF8(), physmod::parameterSpecs(), sound.values);
    }
    // Granular sounds: their own ID block.
    index = 0x6000000;
    for (const auto& sound : granular::factorySounds()) {
        const auto name = String::fromUTF8(sound.category) + String::fromUTF8(" · ") + String::fromUTF8(sound.name);
        write(granular::typeName, granular::displayName, name.toRawUTF8(), granular::parameterSpecs(), sound.values);
    }
}

const PluginDescription* findPresetPlugin(const Array<PluginDescription>& catalog, const var& device) {
    const auto key = device["key"].toString();
    const auto version = device["version"].toString();
    const PluginDescription* compatible = nullptr;
    for (const auto& desc : catalog) if (externalKey(desc) == key && desc.isInstrument == (bool)device["instrument"]
            && File::isAbsolutePath(desc.fileOrIdentifier) && File(desc.fileOrIdentifier).exists()) {
        if (desc.version == version) return &desc;
        if (!compatible) compatible = &desc;
    }
    return compatible;
}

var describePreset(var header, const Array<PluginDescription>& catalog) {
    Array<var> missing, versions;
    for (const auto& device : *header["devices"].getArray()) {
        const auto key = device["key"].toString();
        if (key.startsWith("builtin:") && supportedBuiltin(key.fromFirstOccurrenceOf(":", false, false))) continue;
        if (const auto* desc = findPresetPlugin(catalog, device)) {
            if (desc->version != device["version"].toString())
                versions.add(object({{"name", device["name"]}, {"savedVersion", device["version"]}, {"installedVersion", desc->version}}));
        } else missing.add(device["name"]);
    }
    auto* properties = header.getDynamicObject();
    properties->setProperty("missingDevices", missing);
    properties->setProperty("versionDifferences", versions);
    return header;
}

void validateRackLayout(const Array<var>& layout, const te::Plugin::Array& devices, const String& trackKind, int schema) {
    int expected = 0;
    bool hasRack = false;
    const auto nextDevice = [&](const var& index) {
        require(index.isInt() && (int)index == expected && expected < devices.size(), "Invalid preset rack device order");
        return devices[expected++].get();
    };
    const auto validName = [](const var& row) {
        const auto name = stringField(row, "name");
        require(name.trim().isNotEmpty() && name.length() <= 80 && !name.containsAnyOf("\r\n\t"), "Invalid preset rack or branch name");
    };
    for (const auto& row : layout) {
        if (row.hasProperty("deviceIndex")) {
            nextDevice(row["deviceIndex"]);
            continue;
        }
        hasRack = true;
        const auto kind = stringField(row, "kind");
        require(kind == "effect" || (kind == "instrument" && trackKind == "instrument"), "Invalid preset rack type");
        const bool allowZones = schema == 3 && kind == "instrument";
        if (row.hasProperty("selector")) {
            require(allowZones, "Invalid preset selector");
            integerField(row, "selector", 0, 127);
        }
        validName(row);
        boolField(row, "enabled");
        const auto* branches = row["branches"].getArray();
        require(branches && !branches->isEmpty() && branches->size() <= 8, "Invalid preset branch count");
        int count = 0;
        for (const auto& branch : *branches) {
            if (branch.hasProperty("zone")) {
                require(allowZones, "Invalid preset MIDI zones");
                parseRackZones(branch["zone"]);
            }
            validName(branch);
            numberField(branch, "gainDb", -100, 6);
            numberField(branch, "pan", -1, 1);
            boolField(branch, "muted");
            boolField(branch, "solo");
            const auto* members = branch["devices"].getArray();
            require(members != nullptr, "Invalid preset branch devices");
            Array<te::Plugin*> prepared;
            for (const auto& index : *members) prepared.add(nextDevice(index));
            validateParallelDevices(kind, prepared);
            count += prepared.size();
        }
        require(count <= 32, "Invalid preset rack size");
    }
    require(hasRack && expected == devices.size(), "Incomplete preset rack layout");
}

class ProcessorSuspension {
public:
    explicit ProcessorSuspension(AudioProcessor& p) : processor(p), alreadySuspended(p.isSuspended()) {
        if (!alreadySuspended) processor.suspendProcessing(true);
    }
    ~ProcessorSuspension() { if (!alreadySuspended) processor.suspendProcessing(false); }
private:
    AudioProcessor& processor;
    bool alreadySuspended;
};

ValueTree captureSound(te::Plugin& plugin) {
    require(isPluginReady(plugin), "Wait until the plugin is ready before saving its sound");
    ValueTree sound("DEVICE_SOUND");
    sound.setProperty(te::IDs::enabled, plugin.isEnabled(), nullptr);
    auto* external = dynamic_cast<te::ExternalPlugin*>(&plugin);
    if (external) {
        auto* processor = external->getAudioPluginInstance();
        require(processor != nullptr, "Cannot read the plugin sound");
        const bool remote = remotePlugin::isRemote(processor);
        std::unique_ptr<ProcessorSuspension> suspension;
        if (remote) {
            refreshPluginIsolationCache(*external);
            const auto status = remotePlugin::status(*processor);
            require(status["status"].toString() != "running" || status["checkpointError"].toString().isEmpty(),
                "Could not checkpoint " + plugin.getName() + ": " + status["checkpointError"].toString());
        } else suspension = std::make_unique<ProcessorSuspension>(*processor);
        auto point = remotePlugin::pinRecoveryExport(*processor);
        MemoryBlock chunk;
        processor->getStateInformation(chunk);
        require((int64)chunk.getSize() <= maxPresetSize / 2, "Plugin sound is too large for a preset");
        if (chunk.getSize() > 0) sound.setProperty(te::IDs::state, chunk.toBase64Encoding(), nullptr);
        if (processor->getNumPrograms() > 0) sound.setProperty(te::IDs::programNum, processor->getCurrentProgram(), nullptr);
        sound.addChild(captureNativeParameters(*external), -1, nullptr);
    } else {
        ValueTree properties("BUILTIN_PROPERTIES");
        auto values = builtinStateProperties(plugin);
        for (const auto& property : values.getDynamicObject()->getProperties())
            properties.setProperty(property.name, property.value, nullptr);
        sound.addChild(properties, -1, nullptr);
        if (isModernSampler(plugin)) sound.addChild(captureSamplerAssets(plugin), -1, nullptr);
        if (isPitchTune(plugin)) storePitchTunePresetRouting(plugin, sound);
    }
    ValueTree parameters("HOST_PARAMETERS");
    auto* ownerTrack = deviceOwnerTrack(plugin);
    for (auto* parameter : plugin.getAutomatableParameters()) {
        // External parameters use the stable native IDs alongside the opaque
        // chunk. Only the host's dry/wet controls use its parameter IDs.
        if (external && parameter != external->dryGain.get() && parameter != external->wetGain.get()) continue;
        const bool modulated = ownerTrack && isModulatedByTrackModulator(*ownerTrack, plugin, parameter->paramID);
        const float norm = modulated && !parameter->hasAutomationPoints()
            ? parameter->valueRange.convertTo0to1(parameter->getCurrentExplicitValue())
            : parameter->getCurrentNormalisedValue();
        ValueTree value("PARAM");
        value.setProperty("id", parameter->paramID, nullptr);
        value.setProperty("normalized", norm, nullptr);
        parameters.addChild(value, -1, nullptr);
    }
    sound.addChild(parameters, -1, nullptr);
    return sound;
}

void validateSound(const ValueTree& sound, bool external) {
    require(sound.hasType("DEVICE_SOUND") && sound[te::IDs::enabled].isBool(), "Invalid preset sound");
    auto host = sound.getChildWithName("HOST_PARAMETERS");
    require(host.isValid() && host.getNumChildren() <= 4096, "Invalid preset parameters");
    for (const auto& param : host) {
        const auto v = param["normalized"];
        const auto value = (double)v;
        require(param.hasType("PARAM") && param["id"].isString() && (v.isDouble() || v.isInt())
            && std::isfinite(value) && value >= 0 && value <= 1, "Invalid preset parameter value");
    }
    require(external == sound.getChildWithName("AFM_NATIVE_PARAMETERS").isValid(), "Preset sound does not match its plugin");
    if (external && sound.hasProperty(te::IDs::state)) {
        // JUCE stores the decoded byte count before the first dot. Check it
        // before the plugin loader uses it to allocate the decoded buffer.
        const auto encoded = sound[te::IDs::state].toString();
        const auto separator = encoded.indexOfChar('.');
        require(separator > 0 && separator <= 9, "Invalid VST3 preset state");
        const auto prefix = encoded.substring(0, separator);
        const auto bytes = prefix.getLargeIntValue();
        require(prefix.containsOnly("0123456789") && bytes > 0 && bytes <= maxPresetSize / 2
            && encoded.length() == separator + 1 + (bytes * 8 + 5) / 6
            && encoded.containsOnly(".ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+"),
            "Invalid VST3 preset state");
    }
}

void restoreExternalSound(te::ExternalPlugin& plugin, const ValueTree& sound) {
    auto* processor = plugin.getAudioPluginInstance();
    if (!processor) return;
    ProcessorSuspension suspension(*processor);
    std::vector<std::pair<AudioProcessorParameter*, float>> automated;
    int index = 0;
    for (auto* native : processor->getParameters()) {
        // Tracktion's VST3 host IDs use the wrapped parameter ID or its index.
        auto* identified = dynamic_cast<AudioProcessorParameterWithID*>(native);
        if (auto parameter = plugin.getAutomatableParameterByID(identified ? identified->paramID : String(index));
            parameter && parameter->hasAutomationPoints())
            automated.emplace_back(native, native->getValue());
        ++index;
    }
    plugin.restorePluginStateFromValueTree(sound);
    applyNativeParameters(plugin, sound.getChildWithName("AFM_NATIVE_PARAMETERS"));
    for (const auto& [parameter, value] : automated)
        if (parameter->getValue() != value) parameter->setValueNotifyingHost(value);
}

void applySound(te::Plugin& plugin, const ValueTree& sound, bool currentInstance, const File& project) {
    auto& undo = plugin.edit.getUndoManager();
    if (auto* external = dynamic_cast<te::ExternalPlugin*>(&plugin)) {
        if (currentInstance) {
            auto previous = captureSound(plugin);
            te::Plugin::Ptr keepAlive(&plugin);
            auto apply = [keepAlive, external](const ValueTree& value) { restoreExternalSound(*external, value); };
            require(undo.perform(new CallbackAction([apply, sound] { apply(sound); }, [apply, previous] { apply(previous); })),
                "Could not apply the plugin preset");
        }
        for (auto id : {te::IDs::state, te::IDs::programNum}) {
            if (sound.hasProperty(id)) plugin.state.setProperty(id, sound[id], &undo);
            else plugin.state.removeProperty(id, &undo);
        }
        if (auto values = plugin.state.getChildWithName("AFM_NATIVE_PARAMETERS"); values.isValid()) plugin.state.removeChild(values, &undo);
        plugin.state.addChild(sound.getChildWithName("AFM_NATIVE_PARAMETERS").createCopy(), -1, &undo);
    } else {
        auto properties = sound.getChildWithName("BUILTIN_PROPERTIES");
        NamedValueSet values;
        for (int i = 0; i < properties.getNumProperties(); ++i) {
            const auto name = properties.getPropertyName(i);
            values.set(name, properties[name]);
        }
        setBuiltinStateProperties(plugin, values, &undo);
        if (isModernSampler(plugin)) restoreSamplerAssets(plugin, sound.getChildWithName("SAMPLER_ASSETS"), project);
        if (isPitchTune(plugin)) restorePitchTunePresetRouting(plugin, sound, undo);
    }
    plugin.setEnabled((bool)sound[te::IDs::enabled]);
    for (const auto& value : sound.getChildWithName("HOST_PARAMETERS")) {
        if (auto parameter = plugin.getAutomatableParameterByID(value["id"].toString()); parameter && !parameter->hasAutomationPoints())
            parameter->setNormalisedParameter((float)value["normalized"], sendNotification);
    }
}
}

String presetDeviceKey(const te::Plugin& plugin) {
    if (auto* external = dynamic_cast<const te::ExternalPlugin*>(&plugin)) return externalKey(external->desc);
    const auto type = plugin.state[te::IDs::type].toString();
    return supportedBuiltin(type) ? "builtin:" + type : String();
}

var Session::executePresets(const String& method, const var& p) {
    auto directory = root.getChildFile("Presets");
    const auto catalog = engine.getPluginManager().knownPluginList.getTypes();
    if (method == "preset.list") {
        Array<var> results;
        int unreadable = 0;
        auto files = directory.findChildFiles(File::findFiles, false, "*" + String(presetExtension));
        if (p.hasProperty("includeFactory") && boolField(p, "includeFactory")) {
            ensureBuiltinFactoryPresets(directory);
            files.addArray(directory.getChildFile("Factory").findChildFiles(File::findFiles, false, "*" + String(presetExtension)));
        }
        for (const auto& file : files) {
            try {
                FileInputStream input(file);
                auto header = readHeader(input);
                require(header["id"].toString() == file.getFileNameWithoutExtension(), "Invalid preset ID");
                results.add(describePreset(header, catalog));
            } catch (const std::exception&) { ++unreadable; }
        }
        return object({{"presets", results}, {"unreadable", unreadable}});
    }

    require(!edit->getTransport().isRecording(), "Stop recording before changing presets");
    if (method == "preset.save") {
        auto kind = stringField(p, "kind");
        require(kind == "device" || kind == "effects" || kind == "track", "Unknown preset kind");
        const auto name = presetName(p);
        const auto id = Uuid().toString();
        ValueTree payload("PRESET_SOUND");
        Array<var> devices;
        auto addDevice = [&](te::Plugin& device) {
            const auto key = presetDeviceKey(device);
            require(key.isNotEmpty() && devices.size() < maxDevices, "This device chain contains unsupported presets or too many devices");
            auto* external = dynamic_cast<te::ExternalPlugin*>(&device);
            devices.add(object({{"key", key}, {"name", device.getName()}, {"instrument", device.isSynth()},
                {"manufacturer", external ? external->desc.manufacturerName : "AI for Music"},
                {"version", external ? external->desc.version : String()}}));
            payload.addChild(captureSound(device), -1, nullptr);
        };
        auto header = object({{"schemaVersion", 1}, {"id", id}, {"kind", kind}, {"name", name},
            {"favorite", false}, {"createdAt", Time::currentTimeMillis()}});
        auto* metadata = header.getDynamicObject();
        if (kind == "device") {
            auto* instance = plugin(stringField(p, "instanceId"));
            auto* owner = deviceOwnerTrack(*instance);
            require(!owner || !isFreezing(*owner), "Wait for the track freeze before saving presets");
            addDevice(*instance);
        } else {
            const auto trackId = stringField(p, "trackId");
            auto* owner = trackId == "master" ? nullptr : track(trackId);
            require(!owner || (!isFrozenTrack(*owner) && !isFreezing(*owner)), "Unfreeze the track before saving presets");
            auto& list = owner ? owner->pluginList : edit->getMasterPluginList();
            if (kind == "track") {
                require(owner && !isMixerTrack(*owner), "Choose an audio or instrument track for a track preset");
                metadata->setProperty("trackKind", isInstrumentTrack(*owner) ? "instrument" : "audio");
                metadata->setProperty("color", "#" + owner->getColour().toDisplayString(false).toLowerCase());
                metadata->setProperty("gainDb", jlimit(-100.0f, 12.0f, staticGain(owner->getVolumePlugin())));
                metadata->setProperty("pan", staticPan(owner->getVolumePlugin()));
                // The rest of the channel strip. Sends are matched to return tracks by name when the preset is loaded.
                if (auto* volume = owner->getVolumePlugin(); volume && volume->polarity.get()) metadata->setProperty("polarityInverted", true);
                if (const auto delay = trackDelayMs(*owner); std::abs(delay) >= 0.005) metadata->setProperty("delayMs", delay);
                Array<var> sends;
                for (const auto& send : sendSnapshot(*owner))
                    if (auto* destination = track(send["returnId"].toString()))
                        sends.add(object({{"returnName", destination->getName()}, {"db", send["db"]},
                            {"preFader", send["preFader"]}, {"enabled", send["enabled"]}}));
                if (!sends.isEmpty()) metadata->setProperty("sends", sends);
            }
            Array<var> layout;
            bool hasRack = false;
            bool hasZones = false;
            for (auto* slot : userPlugins(list)) {
                if (kind == "effects" && isInstrumentSlot(*slot)) continue;
                if (auto* rack = parallelRack(*slot)) {
                    hasRack = true;
                    const auto* selector = rackSelector(*rack);
                    hasZones |= selector != nullptr;
                    Array<var> branches;
                    for (const auto& branch : parallelBranches(*rack)) {
                        Array<var> indices;
                        for (auto* device : branch.devices) {
                            indices.add(devices.size());
                            addDevice(*device);
                        }
                        auto entry = object({{"name", branch.name()}, {"gainDb", jlimit(-100.0f, 6.0f, staticGain(branch.mix))},
                            {"pan", staticPan(branch.mix)}, {"muted", branch.muted()}, {"solo", branch.solo()}, {"devices", indices}});
                        if (selector) entry.getDynamicObject()->setProperty("zone", describeRackZones(storedRackZones(branch.filter)));
                        branches.add(entry);
                    }
                    auto entry = object({{"kind", parallelRackKind(*rack)}, {"name", rack->getName()},
                        {"enabled", rack->isEnabled()}, {"branches", branches}});
                    if (selector) entry.getDynamicObject()->setProperty("selector", roundToInt((float)selector->value * 127.0f));
                    layout.add(entry);
                } else if (auto* device = displayedPlugin(*slot)) {
                    layout.add(object({{"deviceIndex", devices.size()}}));
                    addDevice(*device);
                }
            }
            if (hasRack) {
                require(layout.size() <= maxDevices, "This device chain is too large for a preset");
                metadata->setProperty("schemaVersion", hasZones ? 3 : 2);
                metadata->setProperty("rackLayout", layout);
            }
            if (kind == "track" && !trackMacros(*owner).isEmpty()) payload.addChild(saveMacroBank(*owner), -1, nullptr);
            if (kind == "track" && !trackModulators(*owner).isEmpty()) payload.addChild(saveModulatorBank(*owner), -1, nullptr);
            if (kind == "track" && hasChordPadsPreset(*owner)) payload.addChild(saveChordPadsPreset(*owner), -1, nullptr);
            require(kind != "effects" || !devices.isEmpty() || hasRack, "Add an effect before saving an effects chain");
        }
        metadata->setProperty("devices", devices);
        writePreset(directory.getChildFile(id + presetExtension), header, payload);
        ++presetLibraryRevision;
        return describePreset(header, catalog);
    }

    const auto id = stringField(p, "presetId");
    require(validId(id), "Invalid preset ID");
    auto file = directory.getChildFile(id + presetExtension);
    if (!file.existsAsFile() && id.startsWith("afbfac700000400080000000")) {
        ensureBuiltinFactoryPresets(directory);
        file = directory.getChildFile("Factory").getChildFile(id + presetExtension);
    }
    require(file.existsAsFile(), "Preset not found");
    if (method == "preset.update") {
        require(p.hasProperty("name") || p.hasProperty("favorite"), "Choose a new preset name or favorite state");
        auto input = std::make_unique<FileInputStream>(file);
        auto header = readHeader(*input);
        require(header["id"].toString() == id, "Invalid preset ID");
        if (p.hasProperty("name")) header.getDynamicObject()->setProperty("name", presetName(p));
        if (p.hasProperty("favorite")) header.getDynamicObject()->setProperty("favorite", boolField(p, "favorite"));
        writePreset(file, header, {}, std::move(input));
        ++presetLibraryRevision;
        return describePreset(header, catalog);
    }

    require(method == "preset.apply", "Unknown preset method");
    FileInputStream input(file);
    auto header = describePreset(readHeader(input), catalog);
    require(header["id"].toString() == id, "Invalid preset ID");
    auto payload = ValueTree::readFromStream(input);
    auto& devices = *header["devices"].getArray();
    const auto* layout = header["rackLayout"].getArray();
    const auto kind = header["kind"].toString();
    auto bank = kind == "track" ? payload.getChildWithName("AFM_MACRO_BANK") : ValueTree();
    auto modBank = kind == "track" ? payload.getChildWithName("AFM_MODULATOR_BANK") : ValueTree();
    auto chordPadsBank = kind == "track" ? payload.getChildWithName("AFM_CHORD_PADS_PRESET") : ValueTree();
    const int expectedChildren = devices.size() + int(bank.isValid()) + int(modBank.isValid()) + int(chordPadsBank.isValid());
    require(payload.hasType("PRESET_SOUND") && input.isExhausted()
        && payload.getNumChildren() == expectedChildren, "Invalid preset sound");
    const bool newTrack = p.hasProperty("newTrack") && boolField(p, "newTrack");
    const bool currentInstance = p.hasProperty("instanceId");
    const bool replaceEffects = p.hasProperty("replaceEffects") && boolField(p, "replaceEffects");
    require((int)newTrack + (int)currentInstance + (int)p.hasProperty("trackId") == 1, "Choose one preset destination");
    require(!replaceEffects || (kind == "effects" && !newTrack && !currentInstance), "Replace effects on an existing track only");

    var versions = header["versionDifferences"];
    Array<var> warnings;
    auto result = [&](const String& trackId, const Array<var>& instanceIds) {
        return object({{"presetId", id}, {"trackId", trackId}, {"instanceIds", instanceIds},
            {"versionDifferences", versions}, {"warnings", warnings}});
    };
    if (currentInstance) {
        require(kind == "device", "Only a device preset can change an existing plugin");
        te::Plugin::Ptr instance = plugin(stringField(p, "instanceId"));
        require(presetDeviceKey(*instance) == devices[0]["key"].toString(), "Preset belongs to a different plugin");
        require(isPluginReady(*instance), "Wait until the plugin is ready before applying its preset");
        auto* owner = deviceOwnerTrack(*instance);
        require(!owner || (!isFrozenTrack(*owner) && !isFreezing(*owner)), "Unfreeze the track before applying presets");
        const auto sound = payload.getChild(0);
        auto* external = dynamic_cast<te::ExternalPlugin*>(instance.get());
        validateSound(sound, external != nullptr);
        Array<var> differences;
        if (external && external->desc.version != devices[0]["version"].toString())
            differences.add(object({{"name", instance->getName()}, {"savedVersion", devices[0]["version"]},
                {"installedVersion", external->desc.version}}));
        versions = var(differences);
        beginParameterEdit(*edit);
        applySound(*instance, sound, true, projectFolder);
        refreshMappedParameters(*instance);
        return result(owner ? owner->itemID.toString() : "master", {instance->itemID.toString()});
    }

    const auto* missing = header["missingDevices"].getArray();
    if (!missing->isEmpty()) {
        StringArray names;
        for (const auto& device : *missing) names.add(device.toString());
        throw std::runtime_error(("Missing preset plugins; scan first: " + names.joinIntoString(", ")).toStdString());
    }
    const bool instrumentDevice = kind == "device" && (bool)devices[0]["instrument"];
    const auto trackKind = kind == "track" ? stringField(header, "trackKind") : instrumentDevice ? String("instrument") : String("audio");
    String trackId = newTrack ? String() : stringField(p, "trackId");
    auto* owner = newTrack || trackId == "master" ? nullptr : track(trackId);
    require(!owner || (!isFrozenTrack(*owner) && !isFreezing(*owner)), "Unfreeze the track before applying presets");
    require(!layout || ((owner || newTrack) && !edit->getTransport().isPlaying()), "Choose a track and stop playback before applying a rack preset");
    if (kind == "track" && !newTrack)
        require(owner && !isMixerTrack(*owner) && isInstrumentTrack(*owner) == (trackKind == "instrument"),
            "Choose a track of the same type as the preset");
    require(!bank.isValid() || !owner || trackMacros(*owner).isEmpty(), "Load this preset on a track without macros");
    require(!modBank.isValid() || !owner || trackModulators(*owner).isEmpty(), "Load this preset on a track without modulators");
    auto* list = newTrack ? nullptr : owner ? &owner->pluginList : &edit->getMasterPluginList();
    Array<te::Plugin*> replaced;
    if (list) {
        bool hasInstrument = false;
        for (auto* slot : userPlugins(*list)) {
            const bool synth = isInstrumentSlot(*slot);
            hasInstrument |= synth;
            if (kind == "track" || (replaceEffects && !synth)) {
                require(!managedInstrumentRack(*slot), "Load this track preset on a new track to keep the current instrument outputs");
                require(!parallelRack(*slot) || !edit->getTransport().isPlaying(), "Stop playback before changing parallel routing");
                replaced.add(slot);
            }
        }
        if (instrumentDevice) require(owner && !isMixerTrack(*owner) && isInstrumentTrack(*owner) && !hasInstrument,
            "Choose an empty instrument track or load this preset on a new track");
        const auto limits = engine.getEngineBehaviour().getEditLimits();
        const int slots = layout ? layout->size() : devices.size();
        int cueSendCount = 0;
        for (auto* p : *list) if (p->state[te::IDs::type].toString() == cueSendPluginType) ++cueSendCount;
        require(list->size() - cueSendCount - replaced.size() + slots <= (owner ? limits.maxPluginsOnTrack : limits.maxNumMasterPlugins),
            "The channel's plugin and send slots are full");
    }

    // Verify the payload and instantiate every required device before replacing a chain.
    for (int i = 0; i < devices.size(); ++i)
        validateSound(payload.getChild(i), (devices.getReference(i)["key"].toString().startsWith("vst3:") || devices.getReference(i)["key"].toString().startsWith("vst2:")));
    te::Plugin::Array prepared;
    beginParameterEdit(*edit);
    for (int i = 0; i < devices.size(); ++i) {
        const auto& device = devices.getReference(i);
        const auto key = device["key"].toString();
        const auto sound = payload.getChild(i);
        const bool external = key.startsWith("vst3:") || key.startsWith("vst2:");
        te::Plugin::Ptr instance;
        if (external) {
            const auto* description = findPresetPlugin(catalog, device);
            require(description != nullptr, "Preset plugin unavailable");
            instance = edit->getPluginCache().createNewPlugin(te::ExternalPlugin::create(engine, *description));
        } else instance = edit->getPluginCache().createNewPlugin(key.fromFirstOccurrenceOf(":", false, false), {});
        require(instance && isPluginReady(*instance), "Could not load preset plugin: " + device["name"].toString());
        require(instance->isSynth() == (bool)device["instrument"] && (!instance->isSynth() || trackKind == "instrument"),
            "Preset plugin type is incompatible with this track");
        seedParameterState(*instance);
        applySound(*instance, sound, false, projectFolder);
        prepared.add(instance);
    }
    validateMacroBank(bank, prepared);
    int presetMacroCount = owner ? trackMacros(*owner).size() : 0;
    if (bank.isValid()) {
        presetMacroCount = 0;
        for (const auto& r : bank) if (r.hasType("AFM_MACRO_PRESET")) ++presetMacroCount;
    }
    validateModulatorBank(modBank, prepared, presetMacroCount);
    validateChordPadsPreset(chordPadsBank);
    if (layout) validateRackLayout(*layout, prepared, trackKind, (int)header["schemaVersion"]);
    if (newTrack) {
        auto args = object({{"name", header["name"]}, {"kind", trackKind}, {"instrument", false}});
        if (kind == "track") args.getDynamicObject()->setProperty("color", header["color"]);
        trackId = execute("track.add", args)["trackId"].toString();
        owner = track(trackId);
        list = &owner->pluginList;
    }
    te::Plugin::Array priorDevices;
    for (auto* slot : replaced) priorDevices.add(slot);
    if (!priorDevices.isEmpty())
        edit->getUndoManager().perform(new CallbackAction([priorDevices] {}, [] {}));
    for (auto* slot : priorDevices) {
        if (auto* rack = parallelRack(*slot)) removeParallelRack(*rack);
        else {
            slot->hideWindowForShutdown();
            slot->deleteFromParent();
        }
    }
    int index = instrumentDevice ? 0 : userPlugins(*list).size();
    Array<var> instances;
    auto insert = [&](te::Plugin& instance) {
        require(list->insertPlugin(instance.state, pluginInsertIndex(*list, index++)) != nullptr, "Could not insert preset device");
    };
    if (!layout) {
        for (auto* instance : prepared) insert(*instance);
    } else for (const auto& row : *layout) {
        if (row.hasProperty("deviceIndex")) insert(*prepared[(int)row["deviceIndex"]]);
        else {
            auto& rack = insertParallelRack(*list, pluginInsertIndex(*list, index++), row["kind"].toString(), row["name"].toString());
            if (auto* selector = rackSelector(rack); selector && row.hasProperty("selector")) {
                selector->value = (float)(int)row["selector"] / 127.0f;
                selector->updateFromAttachedValue();
            }
            for (const auto& entry : *row["branches"].getArray()) {
                const auto branch = addParallelBranch(rack, entry["name"].toString(), (float)entry["gainDb"], (float)entry["pan"],
                    (bool)entry["muted"], (bool)entry["solo"]);
                Array<te::Plugin*> members;
                for (const auto& member : *entry["devices"].getArray()) members.add(prepared[(int)member].get());
                setParallelDevices(rack, branch, members);
                if (branch.filter && entry.hasProperty("zone")) setRackZones(*branch.filter, parseRackZones(entry["zone"]));
            }
            rebuildParallelRack(rack);
            rack.setEnabled((bool)row["enabled"]);
        }
    }
    bool hasExternal = false;
    for (auto* instance : prepared) {
        hasExternal |= dynamic_cast<te::ExternalPlugin*>(instance) != nullptr;
        instances.add(instance->itemID.toString());
    }
    if (hasExternal) {
        // Prepare the graph before applying VST3 state. Some devices change
        // their internal sound when they are prepared for the first time.
        auto applyChain = [project = edit.get(), prepared, payload] {
            project->dispatchPendingUpdatesSynchronously();
            project->getTransport().ensureContextAllocated();
            for (int i = 0; i < prepared.size(); ++i)
                if (auto* external = dynamic_cast<te::ExternalPlugin*>(prepared[i].get()))
                    restoreExternalSound(*external, payload.getChild(i));
        };
        require(edit->getUndoManager().perform(new CallbackAction(applyChain, [] {})), "Could not restore the preset devices");
    }
    if (kind == "track") {
        if (auto* volume = owner->getVolumePlugin()) {
            if (!volume->volParam->hasAutomationPoints()) execute("track.gain", object({{"trackId", trackId}, {"db", header["gainDb"]}}));
            if (!volume->panParam->hasAutomationPoints()) execute("track.pan", object({{"trackId", trackId}, {"pan", header["pan"]}}));
            if (header.hasProperty("polarityInverted") || volume->polarity.get())
                execute("track.polarity", object({{"trackId", trackId}, {"inverted", (bool)header["polarityInverted"]}}));
        }
        if (header.hasProperty("delayMs") || std::abs(trackDelayMs(*owner)) >= 0.005)
            execute("track.delay", object({{"trackId", trackId}, {"ms", jlimit(-maxTrackDelayMs, maxTrackDelayMs, (double)header["delayMs"])}}));
        if (const auto* sends = header["sends"].getArray()) for (const auto& send : *sends) {
            const auto name = send["returnName"].toString();
            te::AudioTrack* destination = nullptr;
            for (auto* candidate : te::getAudioTracks(*edit))
                if (isReturnTrack(*candidate) && candidate != owner && candidate->getName().equalsIgnoreCase(name)) { destination = candidate; break; }
            if (!destination) {
                warnings.add(String::fromUTF8("当前工程没有名为“") + name + String::fromUTF8("”的返回轨，这条发送没有载入"));
                continue;
            }
            execute("routing.send_set", object({{"trackId", trackId}, {"returnId", destination->itemID.toString()},
                {"db", jlimit(-100.0, 6.0, (double)send["db"])}, {"preFader", (bool)send["preFader"]}, {"enabled", (bool)send["enabled"]}}));
        }
        loadMacroBank(*owner, bank, prepared);
        loadModulatorBank(*owner, modBank, prepared, warnings);
        loadChordPadsPreset(*owner, chordPadsBank);
    }
    return result(trackId, instances);
}
}
