#pragma once
#include "Session.h"
#include "BuiltinAnalysisDSP.h"

namespace afm {
void registerBuiltinAnalysis(te::Engine&);
bool isBuiltinAnalysis(const te::Plugin&);
bool isBuiltinAnalysisType(const String&);
const char* builtinAnalysisType(const String&);
var builtinAnalysisStatistics(te::Plugin&);
var subscribeBuiltinAnalysis(te::Plugin&, const var&);
var resetBuiltinAnalysis(te::Plugin&);
// Match EQ: the spectral equaliser learns the long-term average spectrum of its input.
void setBuiltinEqLearning(te::Plugin&, bool);
bool builtinEqLearning(te::Plugin&);
builtin::LearnedSpectrum builtinEqLearned(te::Plugin&);
void addBuiltinAnalysisParameterMetadata(te::Plugin&, const String&, juce::DynamicObject&);
struct AnalysisFactorySound {
    builtin::AnalysisKind kind;
    const char* name;
    builtin::AnalysisValues values;
};
const std::vector<AnalysisFactorySound>& builtinAnalysisFactorySounds();
var benchmarkBuiltinAnalysisWrappers(Session&);
}
