#pragma once
#include "Session.h"

namespace afm {
void registerBuiltinGranular(te::Engine&);
bool isBuiltinGranular(const te::Plugin&);
bool isBuiltinGranularType(const String&);
// plugin.telemetry for afm_granular: voices, peak, sustain pedal, sounding notes [[note, level 0..1]], the sounding grains
// [[read head 0..1, rate, pan]], the source length and imported file, the live scope, and (unless {"light": true}, used
// by meter pushes) the source overview (256 [min, max] columns), the source names and the polyphony.
var builtinGranularStatistics(te::Plugin&, const var& request);
void addBuiltinGranularParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
// granular.load {instanceId, path}: imports an audio file (empty path drops it) and selects it as the source; undoable.
var executeGranularCommand(Session&, const String& method, const var& params);
inline constexpr auto granularSourceProperty = "granularSource";
}
