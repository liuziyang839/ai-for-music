#include "Commands.h"

namespace afm {
using namespace juce;

void settleClipOrder(te::Edit& edit) {
    // TE's ClipOwner queues this housekeeping sort with the UndoManager. If a
    // recording is stopped and undone in the same message, the queued sort can
    // otherwise insert MoveChild actions after undo and discard the redo take.
    // Child grouping and chronological clip order are derived state; normalize
    // them synchronously within the command's undo transaction. Equal-priority
    // children (in particular the plugin chain) retain their order.
    struct Sorter {
        static int priority(const Identifier& type) {
            if (type == te::IDs::AUTOMATIONTRACK) return 0;
            if (te::Clip::isClipState(type)) return 1;
            if (type == te::IDs::PLUGIN) return 2;
            if (type == te::IDs::OUTPUTDEVICES) return 3;
            if (type == te::IDs::LFOS) return 4;
            return -1;
        }
        int compareElements(const ValueTree& a, const ValueTree& b) const {
            if (auto difference = priority(a.getType()) - priority(b.getType())) return difference;
            if (te::Clip::isClipState(a) && te::Clip::isClipState(b)) {
                auto startA = (double)a[te::IDs::start], startB = (double)b[te::IDs::start];
                return startA < startB ? -1 : startA > startB ? 1 : 0;
            }
            return 0;
        }
    } sorter;
    for (auto* track : te::getAudioTracks(edit)) track->state.sort(sorter, &edit.getUndoManager(), true);
}

Array<var> visibleNotes(te::MidiClip& c) {
    Array<var> result;
    const auto offset = c.getOffsetInBeats().inBeats();
    const auto length = clipLength(c);
    for (auto* n : c.getSequence().getNotes()) {
        auto start = jmax(0.0, n->getStartBeat().inBeats() - offset);
        auto end = jmin(length, n->getStartBeat().inBeats() + n->getLengthBeats().inBeats() - offset);
        if (end > start + 1e-9)
            result.add(object({{"pitch", n->getNoteNumber()}, {"startBeat", start},
                {"lengthBeats", end - start}, {"velocity", n->getVelocity()}}));
    }
    return result;
}
static const Array<var>& validatedNotes(const var& p, double length) {
    auto* notes = p["notes"].getArray();
    require(notes && notes->size() <= 10000, "notes must be an array with at most 10000 notes");
    for (const auto& n : *notes) {
        integerField(n, "pitch", 0, 127);
        auto at = numberField(n, "startBeat", 0, length);
        auto duration = numberField(n, "lengthBeats", 0.001, length);
        require(at + duration <= length + 1e-9, "Note extends beyond clip");
        integerField(n, "velocity", 1, 127);
    }
    return *notes;
}
static void writeNotes(te::MidiClip& c, const Array<var>& notes) {
    auto* undo = &c.edit.getUndoManager();
    c.getSequence().removeAllNotes(undo);
    c.setOffset({});
    for (const auto& n : notes)
        c.getSequence().addNote((int)n["pitch"], te::BeatPosition::fromBeats((double)n["startBeat"]),
            te::BeatDuration::fromBeats((double)n["lengthBeats"]), (int)n["velocity"], 0, undo);
}

var Session::executeClips(const String& method, const var& p) {
    if (method == "midi.add") {
        auto* t = track(stringField(p, "trackId"));
        auto start = numberField(p, "startBeat", 0, 1000000);
        auto length = numberField(p, "lengthBeats", 0.0625, 4096);
        const auto& notes = validatedNotes(p, length);
        auto c = t->insertMIDIClip(p["name"].toString().isEmpty() ? "MIDI" : p["name"].toString(),
            {beatTime(*edit, start), beatTime(*edit, start + length)}, nullptr);
        require(c != nullptr, "Cannot create MIDI clip");
        writeNotes(*c, notes);
        return object({{"clipId", c->itemID.toString()}});
    }
    if (method == "audio.import") {
        auto* t = track(stringField(p, "trackId"));
        auto source = File(stringField(p, "path"));
        auto start = p.hasProperty("startBeat") ? beatTime(*edit, numberField(p, "startBeat", 0, 1000000))
            : te::TimePosition::fromSeconds(numberField(p, "startSeconds", 0, 86400));
        te::AudioFile audio(engine, source);
        require(audio.isValid(), "Unsupported audio file");
        auto assets = projectFolder.getChildFile("Assets"); assets.createDirectory();
        auto destination = assets.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension());
        require(source.copyFileTo(destination), "Could not copy audio into project");
        auto c = t->insertWaveClip(source.getFileNameWithoutExtension(), destination,
            {{start, start + te::TimeDuration::fromSeconds(audio.getLength())}, {}}, false);
        require(c != nullptr, "Could not import audio clip");
        return object({{"clipId", c->itemID.toString()}});
    }
    if (method == "clip.delete") {
        auto* ids = p["clipIds"].getArray();
        require(ids && ids->size() > 0 && ids->size() <= 10000, "clipIds must be a nonempty array");
        te::Clip::Array clips;
        for (const auto& id : *ids) {
            require(id.isString(), "clipIds must contain strings");
            clips.addIfNotAlreadyThere(clip(id.toString()));
        }
        for (auto c : clips) c->removeFromParent();
        return true;
    }
    auto* c = clip(stringField(p, "clipId"));
    const auto start = timeBeat(*edit, c->getPosition().getStart());
    const auto length = clipLength(*c);
    if (method == "clip.move" || method == "clip.duplicate") {
        auto newStart = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0, 1000000) : start + length;
        if (method == "clip.move") require(p.hasProperty("startBeat"), "startBeat is required");
        auto* target = p.hasProperty("trackId") ? track(stringField(p, "trackId")) : dynamic_cast<te::AudioTrack*>(c->getTrack());
        require(target != nullptr, "Target track unavailable");
        auto* moved = c;
        if (method == "clip.duplicate") {
            moved = te::insertClipCopy(*target, te::ClipCopy::fromClip(*c).withNewItemID(*edit));
            require(moved != nullptr, "Cannot duplicate clip");
        } else if (target != c->getTrack()) require(moved->moveTo(*target), "Cannot move clip to this track");
        // Keep musical length even across a tempo change.
        moved->setPosition({{beatTime(*edit, newStart), beatTime(*edit, newStart + length)}, moved->getPosition().offset});
        if (method == "clip.duplicate") return object({{"clipId", moved->itemID.toString()}});
        return true;
    }
    if (method == "clip.resize") {
        auto newStart = numberField(p, "startBeat", 0, 1000000);
        auto newLength = numberField(p, "lengthBeats", 0.001, 1000000);
        // Preserve the source's location in the timeline when trimming either edge.
        auto offset = c->getPosition().offset + (beatTime(*edit, newStart) - c->getPosition().getStart());
        if (offset < te::TimeDuration()) {
            if (auto* mc = dynamic_cast<te::MidiClip*>(c)) {
                mc->extendStart(beatTime(*edit, newStart));
                mc->setEnd(beatTime(*edit, newStart + newLength), true);
            } else throw std::runtime_error("Cannot extend an audio clip before its source begins");
        } else c->setPosition({{beatTime(*edit, newStart), beatTime(*edit, newStart + newLength)}, offset});
        return true;
    }
    if (method == "clip.split") {
        auto beat = numberField(p, "beat", 0, 1000000);
        require(beat > start && beat < start + length, "Split must be inside clip");
        auto* right = te::split(*c, beatTime(*edit, beat));
        require(right != nullptr, "Cannot split clip (split is too close to an edge)");
        return object({{"clipIds", Array<var>{c->itemID.toString(), right->itemID.toString()}}});
    }
    if (method == "clip.rename") { c->setName(stringField(p, "name").substring(0, 128)); return true; }
    if (method == "clip.mute") { c->setMuted(boolField(p, "enabled")); return true; }
    auto* mc = dynamic_cast<te::MidiClip*>(c);
    require(mc != nullptr, "MIDI clip required");
    if (method == "midi.set_notes") { writeNotes(*mc, validatedNotes(p, length)); return true; }
    if (method == "midi.toggle_note") {
        auto pitch = integerField(p, "pitch", 0, 127);
        auto at = numberField(p, "startBeat", 0, 4096);
        auto duration = numberField(p, "lengthBeats", 0.0625, 16);
        require(at + duration <= length + 1e-9, "Note exceeds clip");
        auto notes = visibleNotes(*mc);
        for (int i = 0; i < notes.size(); ++i) {
            if ((int)notes[i]["pitch"] == pitch && std::abs((double)notes[i]["startBeat"] - at) < 0.001) {
                notes.remove(i); writeNotes(*mc, notes); return true;
            }
        }
        notes.add(object({{"pitch", pitch}, {"startBeat", at}, {"lengthBeats", duration}, {"velocity", 96}}));
        writeNotes(*mc, notes); return true;
    }
    if (method == "midi.quantize") {
        auto grid = numberField(p, "grid", 0.001, 4096);
        auto strength = p.hasProperty("strength") ? numberField(p, "strength", 0, 1) : 1.0;
        auto lengths = p.hasProperty("lengths") && boolField(p, "lengths");
        auto notes = visibleNotes(*mc);
        for (auto& n : notes) {
            double at = n["startBeat"], duration = n["lengthBeats"];
            at = jlimit(0.0, jmax(0.0, length - 0.001), at + (std::round(at / grid) * grid - at) * strength);
            if (lengths) duration += (jmax(grid, std::round(duration / grid) * grid) - duration) * strength;
            duration = jlimit(0.001, length - at, duration);
            n.getDynamicObject()->setProperty("startBeat", at);
            n.getDynamicObject()->setProperty("lengthBeats", duration);
        }
        writeNotes(*mc, notes); return true;
    }
    throw std::runtime_error("Unknown clip method: " + method.toStdString());
}
}
