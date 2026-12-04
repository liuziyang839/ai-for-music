#pragma once
#include "Session.h"
#include "BuiltinDynamicsDSP.h"

namespace afm {
void registerBuiltinDynamics(te::Engine&);
bool isBuiltinDynamics(const te::Plugin&);
bool isBuiltinDynamicsType(const String&);
int builtinDynamicsSidechainChannels(const te::Plugin&);
var builtinDynamicsStatistics(te::Plugin&);
void addBuiltinDynamicsParameterMetadata(te::Plugin&, const String& parameterId, juce::DynamicObject&);
struct BuiltinFactorySound {
    builtin::DynamicsKind kind;
    const char* name;
    builtin::Values values;
};
const std::vector<BuiltinFactorySound>& builtinDynamicsFactorySounds();
bool isBuiltinConvolution(const te::Plugin&);
/** The convolution reverb's loaded file, for plugin.state. */
var builtinImpulseState(te::Plugin&);
/** Copies `source` into <project>/Assets/Impulses (unless already inside the project), points the reverb at it
    and selects "loaded file" as the source, in one undo transaction. */
var loadBuiltinImpulse(te::Plugin&, const juce::File& source, const juce::File& projectFolder, juce::UndoManager*);
}
