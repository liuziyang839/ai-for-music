#include "MidiExchange.h"
#include "Timeline.h"
#include "Harmony.h"
#include <tuple>

namespace afm {
using namespace juce;
namespace {
constexpr int exportPpq = 9600, maxEvents = 200000;
constexpr int64 maxBytes = 1024 * 1024;

void matchFileNotes(MidiMessageSequence& sequence) {
    // JUCE's playback pairing inserts early note-offs at overlapping note-ons.
    // Exchange must preserve the file's original overlapping note durations.
    std::map<std::pair<int, int>, std::deque<MidiMessageSequence::MidiEventHolder*>> active;
    for (auto* event : sequence) {
        const auto& message = event->message;
        if (!message.isNoteOnOrOff()) continue;
        auto& queue = active[{message.getChannel(), message.getNoteNumber()}];
        if (message.isNoteOn()) { event->noteOffObject = nullptr; queue.push_back(event); }
        else if (!queue.empty()) { queue.front()->noteOffObject = event; queue.pop_front(); }
    }
    for (const auto& [_, notes] : active) require(notes.empty(), "MIDI note has no matching note-off");
}

void addEvent(MidiMessageSequence& sequence, MidiMessage message, double beat) {
    require(sequence.getNumEvents() < maxEvents, "MIDI export exceeds 200000 events per track");
    message.setTimeStamp((double)std::llround(beat * exportPpq));
    sequence.addEvent(message);
}

void exportClip(te::MidiClip& clip, MidiMessageSequence& sequence) {
    auto& list = clip.getSequenceLooped();
    const double start = timeBeat(clip.edit, clip.getPosition().getStart()), end = start + clipLength(clip);
    const auto base = start - clip.getOffsetInBeats().inBeats();
    const int channel = clip.getMidiChannel().getChannelNumber();
    // Read editable notes directly, so adjacent/overlapping same-pitch notes
    // retain their exact lengths rather than playback's voice-stealing trim.
    for (auto* note : list.getNotes()) {
        if (note->isMute()) continue;
        const auto down = std::max(start, base + note->getStartBeat().inBeats());
        const auto up = std::min(end, base + note->getEndBeat().inBeats());
        if (up <= down) continue;
        const auto downTick = std::llround(down * exportPpq);
        const auto upTick = std::max(downTick + 1, std::llround(up * exportPpq));
        const auto noteChannel = (int)note->state.getProperty("AFM_CHANNEL", channel);
        addEvent(sequence, MidiMessage::noteOn(noteChannel, note->getNoteNumber(), (uint8)note->getVelocity()), (double)downTick / exportPpq);
        addEvent(sequence, MidiMessage::noteOff(noteChannel, note->getNoteNumber(), (uint8)note->getNoteOffVelocity()), (double)upTick / exportPpq);
    }
    const auto events = list.exportToPlaybackMidiSequence(clip, te::MidiList::TimeBase::beatsRaw, false);
    for (const auto* event : events) {
        auto message = event->message;
        if (message.isNoteOnOrOff() || message.isMetaEvent()) continue;
        if (message.isController() && (message.getControllerNumber() == 0 || message.getControllerNumber() == 32)) {
            // Playback can synthesize bank changes before a program change.
            // File exchange retains only bank events actually stored in MIDI.
            const auto& controllers = list.getControllerEvents();
            const bool stored = std::any_of(controllers.begin(), controllers.end(), [&](const auto* controller) {
                return controller->getType() == message.getControllerNumber()
                    && std::abs(controller->getBeatPosition().inBeats() - message.getTimeStamp()) < timelineEpsilon;
            });
            if (!stored) continue;
        }
        const auto beat = base + message.getTimeStamp();
        if (beat < start || beat >= end) continue;
        addEvent(sequence, message, beat);
    }
}

var exportMidi(Session& session, const var& p) {
    auto& edit = *session.edit;
    require(!edit.getTransport().isRecording(), "Stop recording before exporting MIDI");
    const auto scope = p.hasProperty("scope") ? stringField(p, "scope") : "project";
    require(scope == "project" || scope == "track" || scope == "clips", "MIDI scope must be project, track or clips");
    std::set<String> selected;
    if (scope == "clips") {
        const auto* ids = p["clipIds"].getArray();
        require(ids && !ids->isEmpty() && ids->size() <= 128, "Choose 1..128 MIDI clips");
        for (const auto& id : *ids) {
            require(id.isString(), "clipIds must contain MIDI clip IDs");
            session.midiClip(id.toString());
            selected.insert(id.toString());
        }
    }
    auto* onlyTrack = scope == "track" ? session.track(stringField(p, "trackId")) : nullptr;
    MidiFile file;
    file.setTicksPerQuarterNote(exportPpq);
    MidiMessageSequence conductor;
    addEvent(conductor, MidiMessage::textMetaEvent(3, "Tempo and meter"), 0);
    const auto tempos = readTempoPoints(edit.tempoSequence);
    for (size_t i = 0; i < tempos.size(); ++i) {
        const auto& point = tempos[i];
        addEvent(conductor, MidiMessage::tempoMetaEvent((int)std::llround(60000000.0 / point.bpm)), point.beat);
        // SMF has discrete tempo events. Sample an engine ramp at 1/16 beat.
        if (point.curve != 1.0f && i + 1 < tempos.size())
            for (double beat = point.beat + 1.0 / 16; beat < tempos[i + 1].beat - 1e-8; beat += 1.0 / 16)
                addEvent(conductor, MidiMessage::tempoMetaEvent((int)std::llround(60000000.0
                    / edit.tempoSequence.getBpmAt(beatTime(edit, beat)))), beat);
    }
    for (const auto& meter : readMeterPoints(edit.tempoSequence))
        addEvent(conductor, MidiMessage::timeSignatureMetaEvent(meter.numerator, meter.denominator), meter.beat);
    file.addTrack(conductor);
    int clips = 0;
    for (auto* track : te::getAudioTracks(edit)) {
        if (onlyTrack && track != onlyTrack) continue;
        MidiMessageSequence events;
        addEvent(events, MidiMessage::textMetaEvent(3, track->getName()), 0);
        int trackClips = 0;
        double trackEnd = 0;
        for (auto* item : track->getClips())
            if (auto* clip = dynamic_cast<te::MidiClip*>(item);
                clip && (scope != "clips" || selected.contains(clip->itemID.toString()))) {
                exportClip(*clip, events);
                trackEnd = std::max(trackEnd, timeBeat(edit, clip->getPosition().getEnd()));
                ++trackClips;
            }
        if (trackClips > 0) {
            addEvent(events, MidiMessage::endOfTrack(), std::max(trackEnd, events.getEndTime() / exportPpq));
            file.addTrack(events); clips += trackClips;
        }
    }
    require(clips > 0, "No arrangement MIDI clips match this export");
    for (int i = 0; i < file.getNumTracks(); ++i) {
        double previous = 0;
        for (const auto* event : *file.getTrack(i)) {
            const auto tick = event->message.getTimeStamp();
            require(tick <= 2147483646.0 && tick - previous <= 268435455.0,
                "MIDI event position or gap exceeds the standard MIDI writer limit");
            previous = tick;
        }
    }
    auto destination = p.hasProperty("path") ? File(stringField(p, "path"))
        : session.projectFolder.getChildFile("Exports").getChildFile("MIDI-" + Uuid().toString().substring(0, 8) + ".mid");
    require(destination.hasFileExtension("mid;midi"), "Choose a .mid filename");
    require(!destination.exists(), "MIDI export destination already exists; choose a new filename");
    require(destination.getParentDirectory().createDirectory().wasOk(), "Cannot create MIDI export directory");
    TemporaryFile temporary(destination);
    {
        auto stream = temporary.getFile().createOutputStream();
        require(stream && file.writeTo(*stream, 1), "Cannot write MIDI file");
        stream->flush();
        require(stream->getStatus().wasOk(), "MIDI file write failed");
    }
    require(temporary.overwriteTargetFileWithTemporary(), "Cannot publish MIDI export");
    return object({{"path", destination.getFullPathName()}, {"tracks", file.getNumTracks() - 1},
        {"clips", clips}, {"ticksPerQuarterNote", exportPpq}});
}

var importMidi(Session& session, const var& p) {
    auto& edit = *session.edit;
    require(!edit.getTransport().isRecording(), "Stop recording before importing MIDI");
    const double start = p.hasProperty("startBeat") ? numberField(p, "startBeat", 0, 1000000) : 0;
    const bool tempo = p.hasProperty("adoptTempo") && boolField(p, "adoptTempo");
    const bool meter = p.hasProperty("adoptTimeSignatures") && boolField(p, "adoptTimeSignatures");
    require(p.hasProperty("path") != p.hasProperty("dataBase64"), "Supply a MIDI path or dropped file data");
    MemoryBlock data;
    String name;
    if (p.hasProperty("path")) {
        File source(stringField(p, "path"));
        require(source.existsAsFile() && source.getSize() <= maxBytes, "MIDI file is missing or exceeds 1 MiB");
        require(source.loadFileAsData(data), "Cannot read MIDI file");
        name = source.getFileNameWithoutExtension();
    } else {
        const auto encoded = stringField(p, "dataBase64");
        require(encoded.length() <= (int)(maxBytes * 4 / 3 + 4), "Dropped MIDI exceeds 1 MiB");
        MemoryOutputStream output(data, false);
        require(Base64::convertFromBase64(output, encoded), "Invalid dropped MIDI data");
        name = p["name"].toString().substring(0, 128);
    }
    MemoryInputStream input(data, false);
    MidiFile file;
    int type = -1;
    require(file.readFrom(input, false, &type), "Invalid standard MIDI file");
    require(type == 0 || type == 1, "Asynchronous type-2 MIDI files are not supported");
    const int ppq = file.getTimeFormat();
    require(ppq > 0, "SMPTE MIDI timing is not supported; use a PPQ MIDI file");
    require(file.getNumTracks() <= 128, "MIDI file exceeds 128 tracks");
    const auto length = std::max(1.0 / 16, std::ceil(file.getLastTimestamp() / ppq * 960.0) / 960.0);
    require(std::isfinite(length) && start + length <= 1000000, "MIDI file is too long");
    struct Part { String name; MidiMessageSequence sequence; std::set<int> channels; };
    std::vector<Part> parts;
    std::map<double, TempoPoint> tempoPoints{{0, {0, 120, 1.0f, {}}}};
    std::map<double, MeterPoint> meterPoints{{0, {0, 4, 4, false}}};
    int eventCount = 0, noteCount = 0;
    for (int index = 0; index < file.getNumTracks(); ++index) {
        Part part{name + " " + String(index + 1), *file.getTrack(index), {}};
        matchFileNotes(part.sequence);
        for (auto* event : part.sequence) {
            require(++eventCount <= maxEvents, "MIDI file exceeds 200000 events");
            auto& message = event->message;
            const double beat = message.getTimeStamp() / ppq;
            require(std::isfinite(beat) && beat >= 0, "Invalid MIDI event position");
            message.setTimeStamp(beat);
            if (message.isTrackNameEvent()) part.name = message.getTextFromTextMetaEvent().substring(0, 128);
            if (message.getChannel() > 0 && !message.isNoteOff()) part.channels.insert(message.getChannel());
            if (message.isNoteOn()) {
                require(event->noteOffObject && event->noteOffObject->message.getTimeStamp() / ppq > beat,
                    "MIDI note has no positive-length note-off");
                ++noteCount;
            }
            if (tempo && message.isTempoMetaEvent()) {
                const auto bpm = 60.0 / message.getTempoSecondsPerQuarterNote();
                require(std::isfinite(bpm) && bpm >= 20 && bpm <= 300, "MIDI tempo is outside the supported 20..300 BPM range");
                tempoPoints[beat] = {beat, bpm, 1.0f, {}};
            }
            if (meter && message.isTimeSignatureMetaEvent()) {
                int numerator, denominator;
                message.getTimeSignatureInfo(numerator, denominator);
                require(numerator >= 1 && numerator <= 32 && denominator >= 1 && denominator <= 16,
                    "MIDI time signature exceeds supported 1..32 / 1..16 range");
                meterPoints[beat] = {beat, numerator, denominator, false};
            }
        }
        if (!part.channels.empty()) parts.push_back(std::move(part));
    }
    require(!parts.empty(), "MIDI file contains no channel events");
    require(te::getAudioTracks(edit).size() + (int)parts.size() <= 512, "MIDI import exceeds the 512-track project limit");
    auto tempos = readTempoPoints(edit.tempoSequence);
    auto meters = readMeterPoints(edit.tempoSequence);
    if (tempo) {
        std::erase_if(tempos, [start](const auto& point) { return point.beat >= start; });
        if (!tempos.empty() && tempos.back().curve != 1.0f)
            tempos.back().endBpm = edit.tempoSequence.getBpmAt(beatTime(edit, start));
        for (const auto& [_, point] : tempoPoints) { auto shifted = point; shifted.beat += start; tempos.push_back(shifted); }
    }
    if (meter) {
        std::erase_if(meters, [start](const auto& point) { return point.beat >= start; });
        for (const auto& [_, point] : meterPoints) { auto shifted = point; shifted.beat += start; meters.push_back(shifted); }
    }
    require(tempos.size() <= maxTimelinePoints && meters.size() <= maxTimelinePoints, "MIDI tempo/meter map exceeds 512 points");
    for (size_t i = 1; i < meters.size(); ++i)
        require(meters[i].beat - meters[i - 1].beat >= midiTick - timelineEpsilon, "MIDI time signatures must be at least 1/960 beat apart");
    const auto prospective = makeTempoSequence(tempos, meters);
    require(prospective.toTime(te::BeatPosition::fromBeats(start + length)) < te::Edit::getMaximumEditEnd(), "MIDI import exceeds the project time limit");
    if (tempo || meter) {
        for (auto* track : te::getAudioTracks(edit)) require(!isFrozenTrack(*track), "Unfreeze tracks before importing tempo or meter");
        validateHarmony(readHarmony(edit), prospective);
    }
    // All file, geometry and map validation precedes the first edit. The caller
    // owns the single Session::request transaction, including tracks and maps.
    if (tempo || meter) {
        auto& transport = edit.getTransport();
        const auto before = transport.getPosition(), startBefore = transport.startPosition.get();
        const auto playheadBeat = edit.tempoSequence.toBeats(before);
        te::EditTimecodeRemapperSnapshot remap;
        remap.savePreChangeState(edit);
        if (tempo) replaceTempoPoints(edit, tempos);
        if (meter) replaceMeterPoints(edit, meters);
        remap.remapEdit(edit);
        const auto after = edit.tempoSequence.toTime(playheadBeat), startAfter = transport.startPosition.get();
        if (before != after || startBefore != startAfter)
            edit.getUndoManager().perform(new CallbackAction([&transport, after, startAfter] {
                transport.startPosition = startAfter; transport.setPosition(after);
            }, [&transport, before, startBefore] {
                transport.startPosition = startBefore; transport.setPosition(before);
            }));
    }
    Array<var> tracks, clips;
    for (auto& part : parts) {
        const auto added = session.execute("track.add", object({{"kind", "instrument"}, {"name", part.name.isEmpty() ? "MIDI" : part.name}}));
        const auto trackId = added["trackId"].toString();
        auto* track = session.track(trackId);
        tracks.add(trackId);
        for (int channel : part.channels) {
            auto clip = track->insertMIDIClip(part.name + (part.channels.size() > 1 ? " ch " + String(channel) : String()),
                {beatTime(edit, start), beatTime(edit, start + length)}, nullptr);
            require(clip != nullptr, "Cannot create imported MIDI clip");
            clip->setMidiChannel(te::MidiChannel(channel));
            MidiMessageSequence channelEvents;
            for (const auto* event : part.sequence)
                if (event->message.isForChannel(channel)
                    || (event->message.isSysEx() && channel == *part.channels.begin()))
                    channelEvents.addEvent(event->message);
            matchFileNotes(channelEvents);
            clip->getSequence().importMidiSequence(channelEvents, nullptr, {}, &edit.getUndoManager());
            std::map<std::tuple<double, int, int>, std::deque<int>> releases;
            for (const auto* event : channelEvents)
                if (event->message.isNoteOn() && event->noteOffObject)
                    releases[{event->message.getTimeStamp(), event->message.getNoteNumber(), event->message.getVelocity()}]
                        .push_back(event->noteOffObject->message.getVelocity());
            for (auto* note : clip->getSequence().getNotes()) {
                auto& values = releases[{note->getStartBeat().inBeats(), note->getNoteNumber(), note->getVelocity()}];
                if (!values.empty()) { note->setNoteOffVelocity(values.front(), &edit.getUndoManager()); values.pop_front(); }
            }
            clips.add(clip->itemID.toString());
        }
    }
    return object({{"trackIds", tracks}, {"clipIds", clips}, {"notes", noteCount},
        {"adoptedTempo", tempo}, {"adoptedTimeSignatures", meter}});
}
}
var exchangeMidi(Session& session, const String& method, const var& params) {
    if (method == "midi.import") return importMidi(session, params);
    require(method == "midi.export", "Unknown MIDI file command");
    return exportMidi(session, params);
}
}
