#pragma once
#include "Session.h"

namespace afm {
void registerBuiltinMultisample(te::Engine&);
bool isBuiltinMultisample(const te::Plugin&);
bool isBuiltinMultisampleType(const String&);
// plugin.telemetry for afm_multisample: voices, peak, disk underruns, key states, keyswitch,
// loading status and an instrument summary ({"light": true} omits the key map, for meter pushes).
var builtinMultisampleStatistics(te::Plugin&, const var& request);
var builtinMultisampleSnapshot(te::Plugin&);  // small summary for session snapshots
void addBuiltinMultisampleParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
// multisample.load / multisample.get / multisample.presets / multisample.library
var executeMultisampleCommand(Session&, const String& method, const var& params);
bool isMultisampleReadOnly(const String& method);
inline constexpr auto multisamplePathProperty = "instrumentPath", multisampleProgramProperty = "instrumentProgram";
}
