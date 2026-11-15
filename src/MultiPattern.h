#pragma once
#include "Commands.h"

namespace afm {
inline const juce::Identifier patternProperty("AFM_PATTERN_ID");
inline const juce::Identifier patternInstanceProperty("AFM_PATTERN_INSTANCE_ID");
inline const juce::Identifier patternTrimmedProperty("AFM_PATTERN_TRIMMED");

juce::Array<juce::var> patternsSnapshot(te::Edit&);
double patternLengthForClip(const te::MidiClip&);
void syncPatternClipEdits(te::MidiClip&);
void refreshVersionPattern(te::MidiClip&);
void stripPatternLinkState(juce::ValueTree&, juce::UndoManager* = nullptr);
void unlinkDuplicatedTrackPatterns(te::AudioTrack&);
void clearPatternSceneCell(Session&, te::Clip&);
void removeTrackFromPatterns(te::Edit&, te::AudioTrack&);

juce::var movePatternClipGroup(Session&, te::Clip&, double newStart, te::AudioTrack* targetTrack);
juce::var duplicatePatternClipGroup(Session&, te::Clip&, double newStart, te::AudioTrack* targetTrack);
juce::var resizePatternClipGroup(Session&, te::Clip&, double newStart, double newLength);
void expandPatternDeleteGroup(te::Edit&, te::Clip::Array& clips);
}
