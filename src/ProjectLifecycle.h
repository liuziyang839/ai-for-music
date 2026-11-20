// Session project operations compiled with Commands.cpp.
#pragma once
#include "RecordingInput.h"
#include "ProjectCopies.h"
#include "ProjectRecovery.h"
#include "CueMix.h"
#include "MidiTools.h"
#include "DrumRack.h"
#include "SyntheticDrums.h"
#include "BuiltinDynamics.h"

namespace afm {
using namespace juce;
using namespace projectHub;

namespace {
struct BuiltinTemplate { const char* id; const char* name; const char* category; };
constexpr BuiltinTemplate builtinTemplates[] = {
    {"blank", "Blank", "General"}, {"arrangement", "Arrangement", "Composition"}, {"beat", "Beat", "Composition"},
    {"vocals", "Vocal Recording", "Recording"}, {"mix", "Mixing and Mastering", "Mixing"}
};

juce::File templateRoot(const Session& session) { return session.root.getChildFile(".runtime/ProjectTemplates"); }

const BuiltinTemplate* findBuiltinTemplate(const String& id) {
    for (const auto& entry : builtinTemplates) if (id == entry.id) return &entry;
    return nullptr;
}

File templateFolder(const Session& session, const String& id) {
    require(id.length() == 32 && id.containsOnly("0123456789abcdef"), "Unknown project template");
    return templateRoot(session).getChildFile(id);
}

te::Plugin::Ptr insertTemplatePlugin(te::Edit& edit, te::PluginList& plugins, const String& type) {
    auto plugin = edit.getPluginCache().createNewPlugin(type, {});
    require(plugin != nullptr, "Cannot create template device: " + type);
    plugins.insertPlugin(plugin, 0, nullptr);
    seedParameterState(*plugin);
    return plugin;
}

ValueTree builtinTemplateState(Session& session, const String& id, const File& file) {
    auto edit = te::createEmptyEdit(session.engine, file);
    for (auto* track : te::getAudioTracks(*edit)) edit->deleteTrack(track);
    const auto add = [&](const String& name, const String& kind, const String& device = {}) {
        const auto tracks = te::getAudioTracks(*edit).size();
        edit->ensureNumberOfAudioTracks(tracks + 1);
        auto* track = te::getAudioTracks(*edit).getLast();
        track->setName(name);
        track->state.setProperty("AFM_KIND", kind, nullptr);
        if (kind == "instrument") track->state.setProperty("AFM_INPUT", allMidiInputId, nullptr);
        track->getVolumePlugin()->setVolumeDb(kind == "group" ? 0.0f : -12.0f);
        if (device.isNotEmpty()) {
            auto plugin = insertTemplatePlugin(*edit, track->pluginList, device);
            if (device == drumMachineType) {
                const auto staging = file.getSiblingFile(".kit-preview");
                const ScopeGuard cleanup([&] { staging.deleteRecursively(false); });
                const int style = id == "beat" ? 808 : 909;
                restoreSamplerAssets(*plugin, syntheticKitPresetAssets(staging, style), file.getParentDirectory());
                plugin->state.setProperty("AFM_FACTORY_KIT", style, nullptr);
            } else if (device == te::FourOscPlugin::xmlTypeName && (name == "Bass" || name == "808")) {
                for (const auto* choice : {"semi1", "semi2", "semi3", "semi4"})
                    if (auto parameter = plugin->getAutomatableParameterByID(choice))
                        parameter->setParameter(-12.0f, sendNotification);
            }
        }
        return track;
    };
    if (id == "arrangement") {
        add("Piano", "instrument", te::FourOscPlugin::xmlTypeName);
        add("Bass", "instrument", te::FourOscPlugin::xmlTypeName);
        add("Drums", "instrument", drumMachineType);
        add("Chords", "instrument", te::FourOscPlugin::xmlTypeName);
    } else if (id == "beat") {
        add("Drum Machine", "instrument", drumMachineType);
        add("808", "instrument", te::FourOscPlugin::xmlTypeName);
        add("Sampler", "instrument", samplerType);
    } else if (id == "vocals") {
        add("Lead Vocal", "audio");
        add("Backing Vocal", "audio");
        auto click = edit->state.getOrCreateChildWithName(te::IDs::CLICKTRACK, nullptr);
        click.setProperty(te::IDs::active, true, nullptr);
        click.setProperty(te::IDs::emphasiseBars, true, nullptr);
    } else if (id == "mix") {
        add("Instruments Bus", "group");
        add("Vocals Bus", "group");
        insertTemplatePlugin(*edit, edit->getMasterPluginList(), builtin::typeName(builtin::DynamicsKind::limiter));
        insertTemplatePlugin(*edit, edit->getMasterPluginList(), te::EqualiserPlugin::xmlTypeName);
    }
    if (id == "vocals") initializeProjectTemplateCue(*edit);
    edit->flushState();
    return edit->state.createCopy();
}

void stripTemplateMedia(ValueTree state, const File& folder, te::Edit* edit) {
    for (auto& reference : mediaReferences(state, folder, edit)) reference.state.removeProperty(reference.property, nullptr);
    const auto strip = [&](const auto& visit, ValueTree node) -> void {
        for (int i = node.getNumChildren(); --i >= 0;) {
            auto child = node.getChild(i);
            if (child.hasType(te::IDs::AUDIOCLIP) || child.hasType("AFM_TAKE") || child.hasType(te::IDs::TAKE))
                node.removeChild(i, nullptr);
            else visit(visit, child);
        }
    };
    strip(strip, state);
}
}

void Session::newProject(const var& p) {
    const auto option = p.hasProperty("template") ? stringField(p, "template") : String("blank");
    const auto parent = p.hasProperty("location") ? absolutePath(p, "location") : root.getChildFile("Projects");
    const auto folder = creationFolder(parent, p);
    const auto bpm = p.hasProperty("bpm") ? numberField(p, "bpm", te::TempoSetting::minBPM, te::TempoSetting::maxBPM) : 120.0;
    const auto meter = p["timeSig"];
    const auto numerator = meter.isVoid() ? 4 : integerField(meter, "numerator", 1, 32);
    const auto denominator = meter.isVoid() ? 4 : integerField(meter, "denominator", 1, 16);
    require((denominator & (denominator - 1)) == 0, "denominator must be 1, 2, 4, 8 or 16");
    const auto rate = p.hasProperty("sampleRate") ? integerField(p, "sampleRate", 44100, 96000) : 48000;
    require(rate == 44100 || rate == 48000 || rate == 96000, "Unsupported project sample rate");
    require(!folder.exists() && folder != projectFolder && !folder.isAChildOf(projectFolder), "Destination already exists or is inside the current project");
    auto key = p["key"];
    if (!key.isVoid()) {
        integerField(key, "root", 0, 11);
        const auto mode = stringField(key, "mode");
        require(isProjectScaleMode(mode), "Unknown MIDI scale");
    }
    const auto builtin = findBuiltinTemplate(option);
    const auto source = builtin ? File() : templateFolder(*this, option);
    require(builtin || source.getChildFile("template.json").existsAsFile(), "Unknown project template");
    resolveUnsaved(p);
    Stage stage(folder);
    auto state = builtin ? builtinTemplateState(*this, option, stage.folder.getChildFile("session.tracktionedit"))
        : readEdit(source.getChildFile("session.tracktionedit"));
    if (!builtin) copyMedia(source, stage.folder, state, false, true);
    auto tempoMap = state.getOrCreateChildWithName(te::IDs::TEMPOSEQUENCE, nullptr);
    auto tempo = tempoMap.getOrCreateChildWithName(te::IDs::TEMPO, nullptr);
    if (p.hasProperty("bpm") || builtin) tempo.setProperty(te::IDs::bpm, bpm, nullptr);
    auto signature = tempoMap.getOrCreateChildWithName(te::IDs::TIMESIG, nullptr);
    if (!meter.isVoid() || builtin) {
        signature.setProperty(te::IDs::numerator, numerator, nullptr);
        signature.setProperty(te::IDs::denominator, denominator, nullptr);
    }
    if (p.hasProperty("sampleRate") || builtin) state.setProperty("AFM_PROJECT_SAMPLE_RATE", rate, nullptr);
    if (!key.isVoid()) {
        auto scale = state.getOrCreateChildWithName("AFM_MIDI_EDITOR", nullptr);
        scale.setProperty("root", key["root"], nullptr);
        scale.setProperty("mode", key["mode"], nullptr);
    }
    writeProject(stage.folder, Uuid().toString(), state);
    stage.publish();
    try { openProject(folder.getChildFile("project.aimusic"), object({{"unsaved", "discard"}})); }
    catch (...) { folder.deleteRecursively(false); throw; }
}

void Session::saveAs(File folder, bool collectExternal) {
    require(!recovery || !recovery->pending, "Choose a recovery version before saving a copy");
    require(!edit->getTransport().isRecording(), "Stop recording before copying the project");
    require(std::none_of(jobs.begin(), jobs.end(), [](const auto& job) { return !job->collected; }),
        "Wait for background jobs before copying the project");
    if (folder == File()) folder = creationFolder(root.getChildFile("Projects"), {});
    require(folder != projectFolder && !folder.isAChildOf(projectFolder) && !projectFolder.isAChildOf(folder),
        "Choose a different project folder outside the current project");
    const auto progress = [&](const char* phase) {
        if (onActivity) onActivity(object({{"method", "project.save_as"}, {"phase", phase}, {"path", folder.getFullPathName()}}));
    };
    Stage stage(folder);
    try {
        progress("copying");
        captureNativeParameterState(true);
        edit->flushState();
        auto state = edit->state.createCopy();
        copyProjectFiles(projectFolder, stage.folder);
        copyMedia(projectFolder, stage.folder, state, collectExternal, true, edit.get());
        progress("validating");
        writeProject(stage.folder, Uuid().toString(), state);
        if (JUCEApplicationBase::getCommandLineParameterArray().contains("--test-inputs"))
            require(!stage.target.getSiblingFile(".afm-test-save-as-failure").existsAsFile(), "Injected project write failure");
        stage.publish();
        try { openProject(folder.getChildFile("project.aimusic"), object({{"unsaved", "discard"}})); }
        catch (...) { folder.deleteRecursively(false); throw; }
        progress("complete");
    } catch (...) { progress("failed"); throw; }
}

var Session::executeProject(const String& method, const var& p) {
    if (method == "project.save") { save(); return object({{"path", projectFolder.getFullPathName()}}); }
    if (method == "project.create" || method == "project.new") { newProject(p); return snapshot(); }
    if (method == "project.open") { openProject(absolutePath(p, "path"), p); return snapshot(); }
    if (method == "project.close") { resolveUnsaved(p); initialiseScratch(); return snapshot(); }
    if (method == "project.save_as") {
        saveAs(absolutePath(p, "path"), p.hasProperty("collectExternal") && boolField(p, "collectExternal"));
        return object({{"path", projectFolder.getFullPathName()}});
    }
    if (method == "app.quit") {
        require(onQuitConfirmed != nullptr, "Quit is unavailable in this host");
        prepareForShutdown(p);
        return true;
    }
    if (method == "startup.get" || method == "startup.set") {
        auto& preferences = engine.getPropertyStorage().getPropertiesFile();
        if (method == "startup.set") {
            const auto action = stringField(p, "action");
            require(action == "hub" || action == "last" || action == "new", "Unknown startup action");
            preferences.setValue("AFM_STARTUP_ACTION", action);
            require(preferences.saveIfNeeded(), "Cannot save startup settings");
        }
        return object({{"action", preferences.getValue("AFM_STARTUP_ACTION", "hub")}});
    }
    if (method == "project.duplicate") {
        const auto from = manifestAt(absolutePath(p, "path"));
        const auto source = from.getParentDirectory();
        const auto parent = p.hasProperty("location") ? absolutePath(p, "location") : source.getParentDirectory();
        const auto folder = creationFolder(parent, p);
        require(folder != source && !folder.isAChildOf(source), "Choose a new folder outside the source project");
        InterProcessLock sourceLock(lockName(source));
        require(source == projectFolder || sourceLock.enter(0), "Source project is open in another host");
        readManifest(from);
        auto state = readEdit(from.getSiblingFile("session.tracktionedit"));
        Stage stage(folder);
        copyProjectFiles(source, stage.folder);
        copyMedia(source, stage.folder, state, p.hasProperty("collectExternal") && boolField(p, "collectExternal"), true);
        writeProject(stage.folder, Uuid().toString(), state);
        stage.publish();
        return object({{"path", folder.getChildFile("project.aimusic").getFullPathName()}});
    }
    if (method == "templates.list") {
        Array<var> list;
        for (const auto& entry : builtinTemplates)
            list.add(object({{"id", entry.id}, {"name", entry.name}, {"category", entry.category}, {"builtin", true}}));
        for (const auto& entry : RangedDirectoryIterator(templateRoot(*this), false, "*", File::findDirectories, File::FollowSymlinks::no)) {
            const auto data = JSON::parse(entry.getFile().getChildFile("template.json"));
            if (data.isObject()) list.add(data);
        }
        return list;
    }
    if (method == "template.save_current") {
        const auto name = projectName(p);
        const auto category = stringField(p, "category").trim();
        require(category.isNotEmpty() && category.length() <= 64, "Invalid template category");
        const auto id = Uuid().toString();
        Stage stage(templateFolder(*this, id));
        captureNativeParameterState(true);
        edit->flushState();
        auto state = edit->state.createCopy();
        if (p.hasProperty("includeMedia") && boolField(p, "includeMedia")) copyMedia(projectFolder, stage.folder, state, true, true, edit.get());
        else stripTemplateMedia(state, projectFolder, edit.get());
        writeProject(stage.folder, Uuid().toString(), state);
        const auto data = object({{"id", id}, {"name", name}, {"category", category}, {"builtin", false}});
        writeJson(stage.folder.getChildFile("template.json"), data);
        stage.publish();
        return data;
    }
    if (method == "template.delete") {
        const auto folder = templateFolder(*this, stringField(p, "id"));
        require(!folder.isSymbolicLink() && folder.getChildFile("template.json").existsAsFile()
            && folder.deleteRecursively(false), "Cannot delete template");
        return true;
    }
    return executeProjectStorage(method, p);
}

} // namespace afm
