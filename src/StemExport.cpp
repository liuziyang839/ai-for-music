#include "Commands.h"
#include "ExportFormat.h"
#include "TrackFolders.h"
#include "FollowActions.h"
#include <filesystem>

namespace afm {
using namespace juce;

var Session::startStemExport(const var& p) {
    require(!edit->getTransport().isRecording(), "Stop recording before exporting stems");
    for (auto& job : jobs) {
        updateJob(*job);
        require(job->collected, "Another scan or render is still running");
    }
    auto job = std::make_unique<Job>();
    job->id = Uuid().toString();
    job->kind = "stems";
    job->stems = std::make_unique<StemBatch>();
    auto& batch = *job->stems;
    batch.mode = p.hasProperty("mode") ? stringField(p, "mode") : "mix_stems";
    require(batch.mode == "mix_stems" || batch.mode == "tracks", "Unknown stem export mode");
    const auto explicitSceneId = (p.hasProperty("sceneId") && !p["sceneId"].isVoid()) ? stringField(p, "sceneId") : String();
    var chain;
    if (p.hasProperty("chainId")) {
        require(explicitSceneId.isEmpty(), "Choose a playback order or a scene to export");
        require(!p.hasProperty("markerId") && !p.hasProperty("startBeat") && !p.hasProperty("endBeat"),
            "Choose a playback order or a render range");
        chain = chainPlan(stringField(p, "chainId"));
        batch.playbackOrder = chain;
        batch.endBeat = chain["endBeat"];
    } else {
        batch.rangeMarker = exportMarkerRange(*edit, p);
        const auto& range = batch.rangeMarker.isObject() ? batch.rangeMarker : p;
        batch.startBeat = (range.hasProperty("startBeat") || explicitSceneId.isEmpty())
            ? numberField(range, "startBeat", 0, 1000000) : 0.0;
        batch.endBeat = (range.hasProperty("endBeat") || explicitSceneId.isEmpty())
            ? numberField(range, "endBeat", 0, 1000000)
            : defaultSceneRenderEndBeat(*edit, batch.startBeat, explicitSceneId);
    }
    require(batch.endBeat > batch.startBeat, "Render end must be after start");
    if (p.hasProperty("tailSeconds")) batch.tailSeconds = numberField(p, "tailSeconds", 0, 30);
    batch.startSeconds = beatTime(*edit, batch.startBeat).inSeconds();
    const auto end = chain.isObject() ? te::TimePosition::fromSeconds((double)chain["seconds"]) : beatTime(*edit, batch.endBeat);
    batch.seconds = end.inSeconds() - batch.startSeconds + batch.tailSeconds;
    require(batch.seconds >= 0.1 && batch.startSeconds + batch.seconds <= te::Edit::getMaximumEditEnd().inSeconds(),
        "Stem export must be at least 0.1 seconds and within the project time limit");
    const auto format = audioExportFormat(p, 32, "stem", exportSampleRate(*edit));
    batch.sampleRate = format.sampleRate;
    batch.bitDepth = format.bitDepth;
    batch.audioFormat = format.name;
    batch.floatingPoint = format.floatingPoint();
    batch.workerOptions = format.workerOptions();
    const bool includeMix = p.hasProperty("includeMix") && boolField(p, "includeMix");
    auto eligible = [&](te::AudioTrack& t) {
        if (isVcaTrack(t)) return false;
        if (isFolderTrack(t) && (!isSummingFolder(t) || batch.mode == "tracks")) return false;
        if (isInstrumentOutputTrack(t) && !activeInstrumentOutput(t)) return false;
        return batch.mode == "tracks" ? !isGroupTrack(t) && !isReturnTrack(t) : t.getOutput().getDestinationTrack() == nullptr;
    };
    std::set<String> selected;
    if (p.hasProperty("trackIds")) {
        const auto* ids = p["trackIds"].getArray();
        require(ids && !ids->isEmpty() && ids->size() <= 128, "Choose 1..128 stem tracks");
        for (const auto& item : *ids) {
            require(item.isString(), "trackIds must contain track IDs");
            auto* t = track(item.toString());
            if (isFolderTrack(*t) && !isSummingFolder(*t)) {
                for (auto* member:folderMembers(*t)) if (eligible(*member)) selected.insert(member->itemID.toString());
                continue;
            }
            require(eligible(*t), "Track is unavailable for this stem mode: " + t->getName());
            selected.insert(item.toString());
        }
    }
    if (includeMix) batch.targets.push_back({"master", "Main Mix", "master", "00-Main Mix." + format.name});
    require(!p.hasProperty("trackIds") || !selected.empty(), "No eligible stem tracks in this folder");
    int order = 0;
    for (auto* t : te::getAudioTracks(*edit)) {
        ++order;
        if (batch.tailSeconds > 0 && !chain.isObject()) for (auto* clip : t->getClips())
            require(clip->getPosition().getEnd().inSeconds() <= end.inSeconds() + 1e-6,
                "Export tails are available when the range ends at or after the last clip");
        const auto id = t->itemID.toString();
        if (!eligible(*t) || (!selected.empty() && !selected.contains(id))) continue;
        const auto name = t->getName();
        const auto legal = File::createLegalFileName(name).trim().substring(0, 64);
        const auto file = String(order).paddedLeft('0', 3) + "-" + (legal.isEmpty() ? "Track" : legal) + "." + format.name;
        const String kind = isInstrumentOutputTrack(*t) ? "instrument_output" : isGroupTrack(*t) ? "group"
            : isReturnTrack(*t) ? "return" : isInstrumentTrack(*t) ? "instrument" : "audio";
        batch.targets.push_back({id, name, kind, file});
    }
    require(batch.targets.size() > (includeMix ? 1u : 0u), "No tracks match this stem export");
    auto exports = projectFolder.getChildFile("Exports");
    require(exports.createDirectory().wasOk(), "Could not create the Exports folder");
    requireExportSpace(exports, batch.seconds, format, (int)batch.targets.size());
    const auto label = File::createLegalFileName((chain.isObject() ? chain : batch.rangeMarker)["name"].toString()).trim().substring(0, 60);
    batch.destination = exports.getNonexistentChildFile("Stems-" + (label.isEmpty() ? String() : label + "-") + job->id.substring(0, 8), "", false);
    batch.stage = exports.getChildFile(".afm-partial-" + job->id);
    job->snapshotFile = projectFolder.getChildFile("render-" + job->id + ".tracktionedit");
    job->resultFile = root.getChildFile(".runtime").getChildFile(job->id + ".json");
    require(!batch.stage.exists() && batch.stage.createDirectory().wasOk(), "Could not prepare temporary stem output");
    try {
        if (chain.isObject()) writeChainSnapshot(chain["chainId"].toString(), job->snapshotFile);
        else {
            const auto sceneRender = buildSceneRenderState(*edit, batch.startBeat, explicitSceneId);
            captureNativeParameterState(true);
            require(te::EditFileOperations(*edit).writeToFile(job->snapshotFile, false), "Could not save export snapshot");
            writeSceneRenderMetadata(job->snapshotFile, sceneRender);
        }
        require(startStemWorker(*job), "Could not start stem worker");
    } catch (...) {
        cleanStemFiles(*job);
        throw;
    }
    const auto id = job->id;
    const auto total = (int)batch.targets.size();
    if (jobs.size() >= 10) jobs.erase(jobs.begin());
    jobs.push_back(std::move(job));
    return object({{"jobId", id}, {"total", total}});
}

bool Session::startStemWorker(Job& job) {
    auto& batch = *job.stems;
    const auto& target = batch.targets.at((size_t)batch.files.size());
    job.resultFile.deleteFile();
    job.started = Time::getMillisecondCounterHiRes();
    job.result = object({{"completed", batch.files.size()}, {"total", (int)batch.targets.size()}, {"trackName", target.name}});
    StringArray args{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
        "--render", job.snapshotFile.getFullPathName(), batch.stage.getChildFile(target.fileName).getFullPathName(),
        String(batch.seconds, 9), job.resultFile.getFullPathName(), root.getChildFile(".runtime/plugins.xml").getFullPathName(),
        String(batch.startSeconds, 9), batch.mode, target.id, String(batch.sampleRate), String(batch.bitDepth), batch.workerOptions};
    return job.process.start(args, 0);
}

void Session::cleanStemFiles(Job& job) {
    job.snapshotFile.deleteFile();
    if (job.stems->stage.isDirectory()) job.stems->stage.deleteRecursively();
}

void Session::collectStem(Job& job, const var& result) {
    auto& batch = *job.stems;
    const auto& target = batch.targets.at((size_t)batch.files.size());
    auto fail = [&](const String& error, bool cancelled = false) {
        job.result = object({{"ok", false}, {"error", error}, {"cancelled", cancelled}, {"completed", batch.files.size()},
            {"total", (int)batch.targets.size()}});
        cleanStemFiles(job);
        job.collected = true;
    };
    if (!(bool)result["ok"]) {
        const bool cancelled = (bool)result["cancelled"];
        fail(cancelled ? result["error"].toString() : target.name + ": " + result["error"].toString(), cancelled);
        return;
    }
    const auto frames = (int64)result["frames"];
    const bool matching = (int)result["sampleRate"] == batch.sampleRate && (int)result["bitDepth"] == batch.bitDepth
        && (int)result["channels"] == 2 && (bool)result["floatingPoint"] == batch.floatingPoint
        && result["audioFormat"].toString() == batch.audioFormat
        && frames > 0 && (batch.frames == 0 || batch.frames == frames);
    if (!matching || !batch.stage.getChildFile(target.fileName).existsAsFile()) {
        fail("Stem format or length did not match the batch");
        return;
    }
    batch.frames = frames;
    batch.files.add(object({{"trackId", target.id}, {"name", target.name}, {"kind", target.kind}, {"fileName", target.fileName},
        {"peak", result["peak"]}, {"rms", result["rms"]}, {"loudness", result["loudness"]}, {"peakWorkingSetBytes", result["peakWorkingSetBytes"]}}));
    if (batch.files.size() < (int)batch.targets.size()) {
        if (!startStemWorker(job)) fail("Could not start the next stem worker");
        return;
    }
    auto manifest = object({{"format", "ai-for-music-stems"}, {"version", 1}, {"mode", batch.mode},
        {"audioFormat", batch.audioFormat},
        {"startBeat", batch.startBeat}, {"endBeat", batch.endBeat}, {"tailSeconds", batch.tailSeconds},
        {"startSeconds", batch.startSeconds}, {"sampleRate", batch.sampleRate}, {"bitDepth", batch.bitDepth},
        {"floatingPoint", batch.floatingPoint}, {"channels", 2}, {"frames", batch.frames}, {"files", batch.files}});
    if (batch.rangeMarker.isObject()) manifest.getDynamicObject()->setProperty("marker", batch.rangeMarker);
    if (batch.playbackOrder.isObject()) manifest.getDynamicObject()->setProperty("playbackOrder", batch.playbackOrder);
    if (!batch.stage.getChildFile("stems.json").replaceWithText(JSON::toString(manifest, false))) {
        fail("Could not write the stem manifest");
        return;
    }
    std::error_code error;
    // Both directories are siblings. Publish the completed set in one rename.
    std::filesystem::rename(std::filesystem::path(batch.stage.getFullPathName().toWideCharPointer()),
        std::filesystem::path(batch.destination.getFullPathName().toWideCharPointer()), error);
    if (error) {
        fail("Could not publish the finished stem folder");
        return;
    }
    for (auto& file : batch.files)
        file.getDynamicObject()->setProperty("path", batch.destination.getChildFile(file["fileName"].toString()).getFullPathName());
    auto* output = manifest.getDynamicObject();
    output->setProperty("ok", true);
    output->setProperty("path", batch.destination.getFullPathName());
    output->setProperty("files", batch.files);
    job.result = manifest;
    cleanStemFiles(job);
    job.collected = true;
}

var Session::cancelExport(const String& id) {
    for (auto& job : jobs) if (job->id == id) {
        if (job->mix && !job->collected) {
            stopMixJob(*job);
            return true;
        }
        require((job->kind == "render" || job->stems || job->trackRender || job->slicePads) && !job->collected,
            "No running export for this job");
        if (job->process.isRunning() && !job->process.kill())
            require(!job->process.isRunning(), "Could not stop the render worker");
        if (job->stems) job->stems->cancelled = true;
        else if (job->trackRender) job->trackRender->cancelled = true;
        else if (job->slicePads) job->slicePads->cancelled = true;
        else job->resultFile.replaceWithText(JSON::toString(object({{"ok", false}, {"cancelled", true}, {"error", "Export cancelled"}})));
        updateJob(*job);
        return true;
    }
    throw std::runtime_error("Job not found");
}
}
