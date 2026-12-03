#include "Commands.h"
#include <map>
#include <set>

// tomi.export reads the current project and describes it as a TOMI composition
// (He, Xia & Wang, ISMIR 2025): Structure, Sections, Tracks, Clips,
// Transformations and Links. This is an independent implementation written for
// this host; it works from the same snapshot the UI receives.
//
// Sections come from markers; a marker name used more than once is one section
// node. Per section and track, the cell content is reduced to the shortest
// whole-bar period that repeats exactly, so a 2-bar loop over 8 bars becomes a
// 2-bar clip plus a looping transformation. Identical content anywhere in the
// song becomes one clip node, and identical rhythms one transformation node.

namespace afm {
using namespace juce;
namespace {
constexpr int stepsPerBar = 16;

struct NoteEvent {
    int pitch;
    int64 start, length; // in ticks of 1/960 beat
    int velocity;
    bool operator<(const NoteEvent& o) const {
        return std::tie(start, pitch, length, velocity) < std::tie(o.start, o.pitch, o.length, o.velocity);
    }
    bool operator==(const NoteEvent& o) const {
        return pitch == o.pitch && start == o.start && length == o.length && velocity == o.velocity;
    }
};
constexpr double ticksPerBeat = 960.0;
int64 ticks(double beats) { return (int64)std::llround(beats * ticksPerBeat); }

struct Placement {
    String file, label;
    bool reversed = false;
    double start = 0, length = 0, offset = 0, fileBeats = 0; // beats, relative to the section start
};

struct Occurrence {
    String name, markerId;
    double start = 0, end = 0;
    int bars = 1;
};

struct TrackInfo {
    var state;
    String id, name, tomiName, mode; // mode: midi, audio, drums
    std::map<int, var> pads;          // drum rack pads by note
};

String slug(const String& text) {
    String out;
    bool underscore = false;
    for (auto c : text.toLowerCase()) {
        if (CharacterFunctions::isLetterOrDigit(c) && c < 128) { out << String::charToString(c); underscore = false; }
        else if (!underscore && out.isNotEmpty()) { out << "_"; underscore = true; }
    }
    out = out.trimCharactersAtEnd("_");
    return out.isEmpty() ? String("item") : out.substring(0, 40);
}

String uniqueName(const String& base, std::set<String>& used) {
    auto name = base;
    for (int n = 2; used.count(name.toLowerCase()); ++n) name = base + "_" + String(n);
    used.insert(name.toLowerCase());
    return name;
}

String sectionType(const String& name) {
    const auto n = name.toLowerCase().removeCharacters(" -_");
    if (n.contains("intro") || n.contains(String::fromUTF8("前奏")) || n.contains(String::fromUTF8("引子"))) return "Intro";
    if (n.contains("prechorus") || n.contains("pre") || n.contains("build") || n.contains(String::fromUTF8("预副歌")) || n.contains(String::fromUTF8("导歌"))) return "PreChorus";
    if (n.contains("chorus") || n.contains("drop") || n.contains("hook") || n.contains(String::fromUTF8("副歌"))) return "Chorus";
    if (n.contains("bridge") || n.contains("break") || n.contains(String::fromUTF8("桥段")) || n.contains(String::fromUTF8("间奏"))) return "Bridge";
    if (n.contains("outro") || n.contains("ending") || n.contains(String::fromUTF8("尾奏")) || n.contains(String::fromUTF8("结尾"))) return "Outro";
    return "Verse";
}

// Filename words mapped to TOMI audio types. Earlier rows win.
const std::vector<std::pair<const char*, const char*>>& audioTypeWords() {
    static const std::vector<std::pair<const char*, const char*>> table{
        {"reversecymbal", "ReverseCymbal"}, {"revcymbal", "ReverseCymbal"}, {"subdrop", "SubDrop"}, {"sub_drop", "SubDrop"},
        {"sweepup", "SweepUp"}, {"upsweep", "SweepUp"}, {"uplifter", "SweepUp"}, {"sweepdown", "SweepDown"}, {"downsweep", "SweepDown"},
        {"downlifter", "SweepDown"}, {"riser", "Riser"}, {"uplift", "Riser"}, {"buildup", "BuildUp"}, {"build", "BuildUp"},
        {"impact", "Impact"}, {"boom", "Impact"}, {"fill", "DrumFill"}, {"breakbeat", "Breakbeat"}, {"break", "Breakbeat"},
        {"top", "DrumTop"}, {"808", "Bass808"}, {"kick", "Kick"}, {"bd", "Kick"}, {"snare", "Snare"}, {"sd", "Snare"},
        {"clap", "Clap"}, {"snap", "Snap"}, {"openhat", "OpenHihat"}, {"open", "OpenHihat"}, {"oh", "OpenHihat"},
        {"closedhat", "ClosedHihat"}, {"hihat", "ClosedHihat"}, {"hat", "ClosedHihat"}, {"hh", "ClosedHihat"},
        {"ride", "Rides"}, {"crash", "Cymbal"}, {"cymbal", "Cymbal"}, {"perc", "Percussion"}, {"shaker", "Percussion"},
        {"conga", "Percussion"}, {"bongo", "Percussion"}, {"tom", "Percussion"}, {"tamb", "Percussion"}, {"foley", "Foley"},
        {"drum", "DrumFull"}, {"beat", "DrumFull"}, {"vocal", "Vocal"}, {"vox", "Vocal"}, {"chant", "Vocal"},
        {"mutedguitar", "MutedGuitar"}, {"muted", "MutedGuitar"}, {"acoustic", "AcousticGuitar"}, {"guitar", "ElectricGuitar"},
        {"gtr", "ElectricGuitar"}, {"bassguitar", "BassGuitar"}, {"bass", "Bass"}, {"piano", "Keys"}, {"keys", "Keys"},
        {"rhodes", "Keys"}, {"organ", "Keys"}, {"string", "String"}, {"violin", "String"}, {"cello", "String"},
        {"horn", "Horn"}, {"brass", "Horn"}, {"trumpet", "Horn"}, {"sax", "Horn"}, {"arp", "Arp"}, {"stab", "Stab"},
        {"chord", "Keys"}, {"lead", "Melody"}, {"melody", "Melody"}, {"pluck", "Melody"}, {"synth", "Melody"},
        {"noise", "Noise"}, {"ambience", "Ambiance"}, {"ambiance", "Ambiance"}, {"atmos", "Ambiance"}, {"pad", "Texture"},
        {"texture", "Texture"}, {"drone", "Texture"}, {"fx", "Riser"}};
    return table;
}

StringArray filenameWords(const String& stem) {
    String spaced;
    juce_wchar previous = 0;
    for (auto c : stem) {
        if (CharacterFunctions::isUpperCase(c) && CharacterFunctions::isLowerCase(previous)) spaced << " ";
        spaced << String::charToString(CharacterFunctions::isLetterOrDigit(c) ? c : (juce_wchar)' ');
        previous = c;
    }
    auto words = StringArray::fromTokens(spaced.toLowerCase(), " ", "");
    words.removeEmptyStrings();
    return words;
}

String audioTypeFor(const String& stem, int drumNote, bool reversed) {
    const auto words = filenameWords(stem);
    const auto joined = words.joinIntoString("");
    for (const auto& [word, type] : audioTypeWords()) {
        const String w(word);
        if (words.contains(w) || (w.length() >= 5 && joined.contains(w))) {
            const String t(type);
            if (reversed && (t == "Melody" || t == "Keys" || t == "Texture")) return "ReversedSynth";
            if (reversed && t == "Vocal") return "ReversedVocal";
            if (reversed && t.contains("Guitar")) return "ReversedGuitar";
            if (reversed && t == "Cymbal") return "ReverseCymbal";
            return t;
        }
    }
    switch (drumNote) {
        case 35: case 36: return "Kick";
        case 38: case 40: return "Snare";
        case 39: return "Clap";
        case 42: case 44: return "ClosedHihat";
        case 46: return "OpenHihat";
        case 49: case 57: return "Cymbal";
        case 51: case 59: return "Rides";
        default: break;
    }
    if (drumNote >= 0) return "Percussion";
    return reversed ? "ReversedSynth" : "Texture";
}

var keywordsFor(const String& stem) {
    static const StringArray skip{"wav", "aif", "aiff", "flac", "mp3", "ogg", "loop", "loops", "one", "shot", "oneshot", "bpm",
        "maj", "min", "major", "minor", "the", "and", "of", "mix", "stereo", "mono", "dry", "wet", "full", "copy"};
    Array<var> out;
    for (const auto& word : filenameWords(stem)) {
        if (word.length() < 3 || word.containsOnly("0123456789") || skip.contains(word)) continue;
        if (word.length() <= 3 && word.containsAnyOf("0123456789")) continue;
        const auto title = word.substring(0, 1).toUpperCase() + word.substring(1);
        if (!out.contains(title)) out.add(title);
        if (out.size() >= 5) break;
    }
    return out;
}

std::vector<int> scaleSteps(const String& scale) {
    if (scale == "minor") return {0, 2, 3, 5, 7, 8, 10};
    if (scale == "dorian") return {0, 2, 3, 5, 7, 9, 10};
    if (scale == "phrygian") return {0, 1, 3, 5, 7, 8, 10};
    if (scale == "lydian") return {0, 2, 4, 6, 7, 9, 11};
    if (scale == "mixolydian") return {0, 2, 4, 5, 7, 9, 10};
    if (scale == "locrian") return {0, 1, 3, 5, 6, 8, 10};
    if (scale == "harmonic_minor") return {0, 2, 3, 5, 7, 8, 11};
    return {0, 2, 4, 5, 7, 9, 11};
}

int degreeOf(int pitchClass, int keyRoot, const std::vector<int>& steps) {
    const int rel = ((pitchClass - keyRoot) % 12 + 12) % 12;
    int best = 0;
    for (int i = 0; i < (int)steps.size(); ++i) if (steps[(size_t)i] <= rel) best = i;
    return best + 1;
}

// The shortest whole-bar period P (dividing bars) for which `same(P)` holds.
template <typename Same>
int shortestPeriod(int bars, Same same) {
    for (int p = 1; p < bars; ++p) if (bars % p == 0 && same(p)) return p;
    return bars;
}

String noteKey(const std::vector<NoteEvent>& notes) {
    String key;
    for (const auto& n : notes) key << n.pitch << ":" << n.start << ":" << n.length << ":" << n.velocity << ";";
    return key;
}

var actionArray(const std::vector<int>& steps) {
    Array<var> out;
    for (auto s : steps) out.add(s);
    return out;
}
}

var Session::executeTomiExport(const var& p) {
    const auto snap = snapshot();
    const bool includeEmpty = p.hasProperty("includeEmptyTracks") && boolField(p, "includeEmptyTracks");
    Array<var> warnings;

    // Time grid. TOMI assumes 4/4 with 16 steps per bar.
    double beatsPerBar = 4.0;
    if (const auto* sigs = snap["timeSignatureMap"].getArray(); sigs && !sigs->isEmpty()) {
        const auto first = (*sigs)[0];
        if (first.hasProperty("numerator") && first.hasProperty("denominator"))
            beatsPerBar = 4.0 * (double)first["numerator"] / (double)first["denominator"];
        if (sigs->size() > 1) warnings.add("Time signature changes are not represented; the first signature is used throughout");
    }
    if (std::abs(beatsPerBar - 4.0) > 1e-6) warnings.add("TOMI assumes 4/4; steps are still 16 per bar");
    const double stepBeats = beatsPerBar / stepsPerBar;

    int keyRoot = 0;
    String keyScale = "major";
    if (const auto* keys = snap["harmony"]["keys"].getArray(); keys && !keys->isEmpty()) {
        keyRoot = (int)(*keys)[0]["root"];
        keyScale = (*keys)[0]["scale"].toString();
    }
    const auto steps = scaleSteps(keyScale);

    // Tracks.
    std::vector<TrackInfo> tracks;
    std::set<String> usedNames;
    double songEnd = 0;
    if (const auto* list = snap["tracks"].getArray()) for (const auto& t : *list) {
        const auto kind = t["kind"].toString();
        if (kind != "audio" && kind != "instrument") continue;
        TrackInfo info;
        info.state = t;
        info.id = t["id"].toString();
        info.name = t["name"].toString();
        if (const auto* pads = t["drumRack"]["pads"].getArray(); pads && !pads->isEmpty()) {
            info.mode = "drums";
            for (const auto& pad : *pads) info.pads[(int)pad["note"]] = pad;
        } else info.mode = kind == "instrument" ? "midi" : "audio";
        bool hasClips = false;
        if (const auto* clips = t["clips"].getArray()) for (const auto& c : *clips) {
            hasClips = true;
            songEnd = std::max(songEnd, (double)c["startBeat"] + (double)c["lengthBeats"]);
        }
        if (!hasClips && !includeEmpty) continue;
        auto base = slug(info.name);
        if (!base.startsWith("track_")) base = "track_" + base;
        info.tomiName = uniqueName(base, usedNames);
        tracks.push_back(info);
    }
    songEnd = std::ceil(songEnd / beatsPerBar - 1e-6) * beatsPerBar;

    // Section occurrences from markers.
    std::vector<Occurrence> occurrences;
    std::vector<var> markers;
    if (const auto* list = snap["markers"].getArray()) for (const auto& m : *list) markers.push_back(m);
    std::stable_sort(markers.begin(), markers.end(), [](const var& a, const var& b) { return (double)a["startBeat"] < (double)b["startBeat"]; });
    for (size_t i = 0; i < markers.size(); ++i) {
        Occurrence o;
        o.name = markers[i]["name"].toString().trim();
        o.markerId = markers[i]["id"].toString();
        o.start = (double)markers[i]["startBeat"];
        o.end = !markers[i]["endBeat"].isVoid() ? (double)markers[i]["endBeat"]
            : (i + 1 < markers.size() ? (double)markers[i + 1]["startBeat"] : std::max(songEnd, o.start));
        if (o.end - o.start < stepBeats) continue;
        o.bars = std::max(1, (int)std::llround((o.end - o.start) / beatsPerBar));
        if (std::abs(o.bars * beatsPerBar - (o.end - o.start)) > stepBeats)
            warnings.add("Section " + o.name + " is not a whole number of bars; rounded to " + String(o.bars));
        occurrences.push_back(o);
    }
    if (occurrences.empty() && songEnd > 0) {
        Occurrence o;
        o.name = "Main";
        o.start = 0; o.end = songEnd;
        o.bars = std::max(1, (int)std::llround(songEnd / beatsPerBar));
        occurrences.push_back(o);
        warnings.add("The project has no markers; the whole song is one section");
    }
    if (!occurrences.empty() && occurrences.front().start > stepBeats)
        warnings.add("Content before the first marker is not included");

    // Node registries.
    std::set<String> usedNodeNames;
    for (const auto& t : tracks) usedNodeNames.insert(t.tomiName.toLowerCase());
    Array<var> clipNodes, transformNodes, links, sectionNodes, structure;
    std::map<String, String> clipByKey, transformByKey;
    std::map<String, String> sectionByName; // marker name -> section node name
    std::map<String, String> sectionContent; // section node -> content key of its first occurrence
    Array<var> sameContent;
    Array<var> occurrenceRows;
    var trackIds(new DynamicObject());
    for (const auto& t : tracks) trackIds.getDynamicObject()->setProperty(t.tomiName, t.id);

    auto transformNode = [&](const String& type, const var& sequence, const String& hint) {
        const auto key = type + "|" + JSON::toString(sequence, true);
        if (auto found = transformByKey.find(key); found != transformByKey.end()) return found->second;
        const auto name = uniqueName("transform_" + slug(hint), usedNodeNames);
        transformNodes.add(Array<var>{name, type, sequence});
        transformByKey[key] = name;
        return name;
    };

    auto clipNotes = [&](const TrackInfo& t, double from, double to) {
        std::vector<NoteEvent> notes;
        if (const auto* clips = t.state["clips"].getArray()) for (const auto& c : *clips) {
            if (c["type"].toString() != "midi" || (bool)c["muted"]) continue;
            const double cs = c["startBeat"], ce = cs + (double)c["lengthBeats"];
            if (ce <= from + 1e-9 || cs >= to - 1e-9) continue;
            if (const auto* list = c["notes"].getArray()) for (const auto& n : *list) {
                if ((bool)n["muted"]) continue;
                const double s = cs + (double)n["startBeat"];
                if (s < from - 1e-6 || s >= to - 1e-6) continue;
                const double e = std::min(s + (double)n["lengthBeats"], std::min(ce, to));
                notes.push_back({(int)n["pitch"], ticks(s - from), std::max<int64>(1, ticks(e - s)), (int)n["velocity"]});
            }
        }
        std::sort(notes.begin(), notes.end());
        return notes;
    };

    auto placements = [&](const TrackInfo& t, double from, double to) {
        std::vector<Placement> out;
        if (const auto* clips = t.state["clips"].getArray()) for (const auto& c : *clips) {
            if (c["type"].toString() != "audio" || (bool)c["muted"]) continue;
            const double cs = c["startBeat"], cl = c["lengthBeats"];
            if (cs + cl <= from + 1e-9 || cs >= to - 1e-9) continue;
            Placement pl;
            pl.file = c["file"].toString();
            pl.label = c["name"].toString();
            pl.reversed = (bool)c["reversed"];
            pl.start = cs - from;
            pl.length = std::min(cs + cl, to) - std::max(cs, from);
            pl.offset = (double)c["offsetBeats"] + std::max(0.0, from - cs);
            if (pl.start < 0) pl.start = 0;
            out.push_back(pl);
        }
        std::sort(out.begin(), out.end(), [](const Placement& a, const Placement& b) { return a.start < b.start; });
        return out;
    };

    auto midiTypeFor = [&](const TrackInfo& t, const std::vector<NoteEvent>& notes, int bars) -> String {
        const auto lower = (t.name + " " + t.tomiName).toLowerCase();
        int maxPoly = 0, lowest = 127, highest = 0;
        for (const auto& n : notes) {
            int poly = 0;
            for (const auto& m : notes) if (m.start <= n.start && m.start + m.length > n.start) ++poly;
            maxPoly = std::max(maxPoly, poly);
            lowest = std::min(lowest, n.pitch);
            highest = std::max(highest, n.pitch);
        }
        if (lower.contains("bass") || lower.contains(String::fromUTF8("贝斯")) || (maxPoly <= 1 && highest < 55)) return "Bass";
        if (lower.contains("arp")) return "Arp";
        if (maxPoly >= 3) return highest - lowest > 28 ? "Composite" : "Chord";
        const double perBeat = notes.size() / std::max(1.0, bars * beatsPerBar);
        if (maxPoly <= 1 && perBeat >= 2.0) {
            std::set<int> classes;
            for (const auto& n : notes) classes.insert(n.pitch % 12);
            if (classes.size() <= 4) return "Arp";
        }
        return lower.contains("chord") || lower.contains("pad") || maxPoly == 2 ? "Chord" : "Melody";
    };

    auto grooveFor = [&](const std::vector<NoteEvent>& notes, int bars) -> String {
        std::set<int64> onsets;
        for (const auto& n : notes) onsets.insert(n.start);
        const double perBar = onsets.size() / (double)std::max(1, bars);
        return perBar <= 2.0 ? "Plain" : perBar <= 6.0 ? "Normal" : perBar <= 12.0 ? "Fast" : "Rapid";
    };

    auto rootProgression = [&](const std::vector<NoteEvent>& notes, int bars) -> var {
        if (notes.empty()) return {};
        const auto barTicks = ticks(beatsPerBar);
        std::vector<int> degrees;
        int last = 1;
        for (int bar = 0; bar < bars; ++bar) {
            int low = 128;
            const int64 at = bar * barTicks;
            for (const auto& n : notes)
                if (n.start <= at + ticks(stepBeats) && n.start + n.length > at) low = std::min(low, n.pitch);
            if (low == 128) for (const auto& n : notes)
                if (n.start >= at && n.start < at + barTicks) { low = std::min(low, n.pitch); }
            if (low < 128) last = degreeOf(low % 12, keyRoot, steps);
            degrees.push_back(last);
        }
        int group = bars;
        for (int g = 1; g <= bars; ++g) {
            if (bars % g) continue;
            bool uniform = true;
            for (int i = 0; i < bars && uniform; ++i) uniform = degrees[(size_t)i] == degrees[(size_t)(i - i % g)];
            if (uniform) { group = g; break; }
        }
        Array<var> out;
        for (int i = 0; i < bars; i += group) out.add(degrees[(size_t)i]);
        return out;
    };

    // Content of one occurrence for every track, as a comparable key and the links it implies.
    struct CellLink { String transform, clip, track; };
    auto describeOccurrence = [&](const Occurrence& o, std::vector<CellLink>* emit) {
        String contentKey;
        const int totalSteps = o.bars * stepsPerBar;
        for (const auto& t : tracks) {
            if (t.mode == "midi") {
                const auto notes = clipNotes(t, o.start, o.end);
                contentKey << t.id << "{" << noteKey(notes) << "}";
                if (!emit || notes.empty()) continue;
                const auto barTicks = ticks(beatsPerBar);
                const int period = shortestPeriod(o.bars, [&](int pBars) {
                    const auto span = pBars * barTicks;
                    std::vector<NoteEvent> head, shifted;
                    for (const auto& n : notes) {
                        if (n.start + n.length > span && n.start < span) return false; // crosses the period edge
                        (n.start < span ? head : shifted).push_back(n);
                    }
                    std::vector<NoteEvent> expected;
                    for (int r = 1; r < o.bars / pBars; ++r)
                        for (auto n : head) { n.start += r * span; expected.push_back(n); }
                    std::sort(expected.begin(), expected.end());
                    return expected == shifted;
                });
                std::vector<NoteEvent> clipEvents;
                for (const auto& n : notes) if (n.start < period * barTicks) clipEvents.push_back(n);
                const auto key = "midi|" + noteKey(clipEvents) + "|" + String(period);
                String clipName;
                if (auto found = clipByKey.find(key); found != clipByKey.end()) clipName = found->second;
                else {
                    const auto type = midiTypeFor(t, clipEvents, period);
                    String label = slug(t.name);
                    if (const auto* clips = t.state["clips"].getArray()) for (const auto& c : *clips)
                        if ((double)c["startBeat"] < o.end && (double)c["startBeat"] + (double)c["lengthBeats"] > o.start
                            && !c.hasProperty("patternId") && c["name"].toString().isNotEmpty() && c["name"].toString() != "MIDI") { label = slug(c["name"].toString()); break; }
                    if (label.startsWith("clip_")) label = label.substring(5);
                    clipName = uniqueName("clip_" + (label.isEmpty() ? slug(t.name) : label), usedNodeNames);
                    clipNodes.add(Array<var>{clipName, "Midi", type, period, grooveFor(clipEvents, period), var(),
                        type == "Melody" ? var() : rootProgression(clipEvents, period)});
                    clipByKey[key] = clipName;
                }
                var sequence;
                if (period < o.bars) {
                    std::vector<int> s((size_t)(period * stepsPerBar), 1);
                    s[0] = 2;
                    sequence = actionArray(s);
                }
                emit->push_back({transformNode("general_transform", sequence, period < o.bars ? "loop_" + String(period) + "bar" : "whole"), clipName, t.tomiName});
            } else if (t.mode == "drums") {
                const auto notes = clipNotes(t, o.start, o.end);
                contentKey << t.id << "{" << noteKey(notes) << "}";
                if (!emit || notes.empty()) continue;
                std::map<int, std::vector<int>> onsets;
                for (const auto& n : notes) {
                    auto& row = onsets[n.pitch];
                    if (row.empty()) row.assign((size_t)totalSteps, 0);
                    const int step = (int)std::llround((n.start / ticksPerBeat) / stepBeats);
                    if (step >= 0 && step < totalSteps) row[(size_t)step] = 2;
                }
                for (auto& [note, row] : onsets) {
                    const auto pad = t.pads.count(note) ? t.pads.at(note) : var();
                    auto file = pad["libraryPath"].toString();
                    if (file.isEmpty()) file = pad["file"].toString();
                    const auto stem = file.isNotEmpty() ? File(file).getFileNameWithoutExtension()
                        : (pad["name"].toString().isNotEmpty() ? pad["name"].toString() : "pad_" + String(note));
                    const auto key = "pad|" + (file.isNotEmpty() ? file : t.id + ":" + String(note));
                    String clipName;
                    if (auto found = clipByKey.find(key); found != clipByKey.end()) clipName = found->second;
                    else {
                        clipName = uniqueName("clip_" + slug(stem), usedNodeNames);
                        clipNodes.add(Array<var>{clipName, "Audio", audioTypeFor(stem, note, false), keywordsFor(stem), false, false});
                        clipByKey[key] = clipName;
                    }
                    const int period = shortestPeriod(o.bars, [&](int pBars) {
                        const int span = pBars * stepsPerBar;
                        for (int i = span; i < totalSteps; ++i) if (row[(size_t)i] != row[(size_t)(i % span)]) return false;
                        return true;
                    });
                    std::vector<int> seq(row.begin(), row.begin() + period * stepsPerBar);
                    emit->push_back({transformNode("drum_transform", actionArray(seq), audioTypeFor(stem, note, false).toLowerCase() + "_pattern"), clipName, t.tomiName});
                }
            } else {
                const auto list = placements(t, o.start, o.end);
                for (const auto& pl : list)
                    contentKey << t.id << "{" << pl.file << ":" << (int)pl.reversed << ":" << ticks(pl.start) << ":" << ticks(pl.length) << ":" << ticks(pl.offset) << "}";
                if (!emit || list.empty()) continue;
                std::map<String, std::vector<Placement>> byFile;
                for (const auto& pl : list) byFile[pl.file + (pl.reversed ? "|r" : "")].push_back(pl);
                const double sectionBeats = o.bars * beatsPerBar;
                for (const auto& [fileKey, group] : byFile) {
                    const auto stem = File(group.front().file).getFileNameWithoutExtension();
                    const bool reversed = group.front().reversed;
                    const auto type = audioTypeFor(stem, -1, reversed);
                    const bool oneShotKind = type == "Kick" || type == "Snare" || type == "Clap" || type == "Snap" || type == "ClosedHihat"
                        || type == "OpenHihat" || type == "Rides" || type == "Cymbal" || type == "Percussion";
                    const bool shortHits = std::all_of(group.begin(), group.end(), [&](const Placement& pl) { return pl.length <= beatsPerBar / 2 + 1e-6; });
                    const bool isFxType = type == "Riser" || type == "SweepUp" || type == "SweepDown" || type == "Impact" || type == "SubDrop"
                        || type == "ReverseCymbal" || type == "BuildUp" || type == "DrumFill" || type.startsWith("Reverse");
                    String transform;
                    bool loop = false;
                    if (group.size() >= 2 && shortHits && (oneShotKind || group.size() >= 4)) {
                        std::vector<int> row((size_t)totalSteps, 0);
                        for (const auto& pl : group) {
                            const int step = (int)std::llround(pl.start / stepBeats);
                            if (step >= 0 && step < totalSteps) row[(size_t)step] = 2;
                        }
                        const int period = shortestPeriod(o.bars, [&](int pBars) {
                            const int span = pBars * stepsPerBar;
                            for (int i = span; i < totalSteps; ++i) if (row[(size_t)i] != row[(size_t)(i % span)]) return false;
                            return true;
                        });
                        std::vector<int> seq(row.begin(), row.begin() + period * stepsPerBar);
                        transform = transformNode("drum_transform", actionArray(seq), type.toLowerCase() + "_pattern");
                    } else if (group.size() == 1 && group.front().length < sectionBeats - stepBeats
                               && std::abs(group.front().start + group.front().length - sectionBeats) <= stepBeats && group.front().start > stepBeats
                               && (isFxType || group.front().length <= sectionBeats / 2)) {
                        transform = transformNode("fx_transform", false, "riser_end");
                    } else if (group.size() == 1 && group.front().start <= stepBeats && isFxType
                               && group.front().length < sectionBeats - stepBeats) {
                        transform = transformNode("fx_transform", true, "faller_start");
                    } else {
                        std::vector<int> row((size_t)totalSteps, 0);
                        double clipBeats = 0;
                        for (const auto& pl : group) {
                            const int first = std::max(0, (int)std::llround(pl.start / stepBeats));
                            const int count = std::max(1, (int)std::llround(pl.length / stepBeats));
                            for (int i = first; i < std::min(totalSteps, first + count); ++i) row[(size_t)i] = i == first ? 2 : 1;
                            clipBeats = std::max(clipBeats, pl.length);
                        }
                        loop = group.size() >= 2 || clipBeats >= beatsPerBar - 1e-6;
                        const int clipBars = std::max(1, (int)std::ceil(clipBeats / beatsPerBar - 1e-6));
                        const int period = shortestPeriod(o.bars, [&](int pBars) {
                            if (pBars < clipBars) return false;
                            const int span = pBars * stepsPerBar;
                            for (int i = span; i < totalSteps; ++i) if (row[(size_t)i] != row[(size_t)(i % span)]) return false;
                            return true;
                        });
                        const bool whole = group.size() == 1 && group.front().start <= stepBeats / 2 && group.front().offset <= stepBeats / 2;
                        var sequence;
                        if (!(whole && period == o.bars)) {
                            std::vector<int> seq(row.begin(), row.begin() + period * stepsPerBar);
                            sequence = actionArray(seq);
                        }
                        transform = transformNode("general_transform", sequence, sequence.isVoid() ? "whole" : "pattern");
                    }
                    const auto key = "audio|" + fileKey;
                    String clipName;
                    if (auto found = clipByKey.find(key); found != clipByKey.end()) clipName = found->second;
                    else {
                        clipName = uniqueName("clip_" + slug(stem), usedNodeNames);
                        clipNodes.add(Array<var>{clipName, "Audio", type, keywordsFor(stem), loop, reversed});
                        clipByKey[key] = clipName;
                    }
                    emit->push_back({transform, clipName, t.tomiName});
                }
            }
        }
        return contentKey;
    };

    std::map<String, String> firstKeyByName;
    for (const auto& o : occurrences) {
        auto contentKey = describeOccurrence(o, nullptr);
        contentKey = String(o.bars) + "#" + contentKey;
        const auto found = sectionByName.find(o.name.toLowerCase());
        String nodeName;
        if (found == sectionByName.end()) {
            nodeName = o.name.isEmpty() ? String("Section") : o.name;
            nodeName = uniqueName(nodeName.replaceCharacters("\r\n\t", "   "), usedNodeNames);
            sectionByName[o.name.toLowerCase()] = nodeName;
            sectionNodes.add(Array<var>{nodeName, sectionType(o.name), o.bars});
            for (const auto& [otherName, otherKey] : sectionContent)
                if (otherKey == contentKey && contentKey.length() > 8)
                    sameContent.add(object({{"section", nodeName}, {"sameContentAs", otherName}}));
            sectionContent[nodeName] = contentKey;
            std::vector<CellLink> cells;
            describeOccurrence(o, &cells);
            for (const auto& cell : cells)
                links.add(nodeName + "->" + cell.transform + "->" + cell.clip + "->" + cell.track);
        } else {
            nodeName = found->second;
            if (sectionContent[nodeName] != contentKey)
                warnings.add("Section " + nodeName + " at beat " + String(o.start, 2)
                    + " differs from its first occurrence; the first occurrence is exported");
        }
        structure.add(nodeName);
        occurrenceRows.add(object({{"section", nodeName}, {"markerId", o.markerId.isEmpty() ? var() : var(o.markerId)},
            {"startBeat", o.start}, {"endBeat", o.end}, {"bars", o.bars}}));
    }

    Array<var> trackNodes;
    for (const auto& t : tracks) trackNodes.add(Array<var>{t.tomiName, t.mode == "midi" ? "Midi" : "Audio"});

    static const char* pitchNames[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    auto tomi = object({{"Structure", structure}, {"Sections", sectionNodes}, {"Tracks", trackNodes},
        {"Clips", clipNodes}, {"Transformations", transformNodes}, {"Links", links}});
    double bpm = 120;
    if (const auto* tempos = snap["tempoMap"].getArray(); tempos && !tempos->isEmpty() && (*tempos)[0].hasProperty("bpm"))
        bpm = (*tempos)[0]["bpm"];
    return object({{"tomi", tomi}, {"warnings", warnings}, {"sameContent", sameContent},
        {"occurrences", occurrenceRows}, {"trackIds", trackIds},
        {"context", object({{"bpm", bpm}, {"key", String(pitchNames[((keyRoot % 12) + 12) % 12]) + " " + keyScale},
            {"beatsPerBar", beatsPerBar}, {"stepsPerBar", stepsPerBar}})}});
}
}
