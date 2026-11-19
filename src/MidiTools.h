#pragma once
#include "Session.h"

namespace afm {
inline constexpr auto originalStartProperty = "AFM_ORIGINAL_START";
inline constexpr auto originalLengthProperty = "AFM_ORIGINAL_LENGTH";
inline constexpr auto noteIdProperty = "AFM_NOTE_ID";
bool isProjectScaleMode(const String&);
inline const juce::Identifier midiEditorType("AFM_MIDI_EDITOR"), clipScaleType("AFM_SCALE");
var midiEditorSettings(const te::Edit&);
std::vector<int> midiScalePitches(int root, const String& mode);
var clipScaleSettings(const te::MidiClip&);
var executeMidiTools(Session&, const String&, const var&);
var mergeMidiClips(Session&, const var&);
void markMidiSplit(te::MidiClip&);
void shiftOriginalTiming(juce::ValueTree, double beats);
juce::MidiMessageSequence midiToolsPlayback(const te::MidiList&, te::MidiClip&, te::MidiList::TimeBase, bool mpe);
}
