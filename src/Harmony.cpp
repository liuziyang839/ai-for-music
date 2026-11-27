#include "Harmony.h"
#include "DrumPattern.h"
#include "MultiPattern.h"
#include <cmath>
#include <string_view>
#include <vector>

namespace afm {
using namespace juce;
namespace {
const Identifier harmonyType("AFM_HARMONY"), chordType("AFM_CHORD"), keyType("AFM_KEY");
constexpr double maxBeat = 1000000.0;
constexpr int maxNotes = 10000;
constexpr const char* pitchNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

struct ChordQuality {
    const char* name;
    const char* suffix;
    te::Chord::ChordType type;
    Array<int> steps() const {
        if (type == te::Chord::customChord) return {0, 4, 7, 14}; // add9
        return te::Chord(type).getSteps();
    }
};
constexpr ChordQuality qualities[] = {
    {"major", "", te::Chord::majorTriad}, {"minor", "m", te::Chord::minorTriad},
    {"diminished", "dim", te::Chord::diminishedTriad}, {"augmented", "aug", te::Chord::augmentedTriad},
    {"sus2", "sus2", te::Chord::suspendedSecond}, {"sus4", "sus4", te::Chord::suspendedFourth},
    {"power", "5", te::Chord::powerChord}, {"sixth", "6", te::Chord::majorSixthChord},
    {"minor6", "m6", te::Chord::minorSixthChord}, {"dominant7", "7", te::Chord::dominatSeventhChord},
    {"major7", "maj7", te::Chord::majorSeventhChord}, {"minor7", "m7", te::Chord::minorSeventhChord},
    {"half_diminished7", "m7b5", te::Chord::halfDiminishedSeventhChord},
    {"diminished7", "dim7", te::Chord::diminishedSeventhChord}, {"minor_major7", "mMaj7", te::Chord::minorMajorSeventhChord},
    {"add9", "add9", te::Chord::customChord}, {"dominant9", "9", te::Chord::dominantNinthChord},
    {"major9", "maj9", te::Chord::majorNinthChord}, {"minor9", "m9", te::Chord::minorDominantNinthChord}
};

struct ScaleMode {
    const char* name;
    te::Scale::ScaleType type;
    Array<int> steps() const {
        if (std::string_view(name) == "off") return {};
        if (std::string_view(name) == "major_pentatonic") return {0, 2, 4, 7, 9};
        if (std::string_view(name) == "minor_pentatonic") return {0, 3, 5, 7, 10};
        return te::Scale(type).getSteps();
    }
};
constexpr ScaleMode scales[] = {
    {"off", te::Scale::major}, {"major", te::Scale::major}, {"minor", te::Scale::minor},
    {"harmonic_minor", te::Scale::harmonicMinor}, {"melodic_minor", te::Scale::melodicMinor},
    {"dorian", te::Scale::dorian}, {"phrygian", te::Scale::phrygian}, {"lydian", te::Scale::lydian},
    {"mixolydian", te::Scale::mixolydian}, {"locrian", te::Scale::locrian},
    {"major_pentatonic", te::Scale::major}, {"minor_pentatonic", te::Scale::minor}
};

const ChordQuality& quality(const String& name) {
    for (const auto& item : qualities) if (name == item.name) return item;
    throw std::runtime_error("Unknown chord quality");
}

const ScaleMode& scale(const String& name) {
    for (const auto& item : scales) if (name == item.name) return item;
    throw std::runtime_error("Unknown harmony scale");
}

int pc(int pitch) { return (pitch % 12 + 12) % 12; }

Array<var> pitchClasses(const Array<int>& steps, int root) {
    Array<var> result;
    for (const auto step : steps) result.addIfNotAlreadyThere(pc(root + step));
    return result;
}

String symbol(const HarmonyChord& chord) {
    return String(pitchNames[chord.root]) + quality(chord.quality).suffix
        + (chord.bass ? "/" + String(pitchNames[*chord.bass]) : String());
}

Array<int> voicing(const HarmonyChord& chord, int rootPitch) {
    auto notes = quality(chord.quality).steps();
    const auto lowest = notes[chord.inversion];
    for (int i = 0; i < notes.size(); ++i) {
        auto pitch = rootPitch + notes[i];
        // Place inverted chord tones above the chosen lowest tone, including
        // compound extensions whose pitch class can otherwise undercut it.
        if (i < chord.inversion)
            while (pitch < rootPitch + lowest) pitch += 12;
        notes.set(i, pitch);
    }
    std::sort(notes.begin(), notes.end());
    if (chord.bass && pc(notes[0]) != *chord.bass) {
        const auto low = notes[0] - 1;
        notes.insert(0, low - pc(low - *chord.bass));
    }
    require(notes[0] >= 0 && notes.getLast() <= 127, "Chord voicing falls outside the MIDI pitch range");
    return notes;
}

struct Part {
    String style = "chords";
    int octave = 4, velocity = 92;
    double step = 0.5, gate = 0.82;
};

Part readPart(const ValueTree& state) {
    return {state["style"].toString(), (int)state["octave"], (int)state["velocity"], (double)state["stepBeats"], (double)state["gate"]};
}

Part parsePart(const var& params, Part fallback = {}) {
    Part part = fallback;
    if (params.hasProperty("style")) {
        part.style = stringField(params, "style");
        require(part.style == "chords" || part.style == "bass" || part.style == "arp", "Harmony style must be chords, bass or arp");
        if (part.style == "bass" && fallback.style != "bass") part.octave = 2;
        if (part.style != "bass" && fallback.style == "bass") part.octave = 4;
    }
    if (params.hasProperty("octave")) part.octave = integerField(params, "octave", 0, 6);
    if (params.hasProperty("velocity")) part.velocity = integerField(params, "velocity", 1, 127);
    if (params.hasProperty("stepBeats")) part.step = numberField(params, "stepBeats", 0.0625, 4);
    if (params.hasProperty("gate")) part.gate = numberField(params, "gate", 0.1, 1);
    return part;
}

var describePart(const Part& part) {
    return object({{"style", part.style}, {"octave", part.octave}, {"velocity", part.velocity},
        {"stepBeats", part.step}, {"gate", part.gate}});
}

void linkPart(te::MidiClip& clip, const Part& part) {
    auto* undo = clip.getUndoManager();
    auto state = clip.state.getOrCreateChildWithName(harmonyPartType, undo);
    state.setProperty("style", part.style, undo);
    state.setProperty("octave", part.octave, undo);
    state.setProperty("velocity", part.velocity, undo);
    state.setProperty("stepBeats", part.step, undo);
    state.setProperty("gate", part.gate, undo);
}

Array<var> partNotes(const HarmonyMap& map, const Part& part, double start, double end) {
    Array<var> notes;
    const auto add = [&](int pitch, double from, double to) {
        if (to - from < 0.001 - timelineEpsilon) return;
        require(notes.size() < maxNotes, "Harmony part would exceed the MIDI note limit");
        notes.add(object({{"pitch", pitch}, {"startBeat", from - start}, {"lengthBeats", to - from}, {"velocity", part.velocity}}));
    };
    for (const auto& chord : map.chords) {
        if (chord.start >= end) break;
        const auto first = std::max(start, chord.start), last = std::min(end, chord.end);
        if (last <= first + timelineEpsilon) continue;
        const auto base = 12 * (part.octave + 1);
        const auto pitches = voicing(chord, base + chord.root);
        if (part.style == "chords") {
            for (const auto pitch : pitches) add(pitch, first, last);
            continue;
        }
        const auto bassPitch = base + chord.bass.value_or(pc(pitches[0]));
        const auto origin = chord.start - chord.phase;
        auto step = (int)std::floor((first - origin + timelineEpsilon) / part.step);
        for (;; ++step) {
            const auto at = origin + step * part.step;
            if (at >= last - timelineEpsilon) break;
            const auto pitch = part.style == "bass" ? bassPitch : pitches[step % pitches.size()];
            add(pitch, std::max(first, at), std::min(last, at + part.step * part.gate));
        }
    }
    return notes;
}

HarmonyChord readVoicing(const var& params) {
    HarmonyChord chord{.quality = stringField(params, "quality"), .start = 0, .end = 0,
                       .root = integerField(params, "root", 0, 11)};
    const auto count = quality(chord.quality).steps().size();
    if (params.hasProperty("inversion")) chord.inversion = integerField(params, "inversion", 0, count - 1);
    if (params.hasProperty("bass") && !params["bass"].isVoid()) chord.bass = integerField(params, "bass", 0, 11);
    return chord;
}

void validateRange(const te::Edit& edit, double start, double end) {
    require(end >= start + 0.001 - timelineEpsilon && end <= maxBeat
        && beatTime(edit, end) <= te::Edit::getMaximumEditEnd(), "Harmony range exceeds the project time limits");
}

void requireStopped(const te::Edit& edit) {
    require(!edit.getTransport().isPlaying() && !edit.getTransport().isRecording(), "Stop playback before editing harmony");
}

const HarmonyChord* chordAt(const HarmonyMap& map, double beat) {
    const auto next = std::upper_bound(map.chords.begin(), map.chords.end(), beat + timelineEpsilon,
        [](double at, const HarmonyChord& chord) { return at < chord.start; });
    if (next != map.chords.begin() && std::prev(next)->end > beat + timelineEpsilon) return &*std::prev(next);
    return nullptr;
}

std::vector<HarmonyChord> parseChords(const var& value, const std::vector<HarmonyChord>& previous) {
    const auto* items = value.getArray();
    require(items && items->size() <= maxTimelinePoints, "Use up to 512 harmony chords");
    std::vector<HarmonyChord> chords;
    std::set<String> ids;
    for (const auto& item : *items) {
        auto chord = readVoicing(item);
        chord.start = numberField(item, "startBeat", 0, maxBeat);
        chord.end = numberField(item, "endBeat", 0, maxBeat);
        if (item.hasProperty("id")) {
            chord.id = stringField(item, "id");
            const auto found = std::find_if(previous.begin(), previous.end(), [&](const auto& old) { return old.id == chord.id; });
            require(found != previous.end(), "Harmony chord ID is stale");
            if (std::abs(chord.start - found->start) < timelineEpsilon) chord.phase = found->phase;
        } else chord.id = Uuid().toString();
        require(ids.insert(chord.id).second, "Harmony chord IDs must be unique");
        chords.push_back(std::move(chord));
    }
    std::sort(chords.begin(), chords.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    return chords;
}

std::vector<HarmonyKey> parseKeys(const var& value) {
    const auto* items = value.getArray();
    require(items && items->size() <= maxTimelinePoints, "Use up to 512 harmony keys");
    std::vector<HarmonyKey> keys;
    for (const auto& item : *items) {
        const auto mode = stringField(item, "scale");
        scale(mode);
        keys.push_back({numberField(item, "beat", 0, maxBeat),
            item.hasProperty("root") || mode != "off" ? integerField(item, "root", 0, 11) : 0, mode});
    }
    std::sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.beat < b.beat; });
    return keys;
}
}

HarmonyMap readHarmony(const te::Edit& edit) {
    HarmonyMap map;
    for (const auto& item : edit.state.getChildWithName(harmonyType)) {
        if (item.hasType(chordType)) map.chords.push_back({item["id"].toString(), item["quality"].toString(),
            (double)item["startBeat"], (double)item["endBeat"], (double)item["phase"], (int)item["root"], (int)item["inversion"],
            item.hasProperty("bass") ? std::optional((int)item["bass"]) : std::nullopt});
        else if (item.hasType(keyType)) map.keys.push_back({(double)item["beat"], (int)item["root"], item["scale"].toString()});
    }
    return map;
}

std::vector<int> harmonyTones(const HarmonyChord& chord) {
    std::vector<int> tones;
    for (const auto step : quality(chord.quality).steps()) tones.push_back(pc(chord.root + step));
    if (chord.bass && std::find(tones.begin(), tones.end(), *chord.bass) == tones.end()) tones.push_back(*chord.bass);
    return tones;
}

std::optional<HarmonyChord> detectHarmonyChord(const std::vector<int>& pitches, double start, double end) {
    std::set<int> heard;
    for (const auto pitch : pitches) heard.insert(pc(pitch));
    if (heard.size() < 3) return {};
    std::optional<HarmonyChord> best;
    double bestScore = -1.e9;
    for (const auto& item : qualities) for (int root = 0; root < 12; ++root) {
        const HarmonyChord candidate{.quality = item.name, .start = start, .end = end, .root = root};
        const auto tones = harmonyTones(candidate);
        int matches = 0;
        for (const auto tone : tones) matches += heard.contains(tone);
        const auto score = 3. * matches - 2. * ((int)heard.size() - matches) - 2.5 * ((int)tones.size() - matches);
        if (score > bestScore) { bestScore = score; best = candidate; }
    }
    return best;
}

void validateHarmony(const HarmonyMap& map, const te::tempo::Sequence& timeline) {
    require(map.chords.size() <= maxTimelinePoints && map.keys.size() <= maxTimelinePoints, "Harmony map would exceed 512 events per lane");
    const auto inTime = [&](double beat) {
        return beat <= maxBeat && timeline.toTime(te::BeatPosition::fromBeats(beat)) <= te::Edit::getMaximumEditEnd();
    };
    double previousEnd = 0;
    for (const auto& chord : map.chords) {
        require(chord.start >= previousEnd - timelineEpsilon, "Harmony chords cannot overlap");
        require(chord.end > chord.start + timelineEpsilon && inTime(chord.end), "Harmony chord exceeds the timeline limits");
        previousEnd = chord.end;
    }
    double previousKey = -1;
    for (const auto& key : map.keys) {
        require(key.beat >= previousKey + midiTick - timelineEpsilon, "Harmony key changes must be at least one MIDI tick apart");
        require(inTime(key.beat), "Harmony key exceeds the timeline limits");
        previousKey = key.beat;
    }
}

void setHarmony(te::Edit& edit, const HarmonyMap& map, UndoManager* undo) {
    auto previous = edit.state.getChildWithName(harmonyType);
    if (previous.isValid()) edit.state.removeChild(previous, undo);
    if (map.chords.empty() && map.keys.empty()) return;
    ValueTree state(harmonyType);
    for (const auto& chord : map.chords) {
        auto item = te::createValueTree(chordType, "id", chord.id, "quality", chord.quality, "root", chord.root,
            "inversion", chord.inversion, "startBeat", chord.start, "endBeat", chord.end);
        if (chord.bass) item.setProperty("bass", *chord.bass, nullptr);
        if (chord.phase > timelineEpsilon) item.setProperty("phase", chord.phase, nullptr);
        state.appendChild(item, nullptr);
    }
    for (const auto& key : map.keys)
        state.appendChild(te::createValueTree(keyType, "beat", key.beat, "root", key.root, "scale", key.scale), nullptr);
    edit.state.appendChild(state, undo);
}

var harmonySnapshot(const te::Edit& edit, bool catalog) {
    Array<var> chords, keys;
    const auto map = readHarmony(edit);
    for (const auto& chord : map.chords) {
        auto pitches = pitchClasses(quality(chord.quality).steps(), chord.root);
        if (chord.bass) pitches.addIfNotAlreadyThere(*chord.bass);
        chords.add(object({{"id", chord.id}, {"startBeat", chord.start}, {"endBeat", chord.end},
            {"root", chord.root}, {"quality", chord.quality}, {"inversion", chord.inversion},
            {"bass", chord.bass ? var(*chord.bass) : var()}, {"symbol", symbol(chord)}, {"pitchClasses", pitches}}));
    }
    for (const auto& key : map.keys)
        keys.add(object({{"beat", key.beat}, {"root", key.root}, {"scale", key.scale},
            {"pitchClasses", pitchClasses(scale(key.scale).steps(), key.root)}}));
    auto result = object({{"chords", chords}, {"keys", keys}});
    if (catalog) {
        Array<var> names, modes;
        for (const auto& item : qualities) names.add(object({{"id", item.name}, {"suffix", item.suffix}, {"toneCount", item.steps().size()}}));
        for (const auto& item : scales) modes.add(String(item.name));
        result.getDynamicObject()->setProperty("qualities", names);
        result.getDynamicObject()->setProperty("scales", modes);
    }
    return result;
}

var harmonyPartSnapshot(const te::Clip& clip) {
    const auto state = clip.state.getChildWithName(harmonyPartType);
    return state.isValid() ? describePart(readPart(state)) : var();
}

std::optional<Array<var>> planLinkedHarmony(const te::Clip& clip, double start, double end) {
    const auto state = clip.state.getChildWithName(harmonyPartType);
    if (!state.isValid()) return {};
    requireStopped(clip.edit);
    validateRange(clip.edit, start, end);
    require(end - start <= 4096 + timelineEpsilon, "Harmony part can be at most 4096 beats long");
    return partNotes(readHarmony(clip.edit), readPart(state), start, end);
}

void replaceHarmonyNotes(te::MidiClip& clip, const Array<var>& notes) {
    const auto current = visibleNotes(clip);
    if (clip.getPosition().offset == te::TimeDuration() && clip.getSequence().getNumNotes() == notes.size() && current.size() == notes.size()
        && std::equal(current.begin(), current.end(), notes.begin(), [](const auto& a, const auto& b) {
            return (int)a["pitch"] == (int)b["pitch"] && (int)a["velocity"] == (int)b["velocity"]
                && std::abs((double)a["startBeat"] - (double)b["startBeat"]) < timelineEpsilon
                && std::abs((double)a["lengthBeats"] - (double)b["lengthBeats"]) < timelineEpsilon;
        })) return;
    replaceMidiNotes(clip, notes);
}

void refreshVersionHarmony(te::MidiClip& clip) {
    const auto link = clip.state.getChildWithName(harmonyPartType);
    if (link.isValid())
        replaceHarmonyNotes(clip, partNotes(readHarmony(clip.edit), readPart(link), clip.getStartBeat().inBeats(), clip.getEndBeat().inBeats()));
}

void applyHarmonyMap(te::Edit& edit, const HarmonyMap& next) {
    requireStopped(edit);
    validateHarmony(next, edit.tempoSequence.getInternalSequence());
    const auto previous = readHarmony(edit);
    std::vector<std::pair<te::MidiClip*, Array<var>>> updates;
    if (next.chords != previous.chords) for (auto* track : te::getAudioTracks(edit)) {
        for (const auto& archived : frozenSource(*track))
            require(!archived.getChildWithName(harmonyPartType).isValid(), "Unfreeze the harmony part before editing chords");
        for (auto* clip : track->getClips()) {
            auto* midi = dynamic_cast<te::MidiClip*>(clip);
            auto link = clip->state.getChildWithName(harmonyPartType);
            if (!midi || !link.isValid()) continue;
            updates.emplace_back(midi, partNotes(next, readPart(link), midi->getStartBeat().inBeats(), midi->getEndBeat().inBeats()));
        }
    }
    if (next.chords != previous.chords || next.keys != previous.keys) {
        setHarmony(edit, next, &edit.getUndoManager());
        for (const auto& [clip, notes] : updates) replaceHarmonyNotes(*clip, notes);
    }
}

var Session::executeHarmony(const String& method, const var& p) {
    if (method == "harmony.get") return harmonySnapshot(*edit, true);
    const auto map = readHarmony(*edit);
    if (method == "harmony.replace") {
        requireStopped(*edit);
        require(p.hasProperty("chords") || p.hasProperty("keys"), "Provide a chord map or a key map");
        auto next = map;
        if (p.hasProperty("chords")) next.chords = parseChords(p["chords"], map.chords);
        if (p.hasProperty("keys")) next.keys = parseKeys(p["keys"]);
        applyHarmonyMap(*edit, next);
        return harmonySnapshot(*edit);
    }
    if (method == "harmony.audition") {
        requireStopped(*edit);
        auto* target = track(stringField(p, "trackId"));
        require(!isMixerTrack(*target) && isInstrumentTrack(*target), "Choose an instrument track to audition harmony");
        requireEditableClips(*target);
        // {stop: true} silences the previous audition; {pitches: [...]} plays an explicit voicing
        // (the chord assistant voice-leads its ideas so auditioning a progression sounds connected).
        if (p.hasProperty("stop") && boolField(p, "stop")) {
            target->turnOffGuideNotes(te::MidiChannel(1));
            return object({{"pitches", Array<var>()}});
        }
        const auto part = parsePart(p);
        std::vector<int> pitches;
        if (p.hasProperty("pitches")) {
            const auto* items = p["pitches"].getArray();
            require(items != nullptr && !items->isEmpty() && items->size() <= 12, "pitches must be an array of 1 to 12 MIDI notes");
            for (const auto& item : *items) {
                require(item.isInt() || item.isDouble(), "pitches must be MIDI note numbers");
                const auto value = static_cast<double>(item);
                require(value >= 0 && value <= 127 && value == std::floor(value), "pitches must be MIDI note numbers 0 to 127");
                pitches.push_back(static_cast<int>(value));
            }
        } else {
            const auto chord = readVoicing(p);
            for (const auto pitch : voicing(chord, 12 * (part.octave + 1) + chord.root)) pitches.push_back(pitch);
        }
        stopTakePreview();
        edit->getTransport().ensureContextAllocated();
        target->turnOffGuideNotes(te::MidiChannel(1));
        Array<var> played;
        for (const auto pitch : pitches) {
            target->playGuideNote(pitch, te::MidiChannel(1), part.velocity, false, true, true);
            played.add(pitch);
        }
        return object({{"pitches", played}});
    }
    if (method == "harmony.preview" || method == "harmony.generate") {
        const auto start = numberField(p, "startBeat", 0, maxBeat), end = numberField(p, "endBeat", 0, maxBeat);
        validateRange(*edit, start, end);
        require(end - start <= 4096 + timelineEpsilon, "Harmony part can be at most 4096 beats long");
        const auto part = parsePart(p);
        const auto notes = partNotes(map, part, start, end);
        if (method == "harmony.preview") return object({{"startBeat", start}, {"endBeat", end}, {"part", describePart(part)}, {"notes", notes}});
        requireStopped(*edit);
        require(end - start >= 0.0625 - timelineEpsilon, "New harmony parts need at least 1/16 of a beat");
        require(!notes.isEmpty(), "No harmony notes fall in this range");
        auto* target = track(stringField(p, "trackId"));
        require(!isMixerTrack(*target) && isInstrumentTrack(*target), "Choose an instrument track for the harmony part");
        requireEditableClips(*target);
        for (auto* existing : target->getClips())
            require(existing->getEndBeat().inBeats() <= start + timelineEpsilon
                || existing->getStartBeat().inBeats() >= end - timelineEpsilon, "Harmony part would overlap an existing clip");
        const auto linked = !p.hasProperty("linked") || boolField(p, "linked");
        const auto channel = p.hasProperty("midiChannel") ? integerField(p, "midiChannel", 1, 16) : 1;
        const auto name = p.hasProperty("name") ? stringField(p, "name").trim().substring(0, 128)
            : part.style == "bass" ? String::fromUTF8("和弦贝斯") : part.style == "arp" ? String::fromUTF8("和弦琶音") : String::fromUTF8("和弦铺底");
        auto clip = target->insertMIDIClip(name, {beatTime(*edit, start), beatTime(*edit, end)}, nullptr);
        require(clip != nullptr, "Could not create harmony part");
        clip->setMidiChannel(te::MidiChannel(channel));
        if (linked) linkPart(*clip, part);
        replaceMidiNotes(*clip, notes);
        return object({{"clipId", clip->itemID.toString()}, {"noteCount", notes.size()}, {"linked", linked}});
    }

    requireStopped(*edit);
    const auto id = stringField(p, "clipId");
    auto* cell = method == "harmony.stamp" ? sceneClip(id) : nullptr;
    auto* clip = cell ? dynamic_cast<te::MidiClip*>(cell) : midiClip(id);
    require(clip != nullptr, "MIDI clip required");
    auto* owner = dynamic_cast<te::AudioTrack*>(clip->getTrack());
    if (owner) requireEditableClips(*owner);
    const auto link = clip->state.getChildWithName(harmonyPartType);
    if (method == "harmony.detach" || method == "harmony.part_set") {
        require(link.isValid(), "MIDI clip does not follow harmony");
        if (method == "harmony.detach") {
            clip->state.removeChild(link, clip->getUndoManager());
            return true;
        }
        const auto part = parsePart(p, readPart(link));
        const auto notes = partNotes(map, part, clip->getStartBeat().inBeats(), clip->getEndBeat().inBeats());
        linkPart(*clip, part);
        replaceHarmonyNotes(*clip, notes);
        return object({{"clipId", id}, {"noteCount", notes.size()}, {"linked", true}});
    }
    require(method == "harmony.stamp", "Unknown harmony command");
    require(!clip->state.getChildWithName("AFM_PLAYER").isValid(), "请先转为 MIDI，再编辑演奏员音符");
    require(!link.isValid(), "Detach the harmony part before editing its notes");
    require(!clip->state.hasProperty(drumPatternProperty), "Detach the drum pattern before editing its MIDI notes");
    require(!clip->isLooping(), "Stamp chords into a non-looped MIDI clip");
    const auto length = clipLength(*clip);
    const auto at = numberField(p, "startBeat", 0, length);
    const auto duration = numberField(p, "lengthBeats", 0.001, length);
    require(at + duration <= length + timelineEpsilon, "Chord stamp extends beyond the MIDI clip");
    const auto pitch = integerField(p, "pitch", 0, 127);
    const auto velocity = p.hasProperty("velocity") ? integerField(p, "velocity", 1, 127) : 100;
    const auto fromTrack = !p.hasProperty("quality");
    require(!cell || !fromTrack, "Choose an explicit chord for a scene cell");
    Array<int> pitches;
    if (fromTrack) {
        const auto* chord = chordAt(map, clip->getStartBeat().inBeats() + at);
        require(chord != nullptr, "No chord at the stamp position");
        pitches = voicing(*chord, pitch - pc(pitch) + chord->root);
    } else {
        auto params = object({{"root", pc(pitch)}, {"quality", p["quality"]}});
        for (const auto* field : {"inversion", "bass"})
            if (p.hasProperty(field)) params.getDynamicObject()->setProperty(field, p[field]);
        pitches = voicing(readVoicing(params), pitch);
    }
    const auto start = at + clip->getOffsetInBeats().inBeats();
    auto& sequence = clip->getSequence();
    for (const auto* existing : sequence.getNotes())
        if (std::abs(existing->getStartBeat().inBeats() - start) < timelineEpsilon) pitches.removeFirstMatchingValue(existing->getNoteNumber());
    require(sequence.getNumNotes() + pitches.size() <= maxNotes, "Chord stamp would exceed the MIDI note limit");
    for (const auto note : pitches) sequence.addNote(note, te::BeatPosition::fromBeats(start),
        te::BeatDuration::fromBeats(duration), velocity, 0, clip->getUndoManager());
    if (clip->state.hasProperty(patternProperty)) syncPatternClipEdits(*clip);
    return object({{"clipId", id}, {"noteCount", pitches.size()}});
}
}
