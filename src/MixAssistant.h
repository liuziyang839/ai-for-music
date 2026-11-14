#pragma once
#include "Session.h"

namespace afm {

juce::String computeMixSourceFingerprint(Session& session);
juce::var runMixWorkerProcess(const juce::File& configFile, const juce::File& settingsDir);

} // namespace afm
