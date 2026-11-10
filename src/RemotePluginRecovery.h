#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <memory>
#include <vector>

namespace afm::remotePlugin {
// Values follow the original JUCE hosted parameter list. The complete immutable
// recovery point is copied under one lock, rather than sampling live values.
std::vector<float> cachedParameterValues(juce::AudioPluginInstance&);
// Pins the latest accepted raw state and parameter tuple for calls on this
// thread. Nested pins are supported; releasing the returned guard restores the
// previous pin. The storage identity outlives a proxy, so retained guards never
// reference a destroyed processor. A guard may safely be released elsewhere.
std::shared_ptr<void> pinRecoveryExport(juce::AudioPluginInstance&);
}
