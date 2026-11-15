#include "Commands.h"
#include "ParallelRacks.h"
#include "FollowActions.h"
#include <limits>

namespace afm {
using namespace juce;

Array<te::Plugin*> pluginsToFreeze(te::AudioTrack& track, bool sourceOnly) {
    auto plugins = userPlugins(track.pluginList);
    if (!sourceOnly) return plugins;
    int lastInstrument = -1;
    for (int i = 0; i < plugins.size(); ++i)
        if (isInstrumentSlot(*plugins[i])) lastInstrument = i;
    while (plugins.size() > lastInstrument + 1) plugins.removeLast();
    return plugins;
}

bool canFreezeTrack(te::AudioTrack& track) {
    if (isMixerTrack(track)) return false;
    for (auto* slot : userPlugins(track.pluginList))
        if (managedInstrumentRack(*slot)) return false;
    return true;
}

var frozenTrackSnapshot(te::AudioTrack& track) {
    auto source = frozenSource(track);
    if (!source.isValid()) return {};
    int clips = 0;
    Array<var> plugins;
    for (const auto& child : source) {
        if (te::Clip::isClipState(child)) ++clips;
        else if (child.hasType(te::IDs::PLUGIN)) plugins.add(child["AFM_FROZEN_NAME"].toString());
    }
    const auto current = track.getClips();
    return object({{"mode", source["mode"].toString()}, {"sourceClips", clips}, {"sourcePlugins", plugins},
        {"missingAudio", current.isEmpty() || !current.getFirst()->getCurrentSourceFile().existsAsFile()}});
}

static void moveChild(ValueTree from, ValueTree to, ValueTree child, int index, UndoManager& undo) {
    from.removeChild(child, &undo);
    to.addChild(child, index, &undo);
}

static void copyMixer(te::AudioTrack& source, te::AudioTrack& destination) {
    auto& edit = source.edit;
    auto* undo = &edit.getUndoManager();
    destination.state.setProperty(outputRouteProperty, source.state[outputRouteProperty], undo);
    if (auto* volume = destination.getVolumePlugin()) volume->deleteFromParent();
    auto* meter = destination.pluginList.findFirstPluginOfType<te::LevelMeterPlugin>();
    for (auto* plugin : source.pluginList) {
        if (!dynamic_cast<te::VolumeAndPanPlugin*>(plugin) && !dynamic_cast<te::AuxSendPlugin*>(plugin)) continue;
        auto state = plugin->state.createCopy();
        te::EditItemID::remapIDs(state, nullptr, edit);
        if (auto* volume = dynamic_cast<te::VolumeAndPanPlugin*>(plugin)) {
            state.setProperty(te::IDs::volume, state.getProperty("AFM_STATIC_VOLUME", volume->volParam->getCurrentExplicitValue()), nullptr);
            state.setProperty(te::IDs::pan, state.getProperty("AFM_STATIC_PAN", volume->panParam->getCurrentExplicitValue()), nullptr);
        }
        if (auto* send = dynamic_cast<te::AuxSendPlugin*>(plugin))
            state.setProperty(te::IDs::auxSendSliderPos, state.getProperty(staticSendProperty, send->gain->getCurrentExplicitValue()), nullptr);
        const auto index = meter ? destination.pluginList.indexOf(meter) : destination.pluginList.size();
        require(destination.pluginList.insertPlugin(state, index) != nullptr, "Could not copy the channel mixer");
    }
}

bool Session::isFreezing(const te::AudioTrack& track) const {
    for (const auto& job : jobs)
        if (!job->collected && job->trackRender && job->trackRender->freeze && !job->trackRender->cancelled
            && job->trackRender->project == projectFolder && job->trackRender->trackId == track.itemID) return true;
    return false;
}

var Session::startTrackRender(const String& method, const var& p) {
    require(!edit->getTransport().isRecording(), "Stop recording before rendering a track");
    for (auto& job : jobs) require(job->collected, "Another scan or render is still running");
    auto* source = track(stringField(p, "trackId"));
    const bool freeze = method == "track.freeze";
    const bool aux = isInstrumentOutputTrack(*source);
    require(!isMixerTrack(*source) || (!freeze && aux && activeInstrumentOutput(*source)),
        "Choose an audio track, instrument track or active output to render");
    const auto mode = freeze && p.hasProperty("mode") ? stringField(p, "mode") : "pre_fader";
    require(mode == "pre_fader" || mode == "instrument", "Unknown freeze mode");
    const bool sourceOnly = mode == "instrument";
    const auto explicitSceneId = (p.hasProperty("sceneId") && !p["sceneId"].isVoid()) ? stringField(p, "sceneId") : String();
    const auto* material = aux ? track(instrumentOutputSource(*source)["trackId"].toString()) : source;
    const bool sceneMode = explicitSceneId.isNotEmpty() || hasActiveScenePlayback(*edit, material);
    if (freeze) {
        require(!isFrozenTrack(*source), "This track is already frozen");
        require(canFreezeTrack(*source), "Freeze is unavailable for multi-output instruments");
        require(!(bool)source->state["AFM_ARMED"], "Disarm the track before freezing");
        require(!edit->getTransport().isPlaying(), "Stop playback before freezing");
        if (sceneMode)
            require(!p.hasProperty("startBeat") || numberField(p, "startBeat", 0, 1000000) == 0.0,
                "Scene freeze starts at beat 0");
        else
            require(!p.hasProperty("startBeat") && !p.hasProperty("endBeat"), "Freeze always renders the whole track");
    }
    const auto slots = freeze ? pluginsToFreeze(*source, sourceOnly) : Array<te::Plugin*>{};
    require(!sourceOnly || !slots.isEmpty(), "Source-only freeze requires an instrument");
    for (auto* plugin : slots) {
        require(isPluginReady(*plugin), "Plugin is still loading: " + plugin->getName());
        if (auto* rack = parallelRack(*plugin))
            for (auto* member : rack->type->getPlugins()) require(isPluginReady(*member), "Plugin is still loading: " + member->getName());
    }
    double first = std::numeric_limits<double>::infinity(), last = 0;
    for (auto* clip : material->getClips()) {
        first = jmin(first, clip->getPosition().getStart().inSeconds());
        last = jmax(last, clip->getPosition().getEnd().inSeconds());
    }
    if (sceneMode) {
        const double reqStartBeat = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0, 1000000) : 0.0;
        const double fallbackEndBeat = p.hasProperty("beats")
            ? (reqStartBeat + numberField(p, "beats", 0.0625, 1000000))
            : (p.hasProperty("endBeat")
                ? numberField(p, "endBeat", 0, 1000000)
                : defaultSceneRenderEndBeat(*edit, reqStartBeat, explicitSceneId, material));
        first = jmin(first, beatTime(*edit, reqStartBeat).inSeconds());
        last = jmax(last, beatTime(*edit, fallbackEndBeat).inSeconds());
    }
    require(std::isfinite(first) && last > first, "This track has no clips to render");
    const bool hasRange = (!freeze || sceneMode) && (p.hasProperty("startBeat") || p.hasProperty("endBeat") || p.hasProperty("beats"));
    const auto start = (p.hasProperty("startBeat") && !freeze)
        ? beatTime(*edit, numberField(p, "startBeat", 0, 1000000)).inSeconds() : jmax(0.0, first);
    const auto end = p.hasProperty("endBeat")
        ? beatTime(*edit, numberField(p, "endBeat", 0, 1000000)).inSeconds()
        : (p.hasProperty("beats")
            ? beatTime(*edit, timeBeat(*edit, te::TimePosition::fromSeconds(start)) + numberField(p, "beats", 0.0625, 1000000)).inSeconds()
            : last);
    require(end > start && start < last && end > first, "Render range must overlap the track");
    const auto tail = p.hasProperty("tailSeconds") ? numberField(p, "tailSeconds", 0, 30) : 0.0;
    require(tail == 0 || end >= last - 1e-6, "Track render tails require the range to reach the last clip");
    require(end + tail <= 1800 && end + tail - start >= 0.01, "Track render must end within 30 minutes and last at least 0.01 seconds");
    const bool mute = !freeze && (!p.hasProperty("muteSource") ? !hasRange : boolField(p, "muteSource"));
    require(!mute || (start <= first + 1e-6 && end >= last - 1e-6), "Keep the source when rendering part of a track");
    require(!mute || !(bool)source->state["AFM_ARMED"], "Disarm the track before muting the source");
    if (!freeze) require(te::getAudioTracks(*edit).size() < 512, "Project track limit reached");

    auto job = std::make_unique<Job>();
    job->id = Uuid().toString();
    job->kind = "track_render";
    job->trackRender = std::make_unique<TrackRender>();
    auto& render = *job->trackRender;
    render.project = projectFolder;
    render.trackId = source->itemID;
    render.trackName = source->getName();
    render.revision = revision;
    render.freeze = freeze;
    render.mode = mode;
    render.muteSource = mute;
    render.startSeconds = start;
    render.seconds = end + tail - start;
    render.tailSeconds = tail;
    // Match the active device to avoid a sample-rate conversion during playback.
    if (auto* device = engine.getDeviceManager().deviceManager.getCurrentAudioDevice()) {
        const auto rate = roundToInt(device->getCurrentSampleRate());
        if (rate >= 8000 && rate <= 192000) render.sampleRate = rate;
    }
    auto assets = projectFolder.getChildFile("Assets");
    require(assets.createDirectory().wasOk(), "Could not prepare project audio assets");
    const auto bytes = (int64)std::ceil((end + tail + render.seconds) * render.sampleRate) * 8 + 1048576;
    const auto free = assets.getBytesFreeOnVolume();
    require(free < 0 || free >= bytes, "Not enough free space for this track render");
    render.stage = assets.getChildFile(".afm-track-render-" + job->id + ".wav");
    auto name = File::createLegalFileName(render.trackName).trim().substring(0, 60);
    if (name.isEmpty()) name = "Track";
    render.destination = assets.getNonexistentChildFile((freeze ? "Freeze-" : "Bounce-") + name + "-" + job->id.substring(0, 8), ".wav", false);
    job->snapshotFile = projectFolder.getChildFile("render-" + job->id + ".tracktionedit");
    job->resultFile = root.getChildFile(".runtime").getChildFile(job->id + ".json");
    job->result = object({{"trackId", render.trackId.toString()}, {"trackName", render.trackName}, {"operation", freeze ? "freeze" : "bounce"}});
    try {
        const auto sceneRender = sceneMode
            ? buildSceneRenderState(*edit, timeBeat(*edit, te::TimePosition::fromSeconds(start)), explicitSceneId)
            : ValueTree{};
        captureNativeParameterState(true);
        require(te::EditFileOperations(*edit).writeToFile(job->snapshotFile, false), "Could not save track render snapshot");
        writeSceneRenderMetadata(job->snapshotFile, sceneRender);
        for (auto* plugin : slots) if (dynamic_cast<te::ExternalPlugin*>(plugin)) {
            ValueTree chunk("CHUNK");
            chunk.setProperty("instanceId", plugin->itemID.toString(), nullptr);
            for (const auto& property : {te::IDs::state, te::IDs::programNum})
                if (plugin->state.hasProperty(property)) chunk.setProperty(property, plugin->state[property], nullptr);
            render.nativeChunks.addChild(chunk, -1, nullptr);
        }
        StringArray args{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
            "--render", job->snapshotFile.getFullPathName(), render.stage.getFullPathName(), String(render.seconds, 9),
            job->resultFile.getFullPathName(), root.getChildFile(".runtime/plugins.xml").getFullPathName(), String(start, 9),
            sourceOnly ? "track_source" : "track_pre_fader", source->itemID.toString(), String(render.sampleRate), "32"};
        require(job->process.start(args, 0), "Could not start track render worker");
        for (auto* plugin : slots) {
            plugin->hideWindowForShutdown();
            if (auto* rack = parallelRack(*plugin))
                for (auto* member : rack->type->getPlugins()) member->hideWindowForShutdown();
        }
    } catch (...) {
        cleanTrackRenderFiles(*job);
        throw;
    }
    const auto id = job->id;
    if (jobs.size() >= 10) jobs.erase(jobs.begin());
    jobs.push_back(std::move(job));
    return object({{"jobId", id}});
}

void Session::cleanTrackRenderFiles(Job& job) {
    job.snapshotFile.deleteFile();
    const auto stage = job.trackRender->stage;
    stage.deleteFile();
    stage.getSiblingFile(stage.getFileNameWithoutExtension() + ".preroll.wav").deleteFile();
    job.trackRender->nativeChunks.removeAllChildren(nullptr);
}

void Session::restoreArchivedPlugins(const Array<te::EditItemID>& ids) {
    auto wanted = ids;
    for (auto* plugin : te::getAllPlugins(*edit, true)) {
        if (ids.contains(plugin->itemID))
            if (auto* rack = parallelRack(*plugin))
                for (auto* member : rack->type->getPlugins()) wanted.add(member->itemID);
    }
    for (auto* plugin : te::getAllPlugins(*edit, true)) {
        if (!wanted.contains(plugin->itemID) || !dynamic_cast<te::ExternalPlugin*>(plugin)) continue;
        if (isPluginReady(*plugin)) restoreNativeParameterState(plugin);
        else pendingNativeRestores.insert(plugin->itemID.toString());
    }
}

var Session::unfreezeTrack(te::AudioTrack& track) {
    auto source = frozenSource(track);
    require(source.isValid(), "This track is not frozen");
    require(!edit->getTransport().isRecording(), "Stop recording before unfreezing");
    auto& undo = edit->getUndoManager();
    const auto clips = track.getClips();
    for (auto* clip : clips) clip->removeFromParent();
    // The archived prefix must precede any inserts left live by a source-only freeze.
    int pluginIndex = 0;
    Array<te::EditItemID> ids;
    while (source.getNumChildren() != 0) {
        auto child = source.getChild(0);
        if (child.hasType(te::IDs::PLUGIN)) {
            child.removeProperty("AFM_FROZEN_NAME", &undo);
            ids.add(te::EditItemID::fromID(child));
            moveChild(source, track.state, child, pluginIndex++, undo);
        } else moveChild(source, track.state, child, -1, undo);
    }
    track.state.removeChild(source, &undo);
    undo.perform(new CallbackAction([this, ids] { restoreArchivedPlugins(ids); }, [] {}));
    return true;
}

void Session::collectTrackRender(Job& job, const var& result) {
    auto& render = *job.trackRender;
    auto fail = [&](const String& message) {
        job.result = object({{"ok", false}, {"error", message}, {"cancelled", render.cancelled},
            {"trackName", render.trackName}, {"operation", render.freeze ? "freeze" : "bounce"}});
        cleanTrackRenderFiles(job);
        job.collected = true;
    };
    if (!(bool)result["ok"]) { fail(result["error"].toString()); return; }
    if (projectFolder != render.project || revision != render.revision || edit->getTransport().isRecording()) {
        fail("Project changed during the track render; start it again"); return;
    }
    const auto frames = (int64)result["frames"];
    if (!render.stage.existsAsFile() || (int)result["sampleRate"] != render.sampleRate || (int)result["bitDepth"] != 32
        || (int)result["channels"] != 2 || !(bool)result["floatingPoint"] || frames <= 0
        || std::abs((double)frames - render.seconds * render.sampleRate) > 2.0) {
        fail("Track render format or duration did not match"); return;
    }
    if (render.destination.exists() || !render.stage.moveFileTo(render.destination)) {
        fail("Could not publish the rendered audio"); return;
    }
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction(render.freeze ? "track.freeze" : "track.bounce");
    try {
        auto* source = track(render.trackId.toString());
        auto* target = source;
        const auto start = te::TimePosition::fromSeconds(render.startSeconds);
        const auto length = te::TimeDuration::fromSamples(frames, render.sampleRate);
        if (render.freeze) {
            auto plugins = pluginsToFreeze(*source, render.mode == "instrument");
            ValueTree archived("AFM_FROZEN_SOURCE");
            archived.setProperty("mode", render.mode, nullptr);
            archived.setProperty("instrument", isInstrumentTrack(*source), nullptr);
            source->state.addChild(archived, -1, &undo);
            Array<te::EditItemID> pluginIds;
            for (auto* plugin : plugins) pluginIds.add(plugin->itemID);
            undo.perform(new CallbackAction([] {}, [this, pluginIds] { restoreArchivedPlugins(pluginIds); }));
            const auto clips = source->getClips();
            for (auto* clip : clips) moveChild(source->state, archived, clip->state, -1, undo);
            for (auto* plugin : plugins) {
                auto chunk = render.nativeChunks.getChildWithProperty("instanceId", plugin->itemID.toString());
                if (chunk.isValid()) for (const auto& property : {te::IDs::state, te::IDs::programNum}) {
                    if (chunk.hasProperty(property)) plugin->state.setProperty(property, chunk[property], nullptr);
                    else plugin->state.removeProperty(property, nullptr);
                }
                plugin->state.setProperty("AFM_FROZEN_NAME", plugin->getName(), &undo);
                moveChild(source->state, archived, plugin->state, -1, undo);
            }
        } else {
            auto added = edit->insertNewAudioTrack(te::TrackInsertPoint(*source, false), nullptr);
            require(added != nullptr, "Could not create the rendered audio track");
            target = added.get();
            target->setName(render.trackName.substring(0, 115) + " - Audio");
            target->setColour(source->getColour());
            target->state.setProperty("AFM_KIND", "audio", &undo);
            copyMixer(*source, *target);
            if (render.muteSource) {
                // Tracktion's convenience setters intentionally skip the undo manager.
                if (source->isSolo(false)) {
                    source->state.setProperty(te::IDs::solo, false, &undo);
                    target->state.setProperty(te::IDs::solo, true, &undo);
                }
                source->state.setProperty(te::IDs::mute, true, &undo);
            }
            syncTrackOutputs(*edit);
        }
        auto clip = target->insertWaveClip(target->getName(), render.destination, {{start, start + length}, {}}, false);
        require(clip != nullptr, "Could not insert the rendered audio clip");
        clip->setAutoTempo(false);
        clip->setAutoPitch(false);
        clip->setSyncType(te::Clip::syncAbsolute);
        clip->setFadeIn({});
        clip->setFadeOut({});
        settleClipOrder(*edit);
        job.result = object({{"ok", true}, {"operation", render.freeze ? "freeze" : "bounce"}, {"trackName", render.trackName},
            {"sourceTrackId", render.trackId.toString()}, {"trackId", target->itemID.toString()}, {"clipId", clip->itemID.toString()},
            {"path", render.destination.getFullPathName()}, {"frames", frames}, {"sampleRate", render.sampleRate},
            {"startSeconds", render.startSeconds}, {"tailSeconds", render.tailSeconds}, {"sourceMuted", render.muteSource},
            {"peak", result["peak"]}, {"rms", result["rms"]}});
        ++revision;
        undo.beginNewTransaction();
        cleanTrackRenderFiles(job);
        job.collected = true;
    } catch (const std::exception& error) {
        undo.undoCurrentTransactionOnly();
        undo.beginNewTransaction();
        syncTrackOutputs(*edit);
        render.destination.deleteFile();
        fail(String(error.what()));
    }
}
}
