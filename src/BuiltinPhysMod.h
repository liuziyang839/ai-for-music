#pragma once
#include "Session.h"

namespace afm {
void registerBuiltinPhysMod(te::Engine&);
bool isBuiltinPhysMod(const te::Plugin&);
bool isBuiltinPhysModType(const String&);
// plugin.telemetry for afm_physmod: voices, peak, sustain pedal, sounding notes [[note, level 0..1]] for the key lights,
// the live scope, and (unless {"light": true}, used by meter pushes) the materials' mode tables and the polyphony.
var builtinPhysModStatistics(te::Plugin&, const var& request);
void addBuiltinPhysModParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
}
