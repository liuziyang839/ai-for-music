#include "DrumPattern.h"
#include "TrackVersions.h"
#include "Timeline.h"
#include <cmath>

namespace afm {
using namespace juce;
namespace {
const Identifier libraryType("AFM_DRUM_PATTERNS"), patternType("AFM_DRUM_PATTERN"), laneType("LANE"), stepType("STEP");
constexpr int maxPatterns = 128, maxSteps = 128, maxLanes = 32, maxNotes = 10000;

struct Step {
    int index = 0, velocity = 100, repeats = 1;
    double offset = 0, gate = 0.8, probability = 1;
    bool operator==(const Step&) const = default;
};
struct Lane {
    int note = 0, cycle = 0;
    double grid = 0; // Zero inherits the pattern grid, including in legacy projects.
    std::vector<Step> steps;
    bool operator==(const Lane&) const = default;
};
struct Pattern {
    String id, name;
    int count = 16;
    double grid = 0.25, swing = 0;
    uint32_t seed = 0;
    std::vector<Lane> lanes;
    double length() const { return grid * count; }
    double rate(const Lane& lane) const { return lane.grid > 0 ? lane.grid : grid; }
    int steps(const Lane& lane) const { return std::max(1, (int)std::lround(length() / rate(lane) + 1e-12)); }
};

double canonicalRate(double value) {
    if (value <= 0) return 0;
    for (const auto denominator : {1, 2, 3, 4, 6, 8, 12, 16})
        if (std::abs(value - 1.0 / denominator) < 1e-9) return 1.0 / denominator;
    return value;
}

double stepRate(const var& params, double legacy = 0, bool inheritLegacy = false) {
    const auto value = numberField(params, "stepBeats", 1.0 / 16 - 1e-5, 1.0 + 1e-5);
    if (!inheritLegacy && legacy > 0 && std::abs(value - legacy) < 1e-9) return legacy;
    for (const auto denominator : {1, 2, 3, 4, 6, 8, 12, 16})
        if (std::abs(value - 1.0 / denominator) < 1e-5) return 1.0 / denominator;
    // Older versions accepted other pattern rates. A full editor round trip
    // may echo that stored rate, including the effective rate of inherited rows.
    if (legacy > 0 && std::abs(value - legacy) < 1e-9) return inheritLegacy ? 0 : legacy;
    require(false, "stepBeats must be 1, 1/2, 1/3, 1/4, 1/6, 1/8, 1/12 or 1/16 beats");
    return value;
}

ValueTree patternState(const te::Edit& edit, const String& id) {
    auto state = edit.state.getChildWithName(libraryType).getChildWithProperty("id", id);
    require(state.hasType(patternType), "Drum pattern not found");
    return state;
}

Pattern readPattern(ValueTree state, bool full = true) {
    Pattern p{state["id"].toString(), state["name"].toString(), (int)state["stepCount"], canonicalRate((double)state["stepBeats"]), (double)state["swing"]};
    p.seed = (uint32_t)(int)state.getProperty("seed", 0);
    if (!full) return p;
    for (const auto& row : state) {
        Lane lane{(int)row["note"], (int)row["cycle"], canonicalRate((double)row.getProperty("stepBeats", 0.0))};
        for (const auto& hit : row)
            lane.steps.push_back({(int)hit["index"], (int)hit["velocity"], (int)hit["repeats"], (double)hit["offset"], (double)hit["gate"], (double)hit.getProperty("probability", 1.0)});
        std::sort(lane.steps.begin(), lane.steps.end(), [](const auto& a, const auto& b) { return a.index < b.index; });
        p.lanes.push_back(std::move(lane));
    }
    return p;
}

ValueTree storePattern(const Pattern& p) {
    auto state = te::createValueTree(patternType, "id", p.id, "name", p.name, "stepCount", p.count, "stepBeats", p.grid, "swing", p.swing, "seed", (int)p.seed);
    for (const auto& row : p.lanes) {
        auto lane = te::createValueTree(laneType, "note", row.note, "cycle", row.cycle);
        if (row.grid > 0) lane.setProperty("stepBeats", row.grid, nullptr);
        for (const auto& hit : row.steps)
            lane.appendChild(te::createValueTree(stepType, "index", hit.index, "velocity", hit.velocity,
                "repeats", hit.repeats, "offset", hit.offset, "gate", hit.gate, "probability", hit.probability), nullptr);
        state.appendChild(lane, nullptr);
    }
    return state;
}

String patternName(const var& p) {
    auto name = stringField(p, "name").trim();
    require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"), "Use a drum pattern name of 1 to 100 characters on one line");
    return name;
}

Pattern draftPattern(const var& params, Pattern p) {
    const auto legacyGrid = p.id.isNotEmpty() ? p.grid : 0;
    if (p.id.isEmpty() || params.hasProperty("name")) p.name = patternName(params);
    if (params.hasProperty("stepCount")) p.count = integerField(params, "stepCount", 1, maxSteps);
    if (params.hasProperty("stepBeats")) p.grid = stepRate(params, legacyGrid);
    if (params.hasProperty("swing")) p.swing = numberField(params, "swing", 0, 0.4);
    if (params.hasProperty("seed")) p.seed = (uint32_t)integerField(params, "seed", 0, 2147483647);
    if (params.hasProperty("lanes")) {
        const auto* rows = params["lanes"].getArray();
        require(rows && rows->size() <= maxLanes, "Use up to 32 drum lanes");
        p.lanes.clear();
        std::set<int> usedNotes;
        for (const auto& row : *rows) {
            Lane lane;
            lane.note = integerField(row, "note", 0, 127);
            if (row.hasProperty("stepBeats")) lane.grid = stepRate(row, legacyGrid, true);
            const auto count = p.steps(lane);
            lane.cycle = row.hasProperty("cycle") ? integerField(row, "cycle", 0, count) : 0;
            require(usedNotes.insert(lane.note).second, "Drum lane notes must be unique");
            const auto* hits = row["steps"].getArray();
            require(hits && hits->size() <= count, "Invalid drum steps array");
            std::set<int> indices;
            for (const auto& item : *hits) {
                Step hit;
                hit.index = integerField(item, "index", 0, count - 1);
                require(indices.insert(hit.index).second, "Drum steps in a lane must be unique");
                if (item.hasProperty("velocity")) hit.velocity = integerField(item, "velocity", 1, 127);
                if (item.hasProperty("repeats")) hit.repeats = integerField(item, "repeats", 1, 8);
                if (item.hasProperty("offset")) hit.offset = numberField(item, "offset", -0.25, 0.25);
                if (item.hasProperty("gate")) hit.gate = numberField(item, "gate", 0.1, 1.0);
                if (item.hasProperty("probability")) hit.probability = numberField(item, "probability", 0, 1);
                lane.steps.push_back(hit);
            }
            std::sort(lane.steps.begin(), lane.steps.end(), [](const auto& a, const auto& b) { return a.index < b.index; });
            p.lanes.push_back(std::move(lane));
        }
    }
    for (const auto& lane : p.lanes) {
        const auto count = p.steps(lane);
        const auto cycle = lane.cycle == 0 ? count : lane.cycle;
        require(cycle <= count && (lane.steps.empty() || lane.steps.back().index < cycle),
            "Remove steps beyond the new lane length before shortening it");
    }
    return p;
}

var describe(const Pattern& p, bool full, int references = 0) {
    auto data = object({{"id", p.id}, {"name", p.name}, {"stepCount", p.count}, {"stepBeats", p.grid}, {"swing", p.swing},
        {"lengthBeats", p.length()}, {"references", references}, {"seed", (int)p.seed}});
    if (full) {
        Array<var> rows;
        for (const auto& row : p.lanes) {
            Array<var> hits;
            for (const auto& hit : row.steps)
                hits.add(object({{"index", hit.index}, {"velocity", hit.velocity}, {"repeats", hit.repeats}, {"offset", hit.offset}, {"gate", hit.gate}, {"probability", hit.probability}}));
            rows.add(object({{"note", row.note}, {"cycle", row.cycle}, {"stepBeats", p.rate(row)}, {"stepCount", p.steps(row)}, {"steps", hits}}));
        }
        data.getDynamicObject()->setProperty("lanes", rows);
    }
    return data;
}

Array<var> compile(const Pattern& p) {
    struct Hit { int pitch, velocity; double at, length; };
    struct Cell { const Step* step; int index; double at; };
    std::vector<Hit> hits;
    const auto accepted = [&](const Step& step, int note, int index) {
        if (step.probability >= 1) return true;
        uint32_t hash = p.seed ^ ((uint32_t)note * 0x9e3779b9u) ^ ((uint32_t)index * 0x85ebca6bu);
        hash ^= hash >> 16; hash *= 0x7feb352du; hash ^= hash >> 15; hash *= 0x846ca68bu; hash ^= hash >> 16;
        return (hash + .5) / 4294967296.0 < step.probability;
    };
    for (const auto& lane : p.lanes) {
        std::vector<Cell> cells;
        const auto grid = p.rate(lane);
        const auto count = p.steps(lane);
        const auto beat = [&](int index) { return (index + (index % 2 == 1 ? p.swing : 0.0)) * grid; };
        const auto cycle = lane.cycle == 0 ? count : lane.cycle;
        require(cycle > 0, "Invalid drum lane length");
        for (int base = 0; base < count; base += cycle)
            for (const auto& step : lane.steps) if (const auto index = base + step.index; index < count && accepted(step, lane.note, index)) {
                const auto at = std::max(0.0, beat(index) + step.offset * grid);
                if (at < p.length() - 1e-9) cells.push_back({&step, index, at});
            }
        for (size_t i = 0; i < cells.size(); ++i) {
            const auto& [step, index, at] = cells[i];
            auto end = std::min(p.length(), beat(index + 1));
            if (i + 1 < cells.size()) end = std::min(end, cells[i + 1].at);
            const auto spacing = (end - at) / step->repeats;
            require(hits.size() + (size_t)step->repeats <= maxNotes, "Pattern would exceed the MIDI note limit");
            const auto length = std::max(0.001, spacing * step->gate);
            for (int repeat = 0; repeat < step->repeats; ++repeat)
                hits.push_back({lane.note, step->velocity, at + spacing * repeat, length});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) {
        return a.at == b.at ? a.pitch < b.pitch : a.at < b.at;
    });
    Array<var> notes;
    for (const auto& hit : hits)
        notes.add(object({{"pitch", hit.pitch}, {"startBeat", hit.at}, {"lengthBeats", hit.length}, {"velocity", hit.velocity}}));
    return notes;
}

template <typename Visit>
void visitLinks(te::Edit& edit, Visit visit, bool includeAlternatives = true) {
    for (auto* track : te::getAudioTracks(edit)) {
        for (auto* clip : track->getClips())
            if (clip->state.hasProperty(drumPatternProperty)) visit(clip->state, dynamic_cast<te::MidiClip*>(clip), *track);
        for (auto* slot : track->getClipSlotList().getClipSlots())
            if (auto* clip = slot->getClip(); clip && clip->state.hasProperty(drumPatternProperty))
                visit(clip->state, dynamic_cast<te::MidiClip*>(clip), *track);
        for (const auto& clip : frozenSource(*track))
            if (clip.hasProperty(drumPatternProperty)) visit(clip, nullptr, *track);
        if (includeAlternatives)
            for (const auto& clip : inactiveVersionClips(*track))
                if (clip.hasProperty(drumPatternProperty)) visit(clip, nullptr, *track);
    }
}

bool overlaps(const te::Clip& clip, double start, double end) {
    return clip.getStartBeat().inBeats() < end - timelineEpsilon && clip.getEndBeat().inBeats() > start + timelineEpsilon;
}

struct Update {
    te::MidiClip* clip;
    std::optional<te::ClipPosition> position;
};

std::vector<Update> planUpdates(te::Edit& edit, const Pattern& old, const Pattern& next) {
    std::vector<Update> updates;
    if (old.count == next.count && old.grid == next.grid && old.swing == next.swing && old.lanes == next.lanes && old.seed == next.seed) return updates;
    visitLinks(edit, [&](const ValueTree& state, te::MidiClip* clip, te::AudioTrack& track) {
        if (state[drumPatternProperty].toString() != old.id) return;
        require(clip && !isFrozenTrack(track), "Unfreeze tracks that use this pattern before changing its steps");
        std::optional<te::ClipPosition> position;
        if (std::abs(clipLength(*clip) - old.length()) < 1e-6 && std::abs(clip->getOffsetInBeats().inBeats()) < 1e-6
            && std::abs(old.length() - next.length()) > timelineEpsilon) {
            const auto start = clip->getStartBeat().inBeats(), end = start + next.length();
            const auto stop = beatTime(edit, end);
            require(stop <= te::Edit::getMaximumEditEnd(), "Pattern length exceeds the project time limits");
            if (clip->getClipSlot() == nullptr && next.length() > old.length())
                for (auto* other : track.getClips())
                    require(other == clip || !overlaps(*other, start + old.length(), end), "The longer pattern would overlap another timeline clip");
            position = te::ClipPosition{{clip->getPosition().getStart(), stop}, {}};
        }
        updates.push_back({clip, position});
    }, false);
    return updates;
}
}

void refreshVersionDrumPattern(te::MidiClip& clip) {
    const auto id = clip.state[drumPatternProperty].toString();
    if (id.isEmpty()) return;
    const auto pattern = patternState(clip.edit, id);
    if (pattern.isValid()) replaceMidiNotes(clip, compile(readPattern(pattern)), false);
}

Array<var> drumPatternsSnapshot(te::Edit& edit) {
    Array<var> result;
    auto library = edit.state.getChildWithName(libraryType);
    if (!library.isValid() || library.getNumChildren() == 0) return result;
    std::map<String, int> counts;
    visitLinks(edit, [&](const ValueTree& state, te::MidiClip*, te::AudioTrack&) { ++counts[state[drumPatternProperty].toString()]; });
    for (const auto& state : library) if (state.hasType(patternType)) {
        const auto p = readPattern(state, false);
        result.add(describe(p, false, counts[p.id]));
    }
    return result;
}

var Session::executeDrumPattern(const String& method, const var& p) {
    const auto id = p.hasProperty("patternId") ? stringField(p, "patternId") : String();
    const auto current = id.isNotEmpty() ? patternState(*edit, id) : ValueTree();
    const auto saved = current.isValid() ? readPattern(current) : Pattern{};
    if (method == "drum.pattern_get") {
        if (!current.isValid()) return drumPatternsSnapshot(*edit);
        int count = 0;
        visitLinks(*edit, [&](const ValueTree& clip, te::MidiClip*, te::AudioTrack&) { count += clip[drumPatternProperty].toString() == id; });
        return describe(saved, true, count);
    }
    if (method == "drum.pattern_preview") {
        const auto next = draftPattern(p, saved);
        return object({{"pattern", describe(next, true)}, {"notes", compile(next)}});
    }
    require(!edit->getTransport().isRecording(), "Cannot edit drum patterns while recording");
    if (method == "drum.pattern_remove")
        require(!edit->getTransport().isPlaying(), "Stop playback before removing drum patterns");
    auto* undo = &edit->getUndoManager();
    if (method == "drum.pattern_save") {
        auto next = draftPattern(p, saved);
        const auto notes = compile(next);
        const auto updates = current.isValid() ? planUpdates(*edit, saved, next) : std::vector<Update>{};
        auto library = edit->state.getChildWithName(libraryType);
        const int index = library.indexOf(current);
        if (!current.isValid()) {
            require(library.getNumChildren() < maxPatterns, "Drum pattern library is full");
            next.id = Uuid().toString();
        }
        auto state = storePattern(next);
        int references = 0;
        visitLinks(*edit, [&](const ValueTree& clip, te::MidiClip*, te::AudioTrack&) {
            references += clip[drumPatternProperty].toString() == next.id;
        });
        const auto result = describe(next, true, references);
        if (drumSaveBurst.id != next.id) drumSaveBurst = {};
        if (!current.isEquivalentTo(state)) {
            Array<const UndoableAction*> actions;
            undo->getActionsInCurrentTransaction(actions);
            const bool merge = current.isValid() && drumSaveBurst.id == next.id && drumSaveBurst.revision == revision
                && Time::getMillisecondCounterHiRes() - drumSaveBurst.at <= 300
                && !actions.isEmpty() && actions.getLast() == drumSaveBurst.tail && !undo->canRedo();
            // A failed save must preserve earlier successful saves in this group.
            std::vector<std::pair<ValueTree, ValueTree>> rollback;
            if (merge) for (const auto& update : updates)
                rollback.emplace_back(update.clip->state, update.clip->state.createCopy());
            if (!merge) undo->beginNewTransaction(method);
            try {
                library = edit->state.getOrCreateChildWithName(libraryType, undo);
                if (current.isValid()) library.removeChild(current, undo);
                library.addChild(state, index, undo);
                for (const auto& update : updates) {
                    if (update.position) update.clip->setPosition(*update.position);
                    // MidiList edits invalidate the clip's cached sequence and use
                    // Tracktion's normal asynchronous clip/graph update path.
                    replaceMidiNotes(*update.clip, notes, false);
                }
            } catch (...) {
                if (merge) {
                    library.removeChild(state, undo);
                    if (current.getParent() != library) library.addChild(current, index, undo);
                    for (auto& [target, before] : rollback) target.copyPropertiesAndChildrenFrom(before, undo);
                } else {
                    undo->undoCurrentTransactionOnly();
                    undo->beginNewTransaction();
                }
                drumSaveBurst = {};
                throw;
            }
            drumSaveBurst.id = next.id;
            drumSaveBurst.at = Time::getMillisecondCounterHiRes();
        } else if (drumSaveBurst.id.isNotEmpty()) {
            drumSaveBurst.at = Time::getMillisecondCounterHiRes();
        }
        return result;
    }

    if (method == "drum.pattern_detach" || (method == "drum.pattern_clone" && p.hasProperty("clipId"))) {
        const auto clipId = stringField(p, "clipId");
        auto* target = sceneClip(clipId);
        if (!target) target = clip(clipId);
        auto* owner = dynamic_cast<te::AudioTrack*>(target->getTrack());
        if (owner) requireEditableClips(*owner);
        const auto source = target->state[drumPatternProperty].toString();
        require(source.isNotEmpty() && (id.isEmpty() || source == id), "Choose a clip linked to this drum pattern");
        if (method == "drum.pattern_detach") {
            target->state.removeProperty(drumPatternProperty, undo);
            return object({{"clipId", clipId}});
        }
        auto copy = readPattern(patternState(*edit, source));
        auto library = edit->state.getChildWithName(libraryType);
        require(library.getNumChildren() < maxPatterns, "Drum pattern library is full");
        copy.id = Uuid().toString();
        copy.name = p.hasProperty("name") ? patternName(p) : copy.name.substring(0, 91) + " (Copy)";
        library.addChild(storePattern(copy), -1, undo);
        target->state.setProperty(drumPatternProperty, copy.id, undo);
        target->setName(copy.name);
        return describe(copy, true, 1);
    }
    require(current.isValid(), "Choose a drum pattern");
    auto library = edit->state.getChildWithName(libraryType);
    if (method == "drum.pattern_clone") {
        require(library.getNumChildren() < maxPatterns, "Drum pattern library is full");
        auto copy = saved;
        copy.id = Uuid().toString();
        copy.name = p.hasProperty("name") ? patternName(p) : copy.name.substring(0, 91) + " (Copy)";
        library.addChild(storePattern(copy), -1, undo);
        return describe(copy, true);
    }
    if (method == "drum.pattern_remove") {
        visitLinks(*edit, [&](const ValueTree& clip, te::MidiClip*, te::AudioTrack&) {
            require(clip[drumPatternProperty].toString() != id, "Detach or remove every placement before deleting this pattern");
        });
        library.removeChild(current, undo);
        return true;
    }

    require(method == "drum.pattern_place", "Unknown drum pattern command");
    const auto trackId = stringField(p, "trackId");
    auto* target = track(trackId);
    require(!isMixerTrack(*target) && isInstrumentTrack(*target), "Choose an instrument track for the drum pattern");
    requireEditableClips(*target);
    const auto notes = compile(saved);
    const auto channel = p.hasProperty("midiChannel") ? integerField(p, "midiChannel", 1, 16) : 1;
    const auto linked = !p.hasProperty("linked") || boolField(p, "linked");
    te::MidiClip* clip = nullptr;
    if (p.hasProperty("sceneId")) {
        require(!p.hasProperty("startBeat"), "Choose a scene or a timeline position");
        auto result = executeScenes("scene.cell_set", object({{"sceneId", stringField(p, "sceneId")}, {"trackId", trackId},
            {"name", saved.name}, {"lengthBeats", saved.length()}, {"requireEmpty", true},
            {"loop", !p.hasProperty("loop") || boolField(p, "loop")}}), true);
        clip = dynamic_cast<te::MidiClip*>(sceneClip(result["clipId"].toString()));
    } else {
        const auto start = numberField(p, "startBeat", 0, 1000000), end = start + saved.length();
        require(beatTime(*edit, end) <= te::Edit::getMaximumEditEnd(), "Pattern placement exceeds the project time limits");
        for (auto* existing : target->getClips())
            require(!overlaps(*existing, start, end), "Pattern placement would overlap an existing clip");
        clip = target->insertMIDIClip(saved.name, {beatTime(*edit, start), beatTime(*edit, end)}, nullptr).get();
    }
    require(clip != nullptr, "Could not place the drum pattern");
    clip->setUsesProxy(false);
    clip->setMidiChannel(te::MidiChannel(channel));
    replaceMidiNotes(*clip, notes);
    if (linked) clip->state.setProperty(drumPatternProperty, id, undo);
    return object({{"clipId", clip->itemID.toString()}, {"patternId", id}, {"linked", linked}, {"noteCount", notes.size()}});
}
}
