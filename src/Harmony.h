#pragma once
#include "Timeline.h"

namespace afm {
struct HarmonyChord {
    String id, quality;
    double start, end, phase = 0;
    int root, inversion = 0;
    std::optional<int> bass;
    bool operator==(const HarmonyChord&) const = default;
};

struct HarmonyKey {
    double beat;
    int root;
    String scale;
    bool operator==(const HarmonyKey&) const = default;
};

struct HarmonyMap {
    std::vector<HarmonyChord> chords;
    std::vector<HarmonyKey> keys;
};

inline const juce::Identifier harmonyPartType("AFM_HARMONY_PART");

HarmonyMap readHarmony(const te::Edit&);
void setHarmony(te::Edit&, const HarmonyMap&, juce::UndoManager*);
void applyHarmonyMap(te::Edit&, const HarmonyMap&);
var harmonySnapshot(const te::Edit&, bool catalog = false);
var harmonyPartSnapshot(const te::Clip&);
void validateHarmony(const HarmonyMap&, const te::tempo::Sequence&);
std::optional<juce::Array<var>> planLinkedHarmony(const te::Clip&, double start, double end);
void replaceHarmonyNotes(te::MidiClip&, const juce::Array<var>&);
void refreshVersionHarmony(te::MidiClip&);
std::vector<int> harmonyTones(const HarmonyChord&);
std::optional<HarmonyChord> detectHarmonyChord(const std::vector<int>& pitches, double start, double end);
}
