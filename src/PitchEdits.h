#pragma once
#include "PitchEditModel.h"
#include <juce_data_structures/juce_data_structures.h>

namespace afm {
struct PitchPublication {
    juce::ValueTree properties{"AFM_PITCH_PROPERTIES"};
};
juce::var runPitchWorker(const juce::File& configFile);
}
