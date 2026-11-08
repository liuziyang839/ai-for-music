#pragma once
#include "Session.h"

namespace afm {
juce::ReferenceCountedArray<te::MacroParameter> trackMacros(te::AudioTrack&);
String controllingMacro(const te::Plugin&, const String& parameterId);
void refreshMacroValues(te::Plugin&);
void refreshMappedParameters(te::Plugin&);
juce::ValueTree saveMacroBank(te::AudioTrack&);
void validateMacroBank(const juce::ValueTree&, const te::Plugin::Array&);
void loadMacroBank(te::AudioTrack&, const juce::ValueTree&, const te::Plugin::Array&);
void remapRackMacroSources(te::AudioTrack& original, te::AudioTrack& duplicate, const juce::Array<te::Plugin*>&);
}
