#pragma once
#include "Session.h"
namespace afm {
juce::var exchangeMidi(Session&, const String& method, const juce::var& params);
}
