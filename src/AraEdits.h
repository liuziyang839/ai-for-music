#pragma once
#include "Session.h"

namespace afm {
juce::var araCommand(Session&, const String&, const juce::var&);
juce::var araClipSummary(te::AudioClipBase&);
te::AudioClipBase* araClipForPlugin(te::Edit&, const String& instanceId);
void refreshAraClips(te::Edit&);
}
