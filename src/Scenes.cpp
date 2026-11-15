#include "Timeline.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Harmony.h"
#include "Warp.h"
#include "FollowActions.h"

namespace afm {
using namespace juce;
namespace {
constexpr int maxScenes = 64, maxCells = 512, maxCapturedRuns = 8192;
constexpr double maxBeat = 1000000.0;
const Identifier sceneId("AFM_SCENE_ID"), stopEmpty("AFM_STOP_EMPTY"), sceneLoop("AFM_SCENE_LOOP");

te::Scene& findScene(te::Edit& edit, const String& id) {
    for (auto* scene : edit.getSceneList().getScenes())
        if (scene->state[sceneId].toString() == id) return *scene;
    throw std::runtime_error("Scene not found");
}

template <typename Visitor>
void visitCells(te::AudioTrack& track, Visitor visit) {
    for (auto* slot : track.getClipSlotList().getClipSlots())
        if (auto* clip = slot->getClip(); clip && clip->state.hasProperty(sceneLoop)) visit(*clip);
}

String sceneName(const var& p) {
    const auto name = stringField(p, "name").trim();
    require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"),
        "Scene or cell name must be 1 to 100 characters on one line");
    return name;
}

te::Clip* insertCellCopy(te::ClipOwner& owner, ValueTree state) {
    state.removeProperty(te::IDs::linkID, nullptr);
    auto copy = te::ClipCopy::fromClipboardState(state, true).withNewItemID(owner.getClipOwnerEdit());
    auto* result = te::insertClipCopy(owner, copy);
    require(result != nullptr, "Could not copy scene clip");
    return result;
}

void setClipWindow(ValueTree state, te::TimeRange range, te::TimeDuration offset) {
    state.setProperty(te::IDs::start, range.getStart().inSeconds(), nullptr);
    state.setProperty(te::IDs::length, range.getLength().inSeconds(), nullptr);
    state.setProperty(te::IDs::offset, offset.inSeconds(), nullptr);
}

struct FadeFields {
    Identifier length, start, end;
};
const FadeFields fadeIn{te::IDs::fadeIn, "AFM_FADE_IN_START", "AFM_FADE_IN_END"};
const FadeFields fadeOut{te::IDs::fadeOut, "AFM_FADE_OUT_START", "AFM_FADE_OUT_END"};

void convertFadeOrigin(ValueTree state, const FadeFields& fields, double seconds) {
    if (state.hasProperty(fields.start) && state.hasProperty(fields.end)) {
        state.setProperty(fields.start, (double)state[fields.start] - seconds, nullptr);
        state.setProperty(fields.end, (double)state[fields.end] - seconds, nullptr);
    }
}

// Warp fades are stored in seconds relative to the corresponding audible edge.
// Preserve the part of the original envelope audible in the captured slice.
void trimFade(ValueTree state, const FadeFields& fields, bool in, double trim, double duration) {
    const auto length = (double)state[fields.length];
    if (length <= 0) return;
    const auto first = (double)state.getProperty(fields.start, in ? 0.0 : -length) + trim;
    const auto last = (double)state.getProperty(fields.end, in ? length : 0.0) + trim;
    const auto left = in ? 0.0 : -duration, right = in ? duration : 0.0;
    if ((in && first >= right) || (!in && last <= left)) state.setProperty(te::IDs::mute, true, nullptr);
    state.setProperty(fields.length, std::max(0.0, std::min(right, last) - std::max(left, first)), nullptr);
    state.setProperty(fields.start, first, nullptr);
    state.setProperty(fields.end, last, nullptr);
}

ValueTree makeCellState(te::Clip& source, bool loop) {
    auto state = source.state.createCopy();
    state.removeChild(state.getChildWithName(harmonyPartType), nullptr);
    state.removeChild(state.getChildWithName("AFM_PLAYER"), nullptr);
    stripPatternLinkState(state);
    const auto length = clipLength(source);
    require(length >= 0.0625 - timelineEpsilon && length <= 4096, "Scene clips must be between 1/16 and 4096 beats long");
    auto offset = source.getOffsetInBeats().inBeats();
    if (dynamic_cast<te::MidiClip*>(&source)) {
        state.setProperty(te::IDs::proxyAllowed, false, nullptr);
    } else {
        auto* audio = dynamic_cast<te::WaveAudioClip*>(&source);
        require(audio && !takeStack(source).isValid() && !audio->hasAnyTakes(),
            "Bounce the audio comp before adding it to a scene");
        const auto warped = warpState(source).isValid();
        require(!audio->getIsReversed() && !audio->isLooping() && !audio->effectsEnabled() && !audio->isUsingARA()
            && !audio->getAutoPitch() && !audio->getWarpTime() && std::abs(audio->getSpeedRatio() - 1) < timelineEpsilon
            && audio->getPitchChange() == 0 && audio->getTransposeSemiTones(false) == 0
            && audio->getFadeInBehaviour() == te::AudioClipBase::gainFade && audio->getFadeOutBehaviour() == te::AudioClipBase::gainFade
            && (warped || !audio->getAutoTempo()), "Bounce the processed audio before adding it to a scene");
        const auto duration = te::AudioFile(source.edit.engine, source.getCurrentSourceFile()).getLength();
        require(duration > 0, "Scene audio source is unavailable");
        if (!warped) {
            const auto position = source.getPosition();
            const auto beatsPerSecond = length / position.getLength().inSeconds();
            require(beatsPerSecond >= 10.0 / 60 - timelineEpsilon && beatsPerSecond <= 10.0 + timelineEpsilon,
                "Scene audio source tempo must be between 10 and 600 BPM");
            offset = position.offset.inSeconds() * beatsPerSecond;
            auto warp = te::createValueTree(te::IDs::AFM_WARP, "version", Uuid().toString(), "previousSync", (int)source.getSyncType());
            for (const auto seconds : {0.0, duration})
                warp.appendChild(te::createValueTree(te::IDs::AFM_WARP_ANCHOR, te::IDs::sourceTime, seconds,
                    te::IDs::startBeat, seconds * beatsPerSecond), nullptr);
            state.appendChild(warp, nullptr);
            convertFadeOrigin(state, fadeIn, position.offset.inSeconds());
            convertFadeOrigin(state, fadeOut, (position.offset + position.getLength()).inSeconds());
        }
        state.setProperty(te::IDs::autoTempo, true, nullptr);
    }
    setClipWindow(state, {te::TimePosition{}, beatTime(source.edit, length)}, warpOffsetAt(source.edit, {}, offset));
    state.setProperty(te::IDs::sync, (int)te::Clip::syncBarsBeats, nullptr);
    state.setProperty(te::IDs::mute, false, nullptr);
    state.setProperty(sceneLoop, loop, nullptr);
    return state;
}

std::optional<te::SyncPoint> audioClock(te::Edit& edit) {
    if (auto* context = edit.getCurrentPlaybackContext()) return context->getSyncPoint();
    return {};
}

double captureBeat(te::Edit& edit) {
    if (edit.getTransport().isPlaying())
        if (const auto clock = audioClock(edit)) return clock->beat.inBeats();
    return timeBeat(edit, edit.getTransport().getPosition());
}

double audioBlockBeats(te::Edit& edit) {
    double maxBpm = 0;
    for (const auto& tempo : readTempoPoints(edit.tempoSequence))
        maxBpm = std::max({maxBpm, tempo.bpm, tempo.endBpm.value_or(tempo.bpm)});
    const auto& device = edit.engine.getDeviceManager();
    return maxBpm / 60 * device.getBlockSize() / std::max(1.0, device.getSampleRate());
}

struct LaunchTime {
    double beat;
    std::optional<te::MonotonicBeat> target;
};

LaunchTime launchTime(te::Edit& edit, const var& p, double blockBeats) {
    const auto mode = p.hasProperty("quantize") ? stringField(p, "quantize") : "bar";
    require(mode == "immediate" || mode == "bar" || mode == "beat" || mode == "half",
        "Scene quantize must be bar, beat, half or immediate");
    auto& transport = edit.getTransport();
    if (!transport.isPlaying()) return {timeBeat(edit, transport.getPosition()), {}};
    const auto clock = audioClock(edit);
    require(clock.has_value(), "Wait for the audio engine before launching a scene");

    const auto quantize = [&](double beat) {
        if (mode == "immediate") return beat;
        const auto bar = meterBarAt(edit.tempoSequence, beat);
        if (mode == "bar") return beat - bar.start < timelineEpsilon ? bar.start : bar.end;
        const double unit = mode == "beat" ? 1 : 0.5;
        return std::min(bar.end, bar.start + std::ceil((beat - bar.start - timelineEpsilon) / unit) * unit);
    };

    const auto now = clock->beat.inBeats();
    const auto lead = std::max(0.001, 2 * blockBeats);
    const auto ready = now + lead;
    auto target = quantize(ready);
    auto distance = target - now;
    if (transport.looping.get()) {
        const auto range = transport.getLoopRange();
        const auto start = timeBeat(edit, range.getStart()), end = timeBeat(edit, range.getEnd());
        if (end > start && now < end && target >= end) {
            const auto inside = ready >= end ? start + std::fmod(ready - start, end - start) : ready;
            target = quantize(inside);
            distance = lead + target - inside;
            if (target >= end) {
                distance = lead + end - inside;
                target = quantize(start);
                if (target >= end) target = start;
                distance += target - start;
            }
        }
    }
    require(beatTime(edit, target) < te::Edit::getMaximumEditEnd(), "Scene launch is beyond the project time limit");
    return {target, te::MonotonicBeat{clock->monotonicBeat.v + te::BeatDuration::fromBeats(distance)}};
}
}

te::Clip* Session::sceneClip(const String& id) const {
    for (auto* track : te::getAudioTracks(*edit)) {
        te::Clip* found = nullptr;
        visitCells(*track, [&](te::Clip& clip) { if (clip.itemID.toString() == id) found = &clip; });
        if (found) return found;
    }
    return nullptr;
}

var Session::sceneLibrarySnapshot() const {
    const auto rows = edit->getSceneList().getScenes();
    std::vector<Array<var>> cells((size_t)rows.size());
    for (auto* track : te::getAudioTracks(*edit)) {
        const auto slots = track->getClipSlotList().getClipSlots();
        for (int i = 0; i < std::min(rows.size(), slots.size()); ++i)
            if (auto* clip = slots[i]->getClip(); clip && clip->state.hasProperty(sceneLoop))
                cells[(size_t)i].add(object({{"trackId", track->itemID.toString()}, {"loop", (bool)clip->state[sceneLoop]},
                    {"clip", describeClip(*clip)}, {"follow", describeCellFollow(*clip)}}));
    }
    Array<var> result;
    for (int i = 0; i < rows.size(); ++i) {
        const auto& row = *rows[i];
        if (row.state.hasProperty(sceneId))
            result.add(object({{"id", row.state[sceneId]}, {"name", row.name.get()},
                {"color", "#" + row.colour.get().toDisplayString(false).toLowerCase()},
                {"stopEmpty", (bool)row.state[stopEmpty]}, {"follow", describeSceneFollow(row.state)},
                {"cells", cells[(size_t)i]}}));
    }
    return result;
}

var Session::scenePlaybackSnapshot() const {
    Array<var> overrides;
    auto cells = var(new DynamicObject());
    if (edit->getSceneList().getNumScenes() > 0)
        for (auto* track : te::getAudioTracks(*edit)) {
            if (track->isSceneOverridingArrangement()) overrides.add(track->itemID.toString());
            visitCells(*track, [&](te::Clip& clip) {
                const auto handle = clip.getLaunchHandle();
                const auto queued = handle->getQueuedStatus();
                const auto played = handle->getPlayedRange();
                if (queued || played)
                    cells.getDynamicObject()->setProperty(clip.itemID.toString(), object({
                        {"queued", queued ? var(*queued == te::LaunchHandle::QueueState::playQueued ? "play" : "stop") : var()},
                        {"playing", played.has_value()}, {"phaseBeat", played ? played->getLength().inBeats() : 0.0}}));
            });
        }
    var capture;
    if (sceneCapture) {
        const auto& c = *sceneCapture;
        capture = object({{"state", c.active ? "recording" : c.error.isEmpty() ? "ready" : "invalid"},
            {"startBeat", c.start}, {"lengthBeats", c.end - c.start}, {"clipCount", c.count}, {"error", c.error}});
    }
    const auto activeScene = activeFollowSceneId(*edit);
    return object({{"overrides", overrides}, {"cells", cells}, {"capture", capture},
        {"activeSceneId", activeScene.isEmpty() ? var() : var(activeScene)}});
}

void Session::returnSceneTracks(te::AudioTrack* only) {
    if (edit) notifyFollowStopped(*edit, only ? std::optional(only->itemID) : std::nullopt, std::nullopt);
    for (auto* track : te::getAudioTracks(*edit)) {
        if (only && track != only) continue;
        visitCells(*track, [](te::Clip& clip) { clip.getLaunchHandle()->stop({}); });
        track->clearSceneRouting();
        track->playSlotClips = false;
    }
}

void Session::collectSceneCapture(bool finish) {
    if (!sceneCapture || !sceneCapture->active) return;
    auto& capture = *sceneCapture;
    capture.end = std::max(capture.start, captureBeat(*edit));
    for (auto& cell : capture.cells) {
        // Read current before draining. If it completes during the read, its
        // finalized interval is also in the queue and replaces the partial one.
        const auto current = finish ? cell.handle->getPlayedRange() : std::nullopt;
        const auto append = [&](te::BeatRange range) {
            const auto from = range.getStart().inBeats();
            const auto last = std::min({range.getEnd().inBeats(), from + cell.length,
                finish ? capture.end : std::numeric_limits<double>::max()});
            if (last <= std::max(capture.start, from) + timelineEpsilon) return;
            const auto run = te::BeatRange::between(range.getStart(), te::BeatPosition::fromBeats(last));
            if (!cell.runs.empty() && cell.runs.back().getStart() == run.getStart()) {
                cell.runs.back() = cell.runs.back().getUnionWith(run);
                return;
            }
            if (++capture.count <= maxCapturedRuns) cell.runs.push_back(run);
            else capture.error = "Scene capture exceeded its clip limit";
        };
        while (const auto range = cell.handle->popCompletedPlay()) append(*range);
        if (current && (cell.runs.empty() || cell.runs.back().getStart() <= current->getStart())) append(*current);
        if (cell.handle->takePerformanceOverflow()) capture.error = "Audio engine scene history overflowed";
    }
    capture.active = !finish && capture.error.isEmpty();
}

var Session::writeSceneCapture(const var& p) {
    require(sceneCapture && !sceneCapture->active && sceneCapture->error.isEmpty(),
        "Finish a valid scene capture before writing it");
    require(!edit->getTransport().isPlaying(), "Stop playback before writing a scene capture");
    const auto& capture = *sceneCapture;
    double lastBeat = 0;
    for (auto* t : te::getAudioTracks(*edit))
        for (auto* clip : t->getClips()) lastBeat = std::max(lastBeat, timeBeat(*edit, clip->getPosition().getEnd()));
    if ((bool)edit->state["AFM_MARKERS_EXTEND_LENGTH"])
        for (const auto& marker : songMarkers(*edit))
            if (!marker["endBeat"].isVoid()) lastBeat = std::max(lastBeat, (double)marker["endBeat"]);
    const auto bar = meterBarAt(edit->tempoSequence, lastBeat);
    const auto start = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0, maxBeat)
        : lastBeat - bar.start < timelineEpsilon ? bar.start : bar.end;
    struct Placement { te::AudioTrack* track; ValueTree state; };
    std::vector<Placement> placements;
    const auto sourceTime = [&](double beat) { return capture.tempo.toTime(te::BeatPosition::fromBeats(beat)).inSeconds(); };
    for (const auto& cell : capture.cells) {
        if (cell.runs.empty()) continue;
        auto* target = track(cell.trackId);
        requireEditableClips(*target);
        for (const auto& run : cell.runs) {
            const auto cycle = run.getStart().inBeats();
            const auto first = std::max(capture.start, cycle), end = std::min(capture.end, run.getEnd().inBeats());
            if (end <= first + timelineEpsilon) continue;
            const auto a = start + first - capture.start, b = start + end - capture.start;
            const auto range = te::TimeRange{beatTime(*edit, a), beatTime(*edit, b)};
            if (range.getLength() < te::Clip::minimumLength) continue;
            require(b <= maxBeat && range.getEnd() <= te::Edit::getMaximumEditEnd(), "Scene capture exceeds the project time limit");
            for (auto* existing : target->getClips()) {
                const auto position = existing->getPosition();
                require(timeBeat(*edit, position.getEnd()) <= a + timelineEpsilon
                    || timeBeat(*edit, position.getStart()) >= b - timelineEpsilon, "Scene capture would overlap an existing timeline clip");
            }
            auto state = cell.state.createCopy();
            state.removeProperty(sceneLoop, nullptr);
            state.removeProperty(drumPatternProperty, nullptr);
            stripPatternLinkState(state);
            stripFollowActionState(state);
            if (state.getChildWithName(te::IDs::AFM_WARP).isValid()) {
                trimFade(state, fadeIn, true, sourceTime(cycle) - sourceTime(first), range.getLength().inSeconds());
                trimFade(state, fadeOut, false, sourceTime(cycle + cell.length) - sourceTime(end), range.getLength().inSeconds());
            }
            setClipWindow(state, range, warpOffsetAt(*edit, range.getStart(), cell.offset + first - cycle));
            placements.push_back({target, state});
        }
    }
    require(!placements.empty(), "Scene capture contains no played clips");
    Array<var> ids;
    for (const auto& placement : placements) ids.add(insertCellCopy(*placement.track, placement.state)->itemID.toString());
    sceneCapture.reset();
    return object({{"startBeat", start}, {"clipIds", ids}});
}

var Session::executeScenes(const String& method, const var& p, bool liveDrumPlacement) {
    if (method == "scene.get") return object({{"scenes", sceneLibrarySnapshot()}, {"playback", scenePlaybackSnapshot()},
        {"followSeed", (int64)projectFollowSeed(*edit)}});
    if (method == "scene.follow_set") return executeFollowSet(*this, p);
    if (method == "scene.follow_seed") return executeFollowSeed(*this, p);
    if (method == "scene.capture_write") return writeSceneCapture(p);
    if (method == "scene.capture_discard") { sceneCapture.reset(); return true; }
    if (method == "scene.capture_end") {
        require(sceneCapture && sceneCapture->active, "Scene capture is not recording");
        collectSceneCapture(true);
        return scenePlaybackSnapshot()["capture"];
    }
    auto& transport = edit->getTransport();
    if (method == "scene.capture_begin") {
        require(!sceneCapture, "Write or discard the previous scene capture first");
        require(!transport.isRecording() && !transport.looping.get(), "Stop input recording and turn off the timeline loop to capture scenes");
        SceneCapture capture{.tempo = edit->tempoSequence.getInternalSequence()};
        for (auto* track : te::getAudioTracks(*edit)) {
            if (isFrozenTrack(*track)) continue;
            visitCells(*track, [&](te::Clip& clip) {
                auto handle = clip.getLaunchHandle();
                while (handle->popCompletedPlay()) {}
                handle->takePerformanceOverflow();
                capture.cells.push_back({track->itemID.toString(), clip.state.createCopy(), handle,
                    clipLength(clip), clip.getOffsetInBeats().inBeats(), {}});
            });
        }
        require(!capture.cells.empty(), "Add a clip to a scene before capturing");
        stopTakePreview();
        clearPunchPostRoll();
        capture.start = capture.end = captureBeat(*edit);
        sceneCapture = std::move(capture);
        if (!transport.isPlaying()) transport.play(false);
        return scenePlaybackSnapshot()["capture"];
    }

    auto* only = p.hasProperty("trackId") ? track(stringField(p, "trackId")) : nullptr;
    if (method == "scene.return") { returnSceneTracks(only); return true; }
    if (method == "scene.launch" || method == "scene.stop") {
        require(!transport.isRecording(), "Stop input recording before launching scenes");
        auto* row = method == "scene.launch" ? &findScene(*edit, stringField(p, "sceneId")) : nullptr;
        std::vector<std::pair<te::AudioTrack*, te::Clip*>> actions;
        int launches = 0;
        const auto minimum = audioBlockBeats(*edit);
        for (auto* track : te::getAudioTracks(*edit)) {
            if ((only && track != only) || isMixerTrack(*track)) continue;
            auto* slot = row ? track->getClipSlotList().getClipSlots()[row->getIndex()] : nullptr;
            auto* cell = slot ? slot->getClip() : nullptr;
            if (cell && cell->state.hasProperty(sceneLoop)) {
                requireEditableClips(*track);
                require(clipLength(*cell) > minimum, "Scene clip is too short for the current audio buffer");
                if (dynamic_cast<te::WaveAudioClip*>(cell))
                    require(cell->getCurrentSourceFile().existsAsFile(), "Scene audio source is unavailable");
                actions.emplace_back(track, cell);
                ++launches;
            } else if (!row || (!only && (bool)row->state[stopEmpty])) actions.emplace_back(track, nullptr);
        }
        require(!row || launches > 0 || (!only && (bool)row->state[stopEmpty]), "Scene has no clips to launch");
        stopTakePreview();
        clearPunchPostRoll();
        const auto target = launchTime(*edit, p, minimum);
        for (const auto& [track, cell] : actions) {
            visitCells(*track, [&](te::Clip& other) {
                if (&other != cell) other.getLaunchHandle()->stop(target.target);
            });
            if (cell) cell->getLaunchHandle()->play(target.target);
        }
        if (row) {
            if (only) notifyFollowCellLaunched(*edit, only->itemID, row->getIndex(), target.beat, target.target);
            else notifyFollowSceneLaunched(*edit, row->getIndex(), target.beat, target.target);
        } else {
            notifyFollowStopped(*edit, only ? std::optional(only->itemID) : std::nullopt, target.target);
        }
        if (launches > 0 && !transport.isPlaying()) transport.play(false);
        return object({{"beat", target.beat}, {"clipCount", launches}});
    }

    require(!transport.isRecording() && (!transport.isPlaying() || (liveDrumPlacement && method == "scene.cell_set")),
        "Stop playback before editing the scene grid");
    auto& list = edit->getSceneList();
    auto* undo = &edit->getUndoManager();
    if (method == "scene.save") {
        const auto name = sceneName(p);
        const auto color = p.hasProperty("color") ? colourField(p) : Colour(0xff6c83ca);
        const auto stop = p.hasProperty("stopEmpty") ? std::optional(boolField(p, "stopEmpty")) : std::nullopt;
        te::Scene* scene;
        if (p.hasProperty("sceneId")) scene = &findScene(*edit, stringField(p, "sceneId"));
        else {
            require(list.getNumScenes() < maxScenes, "Scene limit reached");
            scene = list.insertScene(list.getNumScenes());
            require(scene != nullptr, "Could not create scene");
            scene->state.setProperty(sceneId, Uuid().toString(), undo);
        }
        scene->name = name;
        if (p.hasProperty("color") || scene->colour.get().isTransparent()) scene->colour = color;
        if (stop) scene->state.setProperty(stopEmpty, *stop, undo);
        return object({{"sceneId", scene->state[sceneId]}});
    }
    auto& row = findScene(*edit, stringField(p, "sceneId"));
    if (method == "scene.remove") { list.deleteScene(row); return true; }
    if (method == "scene.move") { list.moveScene(row.getIndex(), integerField(p, "index", 0, list.getNumScenes() - 1)); return true; }
    require(method == "scene.cell_set", "Unknown scene command");
    require(only && !isMixerTrack(*only), "Choose an audio or instrument track for the scene cell");
    requireEditableClips(*only);
    only->getClipSlotList().ensureNumberOfSlots(list.getNumScenes());
    auto* slot = only->getClipSlotList().getClipSlots()[row.getIndex()];
    require(slot != nullptr, "Scene cell is unavailable");
    te::Clip* existing = slot->getClip();
    if (p.hasProperty("requireEmpty") && boolField(p, "requireEmpty")) require(!existing, "Choose an empty scene cell");
    const auto loop = p.hasProperty("loop") ? boolField(p, "loop") : existing ? (bool)existing->state[sceneLoop] : true;
    const auto name = p.hasProperty("name") ? sceneName(p) : String();
    const bool hasSource = p.hasProperty("clipId"), createMidi = p.hasProperty("lengthBeats");
    require(!(hasSource && createMidi), "Choose a source clip or an empty MIDI cell");
    if (hasSource && p["clipId"].isVoid()) {
        if (existing) {
            clearPatternSceneCell(*this, *existing);
            existing->removeFromParent();
        }
        return true;
    }
    if (!existing && (hasSource || createMidi)) {
        int count = 0;
        for (auto* track : te::getAudioTracks(*edit)) visitCells(*track, [&](te::Clip&) { ++count; });
        require(count < maxCells, "Scene cell limit reached");
    }
    if (hasSource) {
        const auto id = stringField(p, "clipId");
        auto* source = sceneClip(id);
        if (!source) source = clip(id);
        auto state = makeCellState(*source, loop);
        if (existing) {
            clearPatternSceneCell(*this, *existing);
            existing->removeFromParent();
        }
        existing = insertCellCopy(*slot, state);
    } else if (createMidi) {
        const auto length = numberField(p, "lengthBeats", 0.0625, 4096);
        if (existing) {
            clearPatternSceneCell(*this, *existing);
            existing->removeFromParent();
        }
        existing = te::insertMIDIClip(*slot, "MIDI", te::TimeRange{{}, beatTime(*edit, length)}).get();
        require(existing != nullptr, "Could not create MIDI scene cell");
        auto* midi = static_cast<te::MidiClip*>(existing);
        midi->setUsesProxy(false);
        // The default launcher preparation sets its own source loop. Scene
        // repeats instead restart the complete editable cell at its boundary.
        midi->disableLooping();
        midi->setPosition({{{}, beatTime(*edit, length)}, {}});
    }
    require(existing != nullptr, "Add a clip to this scene cell first");
    if (name.isNotEmpty()) existing->setName(name);
    existing->state.setProperty(sceneLoop, loop, undo);
    if (!liveDrumPlacement) edit->restartPlayback();
    return object({{"clipId", existing->itemID.toString()}});
}
}
