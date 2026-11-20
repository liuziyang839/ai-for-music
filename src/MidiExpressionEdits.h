#pragma once
#include "Commands.h"

namespace afm {
var midiControllerSnapshot(te::MidiClip&);
var noteExpressionSnapshot(const te::MidiNote&, double from, double to);
var trackMpeSnapshot(const te::AudioTrack&);
var executeMidiExpression(Session&, const String&, const var&);
}
