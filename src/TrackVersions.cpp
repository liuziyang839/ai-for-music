#include "Commands.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Harmony.h"
#include "TrackVersions.h"

namespace afm {
using namespace juce;
namespace {
const Identifier versionsType("AFM_TRACK_VERSIONS"), versionType("AFM_TRACK_VERSION"), regionType("AFM_VERSION_REGION");
const Identifier versionKey("versionKey"), activeKey("activeKey"), groupKey("groupKey"), sourceKey("sourceKey");
const String originalKey("original");
constexpr int maxVersions = 32;

ValueTree versions(const te::AudioTrack& track) { return track.state.getChildWithName(versionsType); }
String activeVersion(ValueTree list) { return list.getProperty(activeKey, originalKey).toString(); }
ValueTree findVersion(ValueTree list, const String& id) { return list.getChildWithProperty(versionKey, id); }
String versionName(ValueTree row) { return row.getProperty(te::IDs::name, String::fromUTF8("原版")).toString(); }

ValueTree ensureVersions(te::AudioTrack& track, UndoManager& undo) {
    auto list = versions(track);
    if (list.isValid()) return list;
    list = te::createValueTree(versionsType, activeKey, originalKey);
    list.addChild(te::createValueTree(versionType, versionKey, originalKey, te::IDs::name, versionName({})), -1, nullptr);
    if (isInstrumentTrack(track) && track.state["AFM_KIND"].toString() != "instrument")
        track.state.setProperty("AFM_KIND", "instrument", &undo);
    track.state.addChild(list, -1, &undo);
    return list;
}

void requireVersionTrack(const te::AudioTrack& track) {
    require(!isMixerTrack(track), "Choose an audio or instrument track for track versions");
}

bool isVersionClip(const ValueTree& state) {
    return state.hasType(te::IDs::AUDIOCLIP) || state.hasType(te::IDs::MIDICLIP)
        || (state.hasType(te::IDs::CONTAINERCLIP) && state.getChildWithName("AFM_TAKE_STACK").isValid());
}

std::vector<ValueTree> liveClips(const te::AudioTrack& track) {
    std::vector<ValueTree> result;
    const auto parent = isFrozenTrack(track) ? frozenSource(track) : track.state;
    for (const auto& child : parent) if (isVersionClip(child)) result.push_back(child);
    return result;
}

te::ClipPosition storedPosition(const ValueTree& clip) {
    const auto start = te::TimePosition::fromSeconds((double)clip[te::IDs::start]);
    const auto length = te::TimeDuration::fromSeconds((double)clip[te::IDs::length]);
    return {{start, start + length}, te::TimeDuration::fromSeconds((double)clip[te::IDs::offset])};
}

// An inactive placement is resolved against the current song map. Follow the
// same time/beat and source-offset rules as the native tempo remapper.
te::ClipPosition placement(const te::Edit& edit, ValueTree region) {
    const auto clip = region.getChild(0);
    auto position = storedPosition(clip);
    if (!region.hasProperty("startBeat")) return position;
    const auto start = beatTime(edit, (double)region["startBeat"]);
    const auto end = beatTime(edit, (double)region["endBeat"]);
    auto offset = start - beatTime(edit, (double)region["sourceBeat"]);
    const bool warped = clip.getChildWithName(te::IDs::AFM_WARP).isValid();
    if (warped)
        offset = te::TimeDuration::fromSeconds(((double)region["startBeat"] - (double)region["sourceBeat"])
            / edit.tempoSequence.getBeatsPerSecondAt(start));
    const auto delta = std::abs((position.getStart() - start).inSeconds()) + std::abs((position.getEnd() - end).inSeconds())
        + std::abs((position.getOffset() - offset).inSeconds());
    if (!warped && delta <= .001) return position;
    if (clip.hasType(te::IDs::AUDIOCLIP) && !(bool)clip[te::IDs::autoTempo])
        return {{start, start + position.time.getLength()}, position.offset};
    return {{start, end}, std::max(te::TimeDuration{}, offset)};
}

void storePosition(ValueTree clip, te::ClipPosition position, UndoManager* undo) {
    clip.setProperty(te::IDs::start, position.getStart().inSeconds(), undo);
    clip.setProperty(te::IDs::length, position.time.getLength().inSeconds(), undo);
    clip.setProperty(te::IDs::offset, position.getOffset().inSeconds(), undo);
}

void archiveCurrent(te::AudioTrack& track, ValueTree row, UndoManager& undo) {
    require(row.isValid() && row.getNumChildren() == 0, "Invalid active track version");
    const auto clips = track.getClips();
    for (auto* clip : clips) {
        ValueTree region(regionType);
        if (clip->getSyncType() != te::Clip::syncAbsolute) {
            const auto p = clip->getPosition();
            const auto start = timeBeat(track.edit, p.getStart());
            const auto content = clip->state.getChildWithName(te::IDs::AFM_WARP).isValid()
                ? start - clip->getOffsetInBeats().inBeats() : timeBeat(track.edit, p.getStartOfSource());
            region.setProperty("startBeat", start, nullptr);
            region.setProperty("endBeat", timeBeat(track.edit, p.getEnd()), nullptr);
            region.setProperty("sourceBeat", content, nullptr);
        }
        row.addChild(region, -1, &undo);
        // Move the original tree so its identity, takes and clip automation
        // survive the switch, including an undo while the clip is inactive.
        auto state = clip->state;
        track.state.removeChild(state, &undo);
        region.addChild(state, -1, &undo);
    }
}

void requireSwitchable(te::AudioTrack& track) {
    requireEditableClips(track);
    for (auto* clip : track.getClips())
        require(isVersionClip(clip->state), "Track versions support audio and MIDI arrangement clips");
}

struct SavedClip {
    ValueTree region;
    ValueTree state;
    te::ClipPosition position;
};

std::vector<SavedClip> restoredClips(const te::Edit& edit, const ValueTree& row, const std::set<String>& wanted = {}) {
    std::vector<SavedClip> clips;
    for (const auto& region : row) {
        const auto state = region.getChild(0);
        if (!region.hasType(regionType) || !isVersionClip(state)) continue;
        if (!wanted.empty() && !wanted.contains(te::EditItemID::fromID(state).toString())) continue;
        const auto pos = placement(edit, region);
        require(pos.getStart() >= te::TimePosition{} && pos.getEnd() <= te::Edit::getMaximumEditEnd()
            && pos.time.getLength() >= te::Clip::minimumLength, "Track version clip exceeds project time limits");
        clips.push_back({region, state, pos});
    }
    if (!wanted.empty()) require(clips.size() == wanted.size(), "Clip not found in this track version");
    return clips;
}

te::Clip& attach(te::AudioTrack& track, ValueTree state, UndoManager& undo, bool refresh) {
    const auto id = te::EditItemID::fromID(state);
    track.state.addChild(state, -1, &undo);
    auto* clip = track.findClipForID(id);
    require(clip && clip->state == state, "Could not restore a track version clip");
    if (refresh)
        if (auto* midi = dynamic_cast<te::MidiClip*>(clip)) {
            refreshVersionHarmony(*midi);
            refreshVersionDrumPattern(*midi);
            refreshVersionPattern(*midi);
        }
    return *clip;
}

void switchTo(te::AudioTrack& track, ValueTree list, ValueTree destination, const std::vector<SavedClip>& clips,
              UndoManager& undo) {
    archiveCurrent(track, findVersion(list, activeVersion(list)), undo);
    for (const auto& item : clips) {
        auto region = item.region;
        auto state = item.state;
        region.removeChild(state, &undo);
        destination.removeChild(region, &undo);
        if (storedPosition(state) != item.position) storePosition(state, item.position, &undo);
        attach(track, state, undo, true);
    }
    list.setProperty(activeKey, destination[versionKey], &undo);
}

ValueTree independentCopies(const std::vector<ValueTree>& states, te::Edit& edit) {
    ValueTree copies("AFM_VERSION_COPY");
    for (auto state : states) {
        auto copy = state.createCopy();
        // Copies are editable alternatives. Native clip links and groups can
        // refer to material outside the copied selection.
        copy.removeProperty(te::IDs::linkID, nullptr);
        copy.removeProperty(te::IDs::groupID, nullptr);
        stripPatternLinkState(copy);
        copies.addChild(copy, -1, nullptr);
    }
    te::EditItemID::remapIDs(copies, nullptr, edit);
    return copies;
}

var member(te::AudioTrack& track, ValueTree row) {
    const auto list = versions(track);
    const auto source = row[sourceKey].toString();
    auto result = object({{"trackId", track.itemID.toString()}, {"name", track.getName()},
        {"versionId", row[versionKey]}, {"active", activeVersion(list) == row[versionKey].toString()},
        {"editable", !isFrozenTrack(track)}});
    if (findVersion(list, source).isValid()) result.getDynamicObject()->setProperty("sourceVersionId", source);
    return result;
}

Array<var> linkedTracks(te::Edit& edit, ValueTree row) {
    Array<var> result;
    const auto link = row[groupKey].toString();
    if (link.isEmpty()) return result;
    for (auto* track : te::getAudioTracks(edit)) {
        auto match = versions(*track).getChildWithProperty(groupKey, link);
        if (match.isValid()) result.add(member(*track, match));
    }
    return result;
}

var details(te::AudioTrack& track, ValueTree list, const String& chosen) {
    const auto active = activeVersion(list);
    const auto selected = chosen.isNotEmpty() ? chosen : active;
    Array<var> rows, preview;
    bool found = false;
    const auto describe = [&](ValueTree row, String id) {
        const bool isActive = id == active;
        std::vector<std::pair<ValueTree, te::ClipPosition>> clips;
        if (isActive) {
            for (auto clip : liveClips(track)) clips.emplace_back(clip, storedPosition(clip));
        } else for (const auto& region : row)
            if (region.hasType(regionType) && isVersionClip(region.getChild(0)))
                clips.emplace_back(region.getChild(0), placement(track.edit, region));
        int midi = 0;
        for (const auto& [clip, p] : clips) {
            const bool isMidi = clip.hasType(te::IDs::MIDICLIP);
            midi += isMidi;
            if (id != selected) continue;
            preview.add(object({{"clipId", te::EditItemID::fromID(clip).toString()}, {"name", clip[te::IDs::name]},
                {"kind", isMidi ? "midi" : "audio"}, {"startBeat", timeBeat(track.edit, p.getStart())},
                {"endBeat", timeBeat(track.edit, p.getEnd())}, {"muted", (bool)clip[te::IDs::disabled]}}));
        }
        found |= id == selected;
        rows.add(object({{"id", id}, {"name", versionName(row)}, {"midiClips", midi}, {"audioClips", (int)clips.size() - midi},
            {"related", linkedTracks(track.edit, row)}}));
    };
    if (list.isValid()) for (const auto& row : list) describe(row, row[versionKey].toString());
    else describe({}, originalKey);
    require(found, "Track version not found");
    return object({{"trackId", track.itemID.toString()}, {"activeVersionId", active}, {"selectedVersionId", selected},
        {"versions", rows}, {"clips", preview}});
}
}

var trackVersionIndicator(te::AudioTrack& track) {
    const auto list = versions(track);
    if (!list.isValid()) return {};
    const auto active = activeVersion(list);
    return object({{"id", active}, {"name", versionName(findVersion(list, active))}, {"count", list.getNumChildren()}});
}

void unlinkDuplicatedTrackVersions(te::AudioTrack& duplicate) {
    auto* undo = &duplicate.edit.getUndoManager();
    for (auto row : versions(duplicate)) {
        row.removeProperty(groupKey, undo);
        row.removeProperty(sourceKey, undo);
    }
}

std::vector<ValueTree> inactiveVersionClips(const te::AudioTrack& track) {
    std::vector<ValueTree> result;
    for (const auto& row : versions(track))
        for (const auto& region : row)
            if (region.hasType(regionType) && isVersionClip(region.getChild(0))) result.push_back(region.getChild(0));
    return result;
}

var Session::executeTrackVersions(const String& method, const var& p) {
    if (method == "track_versions.get") {
        auto* target = track(stringField(p, "trackId"));
        requireVersionTrack(*target);
        auto result = details(*target, versions(*target), p.hasProperty("versionId") ? stringField(p, "versionId") : String());
        result.getDynamicObject()->setProperty("revision", revision);
        return result;
    }
    require(!edit->getTransport().isRecording(), "Stop recording before changing track versions");
    auto& undo = edit->getUndoManager();
    if (method == "track_versions.copy_clips") {
        auto* target = track(stringField(p, "trackId"));
        requireVersionTrack(*target);
        requireSwitchable(*target);
        const auto list = versions(*target);
        const auto id = stringField(p, "versionId");
        auto row = findVersion(list, id);
        require(row.isValid() && id != activeVersion(list), "Choose an inactive track version");
        const auto* ids = p["clipIds"].getArray();
        require(ids && !ids->isEmpty() && ids->size() <= 512, "Choose 1 to 512 clips to copy");
        std::set<String> wanted;
        for (const auto& value : *ids)
            require(value.isString() && wanted.insert(value.toString()).second, "Choose distinct clip IDs");
        const auto saved = restoredClips(*edit, row, wanted);
        std::vector<ValueTree> states;
        for (const auto& item : saved) states.push_back(item.state);
        auto copies = independentCopies(states, *edit);
        for (int i = 0; i < copies.getNumChildren(); ++i)
            storePosition(copies.getChild(i), saved[(size_t)i].position, nullptr);
        stopTakePreview();
        Array<var> inserted;
        while (copies.getNumChildren()) {
            auto state = copies.getChild(0);
            copies.removeChild(0, nullptr);
            inserted.add(attach(*target, state, undo, true).itemID.toString());
        }
        edit->restartPlayback();
        return object({{"trackId", target->itemID.toString()}, {"clipIds", inserted}});
    }
    const bool create = method == "track_versions.create", activate = method == "track_versions.activate";
    const bool rename = method == "track_versions.rename", remove = method == "track_versions.delete";
    require(create || activate || rename || remove, "Unknown track version command");
    const auto* targets = p[create ? "trackIds" : "targets"].getArray();
    require(targets && !targets->isEmpty() && targets->size() <= 128, "Choose 1 to 128 tracks");
    String name, newId;
    if (create || rename) {
        name = stringField(p, "name").trim();
        require(name.isNotEmpty() && name.length() <= 80 && !name.containsAnyOf("\r\n\t"), "Use a single-line version name of 1 to 80 characters");
    }
    bool copyCurrent = false;
    if (create) {
        const auto source = stringField(p, "source");
        require(source == "copy" || source == "empty", "Choose an empty version or a copy");
        copyCurrent = source == "copy";
        newId = Uuid().toString();
    }
    struct Change {
        te::AudioTrack* track;
        ValueTree list, row, destination;
        std::vector<SavedClip> clips;
        ValueTree copies;
    };
    std::vector<Change> changes;
    std::set<String> seen;
    for (const auto& entry : *targets) {
        const auto id = create ? entry.toString() : stringField(entry, "trackId");
        require((!create || entry.isString()) && seen.insert(id).second, "Choose distinct track IDs");
        auto* target = track(id);
        requireVersionTrack(*target);
        auto list = versions(*target);
        const auto active = activeVersion(list);
        const auto requested = create ? String() : stringField(entry, "versionId");
        auto row = findVersion(list, requested);
        require(create || row.isValid() || (!list.isValid() && requested == originalKey), "Track version not found");
        Change change{target, list, row};
        if (create || rename) {
            if (create && !list.isValid()) require(!name.equalsIgnoreCase(versionName({})), "A track version already has this name");
            for (const auto& other : list)
                require(other == row || !name.equalsIgnoreCase(versionName(other)), "A track version already has this name");
        }
        if (create) {
            requireSwitchable(*target);
            require(list.getNumChildren() < maxVersions, "This track already has 32 versions");
        } else if (activate && requested != active) {
            requireSwitchable(*target);
            change.destination = row;
        } else if (remove) {
            require(list.getNumChildren() > 1, "Keep at least one track version");
            if (row[versionKey].toString() == active) {
                requireSwitchable(*target);
                change.destination = list.getChild(list.indexOf(row) == 0 ? 1 : 0);
            }
        }
        if (change.destination.isValid()) change.clips = restoredClips(*edit, change.destination);
        changes.push_back(std::move(change));
    }

    if (copyCurrent) for (auto& change : changes) change.copies = independentCopies(liveClips(*change.track), *edit);
    const bool swaps = create || std::any_of(changes.begin(), changes.end(), [](const auto& c) { return c.destination.isValid(); });
    if (swaps) stopTakePreview();
    Array<var> selected;
    for (auto& change : changes) {
        auto& target = *change.track;
        auto list = change.list;
        if (create) {
            list = ensureVersions(target, undo);
            const auto source = activeVersion(list);
            auto row = te::createValueTree(versionType, versionKey, newId, te::IDs::name, name);
            if (changes.size() > 1) {
                row.setProperty(groupKey, newId, nullptr);
                row.setProperty(sourceKey, source, nullptr);
            }
            list.addChild(row, -1, &undo);
            archiveCurrent(target, findVersion(list, source), undo);
            while (change.copies.getNumChildren()) {
                auto state = change.copies.getChild(0);
                change.copies.removeChild(0, nullptr);
                attach(target, state, undo, false);
            }
            list.setProperty(activeKey, newId, &undo);
        }
        if (change.destination.isValid()) switchTo(target, list, change.destination, change.clips, undo);
        if (rename) {
            list = ensureVersions(target, undo);
            auto row = change.row.isValid() ? change.row : findVersion(list, originalKey);
            row.setProperty(te::IDs::name, name, &undo);
        }
        if (remove) list.removeChild(change.row, &undo);
        selected.add(object({{"trackId", target.itemID.toString()}, {"versionId", activeVersion(list)}}));
    }
    if (swaps) edit->restartPlayback();
    return object({{"active", selected}, {"versionId", newId.isNotEmpty() ? var(newId) : var()}});
}
}
