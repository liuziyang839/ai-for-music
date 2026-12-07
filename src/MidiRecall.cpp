#include "Commands.h"
#include <array>
#include <bitset>

namespace afm {
namespace {
using Position = te::TransportControl::MidiRecallPosition;
constexpr double retentionSeconds = 180.0;
constexpr double phraseGapSeconds = 2.5;
constexpr double beatEpsilon = 1e-6;
constexpr int maxPhraseLaps = 64;
constexpr size_t maxHistoryEvents = 32768;
constexpr size_t maxPerformances = 12;

double wallSeconds() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

struct Event {
    te::EditItemID track;
    Position position;
    std::array<uint8_t, 3> data{};
    int size;
    int64_t serial = 0;

    juce::MidiMessage message(double at = 0) const { return {data.data(), size, at}; }
};

int cycleLap(const Position& p, double beat) {
    return p.loopEnd > p.loopStart
        ? juce::jmax(0, (int)std::floor((beat - p.loopStart) / (p.loopEnd - p.loopStart) + 1e-9))
        : 0;
}

struct Performance {
    std::vector<const Event*> events;
    std::bitset<16 * 128> held;
    int notes = 0;

    String id() const { return String(events.front()->serial); }
    const Position& start() const { return events.front()->position; }
    const Position& end() const { return events.back()->position; }
    String mode() const { return start().loopEnd > start().loopStart ? "cycle" : start().playing ? "timeline" : "cursor"; }

    bool continues(const Event& event) const {
        const auto& a = end();
        const auto& b = event.position;
        return a.playing == b.playing && a.playbackRun == b.playbackRun && a.noteExpression == b.noteExpression
            && b.streamSeconds >= a.streamSeconds - beatEpsilon
            && (!b.playing || (a.tempoKey == b.tempoKey && a.loopStart == b.loopStart && a.loopEnd == b.loopEnd
                && b.beat >= a.beat - beatEpsilon
                && cycleLap(b, b.beat) - cycleLap(start(), start().beat) < maxPhraseLaps))
            && (held.any() || b.wallSeconds - a.wallSeconds < phraseGapSeconds);
    }

    void add(const Event& event) {
        events.push_back(&event);
        const auto m = event.message();
        if (m.isNoteOnOrOff()) {
            const auto index = (size_t)((m.getChannel() - 1) * 128 + m.getNoteNumber());
            held.set(index, m.isNoteOn());
            if (m.isNoteOn()) ++notes;
        } else if (m.isAllNotesOff() || m.isAllSoundOff()) {
            const auto index = (size_t)((m.getChannel() - 1) * 128);
            for (size_t i = index; i < index + 128; ++i) held.reset(i);
        }
    }
};

struct Pass {
    juce::MidiMessageSequence messages;
    double first = std::numeric_limits<double>::infinity(), last = 0;

    void add(juce::MidiMessage m, double beat) {
        const bool noteOff = m.isNoteOff();
        m.setTimeStamp(beat);
        messages.addEvent(std::move(m));
        first = std::min(first, beat);
        last = std::max(last, beat + (noteOff ? 0.0 : beatEpsilon));
    }
};

struct Lane {
    int channel;
    double start, end;
    std::map<int, Pass> passes;
};

struct RecallPlan {
    String id, mode;
    te::EditItemID track;
    juce::int64 revision;
    double created;
    bool expression, closedNotes = false;
    std::vector<Lane> lanes;
};

RecallPlan planPerformance(te::Edit& edit, const Performance& performance, te::EditItemID track,
                           double anchor, juce::int64 revision, double now) {
    const auto& origin = performance.start();
    const auto mode = performance.mode();
    const bool cycle = mode == "cycle";
    const auto anchorTime = beatTime(edit, anchor);
    const auto anchorStream = origin.streamSeconds;
    const auto toBeat = [&](const Position& position) {
        return origin.playing ? position.beat : timeBeat(edit, anchorTime + te::TimeDuration::fromSeconds(
            std::max(0.0, position.streamSeconds - anchorStream)));
    };
    RecallPlan plan{juce::Uuid().toString(), mode, track, revision, now, origin.noteExpression};
    std::map<int, std::map<int, Pass>> lanes;
    const auto period = origin.loopEnd - origin.loopStart;
    const auto firstLap = cycleLap(origin, origin.beat);
    const auto passFor = [&](const juce::MidiMessage& m, int lap) -> Pass& {
        return lanes[plan.expression ? 1 : m.getChannel()][lap - firstLap];
    };
    const auto placeNote = [&](const juce::MidiMessage& on, const juce::MidiMessage& off, double end) {
        const double begin = on.getTimeStamp();
        end = std::max(end, begin + beatEpsilon * 2);
        if (cycle) end = std::min(end, origin.loopStart + (firstLap + maxPhraseLaps) * period);
        for (int lap = cycleLap(origin, begin); lap <= cycleLap(origin, end); ++lap) {
            const double shift = cycle ? lap * period : 0.0;
            const double start = cycle ? std::max(origin.loopStart, begin - shift) : begin;
            const double stop = cycle ? std::min(origin.loopEnd, end - shift) : end;
            if (stop - start <= beatEpsilon) continue;
            auto& pass = passFor(on, lap);
            pass.add(on, start);
            pass.add(off, stop);
        }
    };

    std::map<int, juce::MidiMessage> sounding;
    const auto release = [&](auto key, const juce::MidiMessage& off, double beat) {
        if (auto note = sounding.find(key); note != sounding.end()) {
            placeNote(note->second, off, beat);
            sounding.erase(note);
        }
    };
    for (const auto* event : performance.events) {
        const double beat = toBeat(event->position);
        const auto m = event->message(beat);
        const int channel = m.getChannel(), key = (channel - 1) * 128 + event->data[1];
        if (m.isNoteOn()) {
            release(key, juce::MidiMessage::noteOff(channel, m.getNoteNumber()), beat);
            sounding.emplace(key, m);
        } else if (m.isNoteOff()) {
            release(key, m, beat);
        } else {
            if (m.isAllNotesOff() || m.isAllSoundOff()) {
                for (auto it = sounding.lower_bound((channel - 1) * 128); it != sounding.end() && it->first < channel * 128;) {
                    const auto note = it++;
                    placeNote(note->second, juce::MidiMessage::noteOff(channel, note->second.getNoteNumber()), beat);
                    sounding.erase(note);
                }
            }
            const int lap = cycleLap(origin, beat);
            const double at = cycle ? juce::jlimit(origin.loopStart, origin.loopEnd - beatEpsilon, beat - lap * period) : beat;
            passFor(m, lap).add(m, at);
        }
    }
    if (!sounding.empty()) {
        plan.closedNotes = true;
        const double last = toBeat(performance.end());
        const double extension = juce::jlimit(0.05, 2.0, now - performance.end().wallSeconds);
        const auto end = timeBeat(edit, beatTime(edit, last) + te::TimeDuration::fromSeconds(extension));
        for (const auto& [key, on] : sounding)
            placeNote(on, juce::MidiMessage::noteOff(on.getChannel(), on.getNoteNumber()), end);
    }
    for (auto& [channel, passes] : lanes) {
        Lane lane{channel, std::numeric_limits<double>::infinity(), 0, std::move(passes)};
        for (const auto& [lap, pass] : lane.passes) {
            lane.start = std::min(lane.start, pass.first);
            lane.end = std::max(lane.end, pass.last);
        }
        if (cycle) {
            lane.start = origin.loopStart;
            lane.end = origin.loopEnd;
        } else {
            lane.end = std::max(lane.end, lane.start + 1.0 / 960.0);
        }
        require(lane.start >= 0 && beatTime(edit, lane.end) <= te::Edit::getMaximumEditEnd(),
            "MIDI recall placement exceeds the project time limit");
        plan.lanes.push_back(std::move(lane));
    }
    require(!plan.lanes.empty(), "There is no playable MIDI to recover");
    return plan;
}

var describePlan(RecallPlan& plan, te::AudioTrack& track) {
    juce::Array<var> clips;
    for (auto& lane : plan.lanes) {
        juce::Array<var> passes, overlaps;
        for (auto& [lap, pass] : lane.passes) {
            pass.messages.updateMatchedPairs();
            juce::Array<var> notes;
            int noteCount = 0, controllerCount = 0;
            for (int i = 0; i < pass.messages.getNumEvents(); ++i) {
                const auto* event = pass.messages.getEventPointer(i);
                const auto& m = event->message;
                if (m.isNoteOn() && event->noteOffObject) {
                    ++noteCount;
                    if (notes.size() < 128)
                        notes.add(object({{"pitch", m.getNoteNumber()}, {"beat", m.getTimeStamp()},
                            {"length", event->noteOffObject->message.getTimeStamp() - m.getTimeStamp()}, {"velocity", (int)m.getVelocity()}}));
                } else if (!m.isNoteOnOrOff()) ++controllerCount;
            }
            passes.add(object({{"lap", lap + 1}, {"notes", notes}, {"noteCount", noteCount}, {"controllerCount", controllerCount}}));
        }
        const te::TimeRange time{beatTime(track.edit, lane.start), beatTime(track.edit, lane.end)};
        for (const auto* clip : track.getClips())
            if (clip->getPosition().time.overlaps(time)) overlaps.add(clip->itemID.toString());
        clips.add(object({{"channel", lane.channel}, {"startBeat", lane.start}, {"endBeat", lane.end},
            {"passes", passes}, {"overlapClipIds", overlaps}}));
    }
    return clips;
}
}

class MidiRecall {
public:
    MidiRecall() { pending.reserve(8192); drained.reserve(8192); }

    void push(te::EditItemID track, const Position& position, const juce::MidiMessage& message) {
        const juce::SpinLock::ScopedTryLockType lock(inboxLock);
        if (!lock.isLocked() || pending.size() == pending.capacity()) {
            dropped = true;
            return;
        }
        Event event{track, position, {}, message.getRawDataSize()};
        std::copy_n(message.getRawData(), event.size, event.data.begin());
        if (position.channelOverride > 0 && !position.noteExpression)
            event.data[0] = (uint8_t)((event.data[0] & 0xf0) | (position.channelOverride - 1));
        pending.push_back(event);
    }

    void collect(double now) {
        {
            const juce::SpinLock::ScopedLockType lock(inboxLock);
            pending.swap(drained);
        }
        if (dropped.exchange(false)) lastDrop = now;
        for (auto& event : drained) {
            event.serial = ++serial;
            history.push_back(event);
        }
        drained.clear();
        while (!history.empty() && (history.size() > maxHistoryEvents || history.front().position.wallSeconds < now - retentionSeconds))
            history.pop_front();
    }

    std::vector<Performance> recent(te::EditItemID track, double now) {
        collect(now);
        std::map<int64_t, size_t> latestByDevice;
        std::vector<Performance> result;
        for (const auto& event : history) {
            if (event.track != track) continue;
            auto [it, isNew] = latestByDevice.try_emplace(event.position.deviceKey, result.size());
            if (isNew || !result[it->second].continues(event)) {
                it->second = result.size();
                result.emplace_back();
            }
            result[it->second].add(event);
        }
        std::erase_if(result, [](const auto& performance) { return performance.notes == 0; });
        std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
            return a.events.back()->serial > b.events.back()->serial;
        });
        if (result.size() > maxPerformances) result.resize(maxPerformances);
        return result;
    }

    std::deque<RecallPlan> plans;
    bool hasDropped(double now) const { return lastDrop >= now - retentionSeconds; }
    const std::deque<Event>& events() const { return history; }

private:
    juce::SpinLock inboxLock;
    std::atomic<bool> dropped{false};
    double lastDrop = -std::numeric_limits<double>::infinity();
    std::vector<Event> pending, drained;
    std::deque<Event> history;
    int64_t serial = 0;
};

void Session::prepareMidiRecall() {
    midiRecall = std::make_shared<MidiRecall>();
    edit->getTransport().midiRecallInput = [recall = midiRecall](auto track, const auto& position, const auto& message) {
        recall->push(track, position, message);
    };
}

void Session::collectMidiRecall() {
    if (midiRecall) midiRecall->collect(wallSeconds());
}

var Session::liveRecordedNotes(const juce::Array<te::AudioTrack*>& armed, double startBeat, double startWall) {
    // Notes played into armed instrument tracks since the take started, as [pitch, startBeat, endBeat|null, velocity];
    // a held note has no end yet. The recall history keeps 180 s, plenty for the live view of a take.
    auto result = object({});
    if (!midiRecall) return result;
    midiRecall->collect(wallSeconds());
    constexpr int maxNotes = 4000;
    for (auto* track : armed) {
        if (!isInstrumentTrack(*track)) continue;
        juce::Array<var> notes;
        std::map<int, std::pair<double, int>> held;
        for (const auto& event : midiRecall->events()) {
            if (event.track != track->itemID || !event.position.playing || event.position.wallSeconds < startWall) continue;
            const auto message = event.message();
            if (!message.isNoteOnOrOff() || event.position.beat < startBeat - beatEpsilon) continue;
            const int key = message.getChannel() * 128 + message.getNoteNumber();
            if (message.isNoteOn()) held[key] = {event.position.beat, (int)message.getVelocity()};
            else if (auto found = held.find(key); found != held.end()) {
                notes.add(juce::Array<var>{message.getNoteNumber(), found->second.first, event.position.beat, found->second.second});
                held.erase(found);
            }
        }
        for (const auto& [key, start] : held) notes.add(juce::Array<var>{key % 128, start.first, var(), start.second});
        if (notes.size() > maxNotes) notes.removeRange(0, notes.size() - maxNotes);
        if (!notes.isEmpty()) result.getDynamicObject()->setProperty(track->itemID.toString(), notes);
    }
    return result;
}

var Session::executeMidiRecall(const String& method, const var& p) {
    auto& transport = edit->getTransport();
    const double now = wallSeconds();
    auto& plans = midiRecall->plans;
    std::erase_if(plans, [&](const auto& plan) { return plan.revision != revision || plan.created < now - retentionSeconds; });
    if (method == "midi.recall_preview") {
        auto* target = track(stringField(p, "trackId"));
        require(!isMixerTrack(*target), "Choose a track with MIDI input");
        auto recent = midiRecall->recent(target->itemID, now);
        juce::Array<var> performances;
        for (const auto& performance : recent)
            performances.add(object({{"id", performance.id()}, {"mode", performance.mode()}, {"noteCount", performance.notes},
                {"ageSeconds", std::max(0.0, now - performance.end().wallSeconds)}}));
        auto result = object({{"trackId", target->itemID.toString()}, {"performances", performances},
            {"revision", revision}, {"droppedEvents", midiRecall->hasDropped(now)}});
        if (recent.empty()) return result;
        const auto id = p.hasProperty("performanceId") ? stringField(p, "performanceId") : recent.front().id();
        const auto found = std::find_if(recent.begin(), recent.end(), [&](const auto& entry) { return entry.id() == id; });
        require(found != recent.end(), "MIDI performance expired; preview the available history again");
        require(!p.hasProperty("anchorBeat") || found->mode() == "cursor", "Only stopped performances can be placed at a new beat");
        const double anchor = p.hasProperty("anchorBeat") ? numberField(p, "anchorBeat", 0, 1000000)
            : timeBeat(*edit, transport.getPosition());
        auto plan = planPerformance(*edit, *found, target->itemID, std::max(0.0, anchor), revision, now);
        auto* fields = result.getDynamicObject();
        fields->setProperty("previewId", plan.id);
        fields->setProperty("selectedId", id);
        fields->setProperty("mode", plan.mode);
        fields->setProperty("closedNotes", plan.closedNotes);
        fields->setProperty("clips", describePlan(plan, *target));
        if (plans.size() >= 8) plans.pop_front();
        plans.push_back(std::move(plan));
        return result;
    }

    require(!transport.isRecording(), "Stop recording before recovering MIDI");
    const auto id = stringField(p, "previewId");
    const auto found = std::find_if(plans.begin(), plans.end(), [&](const auto& plan) { return plan.id == id; });
    require(found != plans.end(), "MIDI recall preview expired or project changed; preview again");
    auto& plan = *found;
    auto* target = track(plan.track.toString());
    requireEditableClips(*target);
    juce::Array<var> clips;
    const auto type = plan.expression ? te::MidiList::NoteAutomationType::expression : te::MidiList::NoteAutomationType::none;
    for (auto& lane : plan.lanes) {
        const auto start = beatTime(*edit, lane.start);
        auto clip = target->insertMIDIClip(String::fromUTF8("回溯 · ") + target->getName(), {start, beatTime(*edit, lane.end)}, nullptr);
        require(clip != nullptr, "Could not create the recovered MIDI clip");
        clip->setMidiChannel(te::MidiChannel(lane.channel));
        clip->setMPEMode(plan.expression);
        bool first = true;
        for (const auto& [lap, pass] : lane.passes) {
            auto messages = pass.messages;
            for (int i = 0; i < messages.getNumEvents(); ++i) {
                auto& m = messages.getEventPointer(i)->message;
                m.setTimeStamp(beatTime(*edit, m.getTimeStamp()).inSeconds());
            }
            messages.updateMatchedPairs();
            if (first) clip->mergeInMidiSequence(messages, type);
            else clip->addTake(messages, type);
            if (plan.mode == "cycle" && lane.passes.size() > 1) {
                auto state = clip->getSequence().state;
                auto* undo = &edit->getUndoManager();
                state.setProperty("AFM_RECORD_LAP", lap + 1, undo);
                state.setProperty("AFM_CAPTURE_START_BEAT", pass.first - lane.start, undo);
                state.setProperty("AFM_CAPTURE_BEATS", std::min(pass.last, lane.end) - lane.start, undo);
            }
            first = false;
        }
        adoptMidiTakes(*clip);
        clips.add(clip->itemID.toString());
    }
    auto result = object({{"clipIds", clips}, {"trackId", plan.track.toString()}, {"mode", plan.mode}});
    plans.erase(found);
    return result;
}
}
