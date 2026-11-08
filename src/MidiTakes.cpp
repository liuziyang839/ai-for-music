#include "Commands.h"

namespace afm {
using namespace juce;
namespace {
const Identifier sectionType("AFM_MIDI_SECTION");
const Identifier lapProperty("AFM_RECORD_LAP"), captureProperty("AFM_CAPTURE_BEATS");
constexpr double epsilon = 1e-7;

struct Section {
    double start, end;
    int take;
};

std::vector<Section> sections(const ValueTree& comp) {
    std::vector<Section> result;
    for (const auto& s : comp)
        if (s.hasType(sectionType)) result.push_back({(double)s["start"], (double)s["end"], (int)s["take"]});
    return result;
}

void setSections(ValueTree comp, const std::vector<Section>& items, UndoManager* undo) {
    comp.removeAllChildren(undo);
    for (const auto& s : items)
        comp.appendChild(te::createValueTree(sectionType, "start", s.start, "end", s.end, "take", s.take), undo);
}

std::vector<Section> replaceSection(const ValueTree& comp, Section selected) {
    std::vector<Section> result;
    for (const auto& old : sections(comp)) {
        if (old.start < selected.start - epsilon)
            result.push_back({old.start, std::min(old.end, selected.start), old.take});
        if (old.end > selected.end + epsilon)
            result.push_back({std::max(old.start, selected.end), old.end, old.take});
    }
    result.push_back(selected);
    std::sort(result.begin(), result.end(), [](const Section& a, const Section& b) { return a.start < b.start; });
    std::vector<Section> joined;
    for (const auto& item : result) {
        if (!joined.empty() && joined.back().take == item.take && std::abs(joined.back().end - item.start) < epsilon)
            joined.back().end = item.end;
        else joined.push_back(item);
    }
    return joined;
}

void copyEvents(te::MidiList& destination, const te::MidiList& source, double start, double end) {
    const te::BeatRange range(te::BeatPosition::fromBeats(start), te::BeatPosition::fromBeats(end));
    for (auto* note : source.getNotes()) {
        const auto part = note->getRangeBeats().getIntersectionWith(range);
        if (part.getLength().inBeats() > epsilon)
            destination.addNote(te::MidiNote(te::MidiNote::createNote(*note, part.getStart(), part.getLength())), nullptr);
    }
    for (auto* cc : source.getControllerEvents())
        if (range.contains(cc->getBeatPosition()))
            destination.addControllerEvent(cc->getBeatPosition(), cc->getType(), cc->getControllerValue(), cc->getMetadata(), nullptr);
    for (auto* event : source.getSysexEvents())
        if (range.contains(event->getBeatPosition()))
            destination.addSysExEvent(event->getMessage(), event->getBeatPosition(), nullptr);
}

// A sustained pedal or bend from the preceding lane must not carry through a cut.
void chaseControls(te::MidiList& destination, const te::MidiList& source, const te::MidiList& previous, double beat) {
    const auto at = te::BeatPosition::fromBeats(beat);
    for (const int type : {64, 66, int(te::MidiControllerEvent::pitchWheelType)}) {
        const auto defaultValue = te::MidiControllerEvent::getControllerDefautValue(type);
        auto value = [type, at, defaultValue](const te::MidiList& list) {
            int result = defaultValue;
            for (auto* cc : list.getControllerEvents()) {
                if (cc->getBeatPosition() >= at) break;
                if (cc->getType() == type) result = cc->getControllerValue();
            }
            return result;
        };
        const auto chased = value(source);
        const bool atBoundary = std::any_of(source.getControllerEvents().begin(), source.getControllerEvents().end(),
            [at, type](auto* cc) { return cc->getType() == type && cc->getBeatPosition() == at; });
        if (!atBoundary && chased != value(previous)) destination.addControllerEvent(at, type, chased, nullptr);
    }
}

double takeEnd(const te::MidiList& take) { return (double)take.state[captureProperty]; }

String takeName(const te::MidiList& take) {
    return take.state.getProperty("AFM_TAKE_NAME",
        String::fromUTF8("第 ") + take.state[lapProperty].toString() + String::fromUTF8(" 圈")).toString();
}
}

String Session::midiCycleMode() const {
    return edit->state["AFM_MIDI_CYCLE"].toString() == "takes" ? "takes" : "overdub";
}

void adoptMidiTakes(te::MidiClip& clip) {
    auto& selected = clip.getSequence();
    if (!selected.state.hasProperty(lapProperty)) return;
    const auto active = clip.getCurrentTake();
    const auto coverage = takeEnd(selected);
    const int count = clip.getNumTakes(true);
    auto sequence = selected.state.createCopy();
    sequence.removeProperty(lapProperty, nullptr);
    sequence.removeProperty(captureProperty, nullptr);
    auto* undo = &clip.edit.getUndoManager();
    auto takes = clip.state.getChildWithName(te::IDs::TAKES);
    if (!takes.isValid()) {
        auto original = selected.state;
        takes = clip.state.getOrCreateChildWithName(te::IDs::TAKES, undo);
        clip.state.removeChild(original, undo);
        takes.appendChild(original, undo);
    }
    takes.appendChild(sequence, undo);
    clip.setCurrentTake(count);
    auto comp = clip.state.getOrCreateChildWithName(midiTakeCompType, undo);
    comp.setProperty("takes", count, undo);
    comp.setProperty("cycleBeats", clipLength(clip), undo);
    setSections(comp, {{0, coverage, active}}, undo);
}

var midiTakeStackSnapshot(te::MidiClip& clip, bool includeNotes) {
    const auto comp = clip.state.getChildWithName(midiTakeCompType);
    if (!comp.isValid()) return {};
    const int count = (int)comp["takes"];
    if (count < 1 || count >= clip.getNumTakes(true)) return {};
    const double origin = timeBeat(clip.edit, clip.getPosition().getStart());
    const double length = clipLength(clip);
    const double offset = clip.getOffsetInBeats().inBeats();
    const auto toTimeline = [origin, length, offset](double source) { return origin + jlimit(0.0, length, source - offset); };
    const auto first = toTimeline(0);
    Array<var> takes, ranges;
    for (int i = 0; i < count; ++i) {
        const auto* take = clip.getTakeSequence(i);
        auto row = object({{"takeId", i + 1}, {"lap", (int)take->state[lapProperty]}, {"name", takeName(*take)},
            {"startBeat", first}, {"endBeat", toTimeline(takeEnd(*take))},
            {"complete", takeEnd(*take) >= (double)comp["cycleBeats"] - epsilon}});
        if (includeNotes) row.getDynamicObject()->setProperty("notes", visibleNotes(clip, take));
        takes.add(row);
    }
    for (const auto& s : sections(comp))
        if (const auto a = toTimeline(s.start), b = toTimeline(s.end); b > a + epsilon)
            ranges.add(object({{"takeId", s.take + 1}, {"startBeat", a}, {"endBeat", b}}));
    return object({{"clipId", clip.itemID.toString()}, {"takes", takes}, {"sections", ranges}, {"editable", !clip.isLooping()}});
}

void Session::stopMidiTakePreview() {
    const auto preview = std::exchange(midiTakePreview, std::nullopt);
    if (!preview) return;
    auto& transport = edit->getTransport();
    transport.midiTakeAudition.reset();
    if (transport.isPlaying()) transport.stop(false, false);
    transport.setPosition(preview->restorePosition);
    if (auto* context = transport.getCurrentPlaybackContext()) context->reallocate();
}

var Session::executeMidiTakes(const String& method, const var& p) {
    if (method == "midi_takes.audition_stop") { stopMidiTakePreview(); return true; }
    auto* clip = midiClip(stringField(p, "clipId"));
    const auto stack = midiTakeStackSnapshot(*clip, method == "midi_takes.get");
    require(stack.isObject(), "This MIDI clip has no recorded takes");
    if (method == "midi_takes.get") return stack;

    auto& transport = edit->getTransport();
    require(!transport.isRecording(), "Stop recording before editing takes");
    auto comp = clip->state.getChildWithName(midiTakeCompType);
    auto* undo = &edit->getUndoManager();
    const int count = (int)comp["takes"];
    const int index = integerField(p, "takeId", 1, count) - 1;
    auto* source = clip->getTakeSequence(index);
    const auto& row = stack["takes"].getArray()->getReference(index);
    const double first = row["startBeat"], last = row["endBeat"];
    if (method == "midi_takes.rename") {
        const auto name = stringField(p, "name").trim();
        require(name.isNotEmpty() && name.length() <= 100 && !name.containsAnyOf("\r\n\t"), "Choose a one-line take name");
        source->state.setProperty("AFM_TAKE_NAME", name, undo);
        return midiTakeStackSnapshot(*clip);
    }
    require(method == "midi_takes.choose" || method == "midi_takes.audition", "Unknown MIDI take command");
    require(!clip->isLooping(), "Turn off clip looping to select or audition the original MIDI takes");
    require(last > first + epsilon, "This take does not cover the visible clip range");
    require(p.hasProperty("startBeat") == p.hasProperty("endBeat"), "Provide both MIDI take range boundaries");
    const auto start = p.hasProperty("startBeat") ? numberField(p, "startBeat", first - epsilon, last) : first;
    const auto end = p.hasProperty("endBeat") ? numberField(p, "endBeat", first, last + epsilon) : last;
    require(end > start + epsilon, "Choose a nonempty range in the take");
    if (method == "midi_takes.audition") {
        require(!transport.isPlaying() || midiTakePreview.has_value(), "Stop playback before auditioning a MIDI take");
        require(!clip->isMuted() && clip->getAudioTrack() && clip->getAudioTrack()->shouldBePlayed(),
            "Make the MIDI clip and its track audible before auditioning a take");
        require(engine.getDeviceManager().deviceManager.getCurrentAudioDevice() != nullptr, "No audio output for MIDI take audition");
        stopTakePreview();
        returnSceneTracks();
        const auto position = transport.getPosition();
        transport.midiTakeAudition = te::TransportControl::MidiTakeAudition{clip->itemID, index};
        midiTakePreview.emplace(MidiTakePreview{position, object({{"clipId", clip->itemID.toString()}, {"takeId", index + 1}})});
        transport.ensureContextAllocated();
        if (auto* context = transport.getCurrentPlaybackContext()) context->reallocate();
        transport.playSectionAndReset({beatTime(*edit, start), beatTime(*edit, end)});
        if (!transport.isPlaying()) {
            stopMidiTakePreview();
            throw std::runtime_error("Could not audition the MIDI take");
        }
        return midiTakePreview->state;
    }

    const auto origin = timeBeat(*edit, clip->getPosition().getStart()) - clip->getOffsetInBeats().inBeats();
    const auto a = std::max(0.0, start - origin), b = std::min(takeEnd(*source), end - origin);
    auto* result = clip->getTakeSequence(count);
    te::MidiList composite;
    composite.setMidiChannel(result->getMidiChannel());
    copyEvents(composite, *result, -1000000, a);
    copyEvents(composite, *source, a, b);
    copyEvents(composite, *result, b, 1000000);
    chaseControls(composite, *source, *result, a);
    chaseControls(composite, *result, *source, b);
    result->copyFrom(composite, undo);
    setSections(comp, replaceSection(comp, {a, b, index}), undo);
    edit->restartPlayback();
    return midiTakeStackSnapshot(*clip);
}
}
