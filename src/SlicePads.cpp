#include "SlicePads.h"
#include "Commands.h"
#include "DrumRack.h"
#include <filesystem>

namespace afm {
using namespace juce;
namespace {
String padNumber(int index) { return String(index + 1).paddedLeft('0', 2); }
File padFile(const File& folder, int index) { return folder.getChildFile("Slice-" + padNumber(index) + ".wav"); }

void deletePadFolder(const File& folder, int count) {
    // Only remove files created by this job.
    for (int i = 0; i < count; ++i) padFile(folder, i).deleteFile();
    folder.deleteFile();
}

void writeClipSnapshot(te::WaveAudioClip& clip, const File& source, const File& file) {
    auto& edit = clip.edit;
    ValueTree state(te::IDs::EDIT);
    state.copyPropertiesFrom(edit.state, nullptr);
    state.appendChild(edit.tempoSequence.getState().createCopy(), nullptr);
    ValueTree track(te::IDs::TRACK);
    track.setProperty(te::IDs::id, clip.getTrack()->itemID.toVar(), nullptr);
    auto audio = clip.state.createCopy();
    audio.setProperty(te::IDs::source, source.getFullPathName(), nullptr);
    audio.setProperty(te::IDs::mute, false, nullptr);
    track.appendChild(audio, nullptr);
    state.appendChild(track, nullptr);
    auto xml = state.createXml();
    require(xml && xml->writeTo(file), "Could not save the slice render snapshot");
}
}

String transientSourceVersion(const File& file) {
    return String::toHexString(file.getFullPathName().hashCode64()) + ":" + String(file.getSize())
        + ":" + String(file.getLastModificationTime().toMilliseconds());
}

void writeSlicePadFiles(AudioFormatReader& audio, const File& folder, const String& frameCounts) {
    const auto counts = StringArray::fromTokens(frameCounts, ",", "");
    require(counts.size() >= 3 && counts.size() <= drumPadLimit + 1
        && audio.usesFloatingPointData && (audio.numChannels == 1 || audio.numChannels == 2) && audio.bitsPerSample == 32
        && audio.sampleRate == slicePadSampleRate, "Unexpected slice render format");
    WavAudioFormat wav;
    const auto options = AudioFormatWriterOptions{}.withSampleRate(audio.sampleRate).withNumChannels((int)audio.numChannels)
        .withBitsPerSample(32).withSampleFormat(AudioFormatWriterOptions::SampleFormat::floatingPoint);
    int64 first = counts[0].getIntValue();
    require(first >= 0 && first < offlineRenderBlockSize, "Invalid slice render start");
    for (int i = 1; i < counts.size(); ++i) {
        const int count = counts[i].getIntValue();
        require(count >= drumPadMinFrames && count <= drumPadMaxSeconds * audio.sampleRate
            && first + count <= audio.lengthInSamples, "Slice render length did not match the preview");
        std::unique_ptr<OutputStream> stream = padFile(folder, i - 1).createOutputStream();
        require(stream != nullptr, "Could not create a drum slice file");
        auto writer = wav.createWriterFor(stream, options);
        require(writer && writer->writeFromAudioReader(audio, first, count), "Could not write a drum slice");
        first += count;
    }
    require(first == audio.lengthInSamples, "Slice render length did not match the preview");
}

var Session::startSlicePads(te::WaveAudioClip& source, const var& plan) {
    require(!edit->getTransport().isPlaying(), "Stop playback before rendering drum slices");
    for (const auto& job : jobs) require(job->collected, "Another scan or render is still running");
    require(te::getAudioTracks(*edit).size() < 128, "Prototype track limit reached");
    auto job = std::make_unique<Job>();
    job->id = Uuid().toString();
    job->kind = "track_render";
    job->slicePads = std::make_unique<SlicePads>();
    auto& batch = *job->slicePads;
    batch.project = projectFolder;
    batch.source = source.getCurrentSourceFile();
    batch.sourceClipId = source.itemID.toString();
    batch.sourceVersion = plan["sourceVersion"].toString();
    batch.name = source.getName().substring(0, 110) + String::fromUTF8(" · 切片");
    batch.plan = plan;
    batch.revision = revision;

    const auto startFrame = std::llround(source.getPosition().getStart().inSeconds() * slicePadSampleRate);
    // Use the mix renderer's block boundaries so the Warp node processes the same tempo segments.
    const auto prelude = startFrame % offlineRenderBlockSize;
    const auto start = (double)(startFrame - prelude) / slicePadSampleRate;
    StringArray counts{String((int)prelude)};
    int64 frames = prelude;
    const auto& pads = *plan["pads"].getArray();
    for (const auto& pad : pads) {
        const int count = pad["frames"];
        counts.add(String(count));
        frames += count;
    }
    const auto assets = projectFolder.getChildFile("Assets/Drums");
    require(assets.createDirectory().wasOk(), "Could not prepare the drum assets folder");
    const auto free = assets.getBytesFreeOnVolume();
    require(free < 0 || free >= frames * 16 + 1048576, "Not enough free space for rendering drum slices");
    auto name = File::createLegalFileName(source.getName()).trim().substring(0, 60);
    if (name.isEmpty()) name = "Audio";
    batch.destination = assets.getNonexistentChildFile("Slices-" + name + "-" + job->id.substring(0, 8), "", false);
    batch.stage = assets.getChildFile(".afm-slices-" + job->id);
    require(!batch.stage.exists() && batch.stage.createDirectory().wasOk(), "Could not prepare slice render files");
    job->snapshotFile = projectFolder.getChildFile("render-" + job->id + ".tracktionedit");
    job->resultFile = root.getChildFile(".runtime").getChildFile(job->id + ".json");
    job->result = object({{"operation", "slice_pads"}, {"sourceClipId", batch.sourceClipId},
        {"trackName", batch.name}, {"padCount", pads.size()}});
    try {
        writeClipSnapshot(source, batch.source, job->snapshotFile);
        StringArray args{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(),
            "--render", job->snapshotFile.getFullPathName(), batch.stage.getChildFile("render.wav").getFullPathName(),
            String((double)frames / slicePadSampleRate, 12), job->resultFile.getFullPathName(),
            root.getChildFile(".runtime/plugins.xml").getFullPathName(), String(start, 12),
            "clip_pads", counts.joinIntoString(","), String(slicePadSampleRate), "32"};
        require(job->process.start(args, 0), "Could not start the slice render worker");
    } catch (...) {
        cleanSlicePadFiles(*job);
        throw;
    }
    const auto id = job->id;
    if (jobs.size() >= 10) jobs.erase(jobs.begin());
    jobs.push_back(std::move(job));
    return id;
}

void Session::cleanSlicePadFiles(Job& job) {
    job.snapshotFile.deleteFile();
    job.resultFile.deleteFile();
    const auto& batch = *job.slicePads;
    batch.stage.getChildFile("render.wav").deleteFile();
    deletePadFolder(batch.stage, (int)batch.plan["sliceCount"]);
}

void Session::collectSlicePads(Job& job, const var& result) {
    const auto& batch = *job.slicePads;
    auto fail = [&](const String& message) {
        auto* status = job.result.getDynamicObject();
        status->setProperty("ok", false);
        status->setProperty("error", message);
        status->setProperty("cancelled", batch.cancelled);
        cleanSlicePadFiles(job);
        job.collected = true;
    };
    if (!(bool)result["ok"]) { fail(result["error"].toString()); return; }
    if (projectFolder != batch.project || revision != batch.revision || edit->getTransport().isPlaying()
        || edit->getTransport().isRecording()) {
        fail("Project changed during the slice render; start it again"); return;
    }
    if (!batch.source.existsAsFile() || transientSourceVersion(batch.source) != batch.sourceVersion) {
        fail("Audio source changed; detect transients again"); return;
    }
    if (!batch.stage.getChildFile("render.wav").deleteFile() || batch.destination.exists()) {
        fail("Could not publish the rendered drum slices"); return;
    }
    std::error_code error;
    std::filesystem::rename(std::filesystem::path(batch.stage.getFullPathName().toWideCharPointer()),
        std::filesystem::path(batch.destination.getFullPathName().toWideCharPointer()), error);
    if (error) { fail("Could not publish the rendered drum slices"); return; }

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("audio.slice_pads");
    try {
        auto* source = clip(batch.sourceClipId);
        auto& owner = *track(source->getTrack()->itemID.toString());
        auto target = edit->insertNewAudioTrack(te::TrackInsertPoint(owner, false), nullptr);
        require(target != nullptr, "Could not create the sliced drum track");
        target->setName(batch.name);
        target->setColour(owner.getColour());
        target->state.setProperty("AFM_KIND", "instrument", &undo);
        target->state.setProperty(outputRouteProperty, owner.state.getProperty(outputRouteProperty, "master"), &undo);
        if (auto* volume = owner.getVolumePlugin()) {
            auto* newVolume = target->getVolumePlugin();
            newVolume->setSliderPos((float)volume->state.getProperty("AFM_STATIC_VOLUME", volume->volParam->getCurrentExplicitValue()));
            newVolume->setPan((float)volume->state.getProperty("AFM_STATIC_PAN", volume->panParam->getCurrentExplicitValue()));
            newVolume->setPanLaw(volume->getPanLaw());
            seedParameterState(*newVolume);
        }
        if (owner.isSolo(false)) target->state.setProperty(te::IDs::solo, true, &undo);
        const auto trackId = target->itemID.toString();
        executePlugins("plugin.builtin", object({{"trackId", trackId}, {"type", drumRackType}}));
        const auto& pads = *batch.plan["pads"].getArray();
        const double start = pads.getFirst()["startBeat"];
        Array<var> notes;
        for (int i = 0; i < pads.size(); ++i) {
            const auto& pad = pads[i];
            executeDrumRack("drum.pad_set", object({{"trackId", trackId}, {"note", pad["note"]},
                {"path", padFile(batch.destination, i).getFullPathName()}, {"name", String::fromUTF8("切片 ") + padNumber(i)}}));
            notes.add(object({{"pitch", pad["note"]}, {"startBeat", (double)pad["startBeat"] - start},
                {"lengthBeats", (double)pad["endBeat"] - (double)pad["startBeat"]}, {"velocity", 127}}));
        }
        const auto midi = executeClips("midi.add", object({{"trackId", trackId}, {"name", batch.name}, {"startBeat", start},
            {"lengthBeats", (double)pads.getLast()["endBeat"] - start}, {"notes", notes}}));
        if ((bool)batch.plan["muteSource"]) source->setMuted(true);
        syncTrackOutputs(*edit);
        settleClipOrder(*edit);
        auto* status = job.result.getDynamicObject();
        status->setProperty("ok", true);
        status->setProperty("trackId", trackId);
        status->setProperty("clipId", midi["clipId"]);
        status->setProperty("sourceMuted", source->isMuted());
        status->setProperty("sampleRate", slicePadSampleRate);
        status->setProperty("path", batch.destination.getFullPathName());
        ++revision;
        undo.beginNewTransaction();
        cleanSlicePadFiles(job);
        job.collected = true;
    } catch (const std::exception& ex) {
        undo.undoCurrentTransactionOnly();
        undo.beginNewTransaction();
        syncTrackOutputs(*edit);
        deletePadFolder(batch.destination, (int)batch.plan["sliceCount"]);
        fail(String(ex.what()));
    }
}
}
