#include "AraEdits.h"
#include "Commands.h"
#include "Warp.h"
#include "PluginIsolation.h"
#include "PluginManagement.h"
#include <memory>
#include <utility>

namespace afm {
using namespace juce;
namespace {
const Identifier processorState("AFM_ARA_PROCESSOR");
const Identifier previousMode("AFM_ARA_PREVIOUS_MODE");
const std::vector<Identifier> araProperties {
    te::IDs::elastiqueMode, te::IDs::araPluginDescription, te::IDs::araArchive,
    te::IDs::araArchiveSourceID, te::IDs::araArchiveModID, te::IDs::araDocumentArchiveID,
    te::IDs::araSourceID, te::IDs::araModID, previousMode
};

ValueTree capture(te::AudioClipBase& clip) {
    clip.captureARAStateToValueTree();
    ValueTree result("AFM_ARA_HISTORY");
    for (const auto& key : araProperties)
        if (clip.state.hasProperty(key)) result.setProperty(key, clip.state[key], nullptr);
    if (auto processor = clip.state.getChildWithName(processorState); processor.isValid())
        result.addChild(processor.createCopy(), -1, nullptr);
    return result;
}

bool restore(te::AudioClipBase& clip, const ValueTree& saved) {
    clip.tearDownARA();
    clip.state.setProperty(te::IDs::elastiqueMode, (int)te::TimeStretcher::defaultMode, nullptr);
    for (const auto& key : araProperties)
        if (key != te::IDs::elastiqueMode) clip.state.removeProperty(key, nullptr);
    if (auto old = clip.state.getChildWithName(processorState); old.isValid())
        clip.state.removeChild(old, nullptr);
    for (const auto& key : araProperties)
        if (key != te::IDs::elastiqueMode && saved.hasProperty(key))
            clip.state.setProperty(key, saved[key], nullptr);
    if (auto processor = saved.getChildWithName(processorState); processor.isValid())
        clip.state.addChild(processor.createCopy(), -1, nullptr);
    if (saved.hasProperty(te::IDs::elastiqueMode))
        clip.state.setProperty(te::IDs::elastiqueMode, saved[te::IDs::elastiqueMode], nullptr);
    else clip.state.removeProperty(te::IDs::elastiqueMode, nullptr);
    return !clip.isUsingARA() || clip.setupARA(true);
}

void retainGesture(te::AudioClipBase& clip, ValueTree before) {
    auto previous = std::make_shared<ValueTree>(std::move(before));
    auto next = std::make_shared<ValueTree>(capture(clip));
    juce::ReferenceCountedObjectPtr<te::AudioClipBase> keepAlive(&clip);
    auto first = std::make_shared<bool>(true);
    clip.edit.getUndoManager().perform(new CallbackAction(
        [keepAlive, previous, next, first] {
            if (std::exchange(*first, false)) return;
            *previous = capture(*keepAlive);
            restore(*keepAlive, *next);
        },
        [keepAlive, previous, next] {
            *next = capture(*keepAlive);
            restore(*keepAlive, *previous);
        }));
}

var describe(te::AudioClipBase& clip) {
    auto result = araClipSummary(clip);
    auto* fields = result.getDynamicObject();
    fields->setProperty("clipId", clip.itemID.toString());
    fields->setProperty("sourcePath", clip.getAudioFile().getFile().getFullPathName());
    fields->setProperty("hostStartSeconds", clip.getPosition().getStart().inSeconds());
    fields->setProperty("hostDurationSeconds", clip.getPosition().getLength().inSeconds());
    fields->setProperty("sourceOffsetSeconds", clip.getPosition().offset.inSeconds());
    if (auto proxy = clip.getARAProxy(); clip.isUsingARA() && proxy && proxy->isValid()) {
        fields->setProperty("diagnostics", proxy->getHostDiagnostics());
        fields->setProperty("sourceId", proxy->getAudioSourcePersistentID());
        fields->setProperty("modificationId", proxy->getAudioModificationPersistentID());
        fields->setProperty("documentArchiveId", proxy->getDocumentArchiveID());
        if (auto* plugin = proxy->getPlugin()) {
            fields->setProperty("instanceId", plugin->itemID.toString());
            fields->setProperty("isolation", pluginIsolationStatus(*plugin));
            fields->setProperty("hasEditor", plugin->getAudioPluginInstance() && plugin->getAudioPluginInstance()->hasEditor());
        }
    }
    return result;
}
}

var araClipSummary(te::AudioClipBase& clip) {
    const auto description = clip.araPluginDescription.get();
    auto proxy = clip.getARAProxy();
    const bool ready = clip.isUsingARA() && proxy && proxy->isValid();
    return object({{"enabled", clip.isUsingARA()}, {"ready", ready},
        {"pluginId", description.name.isEmpty() ? String() : description.createIdentifierString()},
        {"name", description.name}, {"version", description.version},
        {"warning", String::fromUTF8("ARA 插件在主进程中运行")},
        {"error", clip.isUsingARA() && !ready ? String::fromUTF8("ARA 插件未能绑定，请检查插件可用性、授权和 ARA 模式。") : String()}});
}

te::AudioClipBase* araClipForPlugin(te::Edit& edit, const String& instanceId) {
    for (auto* track : te::getAudioTracks(edit)) for (auto* item : track->getClips()) {
        if (auto* audio = dynamic_cast<te::AudioClipBase*>(item); audio && audio->isUsingARA())
            if (auto proxy = audio->getARAProxy(); proxy && proxy->isValid())
                if (auto* plugin = proxy->getPlugin(); plugin && plugin->itemID.toString() == instanceId)
                    return audio;
    }
    return nullptr;
}

void refreshAraClips(te::Edit& edit) {
    for (auto* track : te::getAudioTracks(edit)) for (auto* item : track->getClips()) {
        if (auto* audio = dynamic_cast<te::AudioClipBase*>(item); audio && audio->isUsingARA()) {
            if (auto proxy = audio->getARAProxy(); !proxy || !proxy->isValid()) audio->setupARA(true);
        }
    }
}

var araCommand(Session& session, const String& method, const var& params) {
    if (method == "ara.plugins") {
        Array<var> plugins;
        for (const auto& description : browseablePlugins(session.engine))
            if (description.pluginFormatName == "VST3" && description.hasARAExtension
                && description.araHighestApiGeneration >= ARA::kARAAPIGeneration_2_0_Final)
                plugins.add(object({{"id", description.createIdentifierString()}, {"name", description.name},
                    {"version", description.version}, {"manufacturer", description.manufacturerName}}));
        return object({{"sdkVersion", "2.3.0"}, {"inProcess", true}, {"plugins", plugins}});
    }
    require(StringArray{"ara.get", "ara.enable", "ara.disable", "ara.editor"}.contains(method), "Unknown ARA command");
    auto* wave = dynamic_cast<te::WaveAudioClip*>(session.clip(stringField(params, "clipId")));
    require(wave != nullptr, "ARA needs an audio clip");
    if (method == "ara.get") return describe(*wave);
    if (method == "ara.editor") {
        const bool visible = boolField(params, "visible");
        auto proxy = wave->getARAProxy();
        require(wave->isUsingARA() && proxy && proxy->isValid(), "Enable an available ARA plugin first");
        if (visible) proxy->showPluginWindow();
        else proxy->hidePluginWindow();
        return true;
    }
    require(!session.edit->getTransport().isRecording(), "Stop recording before changing ARA");
    requireEditableClips(*static_cast<te::AudioTrack*>(wave->getTrack()));
    if (method == "ara.disable") {
        if (!wave->isUsingARA()) return describe(*wave);
        auto before = capture(*wave);
        wave->tearDownARA();
        const int mode = wave->state.hasProperty(previousMode) ? (int)wave->state[previousMode] : (int)te::TimeStretcher::defaultMode;
        wave->state.setProperty(te::IDs::elastiqueMode, mode, nullptr);
        retainGesture(*wave, before);
        return describe(*wave);
    }

    const auto pluginId = stringField(params, "pluginId");
    PluginDescription description;
    for (const auto& candidate : session.engine.getPluginManager().knownPluginList.getTypes())
        if (candidate.createIdentifierString() == pluginId) description = candidate;
    if (isPluginBlocked(session.engine, pluginId) || isPluginBlocked(session.engine, description)) throw PluginBlocked{};
    require(description.hasARAExtension && description.pluginFormatName == "VST3"
        && description.araHighestApiGeneration >= ARA::kARAAPIGeneration_2_0_Final, "Select a scanned ARA2-capable VST3 plugin");
    if (wave->isUsingARA() && wave->araPluginDescription.get().createIdentifierString() == pluginId) {
        require(wave->setupARA(true), "ARA plugin could not bind. Check its availability, authorization and ARA mode.");
        return describe(*wave);
    }
    require(!takeStack(*wave).isValid() && !wave->hasAnyTakes(), "Bounce the take comp before enabling ARA");
    require(!wave->getIsReversed() && !wave->effectsEnabled() && !wave->getAutoPitch() && !wave->getAutoTempo()
        && !wave->getWarpTime() && !warpState(*wave).isValid() && std::abs(wave->getSpeedRatio() - 1) < 1e-7
        && wave->getPitchChange() == 0 && wave->getTransposeSemiTones(false) == 0,
        "Bounce existing clip time/pitch processing before enabling ARA");
    require(wave->state["AFM_PITCH_CACHE"].toString().isEmpty()
        && wave->state["AFM_PITCH_VERSION"] == wave->state["AFM_PITCH_CACHE_VERSION"],
        "Finish and bounce cached vocal pitch edits before enabling ARA");
    const auto source = wave->getAudioFile();
    require(source.getFile().existsAsFile() && source.getSampleRate() > 0 && source.getLengthInSamples() > 0,
        "ARA source audio is unavailable");

    auto before = capture(*wave);
    auto after = before.createCopy();
    if (!wave->isUsingARA()) after.setProperty(previousMode, (int)wave->getTimeStretchMode(), nullptr);
    const bool samePlugin = wave->araPluginDescription.get().createIdentifierString() == pluginId;
    if (!samePlugin) {
        for (const auto& key : araProperties)
            if (key != previousMode && key != te::IDs::elastiqueMode) after.removeProperty(key, nullptr);
        if (auto old = after.getChildWithName(processorState); old.isValid()) after.removeChild(old, nullptr);
    }
    after.setProperty(te::IDs::araPluginDescription, VariantConverter<PluginDescription>::toVar(description), nullptr);
    after.setProperty(te::IDs::elastiqueMode, (int)te::TimeStretcher::ara, nullptr);
    bool bound = false;
    try { bound = restore(*wave, after); }
    catch (...) { restore(*wave, before); throw; }
    if (!bound) restore(*wave, before);
    require(bound, "ARA plugin could not bind. Check its availability, authorization and ARA mode.");
    retainGesture(*wave, before);
    return describe(*wave);
}
}
