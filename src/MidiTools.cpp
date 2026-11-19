#include "MidiTools.h"
#include "Commands.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Groove.h"
#include "Harmony.h"
#include <array>
#include <random>

namespace afm {
using namespace juce;
namespace {
constexpr double tick = 1.0 / 960.0, minimumLength = .001;
const std::map<String, std::vector<int>> scales{
    {"off", {}}, {"major", {0,2,4,5,7,9,11}}, {"minor", {0,2,3,5,7,8,10}},
    {"dorian", {0,2,3,5,7,9,10}}, {"phrygian", {0,1,3,5,7,8,10}}, {"lydian", {0,2,4,6,7,9,11}},
    {"mixolydian", {0,2,4,5,7,9,10}}, {"locrian", {0,1,3,5,6,8,10}}, {"harmonic", {0,2,3,5,7,8,11}},
    {"melodic", {0,2,3,5,7,9,11}}, {"pentaMajor", {0,2,4,7,9}}, {"pentaMinor", {0,3,5,7,10}},
    {"blues", {0,3,5,6,7,10}}};

double optionalNumber(const var& p, const Identifier& name, double low, double high, double fallback) {
    return p.hasProperty(name) ? numberField(p, name, low, high) : fallback;
}
bool optionalBool(const var& p, const Identifier& name, bool fallback = false) {
    return p.hasProperty(name) ? boolField(p, name) : fallback;
}
String choice(const var& p, const Identifier& name, const String& fallback, const StringArray& values) {
    const auto result = p.hasProperty(name) ? stringField(p, name) : fallback;
    require(values.contains(result), "Invalid " + name.toString());
    return result;
}
std::vector<int> scalePitches(int root, const String& mode) {
    require(scales.contains(mode), "Unknown MIDI scale");
    const auto& steps = scales.at(mode);
    std::vector<int> pitches;
    for (int pitch = 0; pitch < 128; ++pitch)
        if (steps.empty() || std::find(steps.begin(), steps.end(), (pitch - root + 120) % 12) != steps.end()) pitches.push_back(pitch);
    return pitches;
}
int nearestPitch(int pitch, const std::vector<int>& pitches) {
    return *std::min_element(pitches.begin(), pitches.end(), [pitch](int a, int b) {
        return std::abs(a - pitch) < std::abs(b - pitch);
    });
}
var settings(const ValueTree& state) {
    return object({{"root", (int)state.getProperty("root", 9)}, {"mode", state.getProperty("mode", "off").toString()},
        {"fold", (bool)state.getProperty("fold", false)}, {"snap", (bool)state.getProperty("snap", false)}});
}
struct NoteEdit {
    te::MidiNote* note;
    double start, length;
    int pitch, velocity;
    bool selected;
};
std::vector<NoteEdit> noteEdits(te::MidiClip& clip, const var& p) {
    std::vector<NoteEdit> result;
    const auto offset = clip.getOffsetInBeats().inBeats(), length = clipLength(clip);
    for (auto* note : clip.getSequence().getNotes()) {
        const double from = std::max(0.0, note->getStartBeat().inBeats() - offset);
        const double to = std::min(length, note->getEndBeat().inBeats() - offset);
        if (to > from + 1e-9) result.push_back({note, from, to - from, note->getNoteNumber(), note->getVelocity(), !p.hasProperty("noteIndices")});
    }
    if (p.hasProperty("noteIndices")) {
        const auto* indices = p["noteIndices"].getArray();
        require(indices && !indices->isEmpty() && indices->size() <= 10000 && !result.empty(), "Choose 1..10000 visible note indices");
        for (const auto& item : *indices) {
            const auto i = integerField(object({{"index", item}}), "index", 0, (int)result.size() - 1);
            require(!result[(size_t)i].selected, "Use each note index once");
            result[(size_t)i].selected = true;
        }
    }
    return result;
}
void rememberTiming(te::MidiNote& note, UndoManager* undo) {
    if (!note.state.hasProperty(originalStartProperty)) {
        note.state.setProperty(originalStartProperty, note.getStartBeat().inBeats(), undo);
        note.state.setProperty(originalLengthProperty, note.getLengthBeats().inBeats(), undo);
        if (!note.state.hasProperty(noteIdProperty)) note.state.setProperty(noteIdProperty, Uuid().toString(), undo);
    }
}
double unitRandom(std::mt19937& random) { return (double)random() / 4294967295.0; }
double randomOffset(std::mt19937& random, double range) { return (2.0 * unitRandom(random) - 1.0) * range; }

struct Quantize {
    const te::Edit& edit;
    double origin;
    bool bars = false;
    double grid, strength, swing, capture, randomTicks;
    String captureMode, ends;
    bool original;
    std::optional<GrooveMap> groove;
    Quantize(const te::Edit& project, const var& p, double clipStart) : edit(project), origin(clipStart) {
        grid = numberField(p, "grid", .001, 4096);
        const auto type = choice(p, "gridType", "straight", {"straight", "triplet", "dotted", "bar"});
        bars = type == "bar";
        if (type == "triplet") grid *= 2.0 / 3.0;
        if (type == "dotted") grid *= 1.5;
        strength = optionalNumber(p, "strength", 0, 1, 1);
        swing = optionalNumber(p, "swing", .5, .75, .5);
        capture = optionalNumber(p, "captureRange", 0, 4096, 4096);
        captureMode = choice(p, "captureMode", "inside", {"inside", "outside"});
        ends = choice(p, "ends", optionalBool(p, "lengths") ? "length" : "off", {"off", "end", "length"});
        randomTicks = optionalNumber(p, "randomTicks", 0, 960, 0);
        original = optionalBool(p, "fromOriginal");
        if (p.hasProperty("grooveId")) { groove = readGroove(edit, stringField(p, "grooveId")); grid = groove->grid; }
    }
    double target(double at) const {
        if (groove) {
            if (auto match = groove->match(at, 0, 1)) return match->beat;
            return at;
        }
        if (bars) {
            const auto bar = meterBarAt(edit.tempoSequence, origin + at);
            const auto nearest = origin + at - bar.start < bar.end - origin - at ? bar.start : bar.end;
            return std::max(0.0, nearest - origin);
        }
        if (swing == .5) return std::round(at / grid) * grid;
        const double index = std::floor(at / (2 * grid));
        const std::array<double, 4> points{(index - 1) * 2 * grid + 2 * grid * swing, index * 2 * grid,
            index * 2 * grid + 2 * grid * swing, (index + 1) * 2 * grid};
        double nearest = points.front();
        for (auto point : points) if (std::abs(point - at) <= std::abs(nearest - at) + 1e-12) nearest = point;
        return nearest;
    }
    bool captured(double at) const {
        const auto to = target(at), distance = std::abs(to - at);
        const bool inside = distance <= capture + 1e-12;
        return captureMode == "inside" ? inside : !inside;
    }
    double move(double at) const {
        return at + (target(at) - at) * strength;
    }
};

// Selected notes stay in their original same-pitch slots. Unselected neighbours
// provide fixed boundaries, so a seeded edit cannot create a new overlap.
void constrainNeighbours(std::vector<NoteEdit>& notes, double length, const std::vector<NoteEdit>& original) {
    std::array<std::vector<NoteEdit*>, 128> pitches;
    for (auto& note : notes) pitches[(size_t)note.pitch].push_back(&note);
    for (auto& pitch : pitches) {
        double previousEnd = 0;
        for (size_t i = 0; i < pitch.size(); ++i) {
            auto& note = *pitch[i];
            double nextStart = length;
            if (i + 1 < pitch.size()) {
                const auto nextIndex = (size_t)(pitch[i + 1] - notes.data());
                nextStart = original[nextIndex].start;
            }
            if (note.selected) {
                const auto latest = std::max(previousEnd, nextStart - minimumLength);
                note.start = std::clamp(note.start, previousEnd, latest);
                note.length = std::clamp(note.length, minimumLength, std::max(minimumLength, nextStart - note.start));
            }
            previousEnd = std::max(previousEnd, note.start + note.length);
        }
    }
}

var projectKey(Session& session, const var& p) {
    auto& edit = *session.edit;
    te::MidiClip* clip = nullptr;
    if (p.hasProperty("clipId")) {
        const auto id = stringField(p, "clipId");
        auto* candidate = session.sceneClip(id);
        if (!candidate) candidate = session.clip(id);
        clip = dynamic_cast<te::MidiClip*>(candidate);
        require(clip, "MIDI clip required");
    }
    const bool inherit = optionalBool(p, "inherit");
    require(!inherit || clip, "inherit requires clipId");
    auto parent = clip ? clip->state : edit.state;
    const auto type = clip ? clipScaleType : midiEditorType;
    auto state = parent.getChildWithName(type);
    auto value = clip ? clipScaleSettings(*clip) : midiEditorSettings(edit);
    if (p.hasProperty("root")) value.getDynamicObject()->setProperty("root", integerField(p, "root", 0, 11));
    if (p.hasProperty("mode")) {
        const auto mode = stringField(p, "mode");
        require(scales.contains(mode), "Unknown MIDI scale");
        value.getDynamicObject()->setProperty("mode", mode);
    }
    for (const auto* field : {"fold", "snap"}) if (p.hasProperty(field)) value.getDynamicObject()->setProperty(field, boolField(p, field));
    if (p.hasProperty("referenceMode")) {
        require(!clip, "Reference tracks are project settings");
        value.getDynamicObject()->setProperty("referenceMode", choice(p, "referenceMode", "auto", {"auto", "selected", "off"}));
    }
    if (p.hasProperty("referenceTrackIds")) {
        require(!clip, "Reference tracks are project settings");
        auto* ids = p["referenceTrackIds"].getArray();
        require(ids && ids->size() <= 512, "Choose up to 512 reference tracks");
        std::set<String> seen;
        for (const auto& id : *ids) {
            require(id.isString() && seen.insert(id.toString()).second, "Use each reference track once");
            session.track(id.toString());
        }
        value.getDynamicObject()->setProperty("referenceTrackIds", JSON::toString(p["referenceTrackIds"], true));
    }
    bool mutation = inherit;
    for (const auto* field : {"root", "mode", "fold", "snap", "referenceMode", "referenceTrackIds"}) mutation |= p.hasProperty(field);
    if (mutation) {
        auto* undo = &edit.getUndoManager();
        if (inherit) parent.removeChild(state, undo);
        else {
            if (!state.isValid()) { state = ValueTree(type); parent.appendChild(state, undo); }
            for (const auto& property : value.getDynamicObject()->getProperties()) {
                if (property.name == Identifier("inherited")) continue;
                const auto stored = property.name == Identifier("referenceTrackIds") && property.value.isArray()
                    ? var(JSON::toString(property.value, true)) : property.value;
                state.setProperty(property.name, stored, undo);
            }
        }
    }
    return clip ? clipScaleSettings(*clip) : midiEditorSettings(edit);
}
}

bool isProjectScaleMode(const String& mode) { return scales.contains(mode); }

var midiEditorSettings(const te::Edit& edit) {
    const auto state = edit.state.getChildWithName(midiEditorType);
    auto result = settings(state);
    result.getDynamicObject()->setProperty("referenceMode", state.getProperty("referenceMode", "auto"));
    auto ids = JSON::parse(state.getProperty("referenceTrackIds", "[]").toString());
    result.getDynamicObject()->setProperty("referenceTrackIds", ids.isArray() ? ids : var(Array<var>{}));
    return result;
}
std::vector<int> midiScalePitches(int root, const String& mode) { return scalePitches(root, mode); }
var clipScaleSettings(const te::MidiClip& clip) {
    auto state = clip.state.getChildWithName(clipScaleType);
    auto result = state.isValid() ? settings(state) : settings(clip.edit.state.getChildWithName(midiEditorType));
    result.getDynamicObject()->setProperty("inherited", !state.isValid());
    return result;
}
void shiftOriginalTiming(ValueTree note, double beats) {
    if (note.hasProperty(originalStartProperty)) note.setProperty(originalStartProperty, (double)note[originalStartProperty] + beats, nullptr);
}
void markMidiSplit(te::MidiClip& clip) {
    if (!clip.state.hasProperty("AFM_SPLIT_STREAM"))
        clip.state.setProperty("AFM_SPLIT_STREAM", Uuid().toString(), &clip.edit.getUndoManager());
    for (auto* note : clip.getSequence().getNotes())
        if (!note->state.hasProperty("AFM_SPLIT_NOTE")) note->state.setProperty("AFM_SPLIT_NOTE", Uuid().toString(), &clip.edit.getUndoManager());
    for (auto* event : clip.getSequence().getControllerEvents())
        if (!event->state.hasProperty("AFM_SPLIT_EVENT")) event->state.setProperty("AFM_SPLIT_EVENT", Uuid().toString(), &clip.edit.getUndoManager());
    for (auto* event : clip.getSequence().getSysexEvents())
        if (!event->state.hasProperty("AFM_SPLIT_EVENT")) event->state.setProperty("AFM_SPLIT_EVENT", Uuid().toString(), &clip.edit.getUndoManager());
}

var executeMidiTools(Session& session, const String& method, const var& p) {
    if (method == "project.key") return projectKey(session, p);
    if (method == "midi.groove_extract") return session.execute("groove.capture", p);
    if (p.hasProperty("clipIds")) {
        const auto* ids = p["clipIds"].getArray();
        require(ids && !ids->isEmpty() && ids->size() <= 128, "Choose 1..128 MIDI clips");
        std::set<String> seen;
        Array<var> result;
        for (const auto& id : *ids) {
            require(id.isString() && seen.insert(id.toString()).second, "Use each clip ID once");
            auto params = var(p.getDynamicObject()->clone().release());
            params.getDynamicObject()->removeProperty("clipIds");
            params.getDynamicObject()->setProperty("clipId", id);
            result.add(executeMidiTools(session, method, params));
        }
        return result;
    }
    const auto id = stringField(p, "clipId");
    auto* item = session.sceneClip(id);
    if (!item) item = session.clip(id);
    auto* clip = dynamic_cast<te::MidiClip*>(item);
    require(clip, "MIDI clip required");
    require(!session.edit->getTransport().isRecording(), "Stop recording before editing MIDI tools");
    require(!clip->state.getChildWithName("AFM_PLAYER").isValid(), "请先转为 MIDI，再编辑演奏员音符");
    require(!clip->state.getChildWithName(harmonyPartType).isValid(), "Detach the harmony part before editing its notes");
    require(!clip->state.hasProperty(drumPatternProperty), "Detach the drum pattern before editing its MIDI notes");
    if (auto* track = clip->getAudioTrack()) requireEditableClips(*track);
    const double length = clipLength(*clip), offset = clip->getOffsetInBeats().inBeats();
    auto notes = noteEdits(*clip, p);
    auto* undo = &session.edit->getUndoManager();
    const auto seed = optionalNumber(p, "seed", 0, 4294967295.0, 0);
    require(seed == std::floor(seed), "seed must be an integer");
    std::mt19937 random((uint32_t)seed);
    const auto originals = notes;
    if (method == "midi.quantize") {
        const Quantize quantize(*session.edit, p, clip->getStartBeat().inBeats());
        for (auto& n : notes) if (n.selected) {
            if (quantize.original && n.note->state.hasProperty(originalStartProperty)) {
                n.start = (double)n.note->state[originalStartProperty] - offset;
                n.length = n.note->state[originalLengthProperty];
            }
            if (!quantize.captured(n.start)) continue;
            const auto oldEnd = n.start + n.length;
            const auto start = quantize.move(n.start) + randomOffset(random, quantize.randomTicks) * tick;
            if (quantize.ends == "length") n.length += (std::max(quantize.grid, std::round(n.length / quantize.grid) * quantize.grid) - n.length) * quantize.strength;
            if (quantize.ends == "end") n.length = quantize.move(oldEnd) - start;
            n.start = std::clamp(start, 0.0, std::max(0.0, length - minimumLength));
            n.length = std::clamp(n.length, minimumLength, length - n.start);
        }
        for (auto& n : notes) if (n.selected) rememberTiming(*n.note, undo);
    } else if (method == "midi.restore_timing") {
        for (auto& n : notes) if (n.selected && n.note->state.hasProperty(originalStartProperty)) {
            n.start = (double)n.note->state[originalStartProperty] - offset;
            n.length = n.note->state[originalLengthProperty];
        }
    } else if (method == "midi.scale_quantize") {
        const auto scale = clipScaleSettings(*clip);
        const auto root = p.hasProperty("root") ? integerField(p, "root", 0, 11) : (int)scale["root"];
        const auto mode = p.hasProperty("mode") ? stringField(p, "mode") : scale["mode"].toString();
        const auto pitches = scalePitches(root, mode);
        for (auto& note : notes) if (note.selected) note.pitch = nearestPitch(note.pitch, pitches);
    } else if (method == "midi.humanize") {
        const auto unit = choice(p, "timeUnit", "ticks", {"ticks", "ms"});
        const double time = optionalNumber(p, "time", 0, 960, 0), duration = optionalNumber(p, "length", 0, 960, 0);
        const auto velocity = optionalNumber(p, "velocity", 0, 126, 0);
        const auto clipStart = clip->getStartBeat().inBeats();
        const auto shifted = [&](double at, double delta) {
            if (unit == "ticks") return at + delta * tick;
            const auto seconds = beatTime(*session.edit, clipStart + at) + te::TimeDuration::fromSeconds(delta * .001);
            return timeBeat(*session.edit, seconds) - clipStart;
        };
        for (auto& note : notes) if (note.selected) {
            const auto start = shifted(note.start, randomOffset(random, time));
            const auto randomizedLength = shifted(note.start + note.length, randomOffset(random, duration)) - note.start;
            note.start = std::clamp(start, 0.0, length - minimumLength);
            note.length = std::clamp(randomizedLength, minimumLength, length - note.start);
            note.velocity = std::clamp(roundToInt(note.velocity + randomOffset(random, velocity)), 1, 127);
        }
        std::array<std::vector<size_t>, 128> pitches;
        for (size_t i = 0; i < notes.size(); ++i) pitches[(size_t)notes[i].pitch].push_back(i);
        for (const auto& pitch : pitches) {
            const bool overlapping = std::adjacent_find(pitch.begin(), pitch.end(), [&](size_t a, size_t b) {
                return originals[a].start + originals[a].length > originals[b].start + 1e-9;
            }) != pitch.end();
            double previousEnd = 0;
            for (size_t i = 0; i < pitch.size(); ++i) {
                auto& n = notes[pitch[i]];
                const auto& original = originals[pitch[i]];
                if (n.selected && overlapping) { n.start = original.start; n.length = original.length; }
                else if (n.selected) {
                    const auto next = i + 1 < pitch.size() ? originals[pitch[i + 1]].start : length;
                    const auto lowLength = std::max(std::min(minimumLength, original.length), shifted(original.start + original.length, -duration) - original.start);
                    const auto highLength = shifted(original.start + original.length, duration) - original.start;
                    const auto lowStart = std::max({0.0, previousEnd, shifted(original.start, -time)});
                    const auto highStart = std::min({length - lowLength, next - lowLength, shifted(original.start, time)});
                    n.start = std::clamp(n.start, lowStart, std::max(lowStart, highStart));
                    n.length = std::clamp(n.length, lowLength, std::max(lowLength, std::min(highLength, next - n.start)));
                }
                previousEnd = n.start + n.length;
            }
        }
    } else if (method == "midi.legato") {
        const auto fixed = p.hasProperty("lengthBeats") ? numberField(p, "lengthBeats", minimumLength, 4096) : 0.0;
        for (size_t i = 0; i < notes.size(); ++i) if (notes[i].selected) {
            auto& n = notes[i];
            double end = length;
            for (size_t j = i + 1; j < notes.size(); ++j) if (notes[j].selected && notes[j].start > n.start + 1e-9) { end = notes[j].start; break; }
            n.length = std::min(length - n.start, fixed > 0 ? fixed : end - n.start);
        }
    } else if (method == "midi.velocity") {
        const auto mode = choice(p, "mode", "fixed", {"fixed", "ramp", "scale"});
        const auto value = optionalNumber(p, "value", 1, 127, 100), end = optionalNumber(p, "end", 1, 127, value);
        const auto factor = optionalNumber(p, "factor", 0, 4, 1), centre = optionalNumber(p, "centre", 1, 127, 64);
        double first = length, last = 0;
        for (const auto& n : notes) if (n.selected) { first = std::min(first, n.start); last = std::max(last, n.start); }
        for (auto& n : notes) if (n.selected) {
            double result = value;
            if (mode == "ramp") result += (end - value) * (last > first ? (n.start - first) / (last - first) : 0);
            if (mode == "scale") result = centre + (n.velocity - centre) * factor;
            n.velocity = std::clamp(roundToInt(result), 1, 127);
        }
    } else if (method == "midi.strum") {
        const auto spread = optionalNumber(p, "ticks", 0, 960, 12) * tick;
        const auto direction = choice(p, "direction", "up", {"up", "down"});
        std::map<double, std::vector<NoteEdit*>> chords;
        for (auto& n : notes) if (n.selected) chords[n.start].push_back(&n);
        for (auto& [_, chord] : chords) {
            std::stable_sort(chord.begin(), chord.end(), [&](auto* a, auto* b) { return direction == "up" ? a->pitch < b->pitch : a->pitch > b->pitch; });
            for (size_t i = 0; i < chord.size(); ++i) {
                auto& n = *chord[i];
                n.start = std::min(length - minimumLength, n.start + i * spread);
                n.length = std::min(n.length, length - n.start);
            }
        }
        constrainNeighbours(notes, length, originals);
    } else throw std::runtime_error("Unknown MIDI tool");
    int changed = 0;
    Array<var> noteIds;
    for (size_t i = 0; i < notes.size(); ++i) {
        auto& n = notes[i];
        if (!n.selected) continue;
        if (!n.note->state.hasProperty(noteIdProperty)) n.note->state.setProperty(noteIdProperty, Uuid().toString(), undo);
        noteIds.add(n.note->state[noteIdProperty]);
        const bool restoring = method == "midi.restore_timing";
        const bool timing = restoring || n.start != originals[i].start || n.length != originals[i].length;
        if (timing) n.note->setStartAndLength(te::BeatPosition::fromBeats(n.start + offset), te::BeatDuration::fromBeats(n.length), undo);
        if (n.pitch != n.note->getNoteNumber()) n.note->setNoteNumber(n.pitch, undo);
        if (n.velocity != n.note->getVelocity()) n.note->setVelocity(n.velocity, undo);
        changed += timing || n.pitch != originals[i].pitch || n.velocity != originals[i].velocity;
    }
    if (clip->state.hasProperty(patternProperty)) syncPatternClipEdits(*clip);
    if (method == "midi.quantize" && !p.hasProperty("noteIndices")) return true;
    return object({{"clipId", clip->itemID.toString()}, {"changed", changed}, {"noteIds", noteIds}});
}

var mergeMidiClips(Session& session, const var& p) {
    const auto* ids = p["clipIds"].getArray();
    require(ids && ids->size() >= 2 && ids->size() <= 128, "Choose 2..128 MIDI clips on one track");
    require(!session.edit->getTransport().isRecording(), "Stop recording before merging clips");
    std::vector<te::MidiClip*> clips;
    std::set<String> seen;
    te::AudioTrack* track = nullptr;
    double first = 1000000, last = 0;
    for (const auto& id : *ids) {
        require(id.isString() && seen.insert(id.toString()).second, "Use each clip ID once");
        auto* clip = dynamic_cast<te::MidiClip*>(session.clip(id.toString()));
        require(clip, "MIDI clips required for merge");
        require(!clip->state.getChildWithName("AFM_PLAYER").isValid(), "请先转为 MIDI，再合并演奏员片段");
        require(!clip->state.hasProperty(patternProperty) && !clip->state.hasProperty(patternInstanceProperty),
            "Detach the pattern instance before merging clips");
        if (!track) track = clip->getAudioTrack();
        require(track && track == clip->getAudioTrack(), "Merge clips on the same track");
        requireEditableClips(*track);
        clips.push_back(clip);
        first = std::min(first, clip->getStartBeat().inBeats());
        last = std::max(last, timeBeat(*session.edit, clip->getPosition().getEnd()));
    }
    std::stable_sort(clips.begin(), clips.end(), [](auto* a, auto* b) { return a->getStartBeat() < b->getStartBeat(); });
    auto data = te::MidiList::createMidiList();
    data.setProperty(te::IDs::channelNumber, clips.front()->getMidiChannel().getChannelNumber(), nullptr);
    std::map<String, ValueTree> fragments;
    std::set<std::pair<String, int64>> splitEvents;
    for (auto* clip : clips) {
        auto& sequence = clip->getSequenceLooped();
        const auto start = clip->getStartBeat().inBeats(), length = clipLength(*clip), offset = clip->getOffsetInBeats().inBeats();
        const auto shift = start - first - offset;
        const auto preserveStream = [&](ValueTree copy) {
            copy.setProperty("AFM_MERGE_STREAM", copy.getProperty("AFM_MERGE_STREAM", clip->state.getProperty("AFM_SPLIT_STREAM", clip->itemID.toString())), nullptr);
            auto gains = JSON::parse(copy["AFM_STREAM_GAINS"].toString());
            if (!gains.isArray()) gains = var(Array<var>{});
            if (clip->getVolumeDb() != 0) gains.getArray()->add(Decibels::decibelsToGain(clip->getVolumeDb()));
            if (!gains.getArray()->isEmpty()) copy.setProperty("AFM_STREAM_GAINS", JSON::toString(gains, true), nullptr);
            if ((bool)clip->state["AFM_EXACT_TIMING"]) copy.setProperty("AFM_STREAM_EXACT", true, nullptr);
            if (clip->getMPEMode()) copy.setProperty("AFM_STREAM_MPE", true, nullptr);
        };
        std::map<String, double> originalSourceStarts;
        for (auto* note : clip->getSequence().getNotes()) if (note->state.hasProperty(noteIdProperty))
            originalSourceStarts[note->state[noteIdProperty].toString()] = note->getStartBeat().inBeats();
        for (auto* n : sequence.getNotes()) {
            const auto at = std::max(offset, n->getStartBeat().inBeats());
            const auto end = std::min(offset + length, n->getEndBeat().inBeats());
            if (end <= at) continue;
            auto copy = te::MidiNote::createNote(*n, te::BeatPosition::fromBeats(at + shift), te::BeatDuration::fromBeats(end - at));
            copy.removeProperty("AFM_LOOP_IDX", nullptr);
            copy.removeProperty("AFM_SRC_NOTE_IDX", nullptr);
            copy.removeProperty("AFM_SRC_START", nullptr);
            const auto noteId = n->state[noteIdProperty].toString();
            const auto loopShift = originalSourceStarts.contains(noteId) ? n->getStartBeat().inBeats() - originalSourceStarts[noteId] : 0;
            shiftOriginalTiming(copy, shift + loopShift);
            if (clip->isMuted()) copy.setProperty(te::IDs::m, true, nullptr);
            copy.setProperty("AFM_CHANNEL", (int)copy.getProperty("AFM_CHANNEL", clip->getMidiChannel().getChannelNumber()), nullptr);
            preserveStream(copy);
            // Split copies share source identity. Join only adjoining fragments
            // from that source, leaving intentional repeated notes separate.
            const auto identity = copy["AFM_SPLIT_NOTE"].toString();
            auto previous = fragments[identity];
            if (identity.isNotEmpty() && previous.isValid() && (int)previous[te::IDs::p] == n->getNoteNumber()
                && std::abs((double)previous[te::IDs::b] + (double)previous[te::IDs::l] - (at + shift)) < 1e-8) {
                previous.setProperty(te::IDs::l, end + shift - (double)previous[te::IDs::b], nullptr);
            } else {
                copy.setProperty(noteIdProperty, Uuid().toString(), nullptr);
                data.appendChild(copy, nullptr);
                if (identity.isNotEmpty()) fragments[identity] = copy;
            }
        }
        if (!clip->isMuted()) {
            std::set<int> cumulative;
            for (auto* event : sequence.getControllerEvents()) {
                const auto beat = event->getBeatPosition().inBeats();
                if (beat >= offset + length) continue;
                if (beat < offset - .5 && !cumulative.insert(event->getType()).second) continue;
                const auto identity = event->state["AFM_SPLIT_EVENT"].toString();
                if (identity.isNotEmpty() && !splitEvents.emplace(identity, (int64)std::llround((beat + shift) * 1e9)).second) continue;
                auto copy = te::MidiControllerEvent::createControllerEvent(*event, te::BeatPosition::fromBeats(std::max(offset, beat) + shift));
                copy.setProperty("AFM_CHANNEL", (int)copy.getProperty("AFM_CHANNEL", clip->getMidiChannel().getChannelNumber()), nullptr);
                preserveStream(copy);
                data.appendChild(copy, nullptr);
            }
            for (auto* event : sequence.getSysexEvents()) {
                const auto beat = event->getBeatPosition().inBeats();
                if (beat >= offset && beat < offset + length) {
                    auto copy = te::MidiSysexEvent::createSysexEvent(*event, te::BeatPosition::fromBeats(beat + shift));
                    preserveStream(copy);
                    data.appendChild(copy, nullptr);
                }
            }
        }
    }
    require(data.getNumChildren() <= 200000, "Merged MIDI exceeds 200000 events");
    auto merged = track->insertMIDIClip(p.hasProperty("name") ? stringField(p, "name") : clips.front()->getName(),
        {beatTime(*session.edit, first), beatTime(*session.edit, last)}, nullptr);
    require(merged, "Cannot create merged clip");
    merged->state.setProperty("AFM_MERGED", true, &session.edit->getUndoManager());
    merged->setMidiChannel(clips.front()->getMidiChannel());
    te::MidiList source(data, nullptr);
    merged->getSequence().copyFrom(source, &session.edit->getUndoManager());
    if (auto scale = clips.front()->state.getChildWithName(clipScaleType); scale.isValid())
        merged->state.appendChild(scale.createCopy(), &session.edit->getUndoManager());
    const auto id = merged->itemID.toString();
    for (auto* clip : clips) clip->removeFromParent();
    return object({{"clipId", id}});
}

MidiMessageSequence midiToolsPlayback(const te::MidiList& list, te::MidiClip& clip, te::MidiList::TimeBase base, bool mpe) {
    bool merged = false;
    for (const auto& event : list.state) merged |= event.hasProperty("AFM_MERGE_STREAM");
    const auto exactTiming = [&](MidiMessageSequence result, bool exact) {
        if (exact && base == te::MidiList::TimeBase::seconds)
            for (auto* event : result) {
                if (event->message.isNoteOff()) event->message.addToTimeStamp(.0001);
                if (event->message.isNoteOnOrOff()) event->message.addToTimeStamp(1e-10);
            }
        return result;
    };
    if (!merged) return exactTiming(te::MidiList::createDefaultPlaybackMidiSequence(list, clip, base, mpe), (bool)clip.state["AFM_EXACT_TIMING"]);
    std::map<std::pair<String, int>, ValueTree> streams;
    for (const auto& event : list.state) {
        const auto channel = (int)event.getProperty("AFM_CHANNEL", list.getMidiChannel().getChannelNumber());
        auto& stream = streams[{event["AFM_MERGE_STREAM"].toString(), channel}];
        if (!stream.isValid()) {
            stream = te::MidiList::createMidiList();
            stream.setProperty(te::IDs::channelNumber, channel, nullptr);
        }
        stream.appendChild(event.createCopy(), nullptr);
    }
    MidiMessageSequence result;
    for (const auto& [_, stream] : streams) {
        te::MidiList source(stream, nullptr);
        auto events = te::MidiList::createDefaultPlaybackMidiSequence(source, clip, base, mpe || (bool)stream.getChild(0)["AFM_STREAM_MPE"]);
        const auto gains = JSON::parse(stream.getChild(0)["AFM_STREAM_GAINS"].toString());
        if (const auto* stages = gains.getArray()) for (const auto& gain : *stages)
            for (auto* event : events) event->message.multiplyVelocity((float)gain);
        events.updateMatchedPairs();
        events = exactTiming(std::move(events), (bool)clip.state["AFM_EXACT_TIMING"] || (bool)stream.getChild(0)["AFM_STREAM_EXACT"]);
        std::map<const MidiMessageSequence::MidiEventHolder*, MidiMessageSequence::MidiEventHolder*> copies;
        for (const auto* event : events) copies[event] = result.addEvent(event->message);
        for (const auto* event : events) if (event->noteOffObject) copies[event]->noteOffObject = copies.at(event->noteOffObject);
    }
    return result;
}
}
