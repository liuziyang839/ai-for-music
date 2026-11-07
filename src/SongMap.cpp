#include "Commands.h"

namespace afm {
using namespace juce;
namespace {
const Identifier markersType("AFM_MARKERS");
const Identifier markerType("AFM_MARKER");
constexpr double beatTolerance = 1.0e-8;
constexpr double minSignatureDistance = 1.0 / 960.0;
constexpr int maxMarkers = 512;
constexpr int maxSignatures = 512;

ValueTree markerState(const te::Edit& edit, const String& id) {
    const auto list = edit.state.getChildWithName(markersType);
    for (const auto& marker : list)
        if (marker.hasType(markerType) && marker["id"].toString() == id) return marker;
    throw std::runtime_error("Marker not found");
}

var describeMarker(const ValueTree& state) {
    const auto end = state.hasProperty("endBeat") ? var((double)state["endBeat"]) : var();
    return object({{"id", state["id"]}, {"name", state["name"]}, {"color", state["color"]},
        {"startBeat", (double)state["startBeat"]}, {"endBeat", end}});
}

String markerName(const var& params) {
    auto name = stringField(params, "name").trim();
    require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"),
        "Marker name must be 1 to 100 characters on one line");
    return name;
}

double signatureLength(const te::TimeSigSetting& setting) {
    return 4.0 * setting.numerator.get() / setting.denominator.get();
}

struct Bar {
    double start, end;
};

Bar barAt(const te::TempoSequence& sequence, double beat) {
    const auto point = te::BeatPosition::fromBeats(beat);
    const auto& setting = sequence.getTimeSigAt(point);
    const auto start = setting.getStartBeat().inBeats();
    const auto length = signatureLength(setting);
    const auto bar = start + std::floor((beat - start + beatTolerance) / length) * length;
    const auto* next = sequence.getTimeSig(sequence.indexOfTimeSig(&setting) + 1);
    return {bar, next ? jmin(bar + length, next->getStartBeat().inBeats()) : bar + length};
}

int signatureIndex(const te::TempoSequence& sequence, double beat) {
    for (int i = 0; i < sequence.getNumTimeSigs(); ++i)
        if (std::abs(sequence.getTimeSig(i)->getStartBeat().inBeats() - beat) < beatTolerance) return i;
    return -1;
}

void editSignature(te::Edit& edit, const String& method, const var& p) {
    auto& sequence = edit.tempoSequence;
    const auto beat = p.hasProperty("beat") ? numberField(p, "beat", 0, 1000000) : 0.0;
    if (method == "timesig.remove") {
        const auto index = signatureIndex(sequence, beat);
        require(index > 0, "Choose a time signature change after the beginning of the song");
        sequence.removeTimeSig(index);
    } else {
        require(method == "timesig.set", "Unknown time signature command");
        const int numerator = integerField(p, "numerator", 1, 32);
        const int denominator = integerField(p, "denominator", 1, 16);
        require(denominator == 1 || denominator == 2 || denominator == 4 || denominator == 8 || denominator == 16,
            "denominator must be 1, 2, 4, 8 or 16");
        require(beatTime(edit, beat) < te::Edit::getMaximumEditEnd(), "Time signature exceeds the project time limit");
        const auto destination = signatureIndex(sequence, beat);
        const auto source = p.hasProperty("fromBeat") ? signatureIndex(sequence, numberField(p, "fromBeat", 0, 1000000)) : destination;
        require(!p.hasProperty("fromBeat") || source >= 0, "Time signature not found");
        const bool move = source >= 0 && destination != source;
        require(!move || (source > 0 && destination < 0), "Choose an unused position and keep the first time signature at beat 0");
        if (source >= 0 && !move) {
            auto* current = sequence.getTimeSig(source);
            current->numerator = numerator;
            current->denominator = denominator;
        } else {
            require(move || sequence.getNumTimeSigs() < maxSignatures, "The time signature map is full");
            for (int i = 0; i < sequence.getNumTimeSigs(); ++i) if (i != source) {
                const auto other = sequence.getTimeSig(i)->getStartBeat().inBeats();
                require(jmax(other, beat) >= jmin(other, beat) + minSignatureDistance,
                    "Time signature changes must be at least one MIDI tick apart");
            }
            auto state = sequence.getState();
            auto change = move ? sequence.getTimeSig(source)->state.createCopy() : ValueTree(te::IDs::TIMESIG);
            if (move) sequence.removeTimeSig(source);
            change.setProperty(te::IDs::startBeat, beat, nullptr);
            change.setProperty(te::IDs::numerator, numerator, nullptr);
            change.setProperty(te::IDs::denominator, denominator, nullptr);
            const auto& previous = sequence.getTimeSigAt(te::BeatPosition::fromBeats(beat));
            state.addChild(change, state.indexOf(previous.state) + 1, &edit.getUndoManager());
        }
    }
    sequence.updateTempoData();
}
}

Array<var> songMarkers(const te::Edit& edit) {
    auto list = edit.state.getChildWithName(markersType);
    std::vector<ValueTree> sorted;
    for (const auto& marker : list) if (marker.hasType(markerType)) sorted.push_back(marker);
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return (double)a["startBeat"] < (double)b["startBeat"];
    });
    Array<var> markers;
    for (const auto& marker : sorted) markers.add(describeMarker(marker));
    return markers;
}

var songMarker(const te::Edit& edit, const String& id) {
    return describeMarker(markerState(edit, id));
}

var exportMarkerRange(const te::Edit& edit, const var& params) {
    if (!params.hasProperty("markerId")) return {};
    require(!params.hasProperty("startBeat") && !params.hasProperty("endBeat") && !params.hasProperty("seconds"),
        "Choose a range marker or explicit export bounds");
    auto marker = songMarker(edit, stringField(params, "markerId"));
    require(!marker["endBeat"].isVoid(), "Choose a range marker with a start and end");
    return marker;
}

Array<var> timeSignatureMap(const te::Edit& edit) {
    Array<var> result;
    int firstBar = 1;
    const te::TimeSigSetting* previous = nullptr;
    for (const auto* signature : edit.tempoSequence.getTimeSigs()) {
        const auto beat = signature->getStartBeat().inBeats();
        if (previous) firstBar += jmax(1, (int)std::ceil((beat - previous->getStartBeat().inBeats())
            / signatureLength(*previous) - beatTolerance));
        result.add(object({{"beat", beat}, {"bar", firstBar}, {"numerator", signature->numerator.get()},
            {"denominator", signature->denominator.get()}}));
        previous = signature;
    }
    return result;
}

double offsetBars(const te::Edit& edit, double beat, int bars) {
    if (bars == 0) return beat;
    const auto& sequence = edit.tempoSequence;
    auto bar = barAt(sequence, beat);
    const auto offset = jmax(0.0, beat - bar.start);
    for (int i = 0; i < std::abs(bars); ++i) {
        if (bars < 0 && bar.start <= 0) return 0;
        bar = barAt(sequence, bars > 0 ? bar.end : bar.start - beatTolerance * 100);
    }
    return jmin(bar.start + offset, bar.end);
}

var Session::executeSongMap(const String& method, const var& p) {
    auto& transport = edit->getTransport();
    require(!transport.isRecording(), "Stop recording before changing the song map or jumping to a marker");
    if (method.startsWith("timesig.")) {
        editSignature(*edit, method, p);
        return true;
    }
    auto& undo = edit->getUndoManager();
    if (method == "marker.set") {
        const auto updating = p.hasProperty("markerId");
        auto state = updating ? markerState(*edit, stringField(p, "markerId")) : ValueTree(markerType);
        const auto start = p.hasProperty("startBeat") || !updating ? numberField(p, "startBeat", 0, 1000000) : (double)state["startBeat"];
        auto end = state["endBeat"];
        if (p.hasProperty("endBeat")) end = p["endBeat"].isVoid() ? var() : var(numberField(p, "endBeat", 0, 1000000));
        require(end.isVoid() || (double)end > start + beatTolerance, "Marker end must be after its start");
        require(beatTime(*edit, end.isVoid() ? start : (double)end) < te::Edit::getMaximumEditEnd(), "Marker exceeds the project time limit");
        const auto name = p.hasProperty("name") || !updating ? markerName(p) : state["name"].toString();
        const auto color = p.hasProperty("color") ? "#" + colourField(p).toDisplayString(false).toLowerCase()
            : state.getProperty("color", "#5a7fe0").toString();
        const auto changeUndo = updating ? &undo : nullptr;
        state.setProperty("name", name, changeUndo);
        state.setProperty("color", color, changeUndo);
        state.setProperty("startBeat", start, changeUndo);
        if (end.isVoid()) state.removeProperty("endBeat", changeUndo);
        else state.setProperty("endBeat", end, changeUndo);
        if (!updating) {
            auto list = edit->state.getOrCreateChildWithName(markersType, &undo);
            require(list.getNumChildren() < maxMarkers, "The marker list is full");
            state.setProperty("id", Uuid().toString(), nullptr);
            list.addChild(state, -1, &undo);
        }
        return describeMarker(state);
    }
    if (method == "marker.remove") {
        auto state = markerState(*edit, stringField(p, "markerId"));
        state.getParent().removeChild(state, &undo);
        return true;
    }
    if (method == "marker.loop") {
        auto marker = songMarker(*edit, stringField(p, "markerId"));
        require(!marker["endBeat"].isVoid(), "Choose a range marker with a start and end");
        execute("transport.loop", object({{"enabled", true}, {"startBeat", marker["startBeat"]}, {"endBeat", marker["endBeat"]}}));
        execute("transport.seek", object({{"beat", marker["startBeat"]}}));
        return marker;
    }
    require(method == "marker.jump", "Unknown marker command");
    var marker;
    if (p.hasProperty("markerId")) {
        require(!p.hasProperty("direction"), "Choose a marker or a direction");
        marker = songMarker(*edit, stringField(p, "markerId"));
    } else {
        const auto direction = stringField(p, "direction");
        require(direction == "next" || direction == "previous", "Direction must be next or previous");
        const auto beat = timeBeat(*edit, transport.getPosition());
        for (const auto& candidate : songMarkers(*edit)) {
            if (direction == "next" && (double)candidate["startBeat"] > beat + beatTolerance) { marker = candidate; break; }
            if (direction == "previous" && (double)candidate["startBeat"] < beat - beatTolerance) marker = candidate;
        }
        require(marker.isObject(), direction == "next" ? "No later marker" : "No earlier marker");
    }
    const auto edge = p.hasProperty("edge") ? stringField(p, "edge") : String("start");
    require(edge == "start" || (edge == "end" && !marker["endBeat"].isVoid()), "Choose an available marker edge");
    execute("transport.seek", object({{"beat", marker[edge == "start" ? "startBeat" : "endBeat"]}}));
    return marker;
}
}
