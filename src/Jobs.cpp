#include "Commands.h"
#include "SampleEditor.h"
#include "SampleLibrary.h"
#include "ExportFormat.h"
#include "PluginArchitecture.h"
#include "PluginCatalog.h"
#include "PluginManagement.h"
#include "FollowActions.h"

namespace afm {
using namespace juce;

static void findPlugins(const File& folder, StringArray& paths) {
    for (const auto& file : folder.findChildFiles(File::findFilesAndDirectories, false)) {
        if (file.hasFileExtension("vst3") || (file.existsAsFile() && file.hasFileExtension("dll"))) paths.addIfNotAlreadyThere(file.getFullPathName());
        else if (file.isDirectory() && !file.isSymbolicLink()) findPlugins(file, paths);
    }
}
void Session::startScanWorker(Job& job) {
    job.resultFile.deleteFile();
    job.started = Time::getMillisecondCounterHiRes();
    const File candidate(job.scanPaths[job.scanIndex]);
    job.skipBlockedScan = job.rescanKey.isEmpty() && isPluginScanBlocked(engine, candidate.getFullPathName());
    if (job.skipBlockedScan) {
        job.resultFile.replaceWithText(JSON::toString(object({{"ok", false}, {"error", "Plugin is blocked"},
            {"errorCode", "plugin_blocked"}})));
        return;
    }
    if (candidate.hasFileExtension("dll") && pluginBinaryBits(candidate) != 64) {
        const auto reason = pluginBinaryBits(candidate) == 32 ? String::fromUTF8("32 位插件不受支持") : String("Unsupported or invalid PE plugin binary");
        job.resultFile.replaceWithText(JSON::toString(object({{"ok", false}, {"unsupported", true}, {"error", reason}})));
        return;
    }
    StringArray args{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(), "--scan",
        job.scanPaths[job.scanIndex], job.resultFile.getFullPathName()};
    if (!job.process.start(args, 0))
        job.resultFile.replaceWithText(JSON::toString(object({{"ok", false}, {"error", "Could not start scan worker"}})));
}
void Session::collectScan(Job& job, const var& result) {
    if ((bool)result["ok"]) {
        if (auto* descriptions = result["plugins"].getArray()) for (const auto& xmlText : *descriptions) {
            if (auto xml = XmlDocument::parse(xmlText.toString())) {
                PluginDescription d;
                if (d.loadFromXml(*xml)) {
                    auto& list = engine.getPluginManager().knownPluginList;
                    const int before = list.getNumTypes();
                    list.addType(d);
                    job.added += list.getNumTypes() - before;
                }
            }
        }
    } else {
        auto row = object({{"path", job.scanPaths[job.scanIndex]}, {"error", result["error"].toString()}});
        job.failed.add(row);
        if ((bool)result["unsupported"]) job.unsupported.add(row);
    }
    if (!job.skipBlockedScan && !(bool)result["unsupported"]) {
        updatePluginScanState(engine, job.scanPaths[job.scanIndex], job.rescanKey,
            (bool)result["ok"], result["error"].toString());
        writePluginCatalog(engine, root.getChildFile(".runtime/plugins.xml"));
    }
}
void Session::updateJob(Job& job) {
    if (job.collected) return;
    if (job.sampleRender) { updateSampleJob(job); return; }
    if (job.libraryScan) { updateLibraryScan(job); return; }
    if (job.separation) { updateSeparation(job); return; }
    if (job.stemModelDownload) { updateStemModelDownload(job); return; }
    if (job.pitch) { updatePitch(job); return; }
    if (job.analysis) { updateAnalysis(job); return; }
    if (job.mix) { updateMixJob(job); return; }
    if (job.stems && job.stems->cancelled) {
        if (!job.process.isRunning()) collectStem(job, object({{"ok", false}, {"cancelled", true}, {"error", "Export cancelled"}}));
        return;
    }
    if (job.trackRender && job.trackRender->cancelled) {
        if (!job.process.isRunning()) collectTrackRender(job, object({{"ok", false}, {"error", "Track render cancelled"}}));
        return;
    }
    if (job.slicePads && job.slicePads->cancelled) {
        if (!job.process.isRunning()) collectSlicePads(job, object({{"ok", false}, {"error", "Slice render cancelled"}}));
        return;
    }
    if (job.process.isRunning() && (job.kind == "scan" || job.trackRender || job.slicePads)
        && Time::getMillisecondCounterHiRes() - job.started > (job.kind == "scan" ? 90000 : 300000)) {
        job.process.kill();
        job.resultFile.replaceWithText(JSON::toString(object({{"ok", false}, {"error", "Worker timed out"}})));
    }
    if (job.process.isRunning()) return;
    auto result = JSON::parse(job.resultFile.loadFileAsString());
    if (!result.isObject()) result = object({{"ok", false}, {"error", "Worker exited without result (exit " + String(job.process.getExitCode()) + ")"}});
    if (job.stems) {
        collectStem(job, result);
        return;
    }
    if (job.trackRender) {
        collectTrackRender(job, result);
        return;
    }
    if (job.slicePads) {
        collectSlicePads(job, result);
        return;
    }
    if (job.kind == "scan") {
        try { collectScan(job, result); }
        catch (const std::exception& error) {
            result = object({{"ok", false}, {"error", error.what()}});
            job.failed.add(object({{"path", job.scanPaths[job.scanIndex]}, {"error", result["error"]}}));
        }
        ++job.scanIndex;
        if (job.scanIndex < job.scanPaths.size()) {
            job.result = object({{"added", job.added}, {"failed", job.failed}, {"unsupported", job.unsupported}, {"scanned", job.scanIndex}, {"total", job.scanPaths.size()}});
            startScanWorker(job);
            return;
        }
        if (job.folderScan) result = object({{"ok", true}, {"added", job.added}, {"failed", job.failed}, {"unsupported", job.unsupported}});
    }
    job.result = result;
    if (job.kind == "render") {
        floatExportSource(job.outputFile).deleteFile();
        exportStage(job.outputFile).deleteFile();
        if (!(bool)result["ok"]) job.outputFile.deleteFile();
    }
    job.snapshotFile.deleteFile();
    job.collected = true;
}
void Session::timerCallback() {
    const juce::MessageManager::ScopedTaskObservation task("session.timer");
    if (requestActive || !edit) return;
    collectSmartTempo();
    if (isolationInitialHistoryPending && !edit->isLoading()) {
        isolationInitialHistoryPending = false;
        // Tracktion intentionally ignores processor notifications while loading.
        // Reconcile once after that phase, rather than polling plugins every tick.
        for (auto plugin : observedPlugins)
            if (auto* external = dynamic_cast<te::ExternalPlugin*>(plugin)) updatePluginCrashHistory(*external);
    }
    collectIsolationReloads();
    updateAutosave();
    const ScopedValueSetter<bool> operation(requestActive, true);
    for (auto* track : te::getAudioTracks(*edit)) for (auto* item : track->getClips()) {
        if (auto* wave = dynamic_cast<te::WaveAudioClip*>(item); wave && wave->state["AFM_PITCH_CACHE"].toString().isNotEmpty()) {
            const auto source = wave->getSourceFileReference().getFile();
            if (wave->state["AFM_PITCH_SOURCE"] != wave->state[te::IDs::source]
                || source.getSize() != (int64)wave->state["AFM_PITCH_SOURCE_SIZE"]
                || source.getLastModificationTime().toMilliseconds() != (int64)wave->state["AFM_PITCH_SOURCE_MODIFIED"]) {
                wave->state.removeProperty("AFM_PITCH_CACHE", nullptr);
                ++revision;
                syncHeaderDirty = true;
            }
        }
    }
    collectMidiRecall();
    updatePunch();
    releaseAutoArm();
    returnAfterRecording();
    if (sceneCapture && sceneCapture->active) collectSceneCapture(!edit->getTransport().isPlaying());
    if (chainPlayback && !chainPlayback->edit->getTransport().isPlaying()) stopChainPlayback();
    if (takePreviewSource && !takePreview.isPlaying()) stopTakePreview();
    if (midiTakePreview && !edit->getTransport().isPlaying()) stopMidiTakePreview();
    if (!chainPlayback) {
        enableMidiInputs();
        restoreInputAssignments();
    }
    playPendingDrumAudition();
    for (auto it = pendingNativeRestores.begin(); it != pendingNativeRestores.end();) {
        te::ExternalPlugin* external = nullptr;
        for (auto* plugin : te::getAllPlugins(*edit, true)) if (plugin->itemID.toString() == *it)
            external = dynamic_cast<te::ExternalPlugin*>(plugin);
        if (!external) it = pendingNativeRestores.erase(it);
        else if (!external->isInitialising() && !external->isInitialisingAsync() && external->getAudioPluginInstance()) {
            restoreNativeParameterState(external);
            it = pendingNativeRestores.erase(it);
        } else ++it;
    }
    for (auto& job : jobs) updateJob(*job);
}
var Session::jobStatus(const String& id) {
    for (auto& job : jobs) if (job->id == id) {
        updateJob(*job);
        auto status = object({{"jobId", id}, {"kind", job->kind}, {"running", !job->collected}, {"result", job->result}});
        if (job->sampleRender) {
            status.getDynamicObject()->setProperty("progress", job->collected ? 1.0 : job->sampleRender->progress.load());
            status.getDynamicObject()->setProperty("clipId", job->sampleRender->clipId);
        }
        if (job->libraryScan) {
            auto* fields = status.getDynamicObject();
            fields->setProperty("progress", job->collected ? 1.0 : std::min(.99, job->libraryScan->progress.load()));
            fields->setProperty("scanned", job->libraryScan->scanned.load());
        }
        if (job->separation) {
            auto& data=*job->separation;
            const auto latest=JSON::parse(data.directory.getChildFile("progress.json"));
            if (latest.isObject()) data.progress=latest;
            const auto& progress=data.progress;
            const double value=job->collected?1.:data.preparing?.01:.05+.94*(double)progress["progress"];
            const double elapsed=(Time::getMillisecondCounterHiRes()-job->started)/1000.;
            auto* fields=status.getDynamicObject();
            fields->setProperty("progress",value);
            fields->setProperty("message",data.preparing?String::fromUTF8("正在准备可见音频"):progress["message"].toString());
            fields->setProperty("workerPid",progress["workerPid"]);
            fields->setProperty("elapsedSeconds",elapsed);
            fields->setProperty("requestedPolicyRevision",data.policyRevision);
            fields->setProperty("policyPublishedTicks",data.policyPublishedTicks);
            fields->setProperty("remainingSeconds",job->collected?0.:value>.08?elapsed*(1-value)/value:0.);
            const auto execution=JSON::parse(data.directory.getChildFile("execution.json"));
            if(execution.isObject()) {
                for(const auto& key:{"provider","device","threads","cpuThreads","priorityClass","realtime","completedSegments","totalSegments","fallbackReason",
                                    "activeSegment","phase","policyRevision","policyHistory","restartedOnCpu"})
                    fields->setProperty(key,execution[key]);
                fields->setProperty("remainingSeconds",job->collected?0.:std::max(1.,(double)execution["remainingSeconds"]
                    -(Time::currentTimeMillis()-(int64)execution["updatedAtMs"])/1000.));
            } else if(job->collected && job->result["execution"].isObject()) {
                fields->setProperty("provider",job->result["execution"]["provider"]);
                fields->setProperty("device",job->result["execution"]["device"]);
                fields->setProperty("fallbackReason",job->result["execution"]["fallbackReason"]);
            }
        }
        if (job->analysis) {
            auto& analysis = *job->analysis;
            const auto latest = JSON::parse(analysis.progressFile);
            if (latest.isObject() && (double)latest["progress"] >= (double)analysis.progress["progress"])
                analysis.progress = latest;
            auto* fields = status.getDynamicObject();
            fields->setProperty("clipId", analysis.clipId);
            fields->setProperty("method", analysis.method);
            fields->setProperty("progress", job->collected ? 1.0 : (double)analysis.progress["progress"]);
            fields->setProperty("message", analysis.progress["message"]);
            fields->setProperty("workerPid", analysis.progress["workerPid"]);
        }
        if (job->stemModelDownload) {
            auto* fields = status.getDynamicObject();
            const auto& transfer = job->stemModelDownload->progress;
            for (const auto& key : {"id", "state", "receivedBytes", "totalBytes"})
                fields->setProperty(key, transfer[key]);
            if (transfer.hasProperty("error")) fields->setProperty("error", transfer["error"]);
            fields->setProperty("progress", (double)transfer["receivedBytes"] /
                                std::max(1.0, (double)transfer["totalBytes"]));
        }
        if (job->pitch) {
            const auto progress = JSON::parse(job->pitch->directory.getChildFile("progress.json"));
            status.getDynamicObject()->setProperty("progress", job->collected ? 1. : (double)progress["progress"]);
        }
        if (job->mix) {
            const auto progress = JSON::parse(job->mix->progressFile);
            auto* fields = status.getDynamicObject();
            fields->setProperty("method", "mix.analyze");
            fields->setProperty("expectedRevision", job->mix->expectedRevision);
            fields->setProperty("progress", job->collected ? 1.0 : (double)progress["progress"]);
            fields->setProperty("message", progress["message"]);
            fields->setProperty("workerPid", progress["workerPid"]);
            fields->setProperty("elapsedSeconds", (Time::getMillisecondCounterHiRes() - job->started) / 1000.0);
        }
        return status;
    }
    throw std::runtime_error("Job not found");
}
var Session::startJob(const String& method, const var& p) {
    for (auto& job : jobs) { updateJob(*job); require(job->collected, "Another scan or render is still running"); }
    auto job = std::make_unique<Job>();
    job->id = Uuid().toString();
    job->kind = method.startsWith("plugins.") ? "scan" : "render";
    job->resultFile = root.getChildFile(".runtime").getChildFile(job->id + ".json");
    if (job->kind == "scan") {
        job->folderScan = method == "plugins.scan_folder";
        if (job->folderScan) {
            if (p.hasProperty("path")) {
                const File path(stringField(p, "path"));
                require(path.isDirectory(), "Plugin folder not found");
                findPlugins(path, job->scanPaths);
            } else {
                for (const auto& entry : pluginScanPaths(engine)) {
                    const File path(entry);
                    if (path.isDirectory()) findPlugins(path, job->scanPaths);
                }
            }
            job->scanPaths.sort(true);
        } else {
            if (method == "plugins.rescan") job->rescanKey = stringField(p, "key");
            const File path(job->rescanKey.isNotEmpty() ? pluginManagerPath(engine, job->rescanKey) : stringField(p, "path"));
            require(path.exists() && path.hasFileExtension("vst3;dll"), "Choose a VST3 bundle or VST2 DLL");
            job->scanPaths.add(path.getFullPathName());
        }
        if (!job->scanPaths.isEmpty()) startScanWorker(*job);
        else { job->result = object({{"ok", true}, {"added", 0}, {"failed", Array<var>{}}}); job->collected = true; }
    } else {
        require(!edit->getTransport().isRecording(), "Stop recording before exporting a mix");
        const bool cueExport = method == "render.cue";
        const auto cueInfo = cueExport ? findCueSnapshot(*edit, stringField(p, "cueId")) : var();
        const auto format = audioExportFormat(p, 24, "export", exportSampleRate(*edit));
        const auto explicitSceneId = (p.hasProperty("sceneId") && !p["sceneId"].isVoid()) ? stringField(p, "sceneId") : String();
        const auto explicitTrackId = (p.hasProperty("trackId") && !p["trackId"].isVoid()) ? stringField(p, "trackId") : String();
        double start = 0, seconds;
        var marker, chain;
        if (p.hasProperty("chainId")) {
            require(explicitSceneId.isEmpty(), "Choose a playback order or a scene to render");
            require(!p.hasProperty("markerId") && !p.hasProperty("startBeat") && !p.hasProperty("endBeat")
                && !p.hasProperty("seconds"), "Choose a playback order or a render range");
            chain = chainPlan(stringField(p, "chainId"));
            seconds = (double)chain["seconds"] + (p.hasProperty("tailSeconds") ? numberField(p, "tailSeconds", 0, 30) : 0);
            require(seconds >= 0.1, "Render duration must be at least 0.1 seconds");
        } else {
            marker = exportMarkerRange(*edit, p);
        }
        if (!chain.isObject() && (marker.isObject() || p.hasProperty("startBeat") || p.hasProperty("endBeat"))) {
            const auto& range = marker.isObject() ? marker : p;
            auto startBeat = range.hasProperty("startBeat") ? numberField(range, "startBeat", 0, 1000000) : 0.0;
            auto endBeat = (range.hasProperty("endBeat") || explicitSceneId.isEmpty())
                ? numberField(range, "endBeat", 0, 1000000)
                : (p.hasProperty("seconds")
                    ? timeBeat(*edit, te::TimePosition::fromSeconds(beatTime(*edit, startBeat).inSeconds() + numberField(p, "seconds", 0.1, te::Edit::getMaximumEditEnd().inSeconds())))
                    : defaultSceneRenderEndBeat(*edit, startBeat, explicitSceneId));
            require(endBeat > startBeat, "Render end must be after start");
            start = beatTime(*edit, startBeat).inSeconds();
            seconds = beatTime(*edit, endBeat).inSeconds() - start;
            require(seconds >= 0.1, "Render duration must be at least 0.1 seconds");
        } else if (!chain.isObject()) {
            if (explicitSceneId.isNotEmpty() && !p.hasProperty("seconds")) {
                const double endBeat = defaultSceneRenderEndBeat(*edit, 0.0, explicitSceneId);
                seconds = beatTime(*edit, endBeat).inSeconds();
                require(seconds >= 0.1, "Render duration must be at least 0.1 seconds");
            } else {
                seconds = numberField(p, "seconds", 0.1, te::Edit::getMaximumEditEnd().inSeconds());
            }
        }
        require(start + seconds <= te::Edit::getMaximumEditEnd().inSeconds(), "Render exceeds the project time limit");
        auto exports = projectFolder.getChildFile("Exports");
        require(exports.createDirectory().wasOk(), "Could not create the Exports folder");
        requireExportSpace(exports, seconds, format, 1);
        const auto label = File::createLegalFileName((chain.isObject() ? chain : marker)["name"].toString()).trim().substring(0, 60);
        const auto cueLabel = cueExport
            ? File::createLegalFileName(cueInfo["name"].toString()).trim().substring(0, 40) : String();
        const auto prefix = cueExport
            ? ("Cue-" + (cueLabel.isEmpty() ? String("Mix-") : cueLabel + "-")) : String("Mix-");
        auto output = exports.getChildFile(prefix + (label.isEmpty() ? String() : label + "-") + job->id.substring(0, 8) + "." + format.name);
        job->outputFile = output;
        job->started = Time::getMillisecondCounterHiRes();
        job->snapshotFile = projectFolder.getChildFile("render-" + job->id + ".tracktionedit");
        try {
            if (chain.isObject()) writeChainSnapshot(chain["chainId"].toString(), job->snapshotFile);
            else {
                const auto sceneRender = buildSceneRenderState(*edit, timeBeat(*edit, te::TimePosition::fromSeconds(start)), explicitSceneId, explicitTrackId);
                captureNativeParameterState(true);
                require(te::EditFileOperations(*edit).writeToFile(job->snapshotFile, false), "Could not save render snapshot");
                writeSceneRenderMetadata(job->snapshotFile, sceneRender);
            }
            StringArray args{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
                "--render", job->snapshotFile.getFullPathName(), output.getFullPathName(), String(seconds, 9),
                job->resultFile.getFullPathName(), root.getChildFile(".runtime/plugins.xml").getFullPathName(), String(start, 9),
                cueExport ? "cue" : "mix_stems", cueExport ? cueInfo["id"].toString() : "master",
                String(format.sampleRate), String(format.bitDepth), format.workerOptions()};
            require(job->process.start(args, 0), "Could not start worker process");
        } catch (...) {
            job->snapshotFile.deleteFile();
            throw;
        }
    }
    auto id = job->id;
    if (jobs.size() >= 10) jobs.erase(jobs.begin());
    jobs.push_back(std::move(job));
    return object({{"jobId", id}});
}
}
