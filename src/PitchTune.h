#pragma once
#include "Session.h"

namespace afm {
inline constexpr auto pitchTuneType = "afm_pitch_tune";
void registerPitchTune(te::Engine&);
bool isPitchTune(const te::Plugin&);
var pitchTuneTelemetry(te::Plugin&, const var&);
var pitchTuneMidiSource(te::Plugin&, const var&, bool set);
void storePitchTunePresetRouting(te::Plugin&, juce::ValueTree&);
void restorePitchTunePresetRouting(te::Plugin&, const juce::ValueTree&, juce::UndoManager&);
void addPitchTuneParameterMetadata(te::Plugin&, const String&, juce::DynamicObject&);
}
