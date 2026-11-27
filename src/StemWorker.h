#pragma once
#include "AnalysisTypes.h"
namespace afm::stems {
juce::var downloadModel(const juce::var&, const juce::File& applicationFolder, const analysis::Progress&);
juce::var separateFile(const juce::var&, const juce::File& applicationFolder, const analysis::Progress&);
}
