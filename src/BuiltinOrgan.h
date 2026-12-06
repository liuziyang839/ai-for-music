#pragma once
#include "Session.h"

namespace afm {
void registerBuiltinOrgan(te::Engine&);
bool isBuiltinOrgan(const te::Plugin&);
bool isBuiltinOrganType(const String&);
// plugin.telemetry for afm_organ: held keys (MIDI notes) for the key lights, peak, the percussion envelope, and the
// Leslie's horn and drum speeds (Hz) and angles (radians) for the rotor screen; the full form adds the 91 wheel
// frequencies and the manual's range ({"light": true}, used by meter pushes, omits them).
var builtinOrganStatistics(te::Plugin&, const var& request);
void addBuiltinOrganParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
}
