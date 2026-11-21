#include "MidiExpressionEdits.h"
#include "DrumPattern.h"
#include "Harmony.h"
#include "MultiPattern.h"

namespace afm {
using namespace juce;

namespace {
using Controller = te::MidiControllerEvent;

String laneName(int type) {
    if (type >= 0 && type < 128) return "cc" + String(type);
    if (type == Controller::pitchWheelType) return "pitchbend";
    if (type == Controller::channelPressureType) return "chanpressure";
    if (type == Controller::programChangeType) return "program";
    return {};
}

int laneType(const String& name) {
    if (name == "pitchbend") return Controller::pitchWheelType;
    if (name == "chanpressure") return Controller::channelPressureType;
    if (name == "program") return Controller::programChangeType;
    if (name.startsWith("cc")) {
        const auto number = name.substring(2).getIntValue();
        if (number >= 0 && number < 128 && name == laneName(number)) return number;
    }
    throw std::runtime_error("Invalid MIDI controller lane");
}

double controllerValue(int type, int value) {
    if (type == Controller::pitchWheelType)
        return (value - 8192) / (value < 8192 ? 8192.0 : 8191.0);
    return value >> 7;
}

struct Point { double beat, value; };
Array<var> windowPoints(const std::vector<Point>& source, double from, double to) {
    const auto first = std::lower_bound(source.begin(), source.end(), from - 1e-9,
        [](const Point& point, double beat) { return point.beat < beat; });
    Array<var> points;
    const auto add = [&](double beat, double value) { points.add(object({{"beat", beat}, {"value", value}})); };
    if (first != source.begin() && (first == source.end() || first->beat > from + 1e-9))
        add(0, std::prev(first)->value);
    for (auto it = first; it != source.end() && it->beat <= to + 1e-9; ++it)
        add(std::clamp(it->beat - from, 0.0, to - from), it->value);
    return points;
}

std::vector<Point> inputPoints(const var& p, double length, double low, double high, bool integer) {
    const auto* input = p["points"].getArray();
    require(input && input->size() <= 200000, "points must be an array of at most 200000 points");
    std::vector<Point> points;
    points.reserve((size_t)input->size());
    for (const auto& point : *input) {
        require(point.isObject() && !point["beat"].isBool() && !point["value"].isBool(), "Invalid MIDI point");
        const auto value = integer ? (double)integerField(point, "value", (int)low, (int)high)
                                   : numberField(point, "value", low, high);
        points.push_back({numberField(point, "beat", 0, length), value});
    }
    std::stable_sort(points.begin(), points.end(), [](auto a, auto b) { return a.beat < b.beat; });
    return points;
}

struct Dimension { const char* name; Identifier type, initial; double maximum; };
const std::array dimensions{
    Dimension{"pitchbend", te::IDs::PITCHBEND, te::IDs::bend, 1},
    Dimension{"pressure", te::IDs::PRESSURE, te::IDs::pres, 127},
    Dimension{"timbre", te::IDs::TIMBRE, te::IDs::timb, 127}
};

int bendRange(te::MidiClip& clip) {
    if (auto* track = clip.getAudioTrack())
        return (int)track->state.getProperty("AFM_MPE_RANGE", 48);
    return 48;
}
}

var midiControllerSnapshot(te::MidiClip& clip) {
    auto result = object({});
    if (clip.getSequence().getControllerEvents().isEmpty()) return result;
    std::map<int, std::vector<Point>> lanes;
    for (const auto* event : clip.getSequenceLooped().getControllerEvents())
        if (laneName(event->getType()).isNotEmpty())
            lanes[event->getType()].push_back({event->getBeatPosition().inBeats(),
                controllerValue(event->getType(), event->getControllerValue())});
    const auto offset = clip.getOffsetInBeats().inBeats();
    for (const auto& [type, points] : lanes) {
        auto visible = windowPoints(points, offset, offset + clipLength(clip));
        if (!visible.isEmpty()) result.getDynamicObject()->setProperty(laneName(type), visible);
    }
    return result;
}

var noteExpressionSnapshot(const te::MidiNote& note, double from, double to) {
    if (!note.state.getNumChildren() && !note.state.hasProperty(te::IDs::bend)
        && !note.state.hasProperty(te::IDs::pres) && !note.state.hasProperty(te::IDs::timb)) return {};
    auto result = object({});
    for (const auto& dimension : dimensions) {
        const auto factor = dimension.maximum;
        std::vector<Point> points;
        if (note.state.hasProperty(dimension.initial))
            points.push_back({0, (double)note.state[dimension.initial] * factor});
        for (const auto& child : note.state)
            if (child.hasType(dimension.type))
                points.push_back({(double)child[te::IDs::b], (double)child[te::IDs::v] * factor});
        std::stable_sort(points.begin(), points.end(), [](auto a, auto b) { return a.beat < b.beat; });
        auto visible = windowPoints(points, from, to);
        if (!visible.isEmpty()) result.getDynamicObject()->setProperty(dimension.name, visible);
    }
    return result;
}

var trackMpeSnapshot(const te::AudioTrack& track) {
    return object({{"enabled", (bool)track.state["AFM_MPE_ENABLED"]}, {"zone", "lower"},
        {"pitchBendRange", (int)track.state.getProperty("AFM_MPE_RANGE", 48)}});
}

var executeMidiExpression(Session& session, const String& method, const var& p) {
    require(!session.edit->getTransport().isRecording(), "Stop recording before editing MIDI expression");
    auto* undo = &session.edit->getUndoManager();
    if (method == "track.mpe") {
        auto* track = session.track(stringField(p, "trackId"));
        requireEditableClips(*track);
        const auto enabled = boolField(p, "enabled");
        require(!p.hasProperty("zone") || stringField(p, "zone") == "lower", "Only the lower MPE zone is supported");
        const auto range = p.hasProperty("pitchBendRange") ? integerField(p, "pitchBendRange", 1, 96)
            : (int)track->state.getProperty("AFM_MPE_RANGE", 48);
        track->state.setProperty("AFM_MPE_ENABLED", enabled, undo);
        track->state.setProperty("AFM_MPE_RANGE", range, undo);
        return trackMpeSnapshot(*track);
    }

    const auto id = stringField(p, "clipId");
    auto* item = session.sceneClip(id);
    if (!item) item = session.clip(id);
    auto* clip = dynamic_cast<te::MidiClip*>(item);
    require(clip != nullptr, "MIDI clip required");
    if (auto* track = clip->getAudioTrack()) requireEditableClips(*track);
    require(!clip->state.getChildWithName("AFM_PLAYER").isValid()
        && !clip->state.getChildWithName(harmonyPartType).isValid()
        && !clip->state.hasProperty(drumPatternProperty)
        && !clip->state.hasProperty(patternProperty)
        && !clip->state.hasProperty(patternInstanceProperty), "Detach the linked clip before editing MIDI expression");

    const auto length = clipLength(*clip);
    const auto offset = clip->getOffsetInBeats().inBeats();
    auto& sequence = clip->getSequence();
    if (method == "midi.note_expression_set") {
        const auto name = stringField(p, "kind");
        const auto dimension = std::find_if(dimensions.begin(), dimensions.end(), [&](const auto& d) { return name == d.name; });
        require(dimension != dimensions.end(), "Invalid MIDI note expression kind");
        auto index = integerField(p, "noteIndex", 0, 200000);
        for (const auto* note : sequence.getNotes()) {
            const auto onset = note->getStartBeat().inBeats() - offset;
            const auto from = std::max(0.0, onset);
            const auto to = std::min(length, onset + note->getLengthBeats().inBeats());
            if (to <= from + 1e-9 || index-- != 0) continue;
            const bool bend = name == "pitchbend";
            const auto limit = bend ? (double)bendRange(*clip) : 127.0;
            const auto points = inputPoints(p, to - from, bend ? -limit : 0.0, limit, !bend);
            auto state = note->state;
            state.removeProperty(dimension->initial, undo);
            for (int i = state.getNumChildren(); --i >= 0;)
                if (state.getChild(i).hasType(dimension->type)) state.removeChild(i, undo);
            for (auto point : points) {
                const auto relativeBeat = point.beat + from - onset;
                const auto value = point.value / dimension->maximum;
                if (relativeBeat == 0 && !state.hasProperty(dimension->initial)) {
                    // MPE instruments may latch timbre before handling Note On.
                    state.setProperty(dimension->initial, value, undo);
                    continue;
                }
                ValueTree child(dimension->type);
                child.setProperty(te::IDs::b, relativeBeat, nullptr);
                child.setProperty(te::IDs::v, value, nullptr);
                state.appendChild(child, undo);
            }
            return true;
        }
        throw std::runtime_error("MIDI note index is outside the clip");
    }

    const auto type = laneType(stringField(p, "lane"));
    const bool bend = type == Controller::pitchWheelType;
    const auto points = method == "midi.cc_clear" ? std::vector<Point>{}
        : inputPoints(p, length, bend ? -1.0 : 0.0, bend ? 1.0 : 127.0, !bend);
    if (clip->isLooping() && !points.empty()) {
        // An edit in clip beats addresses individual repetitions. Materialise
        // the already-expanded sequence before replacing the controller lane.
        te::MidiList expanded(clip->getSequenceLooped().state.createCopy(), nullptr);
        clip->setLoopRange({});
        sequence.copyFrom(expanded, undo);
    }
    const auto events = sequence.getControllerEvents();
    for (auto* event : events)
        if (event->getType() == type) sequence.removeControllerEvent(*event, undo);
    for (auto point : points) {
        const auto raw = bend ? roundToInt(8192.0 + point.value * (point.value < 0 ? 8192.0 : 8191.0))
                              : (int)point.value << 7;
        sequence.addControllerEvent(te::BeatPosition::fromBeats(offset + point.beat), type, raw, undo);
    }
    return true;
}
}
