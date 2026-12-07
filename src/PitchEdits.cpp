#include "Commands.h"
#include "PitchEdits.h"
#include "BuiltinContinuity.h"
#include "MidiTools.h"
#include "Warp.h"

namespace afm {
using namespace juce;
namespace {
const StringArray properties{"AFM_PITCH_STATE", "AFM_PITCH_VERSION", "AFM_PITCH_CACHE_VERSION", "AFM_PITCH_CACHE",
    "AFM_PITCH_SOURCE", "AFM_PITCH_SOURCE_SIZE", "AFM_PITCH_SOURCE_MODIFIED", "AFM_PITCH_SOURCE_SHA256", "AFM_PITCH_WARNING", "source"};

ValueTree capture(const ValueTree& state) {
    ValueTree result("AFM_PITCH_PROPERTIES");
    for (const auto& name : properties) if (state.hasProperty(name)) result.setProperty(name, state[name], nullptr);
    return result;
}

void apply(ValueTree state, const ValueTree& value) {
    // Publish the cache last, after its original-source identity and parameters.
    for (const auto& name : properties) {
        if (name == "AFM_PITCH_CACHE") continue;
        if (value.hasProperty(name)) state.setProperty(name, value[name], nullptr);
        else state.removeProperty(name, nullptr);
    }
    if (value.hasProperty("AFM_PITCH_CACHE")) state.setProperty("AFM_PITCH_CACHE", value["AFM_PITCH_CACHE"], nullptr);
    else state.removeProperty("AFM_PITCH_CACHE", nullptr);
}

std::vector<String> selected(const var& params, const pitch::EditModel& model) {
    std::vector<String> ids;
    if (params.hasProperty("blobIds")) {
        require(params["blobIds"].isArray() && params["blobIds"].size() > 0, "Select pitch blobs");
        for (const auto& id : *params["blobIds"].getArray()) {
            require(id.isString() && std::find(ids.begin(), ids.end(), id.toString()) == ids.end(), "Pitch blob IDs must be unique strings");
            require(std::any_of(model.blobs.begin(), model.blobs.end(), [&](const auto& blob) { return blob.id == id.toString(); }), "Pitch blob not found");
            ids.push_back(id.toString());
        }
    } else for (const auto& blob : model.blobs) ids.push_back(blob.id);
    return ids;
}

template <typename Jobs>
std::shared_ptr<PitchPublication> predecessor(const ValueTree& state, const Jobs& jobs) {
    for (const auto& job : jobs) {
        if (job->pitch && job->pitch->clipState == state && state["AFM_PITCH_VERSION"].toString().isNotEmpty()
            && job->pitch->publication->properties["AFM_PITCH_VERSION"] == state["AFM_PITCH_VERSION"]
            && job->pitch->publication->properties[te::IDs::source] == state[te::IDs::source])
            return job->pitch->publication;
    }
    auto before = std::make_shared<PitchPublication>();
    before->properties = capture(state);
    return before;
}

void history(te::Edit& edit, ValueTree state, std::shared_ptr<PitchPublication> before, std::shared_ptr<PitchPublication> after) {
    auto* continuity = &edit;
    edit.getUndoManager().perform(new CallbackAction([state, after, continuity] {
        requestBuiltinLatencyChange(*continuity);
        apply(state, after->properties);
    }, [state, before, continuity] {
        requestBuiltinLatencyChange(*continuity);
        apply(state, before->properties);
    }));
}
}

void Session::cleanPitch(Job& job) {
    auto& data = *job.pitch;
    data.output.deleteFile();
    data.directory.deleteRecursively();
}

void Session::updatePitch(Job& job) {
    if (job.collected) return;
    auto& data = *job.pitch;
    if (job.process.isRunning()) {
        if (Time::getMillisecondCounterHiRes() - job.started < 600000) return;
        data.cancelled = true;
        job.process.kill();
        job.process.waitForProcessToFinish(1000);
    }
    auto result = JSON::parse(job.resultFile);
    if (!result.isObject()) result = object({{"ok", false}, {"error", "Pitch worker exited without a result"}});
    if (data.cancelled) result = object({{"ok", false}, {"cancelled", true}, {"error", "Pitch processing cancelled"}});
    try {
        if ((bool)result["ok"]) {
            require(edit && data.projectState == edit->state && data.project == projectFolder, "Pitch result belongs to an earlier project session");
            require(data.clipState.isAChildOf(edit->state) && data.clipState[te::IDs::source].toString() == data.sourceReference,
                "Pitch source clip was removed or replaced");
            require(data.source.getSize() == data.size && data.source.getLastModificationTime().toMilliseconds() == data.modified,
                "Pitch source changed while rendering");
            if (data.deferred) require(data.clipState["AFM_PITCH_VERSION"].toString() == data.expectedVersion, "Pitch state changed while rendering");
            auto& after = data.publication->properties;
            if (data.method == "pitch.analyze") {
                after.setProperty("AFM_PITCH_STATE", JSON::toString(result["model"], true), nullptr);
                after.setProperty("AFM_PITCH_SOURCE_SHA256", result["sourceSha256"], nullptr);
                after.setProperty("AFM_PITCH_CACHE_VERSION", data.version, nullptr);
                after.removeProperty("AFM_PITCH_CACHE", nullptr);
                after.removeProperty("AFM_PITCH_WARNING", nullptr);
            } else {
                const auto destination = data.output.getSiblingFile("Pitch-" + job.id + ".wav");
                require(data.output.existsAsFile() && data.output.moveFileTo(destination), "Cannot publish completed pitch audio");
                const auto path = te::SourceFileReference::findPathFromFile(*edit, destination, true);
                if (data.method == "pitch.bounce") {
                    for (const auto& name : properties) if (name != "source") after.removeProperty(name, nullptr);
                    after.setProperty(te::IDs::source, path, nullptr);
                } else {
                    after.setProperty("AFM_PITCH_CACHE", path, nullptr);
                    after.setProperty("AFM_PITCH_CACHE_VERSION", data.version, nullptr);
                    String warning;
                    if (const auto* regions = result["diagnostics"]["regions"].getArray())
                        for (const auto& region : *regions) if (region["warning"].toString().isNotEmpty()) warning = region["warning"].toString();
                    after.setProperty("AFM_PITCH_WARNING", warning, nullptr);
                }
                result.getDynamicObject()->setProperty("path", destination.getFullPathName());
            }
            if (data.deferred) {
                edit->getUndoManager().beginNewTransaction(data.method);
                history(*edit, data.clipState, predecessor(data.clipState, jobs), data.publication);
                edit->getUndoManager().beginNewTransaction();
                ++revision;
            } else if (data.clipState["AFM_PITCH_VERSION"].toString() == data.version) {
                requestBuiltinLatencyChange(*edit);
                apply(data.clipState, after);
                ++revision;
            }
            syncHeaderDirty = true;
        }
    } catch (const std::exception& error) {
        result = object({{"ok", false}, {"error", String::fromUTF8(error.what())}});
    }
    job.result = result;
    job.collected = true;
    cleanPitch(job);
}

var Session::executePitch(const String& method, const var& params) {
    if (method == "pitch.cancel") {
        const auto id = stringField(params, "jobId");
        for (auto& job : jobs) if (job->id == id) {
            require(job->pitch && !job->collected, "Pitch job is already complete");
            job->pitch->cancelled = true;
            job->pitch->directory.getChildFile("cancel").replaceWithText("cancel");
            if (!job->process.waitForProcessToFinish(250)) { job->process.kill(); job->process.waitForProcessToFinish(1000); }
            updatePitch(*job);
            return true;
        }
        throw std::runtime_error("Pitch job not found");
    }
    const auto clipId = stringField(params, "clipId");
    auto* wave = dynamic_cast<te::WaveAudioClip*>(clip(clipId));
    require(wave, "Pitch editing needs an audio clip");
    const auto source = wave->getSourceFileReference().getFile();
    const auto stored = wave->state["AFM_PITCH_STATE"].toString();
    if (method == "pitch.get") {
        bool pending = false;
        String error;
        for (auto& job : jobs) if (job->pitch && job->pitch->clipId == clipId && job->pitch->projectState == edit->state) {
            updatePitch(*job);
            if (!job->collected) pending = true;
            else if (job->pitch->version == wave->state["AFM_PITCH_VERSION"].toString() && !(bool)job->result["ok"]) error = job->result["error"].toString();
        }
        const auto currentState = wave->state["AFM_PITCH_STATE"].toString();
        const auto model = currentState.isEmpty() ? var() : JSON::parse(currentState);
        const auto cache = wave->state["AFM_PITCH_CACHE"].toString();
        const bool sourceValid = !model.isObject() || (wave->state["AFM_PITCH_SOURCE"] == wave->state[te::IDs::source]
            && source.getSize() == (int64)wave->state["AFM_PITCH_SOURCE_SIZE"]
            && source.getLastModificationTime().toMilliseconds() == (int64)wave->state["AFM_PITCH_SOURCE_MODIFIED"]);
        if (!sourceValid) error = "Pitch source changed; analyze again";
        const bool ready = sourceValid && model.isObject() && wave->state["AFM_PITCH_VERSION"] == wave->state["AFM_PITCH_CACHE_VERSION"]
            && (cache.isEmpty() || te::SourceFileReference::findFileFromString(*edit, cache).existsAsFile());
        return object({{"clipId", clipId}, {"model", model}, {"pending", pending}, {"ready", ready}, {"error", error},
            {"sourcePath", source.getFullPathName()}, {"playbackPath", wave->getCurrentSourceFile().getFullPathName()},
            {"sourceFirstSeconds", wave->getPosition().offset.inSeconds()}, {"visibleSeconds", wave->getPosition().getLength().inSeconds()},
            {"extraLatencySamples", 0}, {"warning", model.isObject() && !(bool)model["monophonic"] ? String::fromUTF8("复音素材，音质可能下降") : wave->state["AFM_PITCH_WARNING"].toString()}});
    }
    require(StringArray{"pitch.analyze", "pitch.edit", "pitch.quantize", "pitch.split", "pitch.merge", "pitch.reset", "pitch.bounce", "pitch.render"}.contains(method),
        "Unknown pitch command");
    require(!edit->getTransport().isRecording(), "Stop recording before editing vocal pitch");
    const auto reason = warpEligibility(*wave);
    require(reason.isEmpty() && !warpState(*wave).isValid(), "Render existing clip transformations before pitch editing: " + reason);
    require(method == "pitch.analyze" || !stored.isEmpty(), "Analyze pitch before editing note blobs");
    auto after = std::make_shared<PitchPublication>();
    after->properties = capture(wave->state);
    const auto before = predecessor(wave->state, jobs);
    const String version = Uuid().toString();
    pitch::EditModel model;
    if (method != "pitch.analyze") {
        model = pitch::deserialize(JSON::parse(stored));
        require(wave->state["AFM_PITCH_SOURCE"].toString() == wave->state[te::IDs::source].toString()
            && source.getSize() == (int64)wave->state["AFM_PITCH_SOURCE_SIZE"]
            && source.getLastModificationTime().toMilliseconds() == (int64)wave->state["AFM_PITCH_SOURCE_MODIFIED"], "Pitch source changed; analyze again");
        const auto ids = selected(params, model);
        if (method == "pitch.split") pitch::split(model, stringField(params, "blobId"), numberField(params, "sourceSeconds", 0, model.duration));
        else if (method == "pitch.merge") pitch::merge(model, ids);
        else {
            const auto scale = midiEditorSettings(*edit);
            const auto pitches = midiScalePitches((int)scale["root"], scale["mode"].toString());
            for (auto& blob : model.blobs) {
                if (std::find(ids.begin(), ids.end(), blob.id) == ids.end()) continue;
                if (method == "pitch.reset") { pitch::reset(blob); continue; }
                if (method == "pitch.quantize") {
                    blob.quantize = numberField(params, "strength", 0, 1);
                    const double centre = blob.centre + blob.transpose;
                    const int target = *std::min_element(pitches.begin(), pitches.end(), [centre](int a, int b) { return std::abs(a - centre) < std::abs(b - centre); });
                    blob.quantizeShift = target - centre;
                } else if (method == "pitch.edit") {
                    if (params.hasProperty("transposeCents")) blob.transpose = numberField(params, "transposeCents", -2400, 2400) / 100;
                    // Per-note transposes in one step (a drag or a scale/chord snap moves each selected note its own way).
                    if (const auto* byId = params["transposeCentsById"].getDynamicObject(); byId && byId->hasProperty(blob.id)) {
                        const double cents = byId->getProperty(blob.id);
                        require(std::isfinite(cents) && cents >= -2400 && cents <= 2400, "transposeCentsById values must be -2400..2400 cents");
                        blob.transpose = cents / 100;
                    }
                    if (params.hasProperty("driftStrength")) blob.drift = numberField(params, "driftStrength", 0, 1);
                    if (params.hasProperty("vibratoScale")) blob.vibrato = numberField(params, "vibratoScale", 0, 2);
                    if (params.hasProperty("formantSemitones")) blob.formant = numberField(params, "formantSemitones", -24, 24);
                    if (params.hasProperty("preserveFormants")) blob.preserveFormants = boolField(params, "preserveFormants");
                    if (params.hasProperty("targetFirstSeconds") || params.hasProperty("targetEndSeconds")) {
                        require(ids.size() == 1, "Choose one blob for absolute time editing");
                        const double first = params.hasProperty("targetFirstSeconds") ? numberField(params, "targetFirstSeconds", 0, model.duration) : blob.time.front().target;
                        const double end = params.hasProperty("targetEndSeconds") ? numberField(params, "targetEndSeconds", 0, model.duration) : blob.time.back().target;
                        const double oldFirst = blob.time.front().target, oldLength = blob.time.back().target - oldFirst;
                        for (auto& point : blob.time) point.target = first + (point.target - oldFirst) * (end - first) / oldLength;
                    }
                } else require(method == "pitch.render" || method == "pitch.bounce", "Unknown pitch command");
            }
        }
        pitch::validate(model);
        after->properties.setProperty("AFM_PITCH_STATE", JSON::toString(pitch::serialize(model), true), nullptr);
    }
    after->properties.setProperty("AFM_PITCH_VERSION", version, nullptr);
    after->properties.setProperty("AFM_PITCH_SOURCE", wave->state[te::IDs::source], nullptr);
    after->properties.setProperty("AFM_PITCH_SOURCE_SIZE", source.getSize(), nullptr);
    after->properties.setProperty("AFM_PITCH_SOURCE_MODIFIED", source.getLastModificationTime().toMilliseconds(), nullptr);
    if (method != "pitch.analyze" && method != "pitch.bounce"
        && std::none_of(model.blobs.begin(), model.blobs.end(), [](const auto& blob) { return pitch::edited(blob); })) {
        after->properties.removeProperty("AFM_PITCH_CACHE", nullptr);
        after->properties.removeProperty("AFM_PITCH_WARNING", nullptr);
        after->properties.setProperty("AFM_PITCH_CACHE_VERSION", version, nullptr);
        history(*edit, wave->state, before, after);
        return object({{"ready", true}});
    }
    auto job = std::make_unique<Job>();
    job->id = Uuid().toString(); job->kind = "pitch"; job->pitch = std::make_unique<PitchJob>();
    auto& data = *job->pitch;
    data.projectState = edit->state; data.clipState = wave->state; data.clipId = clipId; data.project = projectFolder;
    data.source = source; data.sourceReference = wave->state[te::IDs::source].toString();
    data.size = source.getSize(); data.modified = source.getLastModificationTime().toMilliseconds();
    data.method = method; data.publication = after;
    data.expectedVersion = wave->state["AFM_PITCH_VERSION"].toString();
    data.deferred = method == "pitch.analyze" || method == "pitch.bounce";
    data.version = data.deferred ? wave->state["AFM_PITCH_VERSION"].toString() : version;
    if (method == "pitch.analyze") data.version = version;
    data.directory = root.getChildFile(".runtime/pitch-jobs").getChildFile(job->id);
    require(data.directory.createDirectory().wasOk(), "Cannot create pitch worker directory");
    const auto assets = projectFolder.getChildFile("Assets");
    require(assets.createDirectory().wasOk(), "Cannot create pitch assets directory");
    data.output = assets.getChildFile(".pending-pitch-" + job->id + ".wav");
    job->resultFile = data.directory.getChildFile("result.json");
    const auto config = object({{"operation", method == "pitch.analyze" ? "detect" : "render"}, {"model", pitch::serialize(model)},
        {"source", source.getFullPathName()}, {"sourceSha256", method == "pitch.analyze" ? String() : wave->state["AFM_PITCH_SOURCE_SHA256"].toString()},
        {"output", data.output.getFullPathName()}, {"cancelFile", data.directory.getChildFile("cancel").getFullPathName()},
        {"progressFile", data.directory.getChildFile("progress.json").getFullPathName()}});
    const auto configFile = data.directory.getChildFile("config.json");
    try {
        require(configFile.replaceWithText(JSON::toString(config)), "Cannot write pitch worker request");
        require(job->process.start(StringArray{File::getSpecialLocation(File::currentExecutableFile).getFullPathName(), "--pitch-worker",
            configFile.getFullPathName(), job->resultFile.getFullPathName()}, 0), "Cannot start pitch worker");
        if (!data.deferred) history(*edit, wave->state, before, after);
    } catch (...) { cleanPitch(*job); throw; }
    const auto jobId = job->id;
    std::erase_if(jobs, [](const auto& value) { return value->collected && value->kind == "pitch"; });
    jobs.push_back(std::move(job));
    return object({{"jobId", jobId}, {"ready", false}});
}
}
