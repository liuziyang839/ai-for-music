#include "Articulations.h"
#include "Commands.h"
#include <cmath>
#include <limits>

namespace afm {
using namespace juce;
namespace {
using Switch = te::MidiArticulationSwitch;
constexpr auto markerType = te::MidiControllerEvent::articulationType;
const Identifier mapProperty("AFM_ARTICULATIONS");
constexpr int maxSlots = 64;
constexpr int maxMarkers = 2048;
constexpr int maxId = std::numeric_limits<int>::max();
constexpr double epsilon = 1e-7;

bool isMarker(const te::MidiControllerEvent* event) { return event->getType() == markerType; }

struct ClipTiming {
    explicit ClipTiming(const te::MidiClip& clip)
        : offset(clip.getOffsetInBeats().inBeats()), length(clipLength(clip)),
          loopStart(clip.isLooping() ? clip.getLoopStartBeats().inBeats() : 0.0),
          loopLength(clip.isLooping() ? clip.getLoopLengthBeats().inBeats() : 0.0) {}

    double sourceBeat(double beat) const {
        if (loopLength <= 0) return beat + offset;
        auto phase = std::fmod(beat + offset, loopLength);
        if (phase < 0) phase += loopLength;
        return loopStart + (loopLength - phase < epsilon ? 0.0 : phase);
    }

    double firstOccurrence(double beat) const {
        if (loopLength <= 0) return beat - offset;
        auto phase = std::fmod(beat - loopStart - offset, loopLength);
        if (phase < 0) phase += loopLength;
        return loopLength - phase < epsilon ? 0.0 : phase;
    }

    bool inLoop(double beat) const {
        return loopLength <= 0 || (beat >= loopStart && beat < loopStart + loopLength);
    }

    double offset, length, loopStart, loopLength;
};

std::map<int, Switch> resolve(const Array<var>& map, int clipChannel) {
    std::map<int, Switch> result;
    for (const auto& slot : map) {
        const auto kind = slot["kind"].toString();
        const int channel = (int)slot["channel"];
        result.emplace((int)slot["id"], Switch{kind == "key" ? Switch::key : kind == "cc" ? Switch::controller : Switch::program,
            channel > 0 ? channel : clipChannel, (int)slot["number"], (int)slot["value"]});
    }
    return result;
}

Array<var> validatedMap(const var& p, const Array<var>& previous) {
    const auto* slots = p["slots"].getArray();
    require(slots && slots->size() <= maxSlots, "slots must be an array with up to 64 articulations");
    Array<var> result;
    StringArray names;
    std::set<int> ids, existing;
    for (const auto& slot : previous) existing.insert((int)slot["id"]);
    for (const auto& slot : *slots) {
        auto name = stringField(slot, "name").trim();
        require(name.isNotEmpty() && name.length() <= 64 && !names.contains(name, true),
            "Articulation names must be unique and 1–64 characters");
        names.add(name);
        const auto kind = stringField(slot, "kind");
        require(kind == "key" || kind == "cc" || kind == "program", "Use key, cc, or program");
        const auto channel = slot.hasProperty("channel") ? integerField(slot, "channel", 0, 16) : 0;
        const auto number = integerField(slot, "number", 0, kind == "cc" ? 119 : 127);
        const auto value = kind == "program" ? 0 : integerField(slot, "value", kind == "key" ? 1 : 0, 127);
        int id;
        if (slot.hasProperty("id")) {
            id = integerField(slot, "id", 1, maxId);
            require(existing.contains(id) && !ids.contains(id), "Unknown or repeated articulation ID");
        } else {
            do { id = Random::getSystemRandom().nextInt() & maxId; }
            while (id == 0 || ids.contains(id) || existing.contains(id));
        }
        ids.insert(id);
        result.add(object({{"id", id}, {"name", name}, {"kind", kind}, {"channel", channel},
            {"number", number}, {"value", value}}));
    }
    return result;
}
}

bool hasArticulationMap(const te::MidiClip& clip) {
    const auto* track = clip.getAudioTrack();
    return track && track->state.hasProperty(mapProperty);
}

bool hasArticulationMarkers(const te::MidiList& list) {
    const auto& events = list.getControllerEvents();
    return std::any_of(events.begin(), events.end(), isMarker);
}

Array<var> articulationMap(const te::AudioTrack& track) {
    if (!track.state.hasProperty(mapProperty)) return {};
    auto data = JSON::parse(track.state[mapProperty].toString());
    if (const auto* slots = data.getArray()) return *slots;
    return {};
}

var articulationLane(const te::MidiClip& clip) {
    const auto* track = clip.getAudioTrack();
    const auto map = track ? articulationMap(*track) : Array<var>{};
    const auto& events = clip.getSequence().getControllerEvents();
    if (map.isEmpty() && !std::any_of(events.begin(), events.end(), isMarker)) return {};

    const ClipTiming timing(clip);
    const auto sourceStart = timing.sourceBeat(0);
    std::set<int> available;
    for (const auto& slot : map) available.insert((int)slot["id"]);
    int initial = map.isEmpty() ? 0 : (int)map.getReference(0)["id"];
    std::vector<std::pair<double, int>> markers;
    bool truncated = false;
    constexpr size_t maxVisible = 4096;
    for (const auto* event : events) {
        if (!isMarker(event)) continue;
        const auto source = event->getBeatPosition().inBeats();
        const int id = event->getControllerValue();
        if (available.contains(id) && source <= sourceStart + epsilon) initial = id;
        if (!timing.inLoop(source)) continue;
        for (auto at = timing.firstOccurrence(source); at < timing.length - epsilon; at += timing.loopLength) {
            if (at >= -epsilon) {
                if (markers.size() == maxVisible) { truncated = true; break; }
                markers.emplace_back(std::max(0.0, at), id);
            }
            if (timing.loopLength <= 0) break;
        }
    }
    std::sort(markers.begin(), markers.end());
    Array<var> changes;
    changes.ensureStorageAllocated((int)markers.size());
    for (const auto& [beat, id] : markers) changes.add(object({{"beat", beat}, {"id", id}}));
    return object({{"initialId", initial}, {"changes", changes}, {"truncated", truncated}});
}

MidiMessageSequence articulationPlayback(MidiMessageSequence music, const te::MidiList& list, te::MidiClip& clip) {
    const auto* track = clip.getAudioTrack();
    if (!track) return music;
    const auto map = articulationMap(*track);
    if (map.isEmpty()) return music;

    const auto switches = resolve(map, jlimit(1, 16, list.getMidiChannel().getChannelNumber()));
    const ClipTiming timing(clip);
    const auto start = timing.loopLength > 0 ? timing.loopStart : std::min(0.0, timing.offset);
    const auto* initial = &switches.at((int)map.getReference(0)["id"]);
    MidiMessageSequence result;
    // The lane belongs to the clip. An audition of an alternative take uses
    // the same switches as the composite while supplying its own musical notes.
    for (const auto* event : clip.getSequence().getControllerEvents()) {
        if (!isMarker(event)) continue;
        const auto action = switches.find(event->getControllerValue());
        if (action == switches.end()) continue;
        const auto beat = event->getBeatPosition().inBeats();
        if (beat <= start) initial = &action->second;
        else if (timing.inLoop(beat)) result.addEvent(action->second.toEvent(beat));
    }
    result.addEvent(initial->toEvent(start));
    // In the merged sequence a switch sorts before notes at the same beat.
    result.addSequence(music, 0.0);
    return result;
}

var Session::executeArticulations(const String& method, const var& p) {
    if (method == "articulation.map_get" || method == "articulation.map_set") {
        auto& target = *track(stringField(p, "trackId"));
        require(!isMixerTrack(target), "Articulations need a track that can play MIDI clips");
        auto slots = articulationMap(target);
        if (method == "articulation.map_get")
            return object({{"trackId", target.itemID.toString()}, {"revision", revision}, {"slots", slots}});
        requireEditableClips(target);
        require(!edit->getTransport().isPlaying() && !edit->getTransport().isRecording(),
            "Stop playback before changing the articulation map");
        slots = validatedMap(p, slots);
        const auto before = target.state.getProperty(mapProperty);
        const auto after = slots.isEmpty() ? var() : var(JSON::toString(var(slots), true));
        auto apply = [state = target.state, session = edit.get()](const var& value) mutable {
            if (value.isVoid()) state.removeProperty(mapProperty, nullptr);
            else state.setProperty(mapProperty, value, nullptr);
            session->restartPlayback();
        };
        if (before != after) edit->getUndoManager().perform(new CallbackAction(
            [apply, after]() mutable { apply(after); }, [apply, before]() mutable { apply(before); }));
        return object({{"slots", slots}});
    }

    const auto clipId = stringField(p, "clipId");
    auto* midi = dynamic_cast<te::MidiClip*>(sceneClip(clipId));
    if (!midi) midi = midiClip(clipId);
    if (method == "articulation.clip_get")
        return object({{"clipId", clipId}, {"trackId", midi->getAudioTrack()->itemID.toString()},
            {"revision", revision}, {"lane", articulationLane(*midi)}});

    require(method == "articulation.marker_set", "Unknown articulation command");
    requireEditableClips(*midi->getAudioTrack());
    require(!edit->getTransport().isRecording(), "Stop recording before editing articulation markers");
    const auto id = integerField(p, "id", 0, maxId);
    const ClipTiming timing(*midi);
    const auto beat = numberField(p, "beat", 0, timing.length);
    require(beat < timing.length - epsilon, "Articulation marker must start inside the clip");
    const auto slots = articulationMap(*midi->getAudioTrack());
    if (id != 0) require(std::any_of(slots.begin(), slots.end(), [id](const var& slot) { return (int)slot["id"] == id; }),
        "Articulation is not in this track's map");
    const auto at = timing.sourceBeat(beat);
    auto& sequence = midi->getSequence();
    Array<te::MidiControllerEvent*> existing;
    int count = 0;
    for (auto* event : sequence.getControllerEvents()) {
        if (!isMarker(event)) continue;
        ++count;
        if (std::abs(event->getBeatPosition().inBeats() - at) < epsilon) existing.add(event);
    }
    require(id == 0 || count - existing.size() < maxMarkers, "This clip has reached the articulation marker limit");
    auto* undo = &edit->getUndoManager();
    for (auto* event : existing) sequence.removeControllerEvent(*event, undo);
    if (id != 0) sequence.addControllerEvent(te::BeatPosition::fromBeats(at), markerType, id, undo);
    return articulationLane(*midi);
}
}
