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
}
