#include "Groove.h"
#include "Commands.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Harmony.h"
#include "Timeline.h"
#include "TransientEdits.h"
#include <array>

namespace afm {
using namespace juce;
namespace {
const Identifier libraryType("AFM_GROOVES"), grooveType("AFM_GROOVE"), cellType("CELL");
constexpr int maxGrooves = 64, maxSteps = 256, maxTargets = 32, maxNotes = 10000;

ValueTree findGroove(const te::Edit& edit, const String& id) {
    auto result = edit.state.getChildWithName(libraryType).getChildWithProperty("id", id);
    require(result.hasType(grooveType), "Groove template not found");
    return result;
}

String grooveName(const te::Edit& edit, const var& p, const String& except = {}) {
    const auto name = stringField(p, "name").trim();
    require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"), "Use a groove name of 1 to 100 characters on one line");
    for (const auto& existing : edit.state.getChildWithName(libraryType))
        require(existing["id"].toString() == except || !existing[te::IDs::name].toString().equalsIgnoreCase(name),
            "A groove with this name already exists");
    return name;
}

var describeGroove(const ValueTree& state, bool full) {
    auto result = object({{"id", state["id"]}, {"name", state[te::IDs::name]}, {"sourceType", state["sourceType"]},
        {"grid", (double)state["grid"]}, {"stepCount", (int)state["stepCount"]}, {"filled", state.getNumChildren()}});
    if (full) {
        Array<var> cells;
        for (const auto& cell : state) if (cell.hasType(cellType))
            cells.add(object({{"index", (int)cell["index"]}, {"offset", (double)cell["offset"]},
                {"velocity", cell.hasProperty("velocity") ? var((int)cell["velocity"]) : var()}}));
        result.getDynamicObject()->setProperty("cells", cells);
    }
    return result;
}

struct MidiNoteWindow {
    te::MidiNote* note;
    double start, duration;
};

std::vector<MidiNoteWindow> visibleMidi(te::MidiClip& clip, double length) {
    require(!clip.isLooping(), "Choose a non-looped MIDI clip for groove editing");
    const auto offset = clip.getOffsetInBeats().inBeats();
    std::vector<MidiNoteWindow> visible;
    // Match the order of visibleNotes, including trimmed pickups as indices.
    for (auto* note : clip.getSequence().getNotes()) {
        const auto start = note->getStartBeat().inBeats() - offset;
        const auto duration = note->getLengthBeats().inBeats();
        if (std::min(length, start + duration) > std::max(0.0, start) + 1e-9)
            visible.push_back({note, start, duration});
    }
    return visible;
}

std::vector<bool> noteSelection(const var& p, int count) {
    const bool all = !p.hasProperty("noteIndices");
    std::vector<bool> selected((size_t)count, all);
    if (all) return selected;
    const auto* indices = p["noteIndices"].getArray();
    require(indices && !indices->isEmpty() && indices->size() <= maxNotes && count > 0, "Select MIDI notes from the visible clip");
    for (const auto& item : *indices) {
        const auto index = (size_t)integerField(object({{"noteIndex", item}}), "noteIndex", 0, count - 1);
        require(!selected[index], "Use each MIDI note index once");
        selected[index] = true;
    }
    return selected;
}

ValueTree captureGroove(te::Clip& source, const var& p, const String& id) {
    const auto name = grooveName(source.edit, p);
    const double length = clipLength(source);
    const auto grid = numberField(p, "grid", .03125, 4);
    const auto steps = p.hasProperty("stepCount") ? integerField(p, "stepCount", 1, maxSteps)
        : (int)std::clamp(std::llround(length / grid), 1LL, (long long)maxSteps);
    std::vector<std::optional<GrooveCell>> cells((size_t)steps);
    const auto add = [&](double beat, std::optional<int> velocity) {
        if (beat < -timelineEpsilon || beat >= steps * grid) return;
        beat = std::max(0.0, beat);
        const auto index = std::llround(beat / grid);
        const auto offset = beat - index * grid;
        auto& cell = cells[(size_t)(index % steps)];
        if (!cell || velocity.value_or(0) > cell->velocity.value_or(0)
            || (velocity == cell->velocity && std::abs(offset) < std::abs(cell->offset)))
            cell = GrooveCell{offset, velocity};
    };
    auto* midi = dynamic_cast<te::MidiClip*>(&source);
    if (midi) {
        require(!p.hasProperty("audio"), "MIDI groove capture uses note indices");
        const auto notes = visibleMidi(*midi, length);
        const auto selected = noteSelection(p, (int)notes.size());
        for (size_t i = 0; i < notes.size(); ++i)
            if (selected[i]) add(notes[i].start, notes[i].note->getVelocity());
    } else {
        require(!p.hasProperty("noteIndices") && p["audio"].isObject(), "Choose detected audio hits for the groove");
        const TransientSource audio(source);
        require(stringField(p["audio"], "sourceVersion") == audio.version(), "Audio source changed; detect transients again");
        const auto* hits = p["audio"]["hits"].getArray();
        require(hits && !hits->isEmpty() && hits->size() <= 512, "Choose 1 to 512 audio hits for the groove");
        const auto first = std::max(0.0, audio.first()), last = std::min(audio.duration, audio.last());
        std::set<double> seen;
        for (const auto& hit : *hits) {
            const auto at = numberField(hit, "sourceSeconds", first, last);
            require(at < last && seen.insert(at).second, "Choose distinct audio hits inside the clip");
            std::optional<int> velocity;
            if (hit.hasProperty("strength")) velocity = std::max(1, roundToInt(numberField(hit, "strength", 0, 1) * 127));
            add(std::max(0.0, audio.toBeat(at) - audio.startBeat), velocity);
        }
    }
    auto state = te::createValueTree(grooveType, "id", id, te::IDs::name, name, "sourceType", midi ? "midi" : "audio",
        "grid", grid, "stepCount", steps);
    for (int i = 0; i < steps; ++i) if (const auto& cell = cells[(size_t)i]) {
        auto node = te::createValueTree(cellType, "index", i, "offset", cell->offset);
        if (cell->velocity) node.setProperty("velocity", *cell->velocity, nullptr);
        state.appendChild(node, nullptr);
    }
    require(state.getNumChildren() > 0, "No source hits fall inside the groove cycle");
    return state;
}

struct MidiMove {
    MidiNoteWindow source;
    double desired, target;
    int velocity;
    bool selected;
    String status;
};

void resolvePitch(std::vector<MidiMove*>& notes) {
    struct Cluster { size_t first, last; double end; };
    std::vector<Cluster> clusters;
    for (size_t i = 0; i < notes.size(); ++i) {
        const auto& source = notes[i]->source;
        const auto end = source.start + source.duration;
        if (clusters.empty() || source.start >= clusters.back().end - timelineEpsilon)
            clusters.push_back({i, i, end});
        else {
            clusters.back().last = i;
            clusters.back().end = std::max(end, clusters.back().end);
        }
    }
    std::vector<size_t> candidates;
    for (size_t i = 0; i < clusters.size(); ++i) {
        const auto& cluster = clusters[i];
        if (cluster.first == cluster.last) {
            if (notes[cluster.first]->status == "pending") candidates.push_back(i);
        } else {
            // Keep the timing of an existing overlapping same-pitch group intact.
            for (size_t n = cluster.first; n <= cluster.last; ++n)
                if (notes[n]->status == "pending") notes[n]->status = "collision";
        }
    }
    const auto distance = [&](size_t index) {
        const auto& move = *notes[clusters[index].first];
        return std::abs(move.desired - move.source.start);
    };
    std::stable_sort(candidates.begin(), candidates.end(), [&](size_t a, size_t b) { return distance(a) < distance(b); });
    for (const auto i : candidates) {
        auto& cluster = clusters[i];
        auto& move = *notes[cluster.first];
        const auto end = move.desired + move.source.duration;
        if ((i > 0 && move.desired < clusters[i - 1].end - timelineEpsilon)
            || (i + 1 < clusters.size() && end > notes[clusters[i + 1].first]->target + timelineEpsilon)) {
            move.status = "collision";
        } else {
            move.target = move.desired;
            cluster.end = end;
            move.status = "moved";
        }
    }
}

struct MidiPlan {
    std::vector<MidiMove> moves;
    var result;
};

MidiPlan planMidi(te::MidiClip& clip, const var& target, const GrooveMap& groove, const GrooveSettings& settings) {
    if (auto* track = clip.getAudioTrack()) requireEditableClips(*track);
    require(!clip.state.getChildWithName("AFM_PLAYER").isValid(), "请先转为 MIDI，再编辑演奏员音符");
    require(!clip.state.getChildWithName(harmonyPartType).isValid(), "Detach the harmony part before editing its notes");
    require(!clip.state.hasProperty(drumPatternProperty), "Detach the drum pattern before editing its MIDI notes");
    const auto length = clipLength(clip);
    const auto start = clip.getStartBeat().inBeats();
    const auto earliest = std::max(0.0, -clip.getOffsetInBeats().inBeats());
    const auto origin = settings.origin(clip.edit, start);
    const auto notes = visibleMidi(clip, length);
    const auto selected = noteSelection(target, (int)notes.size());
    MidiPlan plan;
    plan.moves.reserve(notes.size());
    std::array<std::vector<MidiMove*>, 128> pitches;
    for (size_t i = 0; i < notes.size(); ++i) {
        const auto& note = notes[i];
        const auto at = note.start;
        const auto velocity = note.note->getVelocity();
        auto& move = plan.moves.emplace_back(MidiMove{note, at, at, velocity, selected[i], "unmatched"});
        pitches[(size_t)note.note->getNoteNumber()].push_back(&move);
        if (!move.selected) continue;
        if (at < -timelineEpsilon) {
            move.status = "edge";
        } else if (const auto match = groove.match(start + at, origin, settings.capture)) {
            move.velocity = std::clamp(roundToInt(velocity + match->velocityDelta * settings.velocity), 1, 127);
            move.desired = at + (match->beat - start - at) * settings.timing;
            if (std::abs(move.desired - at) < timelineEpsilon) move.status = "matched";
            else if (at + note.duration > length + timelineEpsilon || move.desired < earliest - timelineEpsilon
                     || move.desired + note.duration > length + timelineEpsilon) move.status = "edge";
            else {
                move.desired = std::max(earliest, move.desired);
                move.status = "pending";
            }
        }
    }
    for (auto& pitch : pitches) if (!pitch.empty()) resolvePitch(pitch);

    int moved = 0, accented = 0, changed = 0, blocked = 0;
    Array<var> positions;
    for (size_t i = 0; i < plan.moves.size(); ++i) {
        const auto& move = plan.moves[i];
        if (!move.selected) continue;
        const auto timed = move.status == "moved";
        const auto velocity = move.source.note->getVelocity();
        const auto accent = velocity != move.velocity;
        moved += timed;
        accented += accent;
        changed += timed || accent;
        blocked += move.status == "edge" || move.status == "collision";
        const auto before = std::max(0.0, move.source.start);
        positions.add(object({{"index", (int)i}, {"pitch", move.source.note->getNoteNumber()},
            {"beforeBeat", before}, {"targetBeat", std::max(0.0, move.target)},
            {"lengthBeats", std::min(length, move.source.start + move.source.duration) - before},
            {"beforeVelocity", velocity}, {"velocity", move.velocity}, {"status", move.status}}));
    }
    plan.result = object({{"clipId", clip.itemID.toString()}, {"name", clip.getName()}, {"lengthBeats", length},
        {"positions", positions}, {"moved", moved}, {"accented", accented}, {"changed", changed}, {"blocked", blocked}});
    return plan;
}
}

std::optional<GrooveMatch> GrooveMap::match(double beat, double origin, double capture) const {
    const auto index = std::llround((beat - origin) / grid);
    const auto straight = origin + index * grid;
    if (std::abs(beat - straight) > grid * .5 * capture + timelineEpsilon) return {};
    const auto count = (long long)cells.size();
    const auto& cell = cells[(size_t)((index % count + count) % count)];
    if (!cell) return {};
    return GrooveMatch{straight + cell->offset, cell->velocity ? *cell->velocity - meanVelocity : 0.0};
}

double GrooveSettings::origin(const te::Edit& edit, double clipStart) const {
    return fromBar ? meterBarAt(edit.tempoSequence, clipStart).start : clipStart;
}

GrooveSettings grooveSettings(const var& p) {
    const auto phase = p.hasProperty("phase") ? stringField(p, "phase") : "clip";
    require(phase == "clip" || phase == "bar", "Choose clip or bar phase");
    return {p.hasProperty("timing") ? numberField(p, "timing", 0, 1) : 1.0,
        p.hasProperty("velocity") ? numberField(p, "velocity", 0, 1) : 0.0,
        p.hasProperty("capture") ? numberField(p, "capture", 0, 1) : 1.0, phase == "bar"};
}

GrooveMap readGroove(const te::Edit& edit, const String& id) {
    const auto state = findGroove(edit, id);
    const auto grid = (double)state["grid"];
    const auto steps = (int)state["stepCount"];
    require(grid >= .03125 && grid <= 4 && steps >= 1 && steps <= maxSteps, "Invalid groove template");
    GrooveMap groove{grid, std::vector<std::optional<GrooveCell>>((size_t)steps), 0};
    int sum = 0, count = 0;
    for (const auto& node : state) if (node.hasType(cellType)) {
        const auto index = (int)node["index"];
        const auto offset = (double)node["offset"];
        require(isPositiveAndBelow(index, steps) && std::abs(offset) <= grid * .5 + timelineEpsilon, "Invalid groove step");
        std::optional<int> velocity;
        if (node.hasProperty("velocity")) {
            velocity = (int)node["velocity"];
            require(*velocity >= 1 && *velocity <= 127, "Invalid groove accent");
            sum += *velocity;
            ++count;
        }
        groove.cells[(size_t)index] = GrooveCell{offset, velocity};
    }
    if (count > 0) groove.meanVelocity = (double)sum / count;
    return groove;
}

GrooveMap capturePlayerMidiGroove(te::MidiClip& clip, double grid, int steps) {
    require(grid >= .03125 && grid <= 4 && steps >= 1 && steps <= maxSteps, "Invalid groove capture range");
    GrooveMap groove{grid, std::vector<std::optional<GrooveCell>>((size_t)steps), 0};
    for (const auto& note : visibleNotes(clip)) {
        if ((bool)note["muted"] || (bool)note["startsBeforeClip"]) continue;
        const double beat = note["startBeat"];
        if (beat < 0 || beat >= steps * grid) continue;
        const auto index = std::llround(beat / grid);
        const auto offset = beat - index * grid;
        const int velocity = note["velocity"];
        auto& cell = groove.cells[(size_t)(index % steps)];
        if (!cell || velocity > cell->velocity.value_or(0)
            || (velocity == cell->velocity && std::abs(offset) < std::abs(cell->offset))) cell = GrooveCell{offset, velocity};
    }
    int count = 0;
    for (const auto& cell : groove.cells) if (cell && cell->velocity) { groove.meanVelocity += *cell->velocity; ++count; }
    if (count > 0) groove.meanVelocity /= count;
    return groove;
}

Array<var> grooveSummaries(const te::Edit& edit) {
    Array<var> result;
    for (const auto& state : edit.state.getChildWithName(libraryType))
        if (state.hasType(grooveType)) result.add(describeGroove(state, false));
    return result;
}

var Session::executeGroove(const String& method, const var& p) {
    const auto findClip = [&](const String& id) {
        if (auto* cell = sceneClip(id)) return cell;
        return clip(id);
    };
    auto* undo = &edit->getUndoManager();
    if (method == "groove.get")
        return p.hasProperty("grooveId") ? describeGroove(findGroove(*edit, stringField(p, "grooveId")), true) : var(grooveSummaries(*edit));
    if (method == "groove.capture" || method == "groove.capture_preview") {
        const bool apply = method == "groove.capture";
        auto state = captureGroove(*findClip(stringField(p, "clipId")), p, apply ? Uuid().toString() : String());
        if (apply) {
            require(!edit->getTransport().isRecording(), "Stop recording before editing grooves");
            auto library = edit->state.getOrCreateChildWithName(libraryType, undo);
            require(library.getNumChildren() < maxGrooves, "Use up to 64 groove templates in one project");
            library.appendChild(state, undo);
        }
        return describeGroove(state, true);
    }
    const auto id = stringField(p, "grooveId");
    if (method == "groove.rename" || method == "groove.remove") {
        require(!edit->getTransport().isRecording(), "Stop recording before editing grooves");
        auto state = findGroove(*edit, id);
        if (method == "groove.rename") state.setProperty(te::IDs::name, grooveName(*edit, p, id), undo);
        else state.getParent().removeChild(state, undo);
        return true;
    }
    const bool apply = method == "groove.midi_apply";
    require(apply || method == "groove.midi_preview", "Unknown groove command");
    if (apply) require(!edit->getTransport().isRecording(), "Stop recording before editing grooves");
    const auto groove = readGroove(*edit, id);
    const auto settings = grooveSettings(p);
    const auto* targets = p["targets"].getArray();
    require(targets && targets->size() >= 1 && targets->size() <= maxTargets, "Choose 1 to 32 MIDI clips for groove editing");
    std::set<String> seen;
    std::vector<MidiPlan> plans;
    std::vector<te::MidiClip*> targetClips;
    Array<var> results;
    int changed = 0, count = 0;
    for (const auto& target : *targets) {
        const auto clipId = stringField(target, "clipId");
        require(seen.insert(clipId).second, "Use each groove target once");
        auto* midi = dynamic_cast<te::MidiClip*>(findClip(clipId));
        require(midi, "Choose MIDI clips for this groove operation");
        targetClips.push_back(midi);
        auto& plan = plans.emplace_back(planMidi(*midi, target, groove, settings));
        count += plan.result["positions"].getArray()->size();
        require(count <= maxNotes, "Choose up to 10000 MIDI notes for one groove edit");
        changed += (int)plan.result["changed"];
        results.add(plan.result);
    }
    if (apply) {
        require(changed > 0, "No MIDI notes would change with this groove");
        for (size_t i = 0; i < plans.size(); ++i) {
            const auto& plan = plans[i];
            for (const auto& move : plan.moves) if (move.selected) {
                auto& note = *move.source.note;
                if (move.status == "moved")
                    note.setStartAndLength(note.getStartBeat() + te::BeatDuration::fromBeats(move.target - move.source.start),
                        note.getLengthBeats(), undo);
                if (note.getVelocity() != move.velocity) note.setVelocity(move.velocity, undo);
            }
            if (targetClips[i]->state.hasProperty(patternProperty)) syncPatternClipEdits(*targetClips[i]);
        }
    }
    return object({{"grooveId", id}, {"clips", results}, {"changed", changed}, {"canApply", changed > 0}});
}
}
