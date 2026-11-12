#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_data_structures/juce_data_structures.h>

namespace afm {
struct SyntheticDrum { int note, choke; juce::String name; juce::File file; };
std::vector<SyntheticDrum> generateSyntheticKit(const juce::File& folder, int style);
juce::ValueTree syntheticKitPresetAssets(const juce::File& folder, int style);
}
