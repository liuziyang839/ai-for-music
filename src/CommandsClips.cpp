#include "Commands.h"
#include "ClipFades.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include "Harmony.h"
#include "Timeline.h"
#include "Warp.h"
#include "Articulations.h"
#include "MidiTools.h"
#include "MidiExpressionEdits.h"
#include "FollowActions.h"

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

Array<var> visibleNotes(te::MidiClip& c, const te::MidiList* source) {
    Array<var> result;
    const auto offset = c.getOffsetInBeats().inBeats();
    const auto length = clipLength(c);
    std::vector<te::MidiNote*> ordered;
    const auto& raw = (source ? *source : c.getSequence()).getNotes();
    ordered.reserve((size_t)raw.size());
    bool hasPlayerNotes = false;
    for (auto* n : raw) {
        ordered.push_back(n);
        hasPlayerNotes |= n->state.hasProperty("AFM_PLAYER_BAR_START");
    }
    if (hasPlayerNotes) {
        std::stable_sort(ordered.begin(), ordered.end(), [](const te::MidiNote* a, const te::MidiNote* b) {
            if (a->getStartBeat() != b->getStartBeat()) return a->getStartBeat() < b->getStartBeat();
            if (a->state.hasProperty("AFM_PLAYER_BAR_START") && b->state.hasProperty("AFM_PLAYER_BAR_START")) {
                if (a->getNoteNumber() != b->getNoteNumber()) return a->getNoteNumber() < b->getNoteNumber();
                if (a->getLengthBeats() != b->getLengthBeats()) return a->getLengthBeats() < b->getLengthBeats();
                return a->getVelocity() < b->getVelocity();
            }
            return false;
        });
    }
    for (auto* n : ordered) {
        const auto onset = n->getStartBeat().inBeats() - offset;
        const auto start = jmax(0.0, onset);
        const auto end = jmin(length, onset + n->getLengthBeats().inBeats());
        if (end > start + 1e-9) {
            auto note = object({{"pitch", n->getNoteNumber()}, {"startBeat", start},
                {"lengthBeats", end - start}, {"velocity", n->getVelocity()}});
            if (onset < -1e-6) note.getDynamicObject()->setProperty("startsBeforeClip", true);
            if (n->state.hasProperty(noteIdProperty)) note.getDynamicObject()->setProperty("noteId", n->state[noteIdProperty]);
            if (n->isMute()) note.getDynamicObject()->setProperty("muted", true);
            if (n->state.hasProperty(originalStartProperty))
                note.getDynamicObject()->setProperty("originalTiming", object({{"startBeat", (double)n->state[originalStartProperty] - offset},
                    {"lengthBeats", (double)n->state[originalLengthProperty]}}));
            if (n->state.hasProperty("AFM_CHANCE") && std::abs((double)n->state["AFM_CHANCE"] - 1.0) > 1e-9)
                note.getDynamicObject()->setProperty("chance", std::clamp((double)n->state["AFM_CHANCE"], 0.0, 1.0));
            if (n->state.hasProperty("AFM_VELOCITY_RANGE") && (int)n->state["AFM_VELOCITY_RANGE"] != 0)
                note.getDynamicObject()->setProperty("velocityRange", std::clamp((int)n->state["AFM_VELOCITY_RANGE"], -127, 127));
            auto expression = noteExpressionSnapshot(*n, start - onset, end - onset);
            if (expression.isObject() && !expression.getDynamicObject()->getProperties().isEmpty())
                note.getDynamicObject()->setProperty("expression", expression);
            result.add(note);
        }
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
void replaceMidiNotes(te::MidiClip& c, const Array<var>& notes, bool resetOffset) {
    auto* undo = &c.edit.getUndoManager();
    auto& sequence = c.getSequence();
    std::map<String, ValueTree> retained;
    for (auto* note : sequence.getNotes()) if (note->state.hasProperty(noteIdProperty)) retained[note->state[noteIdProperty].toString()] = note->state.createCopy();
    const auto oldOffset = c.getOffsetInBeats().inBeats();
    const bool preserveSource = c.state.hasProperty(patternProperty) || c.state.getChildWithName(midiTakeCompType).isValid()
        || hasArticulationMarkers(sequence) || sequence.getNumControllerEvents() > 0 || sequence.getNumSysExEvents() > 0;
    const auto offset = preserveSource ? c.getOffsetInBeats() : te::BeatDuration{};
    if (preserveSource) {
        const auto first = te::BeatPosition{} + offset;
        const auto end = first + te::BeatDuration::fromBeats(clipLength(c));
        const auto original = sequence.getNotes();
        for (auto* n : original) if (n->getEndBeat() > first && n->getStartBeat() < end) {
            const auto start = n->getStartBeat(), stop = n->getEndBeat();
            if (start < first) sequence.addNote(te::MidiNote(te::MidiNote::createNote(*n, start, first - start)), undo);
            if (stop > end) sequence.addNote(te::MidiNote(te::MidiNote::createNote(*n, end, stop - end)), undo);
            sequence.removeNote(*n, undo);
        }
    } else {
        sequence.removeAllNotes(undo);
        if (resetOffset) c.setOffset({});
    }
    std::set<String> used;
    for (const auto& n : notes) {
        auto saved = retained[n["noteId"].toString()];
        const auto at = te::BeatPosition::fromBeats((double)n["startBeat"]) + offset;
        if (saved.isValid()) {
            auto copy = saved.createCopy();
            shiftOriginalTiming(copy, offset.inBeats() - oldOffset);
            if (!used.insert(n["noteId"].toString()).second) {
                shiftOriginalTiming(copy, at.inBeats() - (double)saved[te::IDs::b] - offset.inBeats() + oldOffset);
                copy.setProperty(noteIdProperty, Uuid().toString(), nullptr);
                copy.removeProperty("AFM_SPLIT_NOTE", nullptr);
            }
            copy.setProperty(te::IDs::b, at.inBeats(), nullptr);
            copy.setProperty(te::IDs::l, n["lengthBeats"], nullptr);
            copy.setProperty(te::IDs::p, n["pitch"], nullptr);
            copy.setProperty(te::IDs::v, n["velocity"], nullptr);
            if (n.hasProperty("muted")) copy.setProperty(te::IDs::m, boolField(n, "muted"), nullptr);
            if (n.hasProperty("chance")) {
                if (n["chance"].isVoid() || std::abs((double)n["chance"] - 1.0) <= 1e-9) copy.removeProperty("AFM_CHANCE", nullptr);
                else copy.setProperty("AFM_CHANCE", (double)n["chance"], nullptr);
            }
            if (n.hasProperty("velocityRange")) {
                if (n["velocityRange"].isVoid() || (int)n["velocityRange"] == 0) copy.removeProperty("AFM_VELOCITY_RANGE", nullptr);
                else copy.setProperty("AFM_VELOCITY_RANGE", (int)n["velocityRange"], nullptr);
            }
            sequence.addNote(te::MidiNote(copy), undo);
        } else {
            auto* note = sequence.addNote((int)n["pitch"], at, te::BeatDuration::fromBeats((double)n["lengthBeats"]), (int)n["velocity"], 0, undo);
            if (n.hasProperty("muted")) note->setMute(boolField(n, "muted"), undo);
            if (n.hasProperty("chance") && !n["chance"].isVoid() && std::abs((double)n["chance"] - 1.0) > 1e-9)
                note->state.setProperty("AFM_CHANCE", (double)n["chance"], undo);
            if (n.hasProperty("velocityRange") && !n["velocityRange"].isVoid() && (int)n["velocityRange"] != 0)
                note->state.setProperty("AFM_VELOCITY_RANGE", (int)n["velocityRange"], undo);
        }
    }
}

var Session::executeClips(const String& method, const var& p) {
    if (method == "clip.split" && (p.hasProperty("clipIds") || p.hasProperty("startBeat") || !p.hasProperty("beat"))) {
        Array<var> ids;
        if (p.hasProperty("clipIds")) {
            require(p["clipIds"].isArray(), "clipIds must be an array");
            ids = *p["clipIds"].getArray();
        } else ids.add(stringField(p, "clipId"));
        require(!ids.isEmpty() && ids.size() <= 128, "Choose 1..128 clips to split");
        std::vector<double> cuts;
        if (p.hasProperty("startBeat")) {
            const auto from = numberField(p, "startBeat", 0, 1000000), to = numberField(p, "endBeat", 0, 1000000);
            require(to > from, "Split range must have positive length");
            cuts = {from, to};
        } else cuts.push_back(p.hasProperty("beat") ? numberField(p, "beat", 0, 1000000) : timeBeat(*edit, edit->getTransport().getPosition()));
        std::set<String> seen;
        for (const auto& id : ids) {
            require(id.isString() && seen.insert(id.toString()).second, "Use each clip ID once");
            auto* source = clip(id.toString());
            require(!source->state.hasProperty(patternProperty) && !source->state.hasProperty(patternInstanceProperty),
                "Detach the pattern instance before splitting its clips");
            if (auto* owner = dynamic_cast<te::AudioTrack*>(source->getTrack())) requireEditableClips(*owner);
        }
        Array<var> result;
        int splits = 0;
        for (const auto& id : ids) {
            auto current = id.toString();
            for (const auto cut : cuts) {
                auto* source = clip(current);
                if (cut <= source->getStartBeat().inBeats() || cut >= timeBeat(*edit, source->getPosition().getEnd())) continue;
                auto pieces = executeClips("clip.split", object({{"clipId", current}, {"beat", cut}}));
                result.add((*pieces["clipIds"].getArray())[0]);
                current = (*pieces["clipIds"].getArray())[1].toString();
                ++splits;
            }
            result.add(current);
        }
        require(splits > 0, "Split must be inside a selected clip");
        return object({{"clipIds", result}});
    }
    if (method == "clip.crossfade_preview" || method == "clip.crossfade")
        return crossfadeClips(*clip(stringField(p, "leftClipId")), *clip(stringField(p, "rightClipId")), p, method == "clip.crossfade");
    if (method == "midi.add") {
        auto* t = track(stringField(p, "trackId"));
        require(!isMixerTrack(*t), "Mixer channels do not contain clips");
        requireEditableClips(*t);
        auto start = numberField(p, "startBeat", 0, 1000000);
        auto length = numberField(p, "lengthBeats", 0.0625, 4096);
        const auto channel = p.hasProperty("midiChannel") ? integerField(p, "midiChannel", 1, 16) : 0;
        const bool hasSeed = p.hasProperty("seed") && !p["seed"].isVoid();
        uint32_t seedVal = 0;
        if (hasSeed) {
            require(!p["seed"].isBool(), "seed must be an integer");
            const double s = numberField(p, "seed", 0.0, 4294967295.0);
            require(s == std::floor(s), "seed must be an integer");
            seedVal = static_cast<uint32_t>(static_cast<int64_t>(s));
        }
        const auto& notes = validatedNotes(p, length);
        auto c = t->insertMIDIClip(p["name"].toString().isEmpty() ? "MIDI" : p["name"].toString(),
            {beatTime(*edit, start), beatTime(*edit, start + length)}, nullptr);
        require(c != nullptr, "Cannot create MIDI clip");
        if (channel != 0) c->setMidiChannel(te::MidiChannel(channel));
        if (hasSeed) setMidiClipSeed(*c, seedVal, &edit->getUndoManager());
        replaceMidiNotes(*c, notes);
        return object({{"clipId", c->itemID.toString()}});
    }
    if (method == "audio.import") {
        auto* t = track(stringField(p, "trackId"));
        require(!isMixerTrack(*t), "Mixer channels do not contain clips");
        requireEditableClips(*t);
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
        const auto clipId = c->itemID.toString();
        // Optional timing control for scripted imports (TOMI builds): "original" keeps the
        // file's own speed and pitch even when its name or metadata carry loop info;
        // "warp" does the same and then follows the project tempo from sourceBpm.
        if (p.hasProperty("timing")) {
            const auto timing = stringField(p, "timing");
            require(timing == "original" || timing == "warp", "timing must be original or warp");
            if (c->getAutoPitch()) c->setAutoPitch(false);
            if (c->getAutoTempo()) c->setAutoTempo(false);
            if (timing == "warp")
                executeWarp("warp.enable", object({{"clipId", clipId}, {"sourceBpm", numberField(p, "sourceBpm", 1, 1000)}}));
        }
        return object({{"clipId", clipId}});
    }
    if (method == "clip.delete") {
        auto* ids = p["clipIds"].getArray();
        require(ids && ids->size() > 0 && ids->size() <= 10000, "clipIds must be a nonempty array");
        te::Clip::Array clips;
        for (const auto& id : *ids) {
            require(id.isString(), "clipIds must contain strings");
            auto* item = clip(id.toString());
            clips.addIfNotAlreadyThere(item);
        }
        expandPatternDeleteGroup(*edit, clips);
        for (auto c : clips)
            if (auto* owner = dynamic_cast<te::AudioTrack*>(c->getTrack())) requireEditableClips(*owner);
        for (auto c : clips) c->removeFromParent();
        return true;
    }
    const auto id = stringField(p, "clipId");
    auto* cell = (method.startsWith("midi.") || (method == "clip.audio_set" || method == "clip.normalize")) ? sceneClip(id) : nullptr;
    if (cell && !cell->state.hasProperty(patternProperty))
        require(!edit->getTransport().isPlaying(), "Stop playback before editing a scene cell");
    auto* c = cell ? cell : clip(id);
    if (auto* owner = dynamic_cast<te::AudioTrack*>(c->getTrack())) requireEditableClips(*owner);
    const auto start = timeBeat(*edit, c->getPosition().getStart());
    const auto length = clipLength(*c);
    if (method == "clip.move" || method == "clip.duplicate") {
        auto newStart = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0, 1000000) : start + length;
        if (method == "clip.move") require(p.hasProperty("startBeat"), "startBeat is required");
        auto* target = p.hasProperty("trackId") ? track(stringField(p, "trackId")) : dynamic_cast<te::AudioTrack*>(c->getTrack());
        require(target != nullptr, "Target track unavailable");
        require(!isMixerTrack(*target), "Mixer channels do not contain clips");
        requireEditableClips(*target);
        if (c->state.hasProperty(patternInstanceProperty))
            return method == "clip.move" ? movePatternClipGroup(*this, *c, newStart, target)
                                         : duplicatePatternClipGroup(*this, *c, newStart, target);
        const auto harmony = planLinkedHarmony(*c, newStart, newStart + length);
        auto* moved = c;
        if (method == "clip.duplicate") {
            moved = te::insertClipCopy(*target, te::ClipCopy::fromClip(*c).withNewItemID(*edit));
            require(moved != nullptr, "Cannot duplicate clip");
            moved->state.removeProperty("AFM_SPLIT_STREAM", &edit->getUndoManager());
            if (auto* midi = dynamic_cast<te::MidiClip*>(moved)) for (auto event : midi->getSequence().state) {
                event.removeProperty("AFM_SPLIT_NOTE", &edit->getUndoManager());
                event.removeProperty("AFM_SPLIT_EVENT", &edit->getUndoManager());
                if (event.hasProperty("AFM_MERGE_STREAM")) event.setProperty("AFM_MERGE_STREAM",
                    event["AFM_MERGE_STREAM"].toString() + "/" + moved->itemID.toString(), &edit->getUndoManager());
            }
        } else if (target != c->getTrack()) require(moved->moveTo(*target), "Cannot move clip to this track");
        const auto newTime = beatTime(*edit, newStart);
        const auto position = moved->getPosition();
        auto* audio = dynamic_cast<te::AudioClipBase*>(moved);
        if (audio && !audio->getAutoTempo() && !audio->getAutoPitch()) {
            moved->setPosition({{newTime, position.getLength()}, position.offset});
        } else {
            const auto offsetBeats = moved->getOffsetInBeats().inBeats();
            const auto offset = usesBeatSourceOffset(*moved)
                ? te::TimeDuration::fromSeconds(offsetBeats / edit->tempoSequence.getBeatsPerSecondAt(newTime))
                : newTime - beatTime(*edit, newStart - offsetBeats);
            moved->setPosition({{newTime, beatTime(*edit, newStart + length)}, offset});
        }
        if (harmony) replaceHarmonyNotes(*static_cast<te::MidiClip*>(moved), *harmony);
        if (method == "clip.duplicate") return object({{"clipId", moved->itemID.toString()}});
        return true;
    }
    if (method == "clip.resize") {
        auto newStart = numberField(p, "startBeat", 0, 1000000);
        auto newLength = numberField(p, "lengthBeats", 0.001, 1000000);
        if (c->state.hasProperty(patternInstanceProperty))
            return resizePatternClipGroup(*this, *c, newStart, newLength);
        if (c->state.hasProperty(drumPatternProperty)) {
            const auto offset = c->getOffsetInBeats().inBeats() + newStart - start;
            require(offset >= -timelineEpsilon, "Cannot extend a linked pattern before its source begins");
            const auto time = beatTime(*edit, newStart), end = beatTime(*edit, newStart + newLength);
            require(end <= te::Edit::getMaximumEditEnd() && end - time >= te::Clip::minimumLength,
                "Pattern clip trim exceeds the project time limits");
            c->setPosition({{time, end}, te::TimeDuration::fromSeconds(std::max(0.0, offset) / edit->tempoSequence.getBeatsPerSecondAt(time))});
            return true;
        }
        if (auto harmony = planLinkedHarmony(*c, newStart, newStart + newLength)) {
            c->setPosition({{beatTime(*edit, newStart), beatTime(*edit, newStart + newLength)}, {}});
            replaceHarmonyNotes(*static_cast<te::MidiClip*>(c), *harmony);
            return true;
        }
        if (warpState(*c).isValid()) {
            const auto offset = c->getOffsetInBeats().inBeats() + newStart - start;
            require(offset >= -1e-7, "Cannot extend an audio clip before its source begins");
            const auto time = beatTime(*edit, newStart);
            const auto end = beatTime(*edit, newStart + newLength);
            require(end <= te::Edit::getMaximumEditEnd() && end - time >= te::Clip::minimumLength,
                "Warp clip trim exceeds the project time limits");
            c->setPosition({{time, end}, warpOffsetAt(*edit, time, std::max(0.0, offset))});
            return true;
        }
        // Preserve the source's location in the timeline when trimming either edge.
        auto offset = c->getPosition().offset + (beatTime(*edit, newStart) - c->getPosition().getStart());
        if (offset < te::TimeDuration()) {
            if (auto* mc = dynamic_cast<te::MidiClip*>(c)) {
                require(!c->state.getChildWithName(midiTakeCompType).isValid(), "Cannot extend a MIDI take clip before the recorded source begins");
                mc->extendStart(beatTime(*edit, newStart));
                mc->setEnd(beatTime(*edit, newStart + newLength), true);
            } else throw std::runtime_error("Cannot extend an audio clip before its source begins");
        } else c->setPosition({{beatTime(*edit, newStart), beatTime(*edit, newStart + newLength)}, offset});
        return true;
    }
    if (method == "clip.gain_envelope_set") {
        auto* audio = dynamic_cast<te::AudioClipBase*>(c);
        require(audio != nullptr, "Audio clip required");
        require(!edit->getTransport().isRecording(), "Stop recording before editing clip gain");
        setClipGainEnvelope(*audio, p);
        return true;
    }
    if (method == "clip.split") {
        require(!c->state.hasProperty(patternProperty) && !c->state.hasProperty(patternInstanceProperty),
            "Detach the pattern instance before splitting its clips");
        auto beat = numberField(p, "beat", 0, 1000000);
        require(beat > start && beat < start + length, "Split must be inside clip");
        const auto leftHarmony = planLinkedHarmony(*c, start, beat);
        const auto rightHarmony = leftHarmony ? planLinkedHarmony(*c, beat, start + length) : std::nullopt;
        const auto offset = c->getOffsetInBeats().inBeats() + beat - start;
        const auto splitAt = beatTime(*edit, beat);
        const auto original = c->getPosition();
        auto* audio = dynamic_cast<te::AudioClipBase*>(c);
        SourceFade fadeIn, fadeOut;
        std::vector<ClipGainPoint> envelope;
        if (audio) {
            envelope = readClipGain(*audio);
            fadeIn = sourceClipFade(*audio, true);
            fadeOut = sourceClipFade(*audio, false);
            const auto sourceTime = (original.offset + (splitAt - original.getStart())).inSeconds();
            const auto cuts = [&](SourceFade fade) { return sourceTime > fade.start && sourceTime < fade.end; };
            require((audio->getFadeInBehaviour() == te::AudioClipBase::gainFade || !cuts(fadeIn))
                && (audio->getFadeOutBehaviour() == te::AudioClipBase::gainFade || !cuts(fadeOut)), "A split crosses a clip speed fade");
        }
        if (auto* midi = dynamic_cast<te::MidiClip*>(c)) markMidiSplit(*midi);
        auto* right = te::split(*c, splitAt);
        require(right != nullptr, "Cannot split clip (split is too close to an edge)");
        const bool warped = warpState(*right).isValid();
        if (warped) right->setOffset(warpOffsetAt(*edit, right->getPosition().getStart(), offset));
        if (audio) {
            const auto shift = warped ? (right->getPosition().offset - original.offset - (splitAt - original.getStart())).inSeconds() : 0.0;
            setClipFadeSpans(*audio, fadeIn, fadeOut, 0.0);
            auto& rightAudio = *static_cast<te::AudioClipBase*>(right);
            setClipFadeSpans(rightAudio, fadeIn, fadeOut, shift);
            if (!envelope.empty()) {
                replaceClipGain(*audio, sliceClipGain(envelope, 0, beat - start));
                replaceClipGain(rightAudio, sliceClipGain(envelope, beat - start, length));
            }
        }
        if (leftHarmony && rightHarmony) {
            replaceHarmonyNotes(*static_cast<te::MidiClip*>(c), *leftHarmony);
            replaceHarmonyNotes(*static_cast<te::MidiClip*>(right), *rightHarmony);
        }
        return object({{"clipIds", Array<var>{c->itemID.toString(), right->itemID.toString()}}});
    }
    if (method == "clip.rename") { c->setName(stringField(p, "name").substring(0, 128)); return true; }
    if (method == "clip.mute") { c->setMuted(boolField(p, "enabled")); return true; }
    if (method == "clip.audio_set" || method == "clip.normalize") {
        auto* audio = dynamic_cast<te::AudioClipBase*>(c);
        require(audio != nullptr, "Audio clip required");
        if (method == "clip.normalize") return normalizeAudioClip(*audio, p);
        setAudioClip(*audio, p);
        return true;
    }
    auto* mc = dynamic_cast<te::MidiClip*>(c);
    require(mc != nullptr, "MIDI clip required");
    if (method == "midi.channel_set") {
        const auto channel = te::MidiChannel(integerField(p, "midiChannel", 1, 16));
        if (mc->state.getChildWithName(midiTakeCompType).isValid()) {
            for (int i = 0; i < mc->getNumTakes(true); ++i) {
                auto& sequence = *mc->getTakeSequence(i);
                sequence.setMidiChannel(channel);
                for (auto event : sequence.state) event.removeProperty("AFM_CHANNEL", &edit->getUndoManager());
            }
        } else {
            mc->setMidiChannel(channel);
            for (auto event : mc->getSequence().state) event.removeProperty("AFM_CHANNEL", &edit->getUndoManager());
            if (mc->state.hasProperty(patternProperty)) syncPatternClipEdits(*mc);
        }
        return true;
    }
    require(!mc->state.getChildWithName("AFM_PLAYER").isValid(), "请先转为 MIDI，再编辑演奏员音符");
    require(!mc->state.getChildWithName(harmonyPartType).isValid(), "Detach the harmony part before editing its notes");
    require(!mc->state.hasProperty(drumPatternProperty), "Detach the drum pattern before editing its MIDI notes");
    const bool isPattern = mc->state.hasProperty(patternProperty);
    const double patMaxBeat = isPattern ? patternLengthForClip(*mc) - mc->getOffsetInBeats().inBeats() : length;
    if (method == "midi.set_notes") {
        const auto& notes = validatedNotes(p, length);
        if (isPattern) {
            for (const auto& n : notes)
                require((double)n["startBeat"] + (double)n["lengthBeats"] <= patMaxBeat + 1e-9,
                    "Note extends beyond pattern length");
        }
        if (p.hasProperty("seed") && !p["seed"].isVoid()) {
            require(!p["seed"].isBool(), "seed must be an integer");
            const double s = numberField(p, "seed", 0.0, 4294967295.0);
            require(s == std::floor(s), "seed must be an integer");
            setMidiClipSeed(*mc, static_cast<uint32_t>(static_cast<int64_t>(s)), &edit->getUndoManager());
        }
        replaceMidiNotes(*mc, notes);
        if (isPattern) syncPatternClipEdits(*mc);
        return true;
    }
    if (method == "midi.step_set") {
        require(!mc->isLooping(), "Edit a non-looped MIDI clip in the step grid");
        const int pitch = integerField(p, "pitch", 0, 127);
        const auto at = numberField(p, "startBeat", 0, length);
        const bool enabled = boolField(p, "enabled");
        require(at < length, "Step must start inside the clip");
        const auto duration = enabled ? numberField(p, "lengthBeats", 0.001, 16) : 0.0;
        require(at + duration <= length + 1e-9, "Step extends beyond the clip");
        if (isPattern && enabled)
            require(at + duration <= patMaxBeat + 1e-9, "Step extends beyond pattern length");
        const int velocity = p.hasProperty("velocity") ? integerField(p, "velocity", 1, 127) : 96;
        const auto sourceBeat = at + mc->getOffsetInBeats().inBeats();
        auto& sequence = mc->getSequence();
        Array<te::MidiNote*> matching;
        for (auto* note : sequence.getNotes())
            if (note->getNoteNumber() == pitch && std::abs(note->getStartBeat().inBeats() - sourceBeat) < 1e-6)
                matching.add(note);
        auto* undo = &edit->getUndoManager();
        if (!enabled) {
            for (auto* note : matching) sequence.removeNote(*note, undo);
        } else if (matching.isEmpty()) {
            require(sequence.getNumNotes() < 10000, "A MIDI clip can have up to 10000 notes");
            sequence.addNote(pitch, te::BeatPosition::fromBeats(sourceBeat), te::BeatDuration::fromBeats(duration), velocity, 0, undo);
        } else if (p.hasProperty("velocity")) {
            for (auto* note : matching) note->setVelocity(velocity, undo);
        }
        if (isPattern) syncPatternClipEdits(*mc);
        return true;
    }
    if (method == "midi.toggle_note") {
        auto pitch = integerField(p, "pitch", 0, 127);
        auto at = numberField(p, "startBeat", 0, 4096);
        auto duration = numberField(p, "lengthBeats", 0.0625, 16);
        require(at + duration <= length + 1e-9, "Note exceeds clip");
        if (isPattern) require(at + duration <= patMaxBeat + 1e-9, "Note extends beyond pattern length");
        auto notes = visibleNotes(*mc);
        for (int i = 0; i < notes.size(); ++i) {
            if ((int)notes[i]["pitch"] == pitch && std::abs((double)notes[i]["startBeat"] - at) < 0.001) {
                notes.remove(i);
                replaceMidiNotes(*mc, notes);
                if (isPattern) syncPatternClipEdits(*mc);
                return true;
            }
        }
        notes.add(object({{"pitch", pitch}, {"startBeat", at}, {"lengthBeats", duration}, {"velocity", 96}}));
        replaceMidiNotes(*mc, notes);
        if (isPattern) syncPatternClipEdits(*mc);
        return true;
    }
    throw std::runtime_error("Unknown clip method: " + method.toStdString());
}
}
