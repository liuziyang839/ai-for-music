#pragma once
#include "Session.h"

namespace afm {
inline constexpr int slicePadSampleRate = 48000;
inline constexpr int offlineRenderBlockSize = 512;
String transientSourceVersion(const juce::File&);
void writeSlicePadFiles(juce::AudioFormatReader&, const juce::File& folder, const String& frameCounts);
}
