#pragma once
#include "Session.h"

namespace afm {
void registerBuiltinEPiano(te::Engine&);
bool isBuiltinEPiano(const te::Plugin&);
bool isBuiltinEPianoType(const String&);
// plugin.telemetry for afm_epiano: voices, peak, sustain pedal, sounding keys [[note, level 0..1]] for the key lights,
// and (unless {"light": true}, used by meter pushes) the models with their keyboard ranges, the bell ratio and latency.
var builtinEPianoStatistics(te::Plugin&, const var& request);
void addBuiltinEPianoParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
}
