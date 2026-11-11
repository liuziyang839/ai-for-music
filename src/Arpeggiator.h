#pragma once
#include "Session.h"

namespace afm {
inline constexpr auto arpeggiatorType = "afm_arpeggiator";
void registerArpeggiator(te::Engine&);
var arpeggiatorSettings(const te::AudioTrack&);
var arpeggiatorCommand(Session&, const String&, const var&);
}
