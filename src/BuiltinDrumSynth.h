#pragma once
#include "Session.h"

namespace afm {
void registerBuiltinDrumSynth(te::Engine&);
bool isBuiltinDrumSynth(const te::Plugin&);
bool isBuiltinDrumSynthType(const String&);
// plugin.telemetry for afm_drumsynth: voices, peak, per-drum envelope levels (0..1, for pad lights), hit counters,
// the drum list (id, name, GM note) and the note map ({"light": true} omits the static lists, for meter pushes).
var builtinDrumSynthStatistics(te::Plugin&, const var& request);
void addBuiltinDrumSynthParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
}
