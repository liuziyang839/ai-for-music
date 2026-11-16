#include "MultiPattern.h"
#include "DrumPattern.h"
#include "FollowActions.h"
#include "Harmony.h"
#include "MidiTools.h"
#include "Timeline.h"
#include "TrackVersions.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace afm {
using namespace juce;

namespace {
const Identifier patternLibraryType("AFM_PATTERNS");
const Identifier patternNodeType("AFM_PATTERN");
const Identifier patternLaneType("AFM_PATTERN_LANE");
const Identifier sceneIdProp("AFM_SCENE_ID");
const Identifier sceneLoopProp("AFM_SCENE_LOOP");
const Identifier exactTimingProp("AFM_EXACT_TIMING");

constexpr int maxPatterns = 256;
constexpr int maxPatternLanes = 128;
constexpr int maxNotes = 10000;
constexpr double minPatternLength = 0.0625;
constexpr double maxPatternLength = 4096.0;
constexpr double defaultPatternLength = 16.0;
constexpr double maxTimelineBeat = 1000000.0;

String colourHex(Colour c) {
    return "#" + c.toDisplayString(false).toLowerCase();
}

Colour parseColourOrDefault(const var& p, Colour fallback) {
    return p.hasProperty("color") && !p["color"].isVoid() ? colourField(p) : fallback;
}

String parsePatternName(const var& p, const String& fallback) {
    if (!p.hasProperty("name") || p["name"].isVoid()) return fallback;
    const auto name = stringField(p, "name").trim();
    require(name.isNotEmpty() && name.length() <= 80 && !name.containsAnyOf("\r\n\t"),
        "Use a single-line pattern name of 1 to 80 characters");
    return name;
}

double parsePatternLength(const var& p, double fallback) {
    if (!p.hasProperty("lengthBeats") || p["lengthBeats"].isVoid()) return fallback;
    require(!p["lengthBeats"].isBool(), "lengthBeats must be a number");
    return numberField(p, "lengthBeats", minPatternLength, maxPatternLength);
}

bool overlapsRange(const te::Clip& clip, double start, double end) {
    return timeBeat(clip.edit, clip.getPosition().getStart()) < end - timelineEpsilon
        && timeBeat(clip.edit, clip.getPosition().getEnd()) > start + timelineEpsilon;
}

void requireInstrumentLaneTrack(te::AudioTrack& track) {
    require(!isMixerTrack(track) && isInstrumentTrack(track), "Choose an instrument track for each pattern lane");
}

te::AudioTrack* findAudioTrackById(te::Edit& edit, const String& trackId) {
    for (auto* t : te::getAudioTracks(edit))
        if (t->itemID.toString() == trackId) return t;
    return nullptr;
}

int findSceneIndex(te::Edit& edit, const String& id) {
    const auto scenes = edit.getSceneList().getScenes();
    for (int i = 0; i < scenes.size(); ++i)
        if (scenes[i]->state[sceneIdProp].toString() == id) return i;
    return -1;
}

ValueTree findPatternNode(const te::Edit& edit, const String& id) {
    const auto lib = edit.state.getChildWithName(patternLibraryType);
    if (!lib.isValid()) return {};
    for (const auto& child : lib)
        if (child.hasType(patternNodeType) && child[te::IDs::id].toString() == id) return child;
    return {};
}

ValueTree findLaneNode(const ValueTree& patternNode, const String& trackId) {
    for (const auto& child : patternNode)
        if (child.hasType(patternLaneType) && child["trackId"].toString() == trackId) return child;
    return {};
}

const Array<var>& validatePatternNotes(const var& holder, double maxLength) {
    const auto* notes = holder["notes"].getArray();
    require(notes != nullptr && notes->size() <= maxNotes, "notes must be an array with at most 10000 notes");
    for (const auto& n : *notes) {
        require(n.isObject(), "Each note must be an object");
        require(!n["pitch"].isBool(), "pitch must be an integer");
        integerField(n, "pitch", 0, 127);
        require(!n["startBeat"].isBool(), "startBeat must be a number");
        const auto at = numberField(n, "startBeat", 0.0, maxLength);
        require(!n["lengthBeats"].isBool(), "lengthBeats must be a number");
        const auto duration = numberField(n, "lengthBeats", 0.001, maxLength);
        require(at + duration <= maxLength + 1e-9, "Note extends beyond pattern length");
        require(!n["velocity"].isBool(), "velocity must be an integer");
        integerField(n, "velocity", 1, 127);
        if (n.hasProperty("muted") && !n["muted"].isVoid()) boolField(n, "muted");
        if (n.hasProperty("chance") && !n["chance"].isVoid()) {
            require(!n["chance"].isBool(), "chance must be a number");
            numberField(n, "chance", 0.0, 1.0);
        }
        if (n.hasProperty("velocityRange") && !n["velocityRange"].isVoid()) {
            require(!n["velocityRange"].isBool(), "velocityRange must be an integer");
            integerField(n, "velocityRange", -127, 127);
        }
    }
    return *notes;
}

ValueTree buildSequenceTreeFromNotes(const Array<var>& notes, const ValueTree& previousSeq = {}) {
    std::map<String, ValueTree> retained;
    if (previousSeq.isValid()) {
        for (const auto& child : previousSeq)
            if (child.hasType(te::IDs::NOTE) && child.hasProperty(noteIdProperty))
                retained[child[noteIdProperty].toString()] = child.createCopy();
    }
    auto seqState = te::MidiList::createMidiList();
    te::MidiList list(seqState, nullptr);
    std::set<String> used;
    for (const auto& n : notes) {
        const auto noteId = n.hasProperty("noteId") ? n["noteId"].toString() : String();
        auto saved = noteId.isNotEmpty() ? retained[noteId] : ValueTree();
        const double at = (double)n["startBeat"];
        const double len = (double)n["lengthBeats"];
        if (saved.isValid()) {
            auto copy = saved.createCopy();
            if (!used.insert(noteId).second) {
                copy.setProperty(noteIdProperty, Uuid().toString(), nullptr);
                copy.removeProperty("AFM_SPLIT_NOTE", nullptr);
            }
            copy.setProperty(te::IDs::b, at, nullptr);
            copy.setProperty(te::IDs::l, len, nullptr);
            copy.setProperty(te::IDs::p, (int)n["pitch"], nullptr);
            copy.setProperty(te::IDs::v, (int)n["velocity"], nullptr);
            if (n.hasProperty("muted") && !n["muted"].isVoid()) copy.setProperty(te::IDs::m, boolField(n, "muted"), nullptr);
            if (n.hasProperty("chance")) {
                if (n["chance"].isVoid() || std::abs((double)n["chance"] - 1.0) <= 1e-9) copy.removeProperty("AFM_CHANCE", nullptr);
                else copy.setProperty("AFM_CHANCE", (double)n["chance"], nullptr);
            }
            if (n.hasProperty("velocityRange")) {
                if (n["velocityRange"].isVoid() || (int)n["velocityRange"] == 0) copy.removeProperty("AFM_VELOCITY_RANGE", nullptr);
                else copy.setProperty("AFM_VELOCITY_RANGE", (int)n["velocityRange"], nullptr);
            }
            list.addNote(te::MidiNote(copy), nullptr);
        } else {
            auto* added = list.addNote((int)n["pitch"], te::BeatPosition::fromBeats(at),
                te::BeatDuration::fromBeats(len), (int)n["velocity"], 0, nullptr);
            if (n.hasProperty("muted") && !n["muted"].isVoid()) added->setMute(boolField(n, "muted"), nullptr);
            if (noteId.isNotEmpty() && used.insert(noteId).second) added->state.setProperty(noteIdProperty, noteId, nullptr);
            if (n.hasProperty("originalTiming") && n["originalTiming"].isObject()) {
                const auto orig = n["originalTiming"];
                if (orig.hasProperty("startBeat") && orig.hasProperty("lengthBeats")) {
                    added->state.setProperty(originalStartProperty, (double)orig["startBeat"], nullptr);
                    added->state.setProperty(originalLengthProperty, (double)orig["lengthBeats"], nullptr);
                }
            }
            if (n.hasProperty("chance") && !n["chance"].isVoid() && std::abs((double)n["chance"] - 1.0) > 1e-9)
                added->state.setProperty("AFM_CHANCE", (double)n["chance"], nullptr);
            if (n.hasProperty("velocityRange") && !n["velocityRange"].isVoid() && (int)n["velocityRange"] != 0)
                added->state.setProperty("AFM_VELOCITY_RANGE", (int)n["velocityRange"], nullptr);
        }
    }
    return seqState;
}

Array<var> describeLaneNotes(const ValueTree& laneNode, double patternLength) {
    Array<var> result;
    const auto seq = laneNode.getChildWithName(te::IDs::SEQUENCE);
    if (!seq.isValid()) return result;
    te::MidiList list(seq.createCopy(), nullptr);
    for (auto* n : list.getNotes()) {
        const auto onset = n->getStartBeat().inBeats();
        const auto rawLen = n->getLengthBeats().inBeats();
        if (onset >= patternLength - 1e-9 || onset + rawLen <= 1e-9) continue;
        const auto start = jmax(0.0, onset);
        const auto len = (onset >= 0.0 && onset + rawLen <= patternLength) ? rawLen : (jmin(patternLength, onset + rawLen) - start);
        if (len <= 1e-9) continue;
        auto note = object({{"pitch", n->getNoteNumber()}, {"startBeat", start},
            {"lengthBeats", len}, {"velocity", n->getVelocity()}});
        if (n->state.hasProperty(noteIdProperty)) note.getDynamicObject()->setProperty("noteId", n->state[noteIdProperty]);
        if (n->isMute()) note.getDynamicObject()->setProperty("muted", true);
        if (n->state.hasProperty(originalStartProperty))
            note.getDynamicObject()->setProperty("originalTiming", object({{"startBeat", (double)n->state[originalStartProperty]},
                {"lengthBeats", (double)n->state[originalLengthProperty]}}));
        if (n->state.hasProperty("AFM_CHANCE") && std::abs((double)n->state["AFM_CHANCE"] - 1.0) > 1e-9)
            note.getDynamicObject()->setProperty("chance", std::clamp((double)n->state["AFM_CHANCE"], 0.0, 1.0));
        if (n->state.hasProperty("AFM_VELOCITY_RANGE") && (int)n->state["AFM_VELOCITY_RANGE"] != 0)
            note.getDynamicObject()->setProperty("velocityRange", std::clamp((int)n->state["AFM_VELOCITY_RANGE"], -127, 127));
        result.add(note);
    }
    return result;
}

int countLaneNotes(const ValueTree& laneNode, double patternLength) {
    const auto seq = laneNode.getChildWithName(te::IDs::SEQUENCE);
    if (!seq.isValid()) return 0;
    int count = 0;
    for (const auto& child : seq) {
        if (!child.hasType(te::IDs::NOTE)) continue;
        const double b = (double)child[te::IDs::b];
        const double l = (double)child[te::IDs::l];
        if (b < patternLength - 1e-9 && b + l > 1e-9) ++count;
    }
    return count;
}

void trimSequenceTreeToLength(ValueTree seqState, double maxLength, UndoManager* undo) {
    if (!seqState.isValid()) return;
    for (int i = seqState.getNumChildren() - 1; i >= 0; --i) {
        auto child = seqState.getChild(i);
        if (!child.hasType(te::IDs::NOTE)) continue;
        const double b = (double)child[te::IDs::b];
        const double l = (double)child[te::IDs::l];
        if (b >= maxLength - 1e-9 || l <= 1e-9) {
            seqState.removeChild(i, undo);
        } else if (b + l > maxLength + 1e-9) {
            child.setProperty(te::IDs::l, maxLength - b, undo);
        }
    }
}

void applyLaneStateToClip(te::MidiClip& clip, const ValueTree& patternNode, const ValueTree& laneNode, UndoManager* undo) {
    const auto name = patternNode[te::IDs::name].toString();
    const auto colorStr = patternNode["color"].toString();
    if (name.isNotEmpty() && clip.getName() != name) clip.setName(name);
    if (colorStr.length() == 7 && colorStr[0] == '#') {
        const auto colour = Colour::fromString("ff" + colorStr.substring(1));
        if (clip.getColour() != colour) clip.setColour(colour);
    }
    const int channel = jlimit(1, 16, (int)laneNode.getProperty("midiChannel", 1));
    if (clip.getMidiChannel().getChannelNumber() != channel)
        clip.setMidiChannel(te::MidiChannel(channel));
    const auto seed = static_cast<uint32_t>((int64_t)laneNode.getProperty("seed", (int64_t)0));
    if (midiClipSeed(clip) != seed)
        setMidiClipSeed(clip, seed, undo);
    if ((bool)laneNode.getProperty(exactTimingProp, false))
        clip.state.setProperty(exactTimingProp, true, undo);
    else if (clip.state.hasProperty(exactTimingProp))
        clip.state.removeProperty(exactTimingProp, undo);

    if (auto laneScale = laneNode.getChildWithName(clipScaleType); laneScale.isValid()) {
        if (auto existing = clip.state.getChildWithName(clipScaleType); existing.isValid())
            clip.state.removeChild(existing, undo);
        clip.state.appendChild(laneScale.createCopy(), undo);
    }

    auto seq = laneNode.getChildWithName(te::IDs::SEQUENCE);
    if (seq.isValid()) {
        te::MidiList source(seq.createCopy(), nullptr);
        clip.getSequence().copyFrom(source, undo);
    } else {
        clip.getSequence().removeAllNotes(undo);
    }
}

struct InstanceMember {
    te::MidiClip* clip = nullptr;
    te::AudioTrack* track = nullptr;
};

struct PatternInstanceInfo {
    String instanceId;
    String patternId;
    bool isScene = false;
    int sceneIndex = -1;
    String sceneId;
    bool sceneLoop = true;
    double startBeat = 0.0;
    double lengthBeats = 0.0;
    double offsetBeats = 0.0;
    bool trimmed = false;
    std::vector<InstanceMember> members;

    bool isUntrimmed(double oldPatternLength) const {
        if (isScene) return true;
        return !trimmed && std::abs(offsetBeats) <= 1e-6 && std::abs(lengthBeats - oldPatternLength) <= 1e-6;
    }
};

std::map<String, PatternInstanceInfo> collectActiveInstances(te::Edit& edit, const String& filterPatternId = {}) {
    std::map<String, PatternInstanceInfo> instances;
    const auto scenes = edit.getSceneList().getScenes();
    for (auto* track : te::getAudioTracks(edit)) {
        for (auto* item : track->getClips()) {
            auto* mc = dynamic_cast<te::MidiClip*>(item);
            if (!mc || !mc->state.hasProperty(patternProperty) || !mc->state.hasProperty(patternInstanceProperty)) continue;
            const auto patId = mc->state[patternProperty].toString();
            if (filterPatternId.isNotEmpty() && patId != filterPatternId) continue;
            const auto instId = mc->state[patternInstanceProperty].toString();
            if (instId.isEmpty()) continue;
            auto& info = instances[instId];
            if (info.instanceId.isEmpty()) {
                info.instanceId = instId;
                info.patternId = patId;
                info.isScene = false;
                info.startBeat = timeBeat(edit, mc->getPosition().getStart());
                info.lengthBeats = clipLength(*mc);
                info.offsetBeats = mc->getOffsetInBeats().inBeats();
                info.trimmed = (bool)mc->state.getProperty(patternTrimmedProperty, false);
            }
            info.members.push_back({mc, track});
        }
        const auto& slots = track->getClipSlotList().getClipSlots();
        for (int s = 0; s < slots.size() && s < scenes.size(); ++s) {
            auto* item = slots[s]->getClip();
            auto* mc = dynamic_cast<te::MidiClip*>(item);
            if (!mc || !mc->state.hasProperty(sceneLoopProp)
                || !mc->state.hasProperty(patternProperty) || !mc->state.hasProperty(patternInstanceProperty)) continue;
            const auto patId = mc->state[patternProperty].toString();
            if (filterPatternId.isNotEmpty() && patId != filterPatternId) continue;
            const auto instId = mc->state[patternInstanceProperty].toString();
            if (instId.isEmpty()) continue;
            auto& info = instances[instId];
            if (info.instanceId.isEmpty()) {
                info.instanceId = instId;
                info.patternId = patId;
                info.isScene = true;
                info.sceneIndex = s;
                info.sceneId = scenes[s]->state[sceneIdProp].toString();
                info.sceneLoop = (bool)mc->state.getProperty(sceneLoopProp, true);
                info.startBeat = 0.0;
                info.lengthBeats = clipLength(*mc);
                info.offsetBeats = 0.0;
                info.trimmed = false;
            }
            info.members.push_back({mc, track});
        }
    }
    return instances;
}

PatternInstanceInfo findActiveInstance(te::Edit& edit, const String& instanceId) {
    require(instanceId.isNotEmpty(), "instanceId is required");
    auto all = collectActiveInstances(edit);
    auto it = all.find(instanceId);
    require(it != all.end() && !it->second.members.empty(), "Pattern instance not found");
    return it->second;
}

template <typename Visit>
void visitAllPatternLinks(te::Edit& edit, Visit visit) {
    for (auto* track : te::getAudioTracks(edit)) {
        for (auto* clip : track->getClips())
            if (clip->state.hasProperty(patternProperty)) visit(clip->state, dynamic_cast<te::MidiClip*>(clip), *track);
        for (auto* slot : track->getClipSlotList().getClipSlots())
            if (auto* clip = slot->getClip(); clip && clip->state.hasProperty(patternProperty))
                visit(clip->state, dynamic_cast<te::MidiClip*>(clip), *track);
        for (const auto& clip : frozenSource(*track))
            if (clip.hasProperty(patternProperty)) visit(clip, nullptr, *track);
        for (const auto& clip : inactiveVersionClips(*track))
            if (clip.hasProperty(patternProperty)) visit(clip, nullptr, *track);
    }
}

std::map<String, int> countInstancesByPattern(te::Edit& edit) {
    std::map<String, std::set<String>> byPattern;
    for (const auto& [instId, info] : collectActiveInstances(edit))
        byPattern[info.patternId].insert(instId);
    std::map<String, int> counts;
    for (const auto& [patId, set] : byPattern)
        counts[patId] = (int)set.size();
    return counts;
}

var describePattern(const ValueTree& patternNode, bool includeNotes, int instanceCount) {
    const double length = (double)patternNode["lengthBeats"];
    Array<var> lanes;
    for (const auto& child : patternNode) {
        if (!child.hasType(patternLaneType)) continue;
        const auto trackId = child["trackId"].toString();
        if (includeNotes) {
            lanes.add(object({{"trackId", trackId}, {"notes", describeLaneNotes(child, length)}}));
        } else {
            lanes.add(object({{"trackId", trackId}, {"noteCount", countLaneNotes(child, length)}}));
        }
    }
    return object({
        {"id", patternNode[te::IDs::id].toString()},
        {"name", patternNode[te::IDs::name].toString()},
        {"color", patternNode["color"].toString()},
        {"lengthBeats", length},
        {"lanes", lanes},
        {"instanceCount", instanceCount},
    });
}

void setTimelineClipWindow(te::Edit& edit, te::MidiClip& clip, double startBeat, double lengthBeats, double offsetBeats) {
    const auto startTime = beatTime(edit, startBeat);
    const auto endTime = beatTime(edit, startBeat + lengthBeats);
    const auto cleanOffset = std::max(0.0, offsetBeats);
    const auto offset = usesBeatSourceOffset(clip)
        ? te::TimeDuration::fromSeconds(cleanOffset / edit.tempoSequence.getBeatsPerSecondAt(startTime))
        : startTime - beatTime(edit, startBeat - cleanOffset);
    clip.setPosition({{startTime, endTime}, offset});
}

te::MidiClip* createTimelinePatternClip(te::Edit& edit, te::AudioTrack& track, const ValueTree& patternNode,
                                        const ValueTree& laneNode, const String& instanceId,
                                        double startBeat, double lengthBeats, double offsetBeats, bool trimmed) {
    auto* undo = &edit.getUndoManager();
    const auto name = patternNode[te::IDs::name].toString();
    auto created = track.insertMIDIClip(name.isEmpty() ? "Pattern" : name,
        {beatTime(edit, startBeat), beatTime(edit, startBeat + lengthBeats)}, nullptr);
    require(created != nullptr, "Could not create pattern MIDI clip");
    if (offsetBeats > 1e-9) setTimelineClipWindow(edit, *created, startBeat, lengthBeats, offsetBeats);
    applyLaneStateToClip(*created, patternNode, laneNode, undo);
    created->state.setProperty(patternProperty, patternNode[te::IDs::id].toString(), undo);
    created->state.setProperty(patternInstanceProperty, instanceId, undo);
    if (trimmed) created->state.setProperty(patternTrimmedProperty, true, undo);
    return created.get();
}

te::MidiClip* createScenePatternClip(Session& session, const String& sceneId, te::AudioTrack& track,
                                     const ValueTree& patternNode, const ValueTree& laneNode,
                                     const String& instanceId, double lengthBeats, bool loop) {
    auto* undo = &session.edit->getUndoManager();
    auto res = session.executeScenes("scene.cell_set", object({
        {"sceneId", sceneId},
        {"trackId", track.itemID.toString()},
        {"name", patternNode[te::IDs::name].toString()},
        {"lengthBeats", lengthBeats},
        {"requireEmpty", true},
        {"loop", loop},
    }), true);
    auto* cell = dynamic_cast<te::MidiClip*>(session.sceneClip(res["clipId"].toString()));
    require(cell != nullptr, "Could not create pattern scene cell");
    applyLaneStateToClip(*cell, patternNode, laneNode, undo);
    cell->state.setProperty(patternProperty, patternNode[te::IDs::id].toString(), undo);
    cell->state.setProperty(patternInstanceProperty, instanceId, undo);
    return cell;
}

int totalSceneCells(te::Edit& edit) {
    int total = 0;
    for (auto* track : te::getAudioTracks(edit))
        for (auto* slot : track->getClipSlotList().getClipSlots())
            if (auto* clip = slot->getClip(); clip && clip->state.hasProperty(sceneLoopProp)) ++total;
    return total;
}

Array<var> instanceClipIdsOrdered(const ValueTree& patternNode, const std::vector<InstanceMember>& members) {
    Array<var> ids;
    std::set<te::MidiClip*> added;
    if (patternNode.isValid()) {
        for (const auto& lane : patternNode) {
            if (!lane.hasType(patternLaneType)) continue;
            const auto tid = lane["trackId"].toString();
            for (const auto& m : members)
                if (m.track->itemID.toString() == tid && added.insert(m.clip).second)
                    ids.add(m.clip->itemID.toString());
        }
    }
    for (const auto& m : members)
        if (added.insert(m.clip).second) ids.add(m.clip->itemID.toString());
    return ids;
}

struct DraftLane {
    String trackId;
    te::AudioTrack* track = nullptr;
    int midiChannel = 1;
    uint32_t seed = 0;
    bool exactTiming = false;
    ValueTree scaleTree;
    ValueTree sequenceTree;
};

std::vector<DraftLane> parseDraftLanes(Session& session, const var& lanesVar, double maxLength, const ValueTree& existingPattern) {
    const auto* arr = lanesVar.getArray();
    require(arr != nullptr && arr->size() <= maxPatternLanes, "lanes must be an array of at most 128 lanes");
    std::vector<DraftLane> result;
    result.reserve((size_t)arr->size());
    std::set<String> seenTracks;
    for (const auto& item : *arr) {
        require(item.isObject(), "Each lane must be an object");
        const auto trackId = stringField(item, "trackId");
        require(seenTracks.insert(trackId).second, "Pattern cannot contain duplicate lanes for the same track");
        auto* target = session.track(trackId);
        requireInstrumentLaneTrack(*target);
        const auto& notes = validatePatternNotes(item, maxLength);
        const auto prevLane = existingPattern.isValid() ? findLaneNode(existingPattern, trackId) : ValueTree();
        DraftLane lane;
        lane.trackId = trackId;
        lane.track = target;
        lane.midiChannel = item.hasProperty("midiChannel") && !item["midiChannel"].isVoid()
            ? integerField(item, "midiChannel", 1, 16)
            : (prevLane.isValid() ? jlimit(1, 16, (int)prevLane.getProperty("midiChannel", 1)) : 1);
        lane.seed = prevLane.isValid() ? static_cast<uint32_t>((int64_t)prevLane.getProperty("seed", (int64_t)0)) : 0u;
        lane.exactTiming = prevLane.isValid() && (bool)prevLane.getProperty(exactTimingProp, false);
        if (prevLane.isValid()) {
            if (auto s = prevLane.getChildWithName(clipScaleType); s.isValid()) lane.scaleTree = s.createCopy();
        }
        lane.sequenceTree = buildSequenceTreeFromNotes(notes,
            prevLane.isValid() ? prevLane.getChildWithName(te::IDs::SEQUENCE) : ValueTree());
        result.push_back(std::move(lane));
    }
    return result;
}

ValueTree buildLaneTree(const DraftLane& lane) {
    ValueTree node(patternLaneType);
    node.setProperty("trackId", lane.trackId, nullptr);
    if (lane.midiChannel != 1) node.setProperty("midiChannel", lane.midiChannel, nullptr);
    if (lane.seed != 0) node.setProperty("seed", (int64_t)lane.seed, nullptr);
    if (lane.exactTiming) node.setProperty(exactTimingProp, true, nullptr);
    if (lane.scaleTree.isValid()) node.appendChild(lane.scaleTree.createCopy(), nullptr);
    node.appendChild(lane.sequenceTree.createCopy(), nullptr);
    return node;
}

void applyPatternSaveAndSync(Session& session, ValueTree patternNode, const String& nextName, const String& nextColor,
                             double nextLength, const std::optional<std::vector<DraftLane>>& nextLanes) {
    auto& edit = *session.edit;
    auto* undo = &edit.getUndoManager();
    const auto patId = patternNode[te::IDs::id].toString();
    const double oldLength = (double)patternNode["lengthBeats"];
    const auto instances = collectActiveInstances(edit, patId);

    std::vector<DraftLane> effectiveLanes;
    if (nextLanes.has_value()) {
        effectiveLanes = *nextLanes;
    } else {
        for (const auto& child : patternNode) {
            if (!child.hasType(patternLaneType)) continue;
            const auto tid = child["trackId"].toString();
            DraftLane dl;
            dl.trackId = tid;
            dl.track = findAudioTrackById(edit, tid);
            dl.midiChannel = jlimit(1, 16, (int)child.getProperty("midiChannel", 1));
            dl.seed = static_cast<uint32_t>((int64_t)child.getProperty("seed", (int64_t)0));
            dl.exactTiming = (bool)child.getProperty(exactTimingProp, false);
            if (auto s = child.getChildWithName(clipScaleType); s.isValid()) dl.scaleTree = s.createCopy();
            auto seqCopy = child.getChildWithName(te::IDs::SEQUENCE).createCopy();
            if (!seqCopy.isValid()) seqCopy = te::MidiList::createMidiList();
            if (nextLength < oldLength - 1e-9) trimSequenceTreeToLength(seqCopy, nextLength, nullptr);
            dl.sequenceTree = seqCopy;
            effectiveLanes.push_back(std::move(dl));
        }
    }

    std::set<String> nextTrackIds;
    for (const auto& dl : effectiveLanes) nextTrackIds.insert(dl.trackId);

    // Pre-validate every affected track, timeline window, and scene slot BEFORE mutating anything.
    if (!instances.empty()) {
        for (const auto& dl : effectiveLanes) {
            require(dl.track != nullptr, "Pattern lane track not found");
            requireInstrumentLaneTrack(*dl.track);
            requireEditableClips(*dl.track);
        }
        int newSceneCellsNeeded = 0;
        const auto scenes = edit.getSceneList().getScenes();
        for (const auto& [instId, inst] : instances) {
            for (const auto& m : inst.members) requireEditableClips(*m.track);
            std::set<String> existingMemberTracks;
            for (const auto& m : inst.members) existingMemberTracks.insert(m.track->itemID.toString());

            if (!inst.isScene) {
                const bool untrimmed = inst.isUntrimmed(oldLength);
                const double targetStart = inst.startBeat;
                const double targetLen = untrimmed ? nextLength : inst.lengthBeats;
                const double targetEnd = targetStart + targetLen;
                require(beatTime(edit, targetEnd) <= te::Edit::getMaximumEditEnd(),
                    "Pattern placement exceeds the project time limits");
                for (const auto& dl : effectiveLanes) {
                    for (auto* existing : dl.track->getClips()) {
                        if (existing->state.getProperty(patternInstanceProperty).toString() == instId) continue;
                        require(!overlapsRange(*existing, targetStart, targetEnd),
                            "Pattern lane placement would overlap an existing clip");
                    }
                }
            } else {
                require(inst.sceneIndex >= 0 && inst.sceneIndex < scenes.size(), "Scene not found");
                for (const auto& dl : effectiveLanes) {
                    if (existingMemberTracks.count(dl.trackId)) continue;
                    auto& slots = dl.track->getClipSlotList();
                    slots.ensureNumberOfSlots(scenes.size());
                    auto* slot = slots.getClipSlots()[inst.sceneIndex];
                    require(slot != nullptr, "Scene cell unavailable");
                    auto* existing = slot->getClip();
                    require(existing == nullptr || !existing->state.hasProperty(sceneLoopProp),
                        "Target scene cell is already occupied");
                    ++newSceneCellsNeeded;
                }
            }
        }
        if (newSceneCellsNeeded > 0)
            require(totalSceneCells(edit) + newSceneCellsNeeded <= 512, "Scene cell limit reached");
    }

    // Mutate Pattern definition in UndoManager.
    patternNode.setProperty(te::IDs::name, nextName, undo);
    patternNode.setProperty("color", nextColor, undo);
    patternNode.setProperty("lengthBeats", nextLength, undo);

    if (nextLanes.has_value()) {
        for (int i = patternNode.getNumChildren() - 1; i >= 0; --i)
            if (patternNode.getChild(i).hasType(patternLaneType))
                patternNode.removeChild(i, undo);
        for (const auto& dl : effectiveLanes)
            patternNode.appendChild(buildLaneTree(dl), undo);
    } else if (nextLength < oldLength - 1e-9) {
        for (auto child : patternNode)
            if (child.hasType(patternLaneType))
                trimSequenceTreeToLength(child.getChildWithName(te::IDs::SEQUENCE), nextLength, undo);
    }

    // Synchronize all existing instances.
    for (const auto& [instId, inst] : instances) {
        std::map<String, te::MidiClip*> memberByTrack;
        for (const auto& m : inst.members) {
            const auto tid = m.track->itemID.toString();
            if (!nextTrackIds.count(tid)) {
                m.clip->removeFromParent();
            } else {
                memberByTrack[tid] = m.clip;
            }
        }
        const bool untrimmed = inst.isUntrimmed(oldLength);
        const double targetLen = untrimmed ? nextLength : inst.lengthBeats;

        for (const auto& laneNode : patternNode) {
            if (!laneNode.hasType(patternLaneType)) continue;
            const auto tid = laneNode["trackId"].toString();
            auto* laneTrack = findAudioTrackById(edit, tid);
            if (!laneTrack) continue;
            auto it = memberByTrack.find(tid);
            if (it != memberByTrack.end()) {
                auto* mc = it->second;
                if (!inst.isScene) {
                    if (untrimmed && std::abs(clipLength(*mc) - targetLen) > 1e-9)
                        setTimelineClipWindow(edit, *mc, inst.startBeat, targetLen, 0.0);
                } else {
                    if (std::abs(clipLength(*mc) - nextLength) > 1e-9)
                        mc->setPosition({{{}, beatTime(edit, nextLength)}, {}});
                }
                applyLaneStateToClip(*mc, patternNode, laneNode, undo);
            } else {
                if (!inst.isScene) {
                    createTimelinePatternClip(edit, *laneTrack, patternNode, laneNode, instId,
                        inst.startBeat, targetLen, inst.offsetBeats, !untrimmed);
                } else {
                    createScenePatternClip(session, inst.sceneId, *laneTrack, patternNode, laneNode,
                        instId, nextLength, inst.sceneLoop);
                }
            }
        }
    }
}

} // namespace

Array<var> patternsSnapshot(te::Edit& edit) {
    Array<var> result;
    const auto lib = edit.state.getChildWithName(patternLibraryType);
    if (!lib.isValid() || lib.getNumChildren() == 0) return result;
    const auto counts = countInstancesByPattern(edit);
    for (const auto& child : lib) {
        if (!child.hasType(patternNodeType)) continue;
        const auto id = child[te::IDs::id].toString();
        const auto it = counts.find(id);
        result.add(describePattern(child, false, it != counts.end() ? it->second : 0));
    }
    return result;
}

double patternLengthForClip(const te::MidiClip& clip) {
    if (!clip.state.hasProperty(patternProperty)) return clipLength(clip);
    const auto patNode = findPatternNode(clip.edit, clip.state[patternProperty].toString());
    return patNode.isValid() ? (double)patNode["lengthBeats"] : clipLength(clip);
}

void syncPatternClipEdits(te::MidiClip& edited) {
    if (!edited.state.hasProperty(patternProperty)) return;
    auto& edit = edited.edit;
    auto* undo = &edit.getUndoManager();
    const auto patId = edited.state[patternProperty].toString();
    auto patNode = findPatternNode(edit, patId);
    require(patNode.isValid(), "Pattern not found");
    auto* owner = dynamic_cast<te::AudioTrack*>(edited.getTrack());
    require(owner != nullptr, "Pattern clip track unavailable");
    const auto trackId = owner->itemID.toString();
    auto laneNode = findLaneNode(patNode, trackId);
    require(laneNode.isValid(), "Track is not in this pattern");

    const double patLen = (double)patNode["lengthBeats"];
    const int channel = edited.getMidiChannel().getChannelNumber();
    if (channel != 1) laneNode.setProperty("midiChannel", channel, undo);
    else if (laneNode.hasProperty("midiChannel")) laneNode.removeProperty("midiChannel", undo);

    const uint32_t seed = midiClipSeed(edited);
    if (seed != 0) laneNode.setProperty("seed", (int64_t)seed, undo);
    else if (laneNode.hasProperty("seed")) laneNode.removeProperty("seed", undo);

    if (auto existingScale = laneNode.getChildWithName(clipScaleType); existingScale.isValid())
        laneNode.removeChild(existingScale, undo);
    if (auto clipScale = edited.state.getChildWithName(clipScaleType); clipScale.isValid())
        laneNode.appendChild(clipScale.createCopy(), undo);

    // Clamp any tool-nudged note strictly into [0, patLen] so pattern invariants always hold.
    trimSequenceTreeToLength(edited.getSequence().state, patLen, undo);

    auto laneSeq = laneNode.getChildWithName(te::IDs::SEQUENCE);
    if (!laneSeq.isValid()) {
        laneSeq = te::MidiList::createMidiList();
        laneNode.appendChild(laneSeq, undo);
    }
    te::MidiList laneList(laneSeq, nullptr);
    laneList.copyFrom(edited.getSequence(), undo);

    for (auto* item : owner->getClips()) {
        auto* mc = dynamic_cast<te::MidiClip*>(item);
        if (!mc || mc == &edited || mc->state[patternProperty].toString() != patId) continue;
        applyLaneStateToClip(*mc, patNode, laneNode, undo);
    }
    for (auto* slot : owner->getClipSlotList().getClipSlots()) {
        auto* mc = dynamic_cast<te::MidiClip*>(slot->getClip());
        if (!mc || mc == &edited || mc->state[patternProperty].toString() != patId) continue;
        applyLaneStateToClip(*mc, patNode, laneNode, undo);
    }
}

void refreshVersionPattern(te::MidiClip& clip) {
    if (!clip.state.hasProperty(patternProperty)) return;
    auto& edit = clip.edit;
    auto* undo = &edit.getUndoManager();
    const auto patId = clip.state[patternProperty].toString();
    const auto patNode = findPatternNode(edit, patId);
    auto* owner = dynamic_cast<te::AudioTrack*>(clip.getTrack());
    const auto laneNode = (patNode.isValid() && owner) ? findLaneNode(patNode, owner->itemID.toString()) : ValueTree();
    if (!patNode.isValid() || !laneNode.isValid()) {
        stripPatternLinkState(clip.state, undo);
        return;
    }
    applyLaneStateToClip(clip, patNode, laneNode, undo);
}

void stripPatternLinkState(ValueTree& state, UndoManager* undo) {
    state.removeProperty(patternProperty, undo);
    state.removeProperty(patternInstanceProperty, undo);
    state.removeProperty(patternTrimmedProperty, undo);
}

void unlinkDuplicatedTrackPatterns(te::AudioTrack& duplicate) {
    auto* undo = &duplicate.edit.getUndoManager();
    for (auto* clip : duplicate.getClips()) stripPatternLinkState(clip->state, undo);
    for (auto* slot : duplicate.getClipSlotList().getClipSlots())
        if (auto* clip = slot->getClip()) stripPatternLinkState(clip->state, undo);
    for (auto row : duplicate.state.getChildWithName("AFM_TRACK_VERSIONS"))
        for (auto region : row)
            if (region.getNumChildren() > 0) {
                auto child = region.getChild(0);
                stripPatternLinkState(child, undo);
            }
}

void clearPatternSceneCell(Session& session, te::Clip& existing) {
    if (!existing.state.hasProperty(patternInstanceProperty)) return;
    const auto instId = existing.state[patternInstanceProperty].toString();
    if (instId.isEmpty()) return;
    auto all = collectActiveInstances(*session.edit);
    auto it = all.find(instId);
    if (it == all.end() || !it->second.isScene) return;
    for (const auto& m : it->second.members) requireEditableClips(*m.track);
    for (const auto& m : it->second.members)
        if (m.clip != &existing) m.clip->removeFromParent();
}

void removeTrackFromPatterns(te::Edit& edit, te::AudioTrack& deletedTrack) {
    auto lib = edit.state.getChildWithName(patternLibraryType);
    if (!lib.isValid()) return;
    auto* undo = &edit.getUndoManager();
    const auto trackId = deletedTrack.itemID.toString();
    for (auto patNode : lib) {
        if (!patNode.hasType(patternNodeType)) continue;
        for (int i = patNode.getNumChildren() - 1; i >= 0; --i) {
            auto lane = patNode.getChild(i);
            if (lane.hasType(patternLaneType) && lane["trackId"].toString() == trackId)
                patNode.removeChild(i, undo);
        }
    }
}

var movePatternClipGroup(Session& session, te::Clip& clip, double newStart, te::AudioTrack* targetTrack) {
    require(targetTrack == nullptr || targetTrack == clip.getTrack(),
        "Pattern instance clips stay on their assigned lane tracks");
    const auto instId = clip.state[patternInstanceProperty].toString();
    session.executePattern("pattern.move_instance", object({{"instanceId", instId}, {"startBeat", newStart}}));
    return true;
}

var duplicatePatternClipGroup(Session& session, te::Clip& clip, double newStart, te::AudioTrack* targetTrack) {
    require(targetTrack == nullptr || targetTrack == clip.getTrack(),
        "Pattern instance clips stay on their assigned lane tracks");
    const auto instId = clip.state[patternInstanceProperty].toString();
    auto res = session.executePattern("pattern.duplicate_instance",
        object({{"instanceId", instId}, {"startBeat", newStart}}));
    const auto newInstId = res["instanceId"].toString();
    String sameTrackClipId;
    if (auto* owner = dynamic_cast<te::AudioTrack*>(clip.getTrack())) {
        for (auto* c : owner->getClips())
            if (c->state[patternInstanceProperty].toString() == newInstId) {
                sameTrackClipId = c->itemID.toString();
                break;
            }
    }
    if (sameTrackClipId.isEmpty() && res["clipIds"].isArray() && !res["clipIds"].getArray()->isEmpty())
        sameTrackClipId = (*res["clipIds"].getArray())[0].toString();
    return object({{"clipId", sameTrackClipId}, {"instanceId", newInstId}, {"clipIds", res["clipIds"]}});
}

var resizePatternClipGroup(Session& session, te::Clip& clip, double newStart, double newLength) {
    const auto instId = clip.state[patternInstanceProperty].toString();
    session.executePattern("pattern.trim_instance", object({
        {"instanceId", instId},
        {"startBeat", newStart},
        {"endBeat", newStart + newLength},
    }));
    return true;
}

void expandPatternDeleteGroup(te::Edit& edit, te::Clip::Array& clips) {
    std::set<String> instIds;
    for (auto c : clips)
        if (c->state.hasProperty(patternInstanceProperty))
            instIds.insert(c->state[patternInstanceProperty].toString());
    if (instIds.empty()) return;
    for (auto* track : te::getAudioTracks(edit))
        for (auto* c : track->getClips())
            if (c->state.hasProperty(patternInstanceProperty)
                && instIds.count(c->state[patternInstanceProperty].toString()))
                clips.addIfNotAlreadyThere(c);
}

var Session::executePattern(const String& method, const var& p) {
    if (method == "pattern.get") {
        if (!p.isVoid() && p.isObject() && p.hasProperty("patternId") && !p["patternId"].isVoid()) {
            const auto id = stringField(p, "patternId");
            const auto patNode = findPatternNode(*edit, id);
            require(patNode.isValid(), "Pattern not found");
            const auto counts = countInstancesByPattern(*edit);
            const auto it = counts.find(id);
            return describePattern(patNode, true, it != counts.end() ? it->second : 0);
        }
        return patternsSnapshot(*edit);
    }

    require(!edit->getTransport().isRecording(), "Cannot edit patterns while recording");
    auto* undo = &edit->getUndoManager();

    if (method == "pattern.save") {
        const bool hasId = p.isObject() && p.hasProperty("patternId") && !p["patternId"].isVoid();
        if (!hasId) {
            auto lib = edit->state.getChildWithName(patternLibraryType);
            const int existingCount = lib.isValid() ? lib.getNumChildren() : 0;
            require(existingCount < maxPatterns, "Pattern library is full");
            const auto name = parsePatternName(p, "Pattern " + String(existingCount + 1));
            const auto color = colourHex(parseColourOrDefault(p, Colour(0xff6c83ca)));
            const double length = parsePatternLength(p, defaultPatternLength);
            std::vector<DraftLane> lanes;
            if (p.isObject() && p.hasProperty("lanes") && !p["lanes"].isVoid())
                lanes = parseDraftLanes(*this, p["lanes"], length, {});

            const auto id = Uuid().toString();
            ValueTree patNode(patternNodeType);
            patNode.setProperty(te::IDs::id, id, nullptr);
            patNode.setProperty(te::IDs::name, name, nullptr);
            patNode.setProperty("color", color, nullptr);
            patNode.setProperty("lengthBeats", length, nullptr);
            for (const auto& dl : lanes) patNode.appendChild(buildLaneTree(dl), nullptr);

            lib = edit->state.getOrCreateChildWithName(patternLibraryType, undo);
            lib.appendChild(patNode, undo);
            return describePattern(patNode, true, 0);
        }

        const auto id = stringField(p, "patternId");
        auto patNode = findPatternNode(*edit, id);
        require(patNode.isValid(), "Pattern not found");
        const auto nextName = parsePatternName(p, patNode[te::IDs::name].toString());
        const auto nextColor = p.hasProperty("color") && !p["color"].isVoid()
            ? colourHex(colourField(p))
            : patNode["color"].toString();
        const double nextLength = parsePatternLength(p, (double)patNode["lengthBeats"]);
        std::optional<std::vector<DraftLane>> nextLanes;
        if (p.hasProperty("lanes") && !p["lanes"].isVoid())
            nextLanes = parseDraftLanes(*this, p["lanes"], nextLength, patNode);

        applyPatternSaveAndSync(*this, patNode, nextName, nextColor, nextLength, nextLanes);
        const auto counts = countInstancesByPattern(*edit);
        const auto it = counts.find(id);
        return describePattern(patNode, true, it != counts.end() ? it->second : 0);
    }

    if (method == "pattern.lane_set") {
        const auto id = stringField(p, "patternId");
        auto patNode = findPatternNode(*edit, id);
        require(patNode.isValid(), "Pattern not found");
        const auto trackId = stringField(p, "trackId");
        auto* target = track(trackId);
        requireInstrumentLaneTrack(*target);
        const double length = (double)patNode["lengthBeats"];
        const auto& notes = validatePatternNotes(p, length);

        std::vector<DraftLane> nextLanes;
        bool replaced = false;
        for (const auto& child : patNode) {
            if (!child.hasType(patternLaneType)) continue;
            const auto tid = child["trackId"].toString();
            if (tid == trackId) {
                DraftLane dl;
                dl.trackId = trackId;
                dl.track = target;
                dl.midiChannel = p.hasProperty("midiChannel") && !p["midiChannel"].isVoid()
                    ? integerField(p, "midiChannel", 1, 16)
                    : jlimit(1, 16, (int)child.getProperty("midiChannel", 1));
                dl.seed = static_cast<uint32_t>((int64_t)child.getProperty("seed", (int64_t)0));
                dl.exactTiming = (bool)child.getProperty(exactTimingProp, false);
                if (auto s = child.getChildWithName(clipScaleType); s.isValid()) dl.scaleTree = s.createCopy();
                dl.sequenceTree = buildSequenceTreeFromNotes(notes, child.getChildWithName(te::IDs::SEQUENCE));
                nextLanes.push_back(std::move(dl));
                replaced = true;
            } else {
                DraftLane dl;
                dl.trackId = tid;
                dl.track = findAudioTrackById(*edit, tid);
                dl.midiChannel = jlimit(1, 16, (int)child.getProperty("midiChannel", 1));
                dl.seed = static_cast<uint32_t>((int64_t)child.getProperty("seed", (int64_t)0));
                dl.exactTiming = (bool)child.getProperty(exactTimingProp, false);
                if (auto s = child.getChildWithName(clipScaleType); s.isValid()) dl.scaleTree = s.createCopy();
                auto seqCopy = child.getChildWithName(te::IDs::SEQUENCE).createCopy();
                dl.sequenceTree = seqCopy.isValid() ? seqCopy : te::MidiList::createMidiList();
                nextLanes.push_back(std::move(dl));
            }
        }
        if (!replaced) {
            require((int)nextLanes.size() < maxPatternLanes, "Pattern lane limit reached");
            DraftLane dl;
            dl.trackId = trackId;
            dl.track = target;
            dl.midiChannel = p.hasProperty("midiChannel") && !p["midiChannel"].isVoid()
                ? integerField(p, "midiChannel", 1, 16) : 1;
            dl.sequenceTree = buildSequenceTreeFromNotes(notes);
            nextLanes.push_back(std::move(dl));
        }

        applyPatternSaveAndSync(*this, patNode, patNode[te::IDs::name].toString(),
            patNode["color"].toString(), length, nextLanes);
        const auto counts = countInstancesByPattern(*edit);
        const auto it = counts.find(id);
        return describePattern(patNode, true, it != counts.end() ? it->second : 0);
    }

    if (method == "pattern.lane_remove") {
        const auto id = stringField(p, "patternId");
        auto patNode = findPatternNode(*edit, id);
        require(patNode.isValid(), "Pattern not found");
        const auto trackId = stringField(p, "trackId");
        auto existingLane = findLaneNode(patNode, trackId);
        require(existingLane.isValid(), "Track is not in this pattern");

        std::vector<DraftLane> nextLanes;
        for (const auto& child : patNode) {
            if (!child.hasType(patternLaneType)) continue;
            const auto tid = child["trackId"].toString();
            if (tid == trackId) continue;
            DraftLane dl;
            dl.trackId = tid;
            dl.track = findAudioTrackById(*edit, tid);
            dl.midiChannel = jlimit(1, 16, (int)child.getProperty("midiChannel", 1));
            dl.seed = static_cast<uint32_t>((int64_t)child.getProperty("seed", (int64_t)0));
            dl.exactTiming = (bool)child.getProperty(exactTimingProp, false);
            if (auto s = child.getChildWithName(clipScaleType); s.isValid()) dl.scaleTree = s.createCopy();
            auto seqCopy = child.getChildWithName(te::IDs::SEQUENCE).createCopy();
            dl.sequenceTree = seqCopy.isValid() ? seqCopy : te::MidiList::createMidiList();
            nextLanes.push_back(std::move(dl));
        }

        const double length = (double)patNode["lengthBeats"];
        applyPatternSaveAndSync(*this, patNode, patNode[te::IDs::name].toString(),
            patNode["color"].toString(), length, nextLanes);
        const auto counts = countInstancesByPattern(*edit);
        const auto it = counts.find(id);
        return describePattern(patNode, true, it != counts.end() ? it->second : 0);
    }

    if (method == "pattern.place") {
        const auto id = stringField(p, "patternId");
        const auto patNode = findPatternNode(*edit, id);
        require(patNode.isValid(), "Pattern not found");

        std::vector<std::pair<te::AudioTrack*, ValueTree>> lanes;
        for (const auto& child : patNode) {
            if (!child.hasType(patternLaneType)) continue;
            auto* t = track(child["trackId"].toString());
            requireInstrumentLaneTrack(*t);
            requireEditableClips(*t);
            lanes.emplace_back(t, child);
        }
        require(!lanes.empty(), "Add at least one lane to the pattern before placing it");

        const bool hasStart = p.hasProperty("startBeat") && !p["startBeat"].isVoid();
        const bool hasScene = p.hasProperty("sceneId") && !p["sceneId"].isVoid();
        require(hasStart != hasScene, "Choose either startBeat or sceneId to place the pattern");

        const double length = (double)patNode["lengthBeats"];
        const auto instId = Uuid().toString();
        Array<var> clipIds;

        if (hasStart) {
            require(!p["startBeat"].isBool(), "startBeat must be a number");
            const double start = numberField(p, "startBeat", 0.0, maxTimelineBeat);
            const double end = start + length;
            require(beatTime(*edit, end) <= te::Edit::getMaximumEditEnd(),
                "Pattern placement exceeds the project time limits");
            for (const auto& [laneTrack, _] : lanes) {
                for (auto* existing : laneTrack->getClips())
                    require(!overlapsRange(*existing, start, end),
                        "Pattern placement would overlap an existing clip");
            }
            for (const auto& [laneTrack, laneNode] : lanes) {
                auto* created = createTimelinePatternClip(*edit, *laneTrack, patNode, laneNode,
                    instId, start, length, 0.0, false);
                clipIds.add(created->itemID.toString());
            }
            return object({
                {"patternId", id},
                {"instanceId", instId},
                {"startBeat", start},
                {"lengthBeats", length},
                {"clipIds", clipIds},
            });
        }

        const auto sid = stringField(p, "sceneId");
        const int sIdx = findSceneIndex(*edit, sid);
        require(sIdx >= 0, "Scene not found");
        const bool loop = !p.hasProperty("loop") || p["loop"].isVoid() || boolField(p, "loop");
        const auto scenes = edit->getSceneList().getScenes();
        require(totalSceneCells(*edit) + (int)lanes.size() <= 512, "Scene cell limit reached");
        for (const auto& [laneTrack, _] : lanes) {
            auto& slots = laneTrack->getClipSlotList();
            slots.ensureNumberOfSlots(scenes.size());
            auto* slot = slots.getClipSlots()[sIdx];
            require(slot != nullptr, "Scene cell unavailable");
            auto* existing = slot->getClip();
            require(existing == nullptr || !existing->state.hasProperty(sceneLoopProp),
                "Target scene cell is already occupied");
        }
        for (const auto& [laneTrack, laneNode] : lanes) {
            auto* cell = createScenePatternClip(*this, sid, *laneTrack, patNode, laneNode, instId, length, loop);
            clipIds.add(cell->itemID.toString());
        }
        return object({
            {"patternId", id},
            {"instanceId", instId},
            {"sceneId", sid},
            {"lengthBeats", length},
            {"clipIds", clipIds},
        });
    }

    if (method == "pattern.move_instance") {
        const auto inst = findActiveInstance(*edit, stringField(p, "instanceId"));
        require(!inst.isScene, "Scene pattern instances cannot be moved on the timeline");
        require(!p["startBeat"].isBool(), "startBeat must be a number");
        const double newStart = numberField(p, "startBeat", 0.0, maxTimelineBeat);
        const double newEnd = newStart + inst.lengthBeats;
        require(beatTime(*edit, newEnd) <= te::Edit::getMaximumEditEnd(),
            "Pattern placement exceeds the project time limits");
        for (const auto& m : inst.members) {
            requireEditableClips(*m.track);
            for (auto* existing : m.track->getClips()) {
                if (existing->state.getProperty(patternInstanceProperty).toString() == inst.instanceId) continue;
                require(!overlapsRange(*existing, newStart, newEnd),
                    "Moving the pattern instance would overlap an existing clip");
            }
        }
        for (const auto& m : inst.members)
            setTimelineClipWindow(*edit, *m.clip, newStart, inst.lengthBeats, m.clip->getOffsetInBeats().inBeats());

        const auto patNode = findPatternNode(*edit, inst.patternId);
        return object({
            {"patternId", inst.patternId},
            {"instanceId", inst.instanceId},
            {"startBeat", newStart},
            {"lengthBeats", inst.lengthBeats},
            {"clipIds", instanceClipIdsOrdered(patNode, inst.members)},
        });
    }

    if (method == "pattern.duplicate_instance") {
        const auto inst = findActiveInstance(*edit, stringField(p, "instanceId"));
        const auto patNode = findPatternNode(*edit, inst.patternId);
        require(patNode.isValid(), "Pattern not found");
        require(!p["startBeat"].isBool(), "startBeat must be a number");
        const double newStart = numberField(p, "startBeat", 0.0, maxTimelineBeat);
        const double len = inst.lengthBeats;
        const double newEnd = newStart + len;
        require(beatTime(*edit, newEnd) <= te::Edit::getMaximumEditEnd(),
            "Pattern placement exceeds the project time limits");

        for (const auto& m : inst.members) {
            requireEditableClips(*m.track);
            requireInstrumentLaneTrack(*m.track);
            for (auto* existing : m.track->getClips())
                require(!overlapsRange(*existing, newStart, newEnd),
                    "Duplicating the pattern instance would overlap an existing clip");
        }

        const auto newInstId = Uuid().toString();
        std::vector<InstanceMember> duplicated;
        for (const auto& m : inst.members) {
            const auto laneNode = findLaneNode(patNode, m.track->itemID.toString());
            require(laneNode.isValid(), "Track is not in this pattern");
            const double offset = inst.isScene ? 0.0 : m.clip->getOffsetInBeats().inBeats();
            const bool trimmed = !inst.isScene && !inst.isUntrimmed((double)patNode["lengthBeats"]);
            auto* created = createTimelinePatternClip(*edit, *m.track, patNode, laneNode,
                newInstId, newStart, len, offset, trimmed);
            if (m.clip->isMuted()) created->setMuted(true);
            duplicated.push_back({created, m.track});
        }

        return object({
            {"patternId", inst.patternId},
            {"instanceId", newInstId},
            {"startBeat", newStart},
            {"lengthBeats", len},
            {"clipIds", instanceClipIdsOrdered(patNode, duplicated)},
        });
    }

    if (method == "pattern.trim_instance") {
        const auto inst = findActiveInstance(*edit, stringField(p, "instanceId"));
        require(!inst.isScene, "Scene pattern instances cannot be trimmed on the timeline");
        const auto patNode = findPatternNode(*edit, inst.patternId);
        require(patNode.isValid(), "Pattern not found");
        const double patLen = (double)patNode["lengthBeats"];

        const bool hasStart = p.hasProperty("startBeat") && !p["startBeat"].isVoid();
        const bool hasEnd = p.hasProperty("endBeat") && !p["endBeat"].isVoid();
        require(hasStart || hasEnd, "Supply startBeat, endBeat, or both");
        if (hasStart) require(!p["startBeat"].isBool(), "startBeat must be a number");
        if (hasEnd) require(!p["endBeat"].isBool(), "endBeat must be a number");

        const double curStart = inst.startBeat;
        const double curEnd = inst.startBeat + inst.lengthBeats;
        const double nextStart = hasStart ? numberField(p, "startBeat", 0.0, maxTimelineBeat) : curStart;
        const double nextEnd = hasEnd ? numberField(p, "endBeat", 0.0, maxTimelineBeat + maxPatternLength) : curEnd;
        const double nextLen = nextEnd - nextStart;
        require(nextLen >= 0.001, "endBeat must be greater than startBeat");

        const double nextOffset = inst.offsetBeats + (nextStart - curStart);
        require(nextOffset >= -timelineEpsilon, "Cannot extend a pattern instance before its source begins");
        require(nextOffset + nextLen <= patLen + timelineEpsilon,
            "Cannot extend a pattern instance past the pattern length");

        const auto startTime = beatTime(*edit, nextStart);
        const auto endTime = beatTime(*edit, nextEnd);
        require(endTime <= te::Edit::getMaximumEditEnd() && endTime - startTime >= te::Clip::minimumLength,
            "Pattern instance trim exceeds the project time limits");

        for (const auto& m : inst.members) {
            requireEditableClips(*m.track);
            for (auto* existing : m.track->getClips()) {
                if (existing->state.getProperty(patternInstanceProperty).toString() == inst.instanceId) continue;
                require(!overlapsRange(*existing, nextStart, nextEnd),
                    "Trimming the pattern instance would overlap an existing clip");
            }
        }

        const double cleanOffset = std::max(0.0, nextOffset);
        const bool isTrimmed = cleanOffset > 1e-6 || std::abs(nextLen - patLen) > 1e-6;
        for (const auto& m : inst.members) {
            setTimelineClipWindow(*edit, *m.clip, nextStart, nextLen, cleanOffset);
            if (isTrimmed) m.clip->state.setProperty(patternTrimmedProperty, true, undo);
            else m.clip->state.removeProperty(patternTrimmedProperty, undo);
        }

        return object({
            {"patternId", inst.patternId},
            {"instanceId", inst.instanceId},
            {"startBeat", nextStart},
            {"endBeat", nextEnd},
            {"lengthBeats", nextLen},
            {"offsetBeats", cleanOffset},
            {"clipIds", instanceClipIdsOrdered(patNode, inst.members)},
        });
    }

    if (method == "pattern.remove_instance") {
        const auto inst = findActiveInstance(*edit, stringField(p, "instanceId"));
        for (const auto& m : inst.members) requireEditableClips(*m.track);
        const int count = (int)inst.members.size();
        for (const auto& m : inst.members) m.clip->removeFromParent();
        return object({
            {"patternId", inst.patternId},
            {"instanceId", inst.instanceId},
            {"removedClips", count},
        });
    }

    if (method == "pattern.make_unique") {
        const auto inst = findActiveInstance(*edit, stringField(p, "instanceId"));
        const auto srcNode = findPatternNode(*edit, inst.patternId);
        require(srcNode.isValid(), "Pattern not found");
        auto lib = edit->state.getOrCreateChildWithName(patternLibraryType, undo);
        require(lib.getNumChildren() < maxPatterns, "Pattern library is full");
        for (const auto& m : inst.members) requireEditableClips(*m.track);

        const auto baseName = srcNode[te::IDs::name].toString();
        const auto defaultCopyName = (baseName.substring(0, 71) + " (Unique)").trim();
        const auto nextName = parsePatternName(p, defaultCopyName);
        const auto newPatId = Uuid().toString();

        auto copyNode = srcNode.createCopy();
        copyNode.setProperty(te::IDs::id, newPatId, nullptr);
        copyNode.setProperty(te::IDs::name, nextName, nullptr);
        lib.appendChild(copyNode, undo);

        for (const auto& m : inst.members) {
            m.clip->state.setProperty(patternProperty, newPatId, undo);
            m.clip->setName(nextName);
        }

        return object({
            {"patternId", newPatId},
            {"instanceId", inst.instanceId},
            {"clipIds", instanceClipIdsOrdered(copyNode, inst.members)},
            {"pattern", describePattern(copyNode, true, 1)},
        });
    }

    if (method == "pattern.detach") {
        const auto inst = findActiveInstance(*edit, stringField(p, "instanceId"));
        const auto patNode = findPatternNode(*edit, inst.patternId);
        for (const auto& m : inst.members) requireEditableClips(*m.track);
        const auto clipIds = instanceClipIdsOrdered(patNode, inst.members);
        for (const auto& m : inst.members) stripPatternLinkState(m.clip->state, undo);
        return object({
            {"instanceId", inst.instanceId},
            {"clipIds", clipIds},
        });
    }

    if (method == "pattern.remove") {
        const auto id = stringField(p, "patternId");
        auto patNode = findPatternNode(*edit, id);
        require(patNode.isValid(), "Pattern not found");
        visitAllPatternLinks(*edit, [&](const ValueTree& state, te::MidiClip*, te::AudioTrack&) {
            require(state[patternProperty].toString() != id,
                "Remove or detach every placement before deleting this pattern");
        });
        auto lib = edit->state.getChildWithName(patternLibraryType);
        lib.removeChild(patNode, undo);
        return object({{"patternId", id}});
    }

    if (method == "pattern.from_clips") {
        const auto* ids = p["clipIds"].getArray();
        require(ids != nullptr && !ids->isEmpty() && ids->size() <= 128, "Choose 1 to 128 MIDI clips");
        auto lib = edit->state.getChildWithName(patternLibraryType);
        const int existingCount = lib.isValid() ? lib.getNumChildren() : 0;
        require(existingCount < maxPatterns, "Pattern library is full");

        std::set<String> seenClipIds;
        std::vector<std::pair<te::MidiClip*, te::AudioTrack*>> sources;
        sources.reserve((size_t)ids->size());
        double minStart = std::numeric_limits<double>::infinity();
        double maxEnd = -std::numeric_limits<double>::infinity();

        for (const auto& item : *ids) {
            require(item.isString(), "clipIds must contain strings");
            const auto cid = item.toString();
            require(seenClipIds.insert(cid).second, "Choose distinct clip IDs");
            require(sceneClip(cid) == nullptr, "Choose timeline MIDI clips to synthesize a pattern");
            auto* raw = clip(cid);
            auto* mc = dynamic_cast<te::MidiClip*>(raw);
            require(mc != nullptr, "Choose ordinary MIDI clips (audio clips cannot be added to a pattern)");
            auto* owner = dynamic_cast<te::AudioTrack*>(mc->getTrack());
            require(owner != nullptr, "Clip track unavailable");
            requireInstrumentLaneTrack(*owner);
            requireEditableClips(*owner);
            require(!mc->state.hasProperty(patternProperty) && !mc->state.hasProperty(patternInstanceProperty),
                "Clip already belongs to a pattern");
            require(!mc->state.hasProperty(drumPatternProperty),
                "Detach the drum pattern before converting to a multi-track pattern");
            require(!mc->state.getChildWithName(harmonyPartType).isValid(),
                "Detach the harmony part before converting to a pattern");
            require(!mc->state.getChildWithName("AFM_PLAYER").isValid(),
                "Convert the AI player clip to MIDI before creating a pattern");
            require(!mc->state.getChildWithName(midiTakeCompType).isValid(),
                "Flatten MIDI takes before creating a pattern");
            require(!mc->isLooping() && !(bool)mc->state["AFM_MERGED"],
                "Choose ordinary non-looped MIDI clips");

            const double s = timeBeat(*edit, mc->getPosition().getStart());
            const double e = timeBeat(*edit, mc->getPosition().getEnd());
            minStart = std::min(minStart, s);
            maxEnd = std::max(maxEnd, e);
            sources.emplace_back(mc, owner);
        }

        const double patLength = maxEnd - minStart;
        require(patLength >= minPatternLength && patLength <= maxPatternLength,
            "Selected clips span an invalid pattern length");
        require(beatTime(*edit, maxEnd) <= te::Edit::getMaximumEditEnd(),
            "Pattern placement exceeds the project time limits");

        // Sort lanes in project track order for deterministic lane ordering.
        const auto allTracks = te::getAudioTracks(*edit);
        std::map<te::AudioTrack*, std::vector<te::MidiClip*>> byTrack;
        for (const auto& [mc, owner] : sources) byTrack[owner].push_back(mc);

        std::vector<DraftLane> draftLanes;
        for (auto* t : allTracks) {
            auto it = byTrack.find(t);
            if (it == byTrack.end()) continue;
            const auto& trackClips = it->second;
            for (auto* existing : t->getClips()) {
                if (seenClipIds.count(existing->itemID.toString())) continue;
                require(!overlapsRange(*existing, minStart, maxEnd),
                    "Synthesizing the pattern would overlap an unselected clip");
            }
            const int chan = trackClips.front()->getMidiChannel().getChannelNumber();
            const uint32_t seed = midiClipSeed(*trackClips.front());
            bool exact = (bool)trackClips.front()->state.getProperty(exactTimingProp, false);
            for (size_t i = 1; i < trackClips.size(); ++i) {
                require(trackClips[i]->getMidiChannel().getChannelNumber() == chan,
                    "Clips on the same track must use the same MIDI channel");
                require(midiClipSeed(*trackClips[i]) == seed,
                    "Clips on the same track must use the same random seed");
                exact |= (bool)trackClips[i]->state.getProperty(exactTimingProp, false);
            }

            auto seqState = te::MidiList::createMidiList();
            te::MidiList destList(seqState, nullptr);
            for (auto* mc : trackClips) {
                const double clipStart = timeBeat(*edit, mc->getPosition().getStart());
                const double clipLen = clipLength(*mc);
                const double clipOffset = mc->getOffsetInBeats().inBeats();
                const double clipShift = clipStart - minStart;
                for (auto* n : mc->getSequence().getNotes()) {
                    const double rawStart = n->getStartBeat().inBeats();
                    const double rawLen = n->getLengthBeats().inBeats();
                    const double onset = rawStart - clipOffset;
                    const double visStart = std::max(0.0, onset);
                    const double visEnd = std::min(clipLen, onset + rawLen);
                    if (visEnd <= visStart + 1e-9) continue;
                    // Preserve exact IEEE-754 double bits when untrimmed & unshifted so renders match 0.0 delta.
                    const bool exactStart = (clipOffset == 0.0 && clipShift == 0.0 && onset >= 0.0);
                    const bool exactLen = (onset >= 0.0 && onset + rawLen <= clipLen);
                    const double finalStart = exactStart ? rawStart : (clipShift + visStart);
                    const double finalLen = exactLen ? rawLen : (visEnd - visStart);
                    auto copy = n->state.createCopy();
                    copy.setProperty(te::IDs::b, finalStart, nullptr);
                    copy.setProperty(te::IDs::l, finalLen, nullptr);
                    if (copy.hasProperty(originalStartProperty))
                        copy.setProperty(originalStartProperty,
                            (double)copy[originalStartProperty] - clipOffset + clipShift, nullptr);
                    destList.addNote(te::MidiNote(copy), nullptr);
                }
            }
            require(destList.getNotes().size() <= maxNotes, "notes must be an array with at most 10000 notes");

            DraftLane dl;
            dl.trackId = t->itemID.toString();
            dl.track = t;
            dl.midiChannel = chan;
            dl.seed = seed;
            dl.exactTiming = exact;
            if (auto s = trackClips.front()->state.getChildWithName(clipScaleType); s.isValid())
                dl.scaleTree = s.createCopy();
            dl.sequenceTree = seqState;
            draftLanes.push_back(std::move(dl));
        }

        const auto fallbackColor = sources.front().first->getColour().isTransparent()
            ? Colour(0xff6c83ca) : sources.front().first->getColour();
        const auto patName = parsePatternName(p, "Pattern " + String(existingCount + 1));
        const auto patColor = colourHex(parseColourOrDefault(p, fallbackColor));
        const auto patId = Uuid().toString();
        const auto instId = Uuid().toString();

        ValueTree patNode(patternNodeType);
        patNode.setProperty(te::IDs::id, patId, nullptr);
        patNode.setProperty(te::IDs::name, patName, nullptr);
        patNode.setProperty("color", patColor, nullptr);
        patNode.setProperty("lengthBeats", patLength, nullptr);
        for (const auto& dl : draftLanes) patNode.appendChild(buildLaneTree(dl), nullptr);

        lib = edit->state.getOrCreateChildWithName(patternLibraryType, undo);
        lib.appendChild(patNode, undo);

        std::map<te::AudioTrack*, bool> allMutedByTrack;
        for (const auto& [t, list] : byTrack) {
            bool allMuted = true;
            for (auto* mc : list) allMuted &= mc->isMuted();
            allMutedByTrack[t] = allMuted;
        }
        for (const auto& [mc, _] : sources) mc->removeFromParent();

        Array<var> clipIds;
        for (const auto& laneNode : patNode) {
            if (!laneNode.hasType(patternLaneType)) continue;
            auto* laneTrack = findAudioTrackById(*edit, laneNode["trackId"].toString());
            auto* created = createTimelinePatternClip(*edit, *laneTrack, patNode, laneNode,
                instId, minStart, patLength, 0.0, false);
            if (allMutedByTrack[laneTrack]) created->setMuted(true);
            clipIds.add(created->itemID.toString());
        }

        return object({
            {"patternId", patId},
            {"instanceId", instId},
            {"startBeat", minStart},
            {"lengthBeats", patLength},
            {"clipIds", clipIds},
            {"pattern", describePattern(patNode, true, 1)},
        });
    }

    throw std::runtime_error("Unknown pattern command: " + method.toStdString());
}

} // namespace afm
