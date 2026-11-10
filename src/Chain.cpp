#include "Timeline.h"
#include "DrumRack.h"
#include <filesystem>

namespace afm {
using namespace juce;
namespace {
const Identifier libraryType("AFM_PLAYBACK_ORDERS");
const Identifier chainType("AFM_PLAYBACK_ORDER");
const Identifier stepType("AFM_PLAYBACK_STEP");
constexpr int maxChains = 32;
constexpr int maxSteps = 64;
constexpr int maxOccurrences = 256;

ValueTree chainState(const te::Edit& edit, const String& id) {
    for (const auto& chain : edit.state.getChildWithName(libraryType))
        if (chain.hasType(chainType) && chain["id"].toString() == id) return chain;
    throw std::runtime_error("Playback order not found");
}

var describe(const ValueTree& chain) {
    Array<var> steps;
    for (const auto& step : chain) if (step.hasType(stepType))
        steps.add(object({{"markerId", step["markerId"].toString()}, {"repeats", (int)step["repeats"]}}));
    return object({{"id", chain["id"].toString()}, {"name", chain["name"].toString()}, {"steps", steps}});
}

std::vector<ChainOccurrence> resolve(const te::Edit& edit, const ValueTree& chain) {
    std::vector<ChainOccurrence> result;
    int row = 0;
    for (const auto& step : chain) if (step.hasType(stepType)) {
        const auto id = step["markerId"].toString();
        const auto marker = songMarker(edit, id);
        const double start = marker["startBeat"], end = marker["endBeat"];
        require(!marker["endBeat"].isVoid() && end - start >= midiTick - timelineEpsilon,
            "Playback order entries need a range at least one MIDI tick long");
        const int count = step["repeats"];
        require(count >= 1 && count <= 32, "Playback order repeat count is out of range");
        require(result.size() + count <= maxOccurrences, "Playback order can have at most 256 occurrences");
        for (int repeat = 0; repeat < count; ++repeat)
            result.push_back({id, marker["name"].toString(), start, end, row, repeat});
        ++row;
    }
    require(row >= 1 && row <= maxSteps, "Use 1 to 64 playback order steps");
    return result;
}

var planFor(te::Edit& target, const ValueTree& chain, const std::vector<ChainOccurrence>& occurrences, bool apply) {
    auto plan = compileChainTimeline(target, occurrences, apply);
    plan.getDynamicObject()->setProperty("chainId", chain["id"]);
    plan.getDynamicObject()->setProperty("name", chain["name"]);
    return plan;
}

void visitMedia(ValueTree state, const std::function<void(ValueTree)>& visit) {
    if ((te::Clip::isClipState(state) || state.hasType("AFM_TAKE") || state.hasType(te::IDs::TAKE) || state.hasType(drumPadType))
        && state[te::IDs::source].toString().isNotEmpty())
        visit(state);
    for (const auto& child : state) visitMedia(child, visit);
}

void writeEditState(te::Edit& edit, const File& file, const std::function<void(ValueTree)>& prepare = {}) {
    edit.flushState();
    auto state = edit.state.createCopy();
    if (prepare) prepare(state);
    auto xml = state.createXml();
    require(xml && xml->writeTo(file), "Could not write playback order project");
}

File absoluteFolder(const File& folder) {
    std::error_code error;
    const auto resolved = std::filesystem::weakly_canonical(folder.getFullPathName().toWideCharPointer(), error);
    require(!error, "Could not resolve playback order destination");
    return File(String(resolved.c_str()));
}
}

Array<var> arrangementChains(const te::Edit& edit) {
    Array<var> result;
    for (const auto& chain : edit.state.getChildWithName(libraryType))
        if (chain.hasType(chainType)) result.add(describe(chain));
    return result;
}

var Session::chainPlan(const String& id) {
    auto chain = chainState(*edit, id);
    return planFor(*edit, chain, resolve(*edit, chain), false);
}

std::unique_ptr<te::Edit> Session::makeChainEdit(const String& id, const File& destination, te::Edit::EditRole role, var& plan) {
    require(!edit->getTransport().isRecording(), "Stop recording before preparing a playback order");
    const auto chain = chainState(*edit, id);
    const auto occurrences = resolve(*edit, chain);
    // Validate the musical cuts before constructing another set of plugins.
    planFor(*edit, chain, occurrences, false);
    captureNativeParameterState(true);
    edit->flushState();
    auto state = edit->state.createCopy();
    state.removeChild(state.getChildWithName(libraryType), nullptr);
    state.removeChild(state.getChildWithName(te::IDs::INPUTDEVICES), nullptr);
    visitMedia(state, [&](ValueTree media) {
        const auto source = te::SourceFileReference::findFileFromString(*edit, media[te::IDs::source].toString());
        if (source != File()) media.setProperty(te::IDs::source, source.getFullPathName(), nullptr);
    });
    auto copy = te::Edit::createEdit({.engine = engine, .editState = state,
        .editProjectItemID = te::ProjectItemID::createNewID(te::ProjectID{}), .role = role,
        .editFileRetriever = [destination] { return destination; }, .numAudioTracks = 0});
    require(copy != nullptr, "Could not create playback order snapshot");
    te::Edit::UndoTransactionInhibitor inhibit(*copy);
    copy->playInStopEnabled = false;
    copy->clickTrackEnabled = false;
    for (auto* track : te::getAudioTracks(*copy)) {
        track->playSlotClips = false;
        track->state.removeProperty("AFM_ARMED", nullptr);
        track->state.removeProperty("AFM_INPUT", nullptr);
    }
    prepareTrackOutputs(*copy);
    copy->initialiseAllPlugins();
    for (auto* plugin : te::getAllPlugins(*copy, true)) {
        if (auto* external = dynamic_cast<te::ExternalPlugin*>(plugin)) {
            require(!external->isInitialisingAsync() && !external->isInitialising(), "Wait for playback order plugins to finish loading");
            require(external->getAudioPluginInstance() || !external->isEnabled(),
                "Playback order could not load plugin: " + external->getName());
            applyNativeParameters(*external, external->state.getChildWithName("AFM_NATIVE_PARAMETERS"));
        }
    }
    plan = planFor(*copy, chain, occurrences, true);
    copy->getUndoManager().clearUndoHistory();
    return copy;
}

void Session::writeChainSnapshot(const String& id, const File& file) {
    var plan;
    auto copy = makeChainEdit(id, file, te::Edit::forRendering, plan);
    writeEditState(*copy, file);
}

void Session::stopChainPlayback(bool restoreSource) {
    if (!chainPlayback) return;
    chainPlayback->edit->getTransport().stop(false, false);
    chainPlayback->edit->getTransport().freePlaybackContext();
    const auto resumeContext = chainPlayback->sourceContextWasActive;
    chainPlayback.reset();
    if (restoreSource && resumeContext) edit->getTransport().ensureContextAllocated();
}

te::Edit& Session::monitoredEdit() const {
    return chainPlayback ? *chainPlayback->edit : *edit;
}

var Session::chainPlaybackSnapshot() const {
    if (!chainPlayback || !chainPlayback->edit->getTransport().isPlaying()) return {};
    const auto position = chainPlayback->edit->getTransport().getPosition();
    const auto seconds = position.inSeconds();
    const auto& schedule = *chainPlayback->plan["occurrences"].getArray();
    int index = 0;
    while (index + 1 < schedule.size() && seconds >= (double)schedule[index]["endSeconds"]) ++index;
    return object({{"chainId", chainPlayback->plan["chainId"]}, {"name", chainPlayback->plan["name"]},
        {"occurrence", index}, {"markerId", schedule[index]["markerId"]},
        {"positionSeconds", seconds}, {"positionBeat", timeBeat(*chainPlayback->edit, position)},
        {"seconds", chainPlayback->plan["seconds"]}});
}

var Session::executeChain(const String& method, const var& p) {
    if (method == "chain.stop") { stopChainPlayback(); return true; }
    if (method == "chain.save") {
        const auto name = stringField(p, "name").trim();
        require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"), "Choose a one-line playback order name");
        auto old = p.hasProperty("chainId") ? chainState(*edit, stringField(p, "chainId")) : ValueTree();
        auto library = edit->state.getChildWithName(libraryType);
        require(old.isValid() || library.getNumChildren() < maxChains, "Playback order limit reached");
        for (const auto& other : library)
            require(other == old || !other["name"].toString().equalsIgnoreCase(name), "Playback order name already exists");
        auto chain = te::createValueTree(chainType, "id", old.isValid() ? old["id"] : var(Uuid().toString()), "name", name);
        const auto* steps = p["steps"].getArray();
        require(steps && !steps->isEmpty() && steps->size() <= maxSteps, "Use 1 to 64 playback order steps");
        for (const auto& step : *steps)
            chain.appendChild(te::createValueTree(stepType, "markerId", stringField(step, "markerId"),
                "repeats", integerField(step, "repeats", 1, 32)), nullptr);
        resolve(*edit, chain);
        auto* undo = &edit->getUndoManager();
        library = edit->state.getOrCreateChildWithName(libraryType, undo);
        const auto index = old.isValid() ? library.indexOf(old) : -1;
        if (old.isValid()) library.removeChild(old, undo);
        library.addChild(chain, index, undo);
        return describe(chain);
    }

    const auto id = stringField(p, "chainId");
    if (method == "chain.preview") return chainPlan(id);
    if (method == "chain.remove") {
        auto chain = chainState(*edit, id);
        chain.getParent().removeChild(chain, &edit->getUndoManager());
        return true;
    }
    if (method == "chain.play") {
        auto& transport = edit->getTransport();
        require(!transport.isPlaying() && !transport.isRecording(), "Stop playback and recording before auditioning a playback order");
        const auto planned = chainPlan(id);
        const auto* schedule = planned["occurrences"].getArray();
        const auto index = p.hasProperty("occurrence") ? integerField(p, "occurrence", 0, schedule->size() - 1) : 0;
        const auto start = te::TimePosition::fromSeconds((double)(*schedule)[index]["startSeconds"]);
        const auto end = te::TimePosition::fromSeconds((double)planned["seconds"]);
        if (chainPlayback && chainPlayback->plan["chainId"].toString() == id
            && chainPlayback->edit->getTransport().isPlaying()) {
            chainPlayback->edit->getTransport().setPosition(start);
            return chainPlaybackSnapshot();
        }
        var plan;
        const auto scratch = root.getChildFile(".runtime").getChildFile("audition-" + Uuid().toString() + ".tracktionedit");
        auto copy = makeChainEdit(id, scratch, te::Edit::forEditing, plan);
        stopTakePreview();
        stopChainPlayback();
        returnSceneTracks();
        const auto hadContext = transport.isPlayContextActive();
        transport.freePlaybackContext();
        chainPlayback.emplace(ChainPlayback{std::move(copy), plan, hadContext});
        auto& audition = chainPlayback->edit->getTransport();
        audition.playSectionAndReset({start, end});
        if (!audition.isPlaying()) {
            stopChainPlayback();
            throw std::runtime_error("Could not start playback order audition");
        }
        return chainPlaybackSnapshot();
    }
    require(method == "chain.flatten", "Unknown playback order command");
    for (auto* track : te::getAudioTracks(*edit))
        require(!isFrozenTrack(*track), "Unfreeze tracks before saving a playback order as an editable project");
    const auto chain = chainState(*edit, id);
    const auto label = File::createLegalFileName(chain["name"].toString()).trim().substring(0, 60);
    auto destination = p.hasProperty("path") ? File(stringField(p, "path"))
        : root.getChildFile("Projects").getNonexistentChildFile("Order - " + label, "", false);
    destination = absoluteFolder(destination);
    const auto sourceFolder = absoluteFolder(projectFolder);
    require(destination != sourceFolder && !destination.isAChildOf(sourceFolder), "Choose a destination outside the current project");
    const bool existed = destination.isDirectory();
    require(!destination.exists() || (existed && destination.getNumberOfChildFiles(File::findFilesAndDirectories) == 0),
        "Playback order destination must be empty");
    const auto stage = destination.getSiblingFile(".afm-order-" + Uuid().toString());
    require(!stage.exists() && stage.createDirectory().wasOk(), "Could not prepare playback order destination");
    try {
        const auto file = stage.getChildFile("session.tracktionedit");
        var plan;
        auto compiled = makeChainEdit(id, file, te::Edit::forRendering, plan);
        const auto assets = stage.getChildFile("Assets");
        std::map<File, File> copied;
        writeEditState(*compiled, file, [&](ValueTree state) {
            state.setProperty("AFM_MARKERS_EXTEND_LENGTH", true, nullptr);
            visitMedia(state, [&](ValueTree media) {
                const auto source = te::SourceFileReference::findFileFromString(*compiled, media[te::IDs::source].toString());
                require(source.existsAsFile(), "Playback order source file is missing: " + source.getFileName());
                auto it = copied.find(source);
                if (it == copied.end()) {
                    require(assets.createDirectory().wasOk(), "Could not create playback order assets folder");
                    const auto target = assets.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension());
                    require(source.copyFileTo(target), "Could not copy playback order audio: " + source.getFileName());
                    it = copied.emplace(source, target).first;
                }
                media.setProperty(te::IDs::source, it->second.getRelativePathFrom(stage), nullptr);
            });
        });
        compiled.reset();
        require(stage.getChildFile("project.aimusic").replaceWithText(JSON::toString(object({
            {"format", "ai-for-music-project"}, {"schemaVersion", 1}, {"id", Uuid().toString()},
            {"editFile", "session.tracktionedit"}, {"applicationVersion", "0.1.0"}}), false)),
            "Could not write playback order manifest");
        if (existed) {
            require(destination.getNumberOfChildFiles(File::findFilesAndDirectories) == 0 && destination.deleteFile(),
                "Playback order destination is no longer empty");
        } else require(!destination.exists(), "Playback order destination is no longer empty");
        std::error_code error;
        std::filesystem::rename(stage.getFullPathName().toWideCharPointer(), destination.getFullPathName().toWideCharPointer(), error);
        if (error && existed && !destination.exists()) destination.createDirectory();
        require(!error, "Could not publish the playback order project");
        return object({{"path", destination.getChildFile("project.aimusic").getFullPathName()}, {"plan", plan}});
    } catch (...) {
        stage.deleteRecursively();
        throw;
    }
}
}
