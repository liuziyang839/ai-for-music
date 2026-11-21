#pragma once
#include "ExportFormat.h"

namespace afm {
void encodeExport(juce::AudioFormatReader&, const juce::File&, const AudioExportFormat&, juce::DynamicObject&);
var measureExportLoudness(juce::AudioFormatReader&);
}
