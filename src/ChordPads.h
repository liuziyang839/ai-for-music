#pragma once
#include "Session.h"
#include <optional>
#include <span>
#include <vector>

namespace afm {
inline constexpr auto chordPadsType = "afm_chord_pads";

struct ChordPad {
    int root = 0;
    String quality = "major";
    int inversion = 0;
    std::optional<int> bass;
    bool operator==(const ChordPad&) const = default;
};

struct ChordPadSettings {
    bool enabled = false;
    std::vector<ChordPad> pads;
    int triggerNote = 36;
    int octave = 4;
    bool voiceLeading = true;
    String spread = "close";
    bool bass = true;
    int strumMs = 0;
    bool operator==(const ChordPadSettings&) const = default;
};

void registerChordPads(te::Engine&);
String chordPadSymbol(const ChordPad&);
std::vector<ChordPad> suggestChordPads(int root, const String& scale, const String& style = "triads");
std::vector<int> chordPadVoicing(const ChordPad& pad, const ChordPadSettings& settings, std::span<const int> previousNotes = {});
bool hasChordPadsPreset(const te::AudioTrack&);
bool isChordPadsInAudioGraph(const te::AudioTrack&);
var chordPadsSettings(const te::AudioTrack&);
var chordPadsCommand(Session&, const String& method, const var& params);
juce::ValueTree saveChordPadsPreset(const te::AudioTrack&);
void validateChordPadsPreset(const juce::ValueTree&);
void loadChordPadsPreset(te::AudioTrack&, const juce::ValueTree&);
void releaseTrackChordPads(te::AudioTrack&, bool deletingTrack = false);
void releaseEditChordPads(te::Edit&);
void beginChordPadsRecording(te::Edit&, te::TimePosition start);
void finalizeChordPadsRecording(te::Edit&, te::TimePosition start, te::TimePosition end, const te::Clip::Array& recordedClips, bool discard);
}
