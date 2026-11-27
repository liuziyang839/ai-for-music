#include "SampleEditor.h"
#include "SampleEditorPlugin.h"
#include "SampleEditorTimeline.h"
#include "FollowActions.h"
#include "ProjectRecovery.h"
#include "ParallelRacks.h"
#include "BuiltinContinuity.h"

namespace afm {
using namespace juce;
namespace sampleEditor {
namespace {
constexpr int maxEdits = 128;
constexpr int syncFrames = 192000;

ValueTree stackFor(const te::WaveAudioClip& clip) { return clip.state.getChildWithName(stackType); }

File sourceOf(te::WaveAudioClip& clip) { return clip.getSourceFileReference().getFile(); }

te::WaveAudioClip& individual(te::Clip* clip) {
    auto* wave = dynamic_cast<te::WaveAudioClip*>(clip);
    require(wave && !wave->hasAnyTakes() && !takeStack(*wave).isValid(), "Sample editor requires an individual waveform clip");
    return *wave;
}

void requireEditableSample(te::WaveAudioClip& clip) {
    auto* track = dynamic_cast<te::AudioTrack*>(clip.getTrack());
    require(track && !clip.getClipSlot(), "Sample editing requires an arrangement clip");
    requireEditableClips(*track);
    require(!clip.edit.getTransport().isRecording(), "Stop recording before applying sample edits");
    require(!clip.getIsReversed() && !clip.isLooping() && !clip.getWarpTime() && !clip.effectsEnabled()
        && !clip.isUsingARA() && !clip.state.hasProperty("AFM_PITCH_STATE") && !clip.getAutoPitch()
        && (!clip.getAutoTempo() || warpState(clip).isValid()),
        "Sample editing requires a forward source without looping, clip effects, ARA or automatic source processing");
}

Target targetFor(te::WaveAudioClip& clip) {
    const auto state = stackFor(clip);
    const auto source = inspect(originalFile(clip));
    auto before = readStack(state, clip.edit);
    return {clip.itemID.toString(), source, state, before, before, sourceOf(clip), {}};
}

Range currentRange(const var& p, int frames) {
    const auto range = readRange(p, frames);
    require(range.length() > 0, "Choose a nonempty sample selection");
    return range;
}

bool renderSpace(const var& params, const char* key) {
    if (!params.hasProperty(key)) return false;
    const auto space = stringField(params, key);
    require(space == "original" || space == "render", String(key) + " must be original or render");
    return space == "render";
}

Array<te::Plugin*> masterSampleDevices(te::Edit& edit) {
    Array<te::Plugin*> devices;
    for (auto* slot : userPlugins(edit.getMasterPluginList())) {
        if (auto* rack = parallelRack(*slot)) {
            for (const auto& branch : parallelBranches(*rack)) devices.addArray(branch.devices);
        } else devices.add(slot);
    }
    return devices;
}

var describeDeviceSources(te::Edit& edit, te::AudioTrack* owner) {
    Array<var> sources;
    const auto append = [&](const String& trackId, const String& trackName, const Array<te::Plugin*>& devices) {
        for (auto* device : devices) if (const auto kind = offlineDeviceKind(*device); kind.isNotEmpty())
            sources.add(object({{"trackId", trackId}, {"trackName", trackName}, {"pluginId", device->itemID.toString()},
                {"name", device->getName()}, {"kind", kind}, {"bypassed", !device->isEnabled()}}));
    };
    if (owner) append(owner->itemID.toString(), owner->getName(), soundDevices(*owner));
    for (auto* track : te::getAudioTracks(edit))
        if (track != owner) append(track->itemID.toString(), track->getName(), soundDevices(*track));
    append("master", "Master", masterSampleDevices(edit));
    return sources;
}

te::Plugin::Ptr findSampleDevice(Session& session, const var& source) {
    require(source.isObject(), "fromDevice must contain trackId and pluginId");
    const auto pluginId = stringField(source, "pluginId");
    const auto trackId = stringField(source, "trackId");
    const auto devices = trackId == "master" ? masterSampleDevices(*session.edit) : soundDevices(*session.track(trackId));
    for (auto* device : devices) if (device->itemID.toString() == pluginId) return device;
    throw std::runtime_error("Sample device instance not found on that track");
}

Step requestStep(Session& session, String id, String op, Range range, var params, double rate, const File& folder,
                 const File& previousPaste = {}) {
    File paste = previousPaste;
    if (op == "paste") {
        require(params.isObject(), "Sample edit params must be an object");
        const auto rendered = renderSpace(params, "sourceSpace");
        if (params.hasProperty("sourceClipId")) {
            auto& source = individual(session.clip(stringField(params, "sourceClipId")));
            paste = rendered ? sourceOf(source) : originalFile(source);
            if (rendered) {
                const auto info = inspect(paste);
                const auto start = integerField(params, "sourceStart", 0, info.frames - 1);
                const auto end = integerField(params, "sourceEnd", start + 1, info.frames);
                const auto mode = params.hasProperty("mode") ? stringField(params, "mode") : String("insert");
                require(mode == "insert" || mode == "overwrite", "Paste mode must be insert or overwrite");
                auto reader = readerFor(paste);
                paste = freezePasteSource(*reader, {start, end}, folder);
                params = object({{"sourceStart", 0}, {"sourceEnd", end - start}, {"mode", mode}, {"sourceSpace", "render"}});
            }
        }
        require(paste != File(), "Paste requires sourceClipId");
    }
    return readStep(std::move(id), std::move(op), range, params, paste, rate);
}

bool needsOfflineProcessing(const Step& step) {
    return step.enabled && (step.op == "pitch_shift" || step.op == "time_stretch" || step.op == "plugin"
        || step.pasteFrames > syncFrames);
}

var mergedParams(const Step& step, const var& patch) {
    require(patch.isObject(), "Sample edit params must be an object");
    auto merged = object({});
    auto* fields = merged.getDynamicObject();
    for (const auto& entry : step.params.getDynamicObject()->getProperties()) fields->setProperty(entry.name, entry.value);
    if (step.op == "paste") {
        if (patch.hasProperty("sourceClipId")) fields->removeProperty("sourceSpace");
        else if (patch.hasProperty("sourceSpace"))
            require(renderSpace(patch, "sourceSpace") == renderSpace(step.params, "sourceSpace"),
                "Changing paste sourceSpace requires sourceClipId");
    }
    if (step.op == "normalize" && patch.hasProperty("mode")) {
        if (patch["mode"].toString() == "lufs") fields->removeProperty("targetDb");
        else {
            fields->removeProperty("targetLufs");
            fields->removeProperty("truePeakDb");
        }
    }
    if (step.op == "plugin" && (patch.hasProperty("builtin") != patch.hasProperty("pluginId"))) {
        const Identifier key(patch.hasProperty("builtin") ? "builtin" : "pluginId");
        if (patch[key] != step.params[key])
            require(patch.hasProperty("state"), "Supply state when changing the sample plugin");
        fields->removeProperty(key == Identifier("builtin") ? "pluginId" : "builtin");
    }
    if (step.op == "plugin" && patch.hasProperty("state")) {
        fields->removeProperty("deviceParameters");
        fields->removeProperty("deviceMix");
    }
    for (const auto& entry : patch.getDynamicObject()->getProperties()) {
        const bool removable = (step.op == "plugin" && entry.name == Identifier("tailSeconds"))
            || (step.op == "normalize" && entry.name == Identifier("truePeakDb"));
        if (removable && (entry.value.isVoid() || entry.value.isUndefined())) fields->removeProperty(entry.name);
        else fields->setProperty(entry.name, entry.value);
    }
    return merged;
}

bool needsWorker(const Target& target) {
    if (target.source.frames > syncFrames) return true;
    return std::any_of(target.after.begin(), target.after.end(), needsOfflineProcessing);
}

ValueTree makeStack(const Target& target, const File& folder) {
    ValueTree stack(stackType);
    stack.setProperty(sourceProperty, mediaPath(target.source.file, folder), nullptr);
    if (target.output != target.source.file) stack.setProperty(cacheProperty, mediaPath(target.output, folder), nullptr);
    if (const auto metadata = renderMetadataFile(target.output, target.after); metadata != File())
        stack.setProperty("AFM_SAMPLE_META", mediaPath(metadata, folder), nullptr);
    stack.setProperty("rate", target.source.rate, nullptr);
    stack.setProperty("sourceFrames", target.source.frames, nullptr);
    stack.setProperty("renderFrames", outputFrames(target.source.frames, plan(target.after, target.source.frames)), nullptr);
    for (const auto& step : target.after) {
        ValueTree state(stepType);
        const auto description = describeStep(step);
        for (const auto& field : description.getDynamicObject()->getProperties()) {
            const bool structured = field.name == Identifier("params") || field.name == Identifier("result");
            state.setProperty(field.name, structured ? var(JSON::toString(field.value, true)) : field.value, nullptr);
        }
        if (step.pasteFile != File()) {
            state.setProperty(pasteProperty, mediaPath(step.pasteFile, folder), nullptr);
            state.setProperty("pasteFrames", step.pasteFrames, nullptr);
        }
        stack.appendChild(state, nullptr);
    }
    return stack;
}

struct Publication {
    te::WaveAudioClip& clip;
    const Target& target;
    ValueTree stack;
    std::optional<Timeline> timeline;
};

var publish(Session& session, RenderJob& data) {
    require(session.edit->state == data.editState && session.projectFolder == data.folder, "Project changed while rendering samples");
    if (data.allCopies) {
        std::set<String> expected, current;
        for (const auto& target : data.targets) expected.insert(target.id);
        for (auto* track : te::getAudioTracks(*session.edit)) for (auto* item : track->getClips())
            if (auto* wave = dynamic_cast<te::WaveAudioClip*>(item); wave && originalFile(*wave) == data.targets.front().source.file)
                current.insert(item->itemID.toString());
        require(current == expected, "Clips sharing the sample source changed during rendering");
    }
    std::vector<Publication> publications;
    for (const auto& target : data.targets) {
        auto& clip = individual(session.clip(target.id));
        requireEditableSample(clip);
        require(stackFor(clip) == target.oldStack && originalFile(clip) == target.source.file && sourceOf(clip) == target.current,
            "Sample source or edit list changed while rendering");
        const auto current = readStack(target.oldStack, clip.edit);
        require(std::ranges::equal(current, target.before, [](const Step& a, const Step& b) { return a.pasteFile == b.pasteFile; }),
            "Sample clipboard references changed while rendering");
        auto stack = makeStack(target, data.folder);
        auto publication = Publication{clip, target, stack, {}};
        const auto before = plan(target.before, target.source.frames);
        const auto after = plan(target.after, target.source.frames);
        const auto changesLength = [](const Splices& splices) {
            return std::any_of(splices.begin(), splices.end(), [](const auto& splice) { return splice.removed != splice.inserted; });
        };
        if (changesLength(before) || changesLength(after)) {
            const auto base = originalTimeline(clip, target.oldStack, target.source.rate, before);
            stack.setProperty("baseTimeline", JSON::toString(base.encode(), true), nullptr);
            publication.timeline = base;
            publication.timeline->transform(after, target.source.rate);
            publication.timeline->position(clip, target.source.rate);
        }
        publications.push_back(std::move(publication));
    }
    Array<var> updated;
    var result;
    auto* undo = &session.edit->getUndoManager();
    if (session.builtinContinuity && std::any_of(publications.begin(), publications.end(),
        [](const auto& entry) { return entry.target.current != entry.target.output; }))
        session.builtinContinuity->arm();
    for (auto& entry : publications) {
        auto& clip = entry.clip;
        const auto& target = entry.target;
        if (entry.timeline) {
            entry.timeline->apply(clip, target.source.rate);
            entry.stack.setProperty("appliedTimeline",
                JSON::toString(Timeline::capture(clip, target.source.rate).encode(), true), nullptr);
        }
        if (target.oldStack.isValid()) clip.state.removeChild(target.oldStack, undo);
        if (!target.after.empty()) clip.state.appendChild(entry.stack, undo);
        if (sourceOf(clip) != target.output)
            clip.state.setProperty(te::IDs::source, mediaPath(target.output, data.folder), undo);
        if (target.id == data.clipId) result = describeClip(clip);
        updated.add(target.id);
    }
    result.getDynamicObject()->setProperty("updatedClipIds", updated);
    return result;
}
}

bool changesStack(const String& method) {
    return method == "sample.edit" || method == "sample.update" || method == "sample.remove" || method == "sample.clear";
}

var describeClip(te::WaveAudioClip& clip, const Session* session) {
    const auto state = stackFor(clip);
    const auto original = originalFile(clip), current = sourceOf(clip);
    auto rate = (double)state["rate"];
    auto frames = (int64)state["sourceFrames"], rendered = (int64)state["renderFrames"];
    if (!state.isValid() && current.existsAsFile()) {
        const auto info = te::AudioFile(clip.edit.engine, current).getInfo();
        rate = info.sampleRate;
        frames = rendered = info.lengthInSamples;
    }
    Array<var> steps;
    for (const auto& step : state) if (step.hasType(stepType))
    {
        auto item = object({{"id", step["id"]}, {"op", step["op"]}, {"start", (int)step["start"]}, {"end", (int)step["end"]},
            {"params", JSON::parse(step["params"].toString())}, {"enabled", (bool)step["enabled"]}});
        if (step.hasProperty(pasteProperty)) item.getDynamicObject()->setProperty("pasteSourcePath",
            te::SourceFileReference::findFileFromString(clip.edit, step[pasteProperty].toString()).getFullPathName());
        if (step.hasProperty("result")) item.getDynamicObject()->setProperty("result", JSON::parse(step["result"].toString()));
        if (step.hasProperty("deviceName")) item.getDynamicObject()->setProperty("deviceName", step["deviceName"]);
        steps.add(item);
    }
    auto result = object({{"clipId", clip.itemID.toString()}, {"sampleEdits", steps}, {"sourcePath", original.getFullPathName()},
        {"renderPath", current.getFullPathName()}, {"sourceSampleRate", rate}, {"sourceLength", frames},
        {"renderLength", rendered}, {"renderStatus", current.existsAsFile() ? "ready" : "missing"}});
    if (session) session->describeSampleJob(clip.itemID.toString(), *result.getDynamicObject());
    return result;
}

void RenderJob::render() {
    if (previewStep) {
        // Repeated requests cancel earlier previews. Hold a single decode buffer
        // and child at a time even before the cancelled worker has returned.
        static std::mutex previewWorker;
        const std::scoped_lock guard(previewWorker);
        require(!cancelled.load(), "Sample preview cancelled");
        const auto& target = targets.front();
        const auto audio = preview(target.source, target.current, target.before, *previewStep, previewFile.getParentDirectory(),
            [&](double value) {
            require(!cancelled.load(), "Sample preview cancelled");
            progress.store(value);
        });
        require(!cancelled.load(), "Sample preview cancelled");
        writeWav(previewFile, audio.audio, audio.rate);
        return;
    }
    for (size_t i = 0; i < targets.size(); ++i) {
        auto& target = targets[i];
        require(!cancelled.load(), "Sample render cancelled");
        target.output = cachedRender(target.source, target.after, folder.getChildFile("media/edits"), [&](double value) {
            require(!cancelled.load(), "Sample render cancelled");
            progress.store((i + value) / targets.size());
        });
        progress.store((i + .99) / targets.size());
    }
}
}

void Session::describeSampleJob(const String& id, DynamicObject& result) const {
    for (auto it = jobs.rbegin(); it != jobs.rend(); ++it) {
        const auto& job = **it;
        if (!job.sampleRender || job.sampleRender->previewStep || job.sampleRender->editState != edit->state) continue;
        if (std::none_of(job.sampleRender->targets.begin(), job.sampleRender->targets.end(), [&](const auto& t) { return t.id == id; })) continue;
        if (!job.collected) {
            result.setProperty("renderStatus", "rendering");
            result.setProperty("jobId", job.id);
            return;
        }
        break;
    }
    if (const auto error = sampleRenderErrors.find(id); error != sampleRenderErrors.end()) {
        result.setProperty("renderStatus", "error");
        result.setProperty("renderError", error->second);
    }
}

void Session::startSamplePlayback(std::unique_ptr<AudioFormatReader> reader, int start, int end, bool loop, File temporary) {
    auto& devices = engine.getDeviceManager().deviceManager;
    require(devices.getCurrentAudioDevice() != nullptr, "No audio output for sample playback");
    stopTakePreview();
    if (!takePreviewThread.isThreadRunning()) takePreviewThread.startThread();
    const auto rate = reader->sampleRate;
    takePreviewSource = std::make_unique<AudioFormatReaderSource>(
        new AudioSubsectionReader(reader.release(), start, end - start, true), true);
    takePreviewSource->setLooping(loop);
    takePreview.setSource(takePreviewSource.get(), 16384, &takePreviewThread, rate, 2);
    takePreview.setGain(0.5f);
    takePreviewPlayer.setSource(&takePreview);
    devices.addAudioCallback(&takePreviewPlayer);
    samplePreviewActive = true;
    samplePreviewFile = temporary;
    takePreview.start();
}

bool Session::isSampleJob(const String& id) const {
    return std::any_of(jobs.begin(), jobs.end(), [&](const auto& job) { return job->id == id && job->sampleRender; });
}

var Session::cancelSampleJob(const String& id) {
    for (auto& job : jobs) if (job->id == id && job->sampleRender) {
        require(!job->collected, "Sample job has already finished");
        job->sampleRender->cancelled.store(true);
        return true;
    }
    throw std::runtime_error("Sample job not found");
}

void Session::stopSampleJobs() {
    for (auto& job : jobs) if (job->sampleRender && !job->collected) {
        job->sampleRender->cancelled.store(true);
        job->sampleRender->worker.wait();
        updateSampleJob(*job);
    }
    for (auto& job : jobs) if (job->sampleRender) job->sampleRender->editState = ValueTree();
}

void Session::updateSampleJob(Job& job) {
    using namespace sampleEditor;
    auto& data = *job.sampleRender;
    if (data.worker.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    bool transaction = false;
    try {
        data.worker.get();
        require(!data.cancelled.load(), "Sample render cancelled");
        require(edit && data.editState == edit->state, "Project changed while rendering samples");
        if (data.previewStep) {
            auto reader = readerFor(data.previewFile);
            const auto length = (int)reader->lengthInSamples;
            startSamplePlayback(std::move(reader), 0, length, false, data.previewFile);
            job.result = object({{"ok", true}, {"clipId", data.clipId}, {"playing", true}, {"frames", length}});
            if (data.previewStep->result.isObject())
                job.result.getDynamicObject()->setProperty("result", data.previewStep->result);
        } else {
            auto& undo = edit->getUndoManager();
            undo.beginNewTransaction(data.method);
            transaction = true;
            job.result = publish(*this, data);
            settleClipOrder(*edit);
            publishFollowActionPlan(*edit);
            undo.beginNewTransaction();
            ++revision;
            syncHeaderDirty = true;
            if (recovery) recovery->edited = true;
            job.result.getDynamicObject()->setProperty("ok", true);
        }
    } catch (const std::exception& error) {
        if (transaction) {
            edit->getUndoManager().undoCurrentTransactionOnly();
            edit->getUndoManager().beginNewTransaction();
        }
        data.previewFile.deleteFile();
        job.result = object({{"ok", false}, {"cancelled", data.cancelled.load()}, {"error", String::fromUTF8(error.what())}});
    }
    job.collected = true;
    if (!data.previewStep && edit && data.editState == edit->state) {
        std::set<String> targets;
        for (const auto& target : data.targets) {
            targets.insert(target.id);
            if (!(bool)job.result["ok"] && !(bool)job.result["cancelled"])
                sampleRenderErrors[target.id] = job.result["error"].toString();
        }
        for (auto* track : te::getAudioTracks(*edit)) for (auto* item : track->getClips())
            if (targets.contains(item->itemID.toString())) markStateDirty(item->state);
    }
    data.targets.clear();
}

var Session::executeSampleEditor(const String& method, const var& p) {
    using namespace sampleEditor;
    if (method == "sample.plugin_targets") return offlinePluginTargets(engine);
    if (method == "sample.preview_stop") {
        for (auto& job : jobs) if (job->sampleRender && job->sampleRender->previewStep && !job->collected)
            job->sampleRender->cancelled.store(true);
        if (samplePreviewActive) stopTakePreview();
        return true;
    }
    auto& wave = individual(clip(stringField(p, "clipId")));
    if (method == "sample.device_sources") return describeDeviceSources(*edit, dynamic_cast<te::AudioTrack*>(wave.getTrack()));
    const auto id = wave.itemID.toString();
    const auto file = sourceOf(wave);
    if (method == "sample.get") return sampleEditor::describeClip(wave, this);
    if (changesStack(method) || method == "sample.preview") {
        const bool isPreview = method == "sample.preview";
        if (!isPreview) requireEditableSample(wave);
        for (auto& job : jobs) if (job->sampleRender && !job->collected) {
            if (job->sampleRender->previewStep && isPreview) job->sampleRender->cancelled.store(true);
            if (!job->sampleRender->previewStep && !isPreview) throw std::runtime_error("Wait for the running sample render");
        }
        auto data = std::make_shared<RenderJob>();
        data->method = method; data->clipId = id; data->folder = projectFolder; data->editState = edit->state;
        data->targets.push_back(targetFor(wave));
        const auto source = data->targets.front().source;
        const auto makeEdit = [&](const String& editId) {
            const auto op = stringField(p, "op");
            auto params = p.hasProperty("params") ? p["params"] : object({});
            Range range;
            if (renderSpace(p, "space")) {
                const auto splices = plan(data->targets.front().before, source.frames);
                range = originalRange(readRange(p, outputFrames(source.frames, splices)), source.frames, splices);
            } else range = readRange(p, source.frames);
            String deviceName;
            if (op == "plugin" && params.hasProperty("fromDevice")) {
                require(range.length() > 0, "Choose a nonempty sample selection");
                auto device = findSampleDevice(*this, params["fromDevice"]);
                deviceName = device->getName();
                params = captureOfflineDevice(*device, params);
            }
            auto step = requestStep(*this, editId, op, range, params, source.rate, projectFolder);
            step.deviceName = deviceName;
            return step;
        };
        bool background = false;
        if (isPreview) {
            data->previewStep = makeEdit({});
            resolveOfflinePlugin(*data->previewStep, engine);
            const auto& target = data->targets.front();
            const auto& step = *data->previewStep;
            background = target.source.frames > syncFrames || needsOfflineProcessing(step);
            data->previewFile = root.getChildFile(".runtime/sample-previews").getChildFile(Uuid().toString() + ".wav");
        } else if (method == "sample.edit") {
            const auto scope = p.hasProperty("scope") ? stringField(p, "scope") : String("clip");
            require(scope == "clip" || scope == "all", "Sample edit scope must be clip or all");
            data->allCopies = scope == "all";
            if (data->allCopies)
                for (auto* track : te::getAudioTracks(*edit)) for (auto* candidate : track->getClips())
                    if (auto* other = dynamic_cast<te::WaveAudioClip*>(candidate);
                        other && other != &wave && originalFile(*other) == source.file) {
                        requireEditableSample(individual(other));
                        data->targets.push_back(targetFor(*other));
                    }
            const auto step = makeEdit(Uuid().toString());
            for (auto& target : data->targets) {
                require(target.after.size() < maxEdits, "A sample edit list can contain at most 128 steps");
                target.after.push_back(step);
            }
        } else {
            auto& target = data->targets.front();
            if (method == "sample.clear") target.after.clear();
            else {
                const auto stepId = stringField(p, "id");
                auto first = std::find_if(target.after.begin(), target.after.end(), [&](const auto& step) { return step.id == stepId; });
                require(first != target.after.end(), "Sample edit ID not found");
                if (method == "sample.remove") target.after.erase(first);
                else {
                    require(p.hasProperty("params") || p.hasProperty("enabled"), "Supply sample params or enabled");
                    if (p.hasProperty("params")) {
                        const auto params = mergedParams(*first, p["params"]);
                        auto next = requestStep(*this, first->id, first->op, first->range, params, source.rate,
                            projectFolder, first->pasteFile);
                        if (!p["params"].hasProperty("state")) next.deviceName = first->deviceName;
                        next.enabled = first->enabled;
                        *first = std::move(next);
                    }
                    if (p.hasProperty("enabled")) first->enabled = boolField(p, "enabled");
                }
            }
        }
        if (!isPreview) {
            int64 totalFrames = 0;
            for (auto& target : data->targets) {
                for (auto& step : target.after) resolveOfflinePlugin(step, engine);
                if (std::none_of(target.after.begin(), target.after.end(), [](const auto& step) { return step.enabled && step.op == "plugin"; }))
                    plan(target.after, target.source.frames);
                background |= needsWorker(target);
                totalFrames += target.source.frames;
            }
            background |= totalFrames > syncFrames;
        }
        if (background) {
            auto job = std::make_unique<Job>();
            job->id = Uuid().toString();
            job->kind = isPreview ? "sample.preview" : "sample.render";
            job->sampleRender = data;
            data->worker = std::async(std::launch::async, [render = data.get()] { render->render(); });
            const auto jobId = job->id;
            jobs.push_back(std::move(job));
            if (!isPreview)
                for (const auto& target : data->targets) {
                    sampleRenderErrors.erase(target.id);
                    markStateDirty(clip(target.id)->state);
                }
            return object({{"clipId", id}, {"jobId", jobId}, {"renderStatus", "rendering"}});
        }
        if (!isPreview) {
            data->render();
            auto result = publish(*this, *data);
            for (const auto& target : data->targets) sampleRenderErrors.erase(target.id);
            return result;
        }
        bool playing = false;
        const ScopeGuard cleanup([&] { if (!playing) data->previewFile.deleteFile(); });
        data->render();
        auto reader = readerFor(data->previewFile);
        const auto length = (int)reader->lengthInSamples;
        startSamplePlayback(std::move(reader), 0, length, false, data->previewFile);
        playing = true;
        auto response = object({{"clipId", id}, {"playing", true}, {"frames", length}});
        if (data->previewStep->result.isObject()) response.getDynamicObject()->setProperty("result", data->previewStep->result);
        return response;
    }
    if (method == "sample.peaks") {
        const auto start = integerField(p, "startSample", 0, 33554432);
        const auto end = integerField(p, "endSample", start + 1, 33554432);
        const auto width = integerField(p, "width", 1, 65536);
        const auto channel = p.hasProperty("channel") ? integerField(p, "channel", 0, 1) : -1;
        const auto key = file.getFullPathName() + ":" + String(file.getSize()) + ":" + String(file.getLastModificationTime().toMilliseconds())
            + ":" + String(start) + ":" + String(end) + ":" + String(width) + ":" + String(channel);
        if (const auto found = samplePeakCache.find(key); found != samplePeakCache.end()) return found->second;
        auto reader = readerFor(file);
        require(end <= reader->lengthInSamples && channel < (int)reader->numChannels, "Sample waveform range or channel exceeds the source");
        auto result = peaks(*reader, {start, end}, width, channel);
        if (samplePeakCache.size() >= 32) samplePeakCache.erase(samplePeakCache.begin());
        samplePeakCache.emplace(key, result);
        return result;
    }
    auto reader = readerFor(file);
    require(reader->lengthInSamples <= 33554432, "Sample audio exceeds the frame limit");
    const sampleEditor::Source source{file, reader->sampleRate, (int)reader->lengthInSamples, (int)reader->numChannels};
    if (method == "sample.zero_crossing")
        return zeroCrossing(*reader, integerField(p, "sample", 0, source.frames), stringField(p, "direction"));
    const auto range = currentRange(p, source.frames);
    if (method == "sample.measure") return measureSelection(*reader, range);
    if (method == "sample.audition") {
        const bool loop = p.hasProperty("loop") && boolField(p, "loop");
        for (auto& job : jobs) if (job->sampleRender && job->sampleRender->previewStep && !job->collected)
            job->sampleRender->cancelled.store(true);
        startSamplePlayback(std::move(reader), range.start, range.end, loop, {});
        return object({{"clipId", id}, {"playing", true}, {"loop", loop}, {"frames", range.length()}});
    }
    if (method == "sample.export") {
        const auto path = stringField(p, "path");
        const auto file = projectFolder.getChildFile(path);
        require(File::isAbsolutePath(path) || file.isAChildOf(projectFolder), "Sample export path must stay within the project");
        auto format = audioExportFormat(p, 24, "sample export", 48000);
        if (!p.hasProperty("sampleRate") && (format.name == "wav" || format.name == "aiff" || format.name == "flac"))
            format.sampleRate = (int)source.rate;
        return exportSelection(*reader, range, file, format);
    }
    if (method == "sample.to_clip") {
        require(!edit->getTransport().isRecording(), "Stop recording before creating a sample clip");
        auto* target = p.hasProperty("trackId") ? track(stringField(p, "trackId")) : dynamic_cast<te::AudioTrack*>(wave.getTrack());
        require(target && !isMixerTrack(*target), "Choose an audio track for the new clip");
        requireEditableClips(*target);
        const auto timeline = Timeline::capture(wave, source.rate);
        const auto start = p.hasProperty("beat") ? beatTime(*edit, numberField(p, "beat", 0, 1000000))
            : std::max(te::TimePosition{}, timeline.timeAt(wave, range.start, source.rate));
        const auto end = start + te::TimeDuration::fromSeconds(range.length() / source.rate);
        require(end <= te::Edit::getMaximumEditEnd() && end - start >= te::Clip::minimumLength,
            "Sample selection is outside the supported clip length");
        const auto selection = projectFolder.getChildFile("Assets").getChildFile("Sample-" + Uuid().toString() + ".wav");
        writeWav(selection, readAudio(*reader, range), source.rate);
        const auto created = target->insertWaveClip(wave.getName() + " selection", selection, {{start, end}, {}}, false);
        if (!created) selection.deleteFile();
        require(created != nullptr, "Cannot create sample clip");
        return object({{"clipId", created->itemID.toString()}, {"trackId", target->itemID.toString()}});
    }
    throw std::runtime_error("Unknown sample editor command");
}
}
