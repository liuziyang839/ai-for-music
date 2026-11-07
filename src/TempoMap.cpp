#include "Commands.h"

namespace afm {
using namespace juce;
namespace {
constexpr double maxBeat = 1000000;
constexpr double beatTolerance = 1.0e-8;
constexpr double minPointSpacing = 1.0 / 960.0;
constexpr int maxTempoPoints = 512;

struct TempoPoint {
    double beat, bpm;
    float curve;
    bool operator==(const TempoPoint&) const = default;
};

std::vector<TempoPoint> tempoPoints(const te::TempoSequence& sequence) {
    std::vector<TempoPoint> points;
    for (const auto* tempo : sequence.getTempos())
        points.push_back({tempo->getStartBeat().inBeats(), tempo->getBpm(), tempo->getCurve()});
    return points;
}

auto findPoint(std::vector<TempoPoint>& points, double beat) {
    return std::find_if(points.begin(), points.end(), [beat](const auto& point) {
        return std::abs(point.beat - beat) < beatTolerance;
    });
}

float transition(const var& p, float fallback = 1.0f) {
    if (!p.hasProperty("transition")) return fallback;
    const auto name = stringField(p, "transition");
    require(name == "step" || name == "linear", "Tempo transition must be step or linear");
    return name == "linear" ? 0.0f : 1.0f;
}

double bpmField(const var& p) {
    return numberField(p, "bpm", te::TempoSetting::minBPM, te::TempoSetting::maxBPM);
}

std::vector<TempoPoint> editedPoints(const String& method, const var& p, std::vector<TempoPoint> points) {
    if (method == "tempo.replace") {
        const auto* list = p["points"].getArray();
        require(list && !list->isEmpty() && list->size() <= maxTempoPoints, "Use 1 to 512 tempo points");
        points.clear();
        for (const auto& point : *list)
            points.push_back({numberField(point, "beat", 0, maxBeat), bpmField(point), transition(point)});
    } else {
        const auto beat = p.hasProperty("beat") ? numberField(p, "beat", 0, maxBeat) : 0.0;
        const auto destination = findPoint(points, beat);
        if (method == "tempo.remove") {
            require(destination != points.end() && destination != points.begin(), "Choose a tempo point after beat 0");
            points.erase(destination);
        } else {
            require(method == "tempo.set", "Unknown tempo command");
            const bool moving = p.hasProperty("fromBeat");
            const auto source = moving ? findPoint(points, numberField(p, "fromBeat", 0, maxBeat)) : destination;
            require(!moving || source != points.end(), "Tempo point not found");
            require(destination == points.end() || destination == source, "A tempo point already exists at that position");
            const auto at = destination == points.end() ? beat : destination->beat;
            const auto curve = transition(p, source == points.end() ? 1.0f : source->curve);
            if (source == points.end()) {
                require(points.size() < maxTempoPoints, "The tempo map is full");
                points.push_back({at, bpmField(p), curve});
            } else {
                require(source != points.begin() || at == 0.0, "Keep the opening tempo at beat 0");
                *source = {at, bpmField(p), curve};
            }
        }
    }
    std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    require(points.front().beat == 0.0, "The tempo map needs an opening point at beat 0");
    for (size_t i = 1; i < points.size(); ++i)
        require(points[i].beat >= points[i - 1].beat + minPointSpacing - beatTolerance,
            "Tempo points must be at least one MIDI tick apart");
    return points;
}

var convertPositions(const te::Edit& edit, const var& p) {
    const bool beats = p.hasProperty("beats");
    require(beats != p.hasProperty("seconds"), "Choose beats or seconds");
    const auto* values = p[beats ? "beats" : "seconds"].getArray();
    require(values && !values->isEmpty() && values->size() <= 64, "Use 1 to 64 timeline positions");
    const auto limit = te::Edit::getMaximumEditEnd();
    auto cursor = te::createPosition(edit.tempoSequence);
    Array<var> result;
    for (const auto& entry : *values) {
        require(entry.isDouble() || entry.isInt() || entry.isInt64(), "Timeline positions must be numbers");
        const auto value = (double)entry;
        require(std::isfinite(value) && value >= 0 && value <= (beats ? maxBeat : limit.inSeconds()),
            "Timeline position is out of range");
        if (beats) cursor.set(te::BeatPosition::fromBeats(value));
        else cursor.set(te::TimePosition::fromSeconds(value));
        const auto time = cursor.getTime();
        require(time <= limit, "Timeline position exceeds the project time limit");
        result.add(object({{"beat", beats ? value : cursor.getBeats().inBeats()}, {"seconds", time.inSeconds()},
            {"bpm", cursor.getTempo()}}));
    }
    return result;
}
}

Array<var> tempoMap(const te::Edit& edit) {
    Array<var> result;
    for (const auto& point : tempoPoints(edit.tempoSequence))
        result.add(object({{"beat", point.beat}, {"bpm", point.bpm}, {"seconds", beatTime(edit, point.beat).inSeconds()},
            {"transition", point.curve == 0.0f ? "linear" : point.curve == 1.0f ? "step" : "custom"}}));
    return result;
}

var Session::executeTempo(const String& method, const var& p) {
    if (method == "tempo.convert") return convertPositions(*edit, p);
    auto& transport = edit->getTransport();
    require(!transport.isRecording(), "Stop recording before changing the tempo");
    auto& sequence = edit->tempoSequence;
    const auto previous = tempoPoints(sequence);
    const auto points = editedPoints(method, p, previous);
    if (points == previous) return true;

    for (auto* track : te::getAudioTracks(*edit))
        require(!isFrozenTrack(*track), "Unfreeze tracks before changing the tempo");
    std::vector<te::tempo::TempoChange> tempos;
    std::vector<te::tempo::TimeSigChange> meters;
    for (const auto& point : points)
        tempos.push_back({te::BeatPosition::fromBeats(point.beat), point.bpm, point.curve});
    for (auto* meter : sequence.getTimeSigs())
        meters.push_back({meter->getStartBeat(), meter->numerator.get(), meter->denominator.get(), meter->triplets.get()});
    const te::tempo::Sequence prospective(std::move(tempos), std::move(meters), te::tempo::LengthOfOneBeat::isAlwaysACrotchet);
    const auto before = transport.getPosition();
    const auto startBefore = transport.startPosition.get();
    const auto playheadBeat = sequence.toBeats(before);
    const auto farthestBeat = std::max({te::BeatPosition::fromBeats(points.back().beat),
        sequence.toBeats(toPosition(edit->getLength())), sequence.toBeats(transport.getLoopRange().getEnd()), playheadBeat});
    require(prospective.toTime(farthestBeat) < te::Edit::getMaximumEditEnd(), "Tempo map exceeds the project time limit");

    stopTakePreview();
    te::EditTimecodeRemapperSnapshot remap;
    remap.savePreChangeState(*edit);
    auto& undo = edit->getUndoManager();
    // Keep the first point in place and publish the new timing in a single pass.
    sequence.getTempo(0)->set({}, points.front().bpm, points.front().curve, false);
    for (int i = sequence.getNumTempos(); --i > 0;) sequence.removeTempo(i, false);
    for (size_t i = 1; i < points.size(); ++i) {
        const auto& point = points[i];
        sequence.insertTempo(te::BeatPosition::fromBeats(point.beat), point.bpm, point.curve);
    }
    remap.remapEdit(*edit);
    const auto after = sequence.toTime(playheadBeat);
    const auto startAfter = transport.startPosition.get();
    if (before != after || startBefore != startAfter)
        undo.perform(new CallbackAction([&transport, after, startAfter] {
            transport.startPosition = startAfter;
            transport.setPosition(after);
        }, [&transport, before, startBefore] {
            transport.startPosition = startBefore;
            transport.setPosition(before);
        }));
    return true;
}
}
